#include <windows.h>
#include <shlobj.h>

#include "include/cef_command_line.h"
#include "include/cef_sandbox_win.h"
#include "shell_app.h"
#include "runtime.h"
#include "frameless_dialog.h"
#include "process_privilege.h"
#include "vulkan_cleanup.h"

namespace {
struct ComApartment {
  HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
struct ScopedHandle {
  HANDLE handle = nullptr;
  ~ScopedHandle() { if (handle) CloseHandle(handle); }
};
void WaitForPreviousInstance(const std::string& pid_text) {
  if (pid_text.empty() || pid_text.size() > 10) return;
  DWORD pid = 0;
  for (unsigned char c : pid_text) {
    if (c < '0' || c > '9') return;
    pid = pid * 10 + (c - '0');
  }
  if (pid <= 4 || pid == GetCurrentProcessId()) return;
  HANDLE previous = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!previous) return;
  WaitForSingleObject(previous, 15000);
  CloseHandle(previous);
}
int RunMain(HINSTANCE instance, void* sandbox_info) {
  CefMainArgs args(instance);
  CefRefPtr<gamemate::ShellApp> app = new gamemate::ShellApp;
  const int subprocess_exit = CefExecuteProcess(args, app, sandbox_info);
  if (subprocess_exit >= 0) return subprocess_exit;
  ComApartment com;
  if (FAILED(com.result)) return 1;
  auto command = CefCommandLine::CreateCommandLine();
  command->InitFromString(GetCommandLineW());
  PWSTR local_app_data = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &local_app_data))) return 1;
  std::filesystem::path data = std::filesystem::path(local_app_data) / L"XinGameMate";
  CoTaskMemFree(local_app_data);
  if (command->HasSwitch("gamemate-cleanup-vulkan")) {
    if (command->HasSwitch("gamemate-data-dir")) {
      data = std::filesystem::path(command->GetSwitchValue("gamemate-data-dir").ToWString());
      if (!data.is_absolute()) return 1;
    }
    const bool purge_data = command->HasSwitch("gamemate-purge-data");
    const bool touch_registry = !command->HasSwitch("gamemate-no-registry");
    try {
      gamemate::CleanupVulkanForUninstall(data, purge_data, touch_registry);
      return 0;
    } catch (...) {
      return 1;
    }
  }
  if (!sandbox_info) {
    gamemate::FramelessMessageBox(nullptr, L"请通过 XinGameMate.exe 启动，浏览器沙箱必须保持启用。", L"Xin GameMate", MB_OK);
    return 1;
  }
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  wchar_t executable[32768]{};
  if (!GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)))) return 1;
  const auto assets = std::filesystem::path(executable).parent_path() / L"ui";
  if (!std::filesystem::is_regular_file(assets / L"index.html")) {
    gamemate::FramelessMessageBox(nullptr, L"未找到本地界面资源。请重新构建，或恢复程序旁的 ui 文件夹。", L"Xin GameMate", MB_OK);
    return 1;
  }
  const bool test_mode = command->HasSwitch("gamemate-test");
  if (test_mode && command->HasSwitch("gamemate-data-dir")) {
    data = std::filesystem::path(command->GetSwitchValue("gamemate-data-dir").ToWString());
    if (!data.is_absolute()) return 1;
  }
  if (command->HasSwitch("gamemate-wait-pid")) {
    WaitForPreviousInstance(command->GetSwitchValue("gamemate-wait-pid").ToString());
  }
  ScopedHandle instance_mutex;
  if (!test_mode) instance_mutex.handle = CreateMutexW(nullptr, FALSE, L"Local\\XinGameMate.Instance");
  std::error_code error;
  std::filesystem::create_directories(data / L"logs", error);
  if (error) {
    gamemate::FramelessMessageBox(nullptr, L"无法创建本机运行目录，请检查磁盘空间与目录权限。", L"Xin GameMate", MB_OK);
    return 1;
  }
  gamemate::SetLogFile(data / L"logs" / L"host.log");
  gamemate::Log("app.starting");
  if (gamemate::IsCurrentProcessElevated()) gamemate::Log("app.elevated");
  std::string update_url_override;
  bool update_dry_run = false;
  if (test_mode) {
    if (command->HasSwitch("gamemate-update-url")) {
      update_url_override = command->GetSwitchValue("gamemate-update-url").ToString();
    }
    update_dry_run = command->HasSwitch("gamemate-update-dry-run");
  }
  app->Configure(instance, assets, data, test_mode, std::move(update_url_override), update_dry_run);
  CefSettings settings;
  settings.command_line_args_disabled = true;
  settings.windowless_rendering_enabled = true;
  settings.log_severity = LOGSEVERITY_ERROR;
  CefString(&settings.log_file) = (data / L"logs" / L"cef.log").wstring();
  CefString(&settings.root_cache_path) = (data / L"cef").wstring();
  CefString(&settings.locale) = "zh-CN";
  settings.background_color = CefColorSetARGB(255, 12, 16, 24);
  if (test_mode && command->HasSwitch("gamemate-debug-port")) {
    const auto value = command->GetSwitchValue("gamemate-debug-port").ToString();
    unsigned port = 0;
    for (const unsigned char c : value) {
      if (c < '0' || c > '9' || port > 6553) return 1;
      port = port * 10 + (c - '0');
    }
    if (port < 1024 || port > 65535) return 1;
    settings.remote_debugging_port = port;
    gamemate::Log("app.test_mode");
  }
  if (!CefInitialize(args, settings, app, sandbox_info)) {
    const int code = CefGetExitCode();
    gamemate::Log("cef.initialize_ended", code);
    return code;
  }
  CefRunMessageLoop();
  gamemate::Log("cef.message_loop_exited");
  app->ReleaseWindow();
  gamemate::Log("cef.shutdown_started");
  CefShutdown();
  gamemate::Log("app.shutdown_complete");
  return 0;
}
}

CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE instance, LPWSTR, int, void* sandbox_info, cef_version_info_t*) {
  return RunMain(instance, sandbox_info);
}
