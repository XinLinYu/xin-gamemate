#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

// Short-lived 32-bit attach helper (ADR 0017).
// Spawned silently by the x64 host only when attaching to a 32-bit (WOW64)
// game process. Performs the exact same target identity and same-directory DLL
// checks using standard 32-bit Win32 APIs, starts StartOverlay in the target,
// prints a single status line to stdout, and exits immediately.
namespace {
constexpr DWORD kHelperProtocolError = ERROR_INVALID_PARAMETER;

struct Failure {
  const char* stage;
  DWORD code;
};

void WritePipeLine(const char* text) {
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!out || out == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(out, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
}

int EmitError(const char* stage, DWORD code) {
  char buf[128]{};
  std::snprintf(buf, sizeof(buf), "ERR %s %lu\n", stage, static_cast<unsigned long>(code));
  WritePipeLine(buf);
  return 1;
}

std::filesystem::path SiblingOverlayDll() {
  wchar_t path[32768]{};
  GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  return std::filesystem::path(path).parent_path() / L"XinGameMate.Overlay.x86.dll";
}

bool RemoteModule(DWORD pid, const std::wstring& name, const std::filesystem::path& expected,
                  uintptr_t& out_base, Failure& out_failure) {
  out_base = 0;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
  if (snapshot == INVALID_HANDLE_VALUE) return true;
  MODULEENTRY32W entry{sizeof(entry)};
  if (Module32FirstW(snapshot, &entry)) {
    do {
      if (_wcsicmp(entry.szModule, name.c_str()) == 0) {
        if (!expected.empty() &&
            _wcsicmp(std::filesystem::path(entry.szExePath).lexically_normal().c_str(),
                     expected.lexically_normal().c_str()) != 0) {
          CloseHandle(snapshot);
          out_failure = {"module_identity", ERROR_REVISION_MISMATCH};
          return false;
        }
        out_base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
        break;
      }
    } while (Module32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return true;
}

bool ValidMappingName(const std::wstring& name) {
  if (name.size() < 26 || name.size() > 128) return false;
  return name.rfind(L"Local\\XinGameMate.Overlay.", 0) == 0 ||
         name.rfind(L"Local\\XinGameMate.OverlayTest.", 0) == 0;
}
}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return EmitError("helper_args", GetLastError());

  DWORD pid = 0;
  uint64_t created = 0;
  std::wstring mapping_name;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::wstring flag = argv[i];
    const std::wstring value = argv[i + 1];
    if (flag == L"--pid") {
      wchar_t* end = nullptr;
      const unsigned long parsed = std::wcstoul(value.c_str(), &end, 10);
      if (end && *end == L'\0') pid = static_cast<DWORD>(parsed);
    } else if (flag == L"--created") {
      wchar_t* end = nullptr;
      const unsigned long long parsed = std::wcstoull(value.c_str(), &end, 10);
      if (end && *end == L'\0') created = static_cast<uint64_t>(parsed);
    } else if (flag == L"--mapping") {
      mapping_name = value;
    }
  }
  LocalFree(argv);

  if (pid == 0 || created == 0 || !ValidMappingName(mapping_name)) {
    return EmitError("helper_args", kHelperProtocolError);
  }

  HANDLE process = OpenProcess(
      PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
          PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE,
      FALSE, pid);
  if (!process) return EmitError("open_process", GetLastError());

  FILETIME started{}, ended{}, kernel_time{}, user_time{};
  if (!GetProcessTimes(process, &started, &ended, &kernel_time, &user_time)) {
    const DWORD code = GetLastError();
    CloseHandle(process);
    return EmitError("process_identity", code);
  }
  const uint64_t actual_created =
      (static_cast<uint64_t>(started.dwHighDateTime) << 32) | started.dwLowDateTime;
  if (actual_created != created) {
    CloseHandle(process);
    return EmitError("process_identity", ERROR_INVALID_HANDLE);
  }

  USHORT machine = 0, native = 0;
  if (!IsWow64Process2(process, &machine, &native)) {
    const DWORD code = GetLastError();
    CloseHandle(process);
    return EmitError("architecture", code);
  }
  if (machine != IMAGE_FILE_MACHINE_I386) {
    CloseHandle(process);
    return EmitError("architecture", ERROR_EXE_MACHINE_TYPE_MISMATCH);
  }

  const auto dll = SiblingOverlayDll();
  if (!std::filesystem::is_regular_file(dll)) {
    CloseHandle(process);
    return EmitError("component_file", ERROR_FILE_NOT_FOUND);
  }

  uintptr_t existing_module = 0;
  Failure failure{};
  if (!RemoteModule(pid, dll.filename().wstring(), dll, existing_module, failure)) {
    CloseHandle(process);
    return EmitError(failure.stage, failure.code);
  }

  const std::wstring dll_path = dll.wstring();
  const size_t path_bytes = (dll_path.size() + 1) * sizeof(wchar_t);
  void* remote_path = VirtualAllocEx(process, nullptr, path_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!remote_path || !WriteProcessMemory(process, remote_path, dll_path.c_str(), path_bytes, nullptr)) {
    const DWORD code = GetLastError();
    if (remote_path) VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
    CloseHandle(process);
    return EmitError("load_parameter", code);
  }

  const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
  const FARPROC loader = kernel ? GetProcAddress(kernel, "LoadLibraryW") : nullptr;
  HMODULE loader_module = nullptr;
  if (loader) {
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(loader), &loader_module);
  }
  wchar_t loader_name[MAX_PATH]{};
  if (loader_module) GetModuleFileNameW(loader_module, loader_name, MAX_PATH);
  uintptr_t remote_base = 0;
  if (loader_module) {
    RemoteModule(pid, std::filesystem::path(loader_name).filename().wstring(), {}, remote_base, failure);
  }
  const auto remote_loader = remote_base && loader && loader_module
      ? reinterpret_cast<LPTHREAD_START_ROUTINE>(
            remote_base + reinterpret_cast<uintptr_t>(loader) - reinterpret_cast<uintptr_t>(loader_module))
      : nullptr;
  HANDLE load = remote_loader
      ? CreateRemoteThread(process, nullptr, 0, remote_loader, remote_path, 0, nullptr)
      : nullptr;
  if (!load) {
    const DWORD code = remote_loader ? GetLastError() : ERROR_MOD_NOT_FOUND;
    VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
    CloseHandle(process);
    return EmitError("load_component", code);
  }
  const DWORD wait = WaitForSingleObject(load, 3000);
  CloseHandle(load);
  if (wait == WAIT_OBJECT_0) {
    VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
  } else {
    const DWORD code = wait == WAIT_TIMEOUT ? WAIT_TIMEOUT : GetLastError();
    CloseHandle(process);
    return EmitError("load_component", code);
  }

  uintptr_t remote_module = 0;
  if (!RemoteModule(pid, dll.filename().wstring(), dll, remote_module, failure)) {
    CloseHandle(process);
    return EmitError(failure.stage, failure.code);
  }
  if (!remote_module) {
    CloseHandle(process);
    return EmitError("load_component", ERROR_DLL_INIT_FAILED);
  }

  HMODULE local = LoadLibraryExW(dll_path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
  const FARPROC entry = local ? GetProcAddress(local, "StartOverlay") : nullptr;
  const uintptr_t offset = entry ? reinterpret_cast<uintptr_t>(entry) - reinterpret_cast<uintptr_t>(local) : 0;
  if (local) FreeLibrary(local);
  if (!offset) {
    CloseHandle(process);
    return EmitError("component_export", ERROR_PROC_NOT_FOUND);
  }

  const size_t name_bytes = (mapping_name.size() + 1) * sizeof(wchar_t);
  void* remote_param = VirtualAllocEx(process, nullptr, name_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!remote_param || !WriteProcessMemory(process, remote_param, mapping_name.c_str(), name_bytes, nullptr)) {
    const DWORD code = GetLastError();
    if (remote_param) VirtualFreeEx(process, remote_param, 0, MEM_RELEASE);
    CloseHandle(process);
    return EmitError("worker_parameter", code);
  }

  DWORD thread_id = 0;
  HANDLE worker = CreateRemoteThread(
      process, nullptr, 0,
      reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_module + offset),
      remote_param, 0, &thread_id);
  if (!worker) {
    const DWORD code = GetLastError();
    VirtualFreeEx(process, remote_param, 0, MEM_RELEASE);
    CloseHandle(process);
    return EmitError("start_worker", code);
  }
  CloseHandle(worker);
  CloseHandle(process);

  char buf[128]{};
  std::snprintf(buf, sizeof(buf), "OK %lu %llx\n",
                static_cast<unsigned long>(thread_id),
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(remote_param)));
  WritePipeLine(buf);
  return 0;
}
