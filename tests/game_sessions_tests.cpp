#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include "game_sessions.h"
#include "game_library.h"
#include "local_data.h"
#include "process_privilege.h"

namespace {
HWND Window(DWORD pid) {
  struct Query { DWORD pid; HWND window = nullptr; } query{pid};
  EnumWindows([](HWND window, LPARAM value) -> BOOL {
    auto& query = *reinterpret_cast<Query*>(value); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
    if (pid == query.pid && IsWindowVisible(window)) { query.window = window; return FALSE; }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&query));
  return query.window;
}
struct Child {
  HANDLE handle = nullptr; DWORD pid = 0;
  Child() = default;
  explicit Child(const std::filesystem::path& executable) {
    std::wstring command = L"\"" + executable.wstring() + L"\"";
    STARTUPINFOW startup{sizeof(startup)}; PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) throw std::runtime_error("Cannot create owned fixture");
    handle = process.hProcess; pid = process.dwProcessId; CloseHandle(process.hThread);
  }
  Child(const Child&) = delete;
  ~Child() { Close(); }
  HWND WaitWindow() const {
    for (unsigned attempt = 0; attempt < 100; ++attempt) { if (const auto window = Window(pid)) return window; Sleep(30); }
    throw std::runtime_error("Owned fixture window unavailable");
  }
  void Close() {
    if (!handle) return;
    if (const auto window = Window(pid)) PostMessageW(window, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(handle, 3000) != WAIT_OBJECT_0) { TerminateProcess(handle, 1); WaitForSingleObject(handle, 3000); }
    CloseHandle(handle); handle = nullptr;
  }
};
}

int wmain(int argc, wchar_t** argv) {
  if (argc != 4) return 2;
  const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const auto temporary = std::filesystem::temp_directory_path();
  const auto root = temporary / (L"gamemate-sessions-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  if (!std::filesystem::equivalent(root.parent_path(), temporary) || !root.filename().wstring().starts_with(L"gamemate-sessions-")) return 3;
  int checks = 0, result = 0;
  auto check = [&](bool condition, const char* name) { ++checks; if (!condition) throw std::runtime_error(name); };
  auto rejects = [&](auto operation, const char* name) { bool failed = false; try { operation(); } catch (const std::exception&) { failed = true; } check(failed, name); };
  try {
    auto library = std::make_shared<gamemate::GameLibrary>(root);
    auto a = library->PrepareManual(argv[1]), b = library->PrepareManual(argv[2]), launcher = library->PrepareManual(argv[3]);
    library->Import({a.id}, "Same title"); library->Import({b.id}, "Same title"); library->Import({launcher.id});
    library->data().WriteEntry(a.id, "records", "A records"); library->data().WriteEntry(b.id, "records", "B records");
    gamemate::GameSessions sessions(library);
    auto state = [&](const std::string& id) { for (const auto& item : sessions.States()) if (item.id == id) return item; throw std::runtime_error("Missing session: " + sessions.error()); };
    sessions.Refresh();
    check(state(a.id).status == "unconfirmed", "absence of evidence is not a running game");
    sessions.Reveal(a.id); sessions.SetPage(a.id, "search");
    Child first(argv[1]); const auto first_window = first.WaitWindow();
    sessions.Refresh();
    check(state(a.id).status == "running", "external fixture startup is detected through the real process");
    check(state(a.id).first_reveal && state(a.id).page == "records", "actual startup resets a previously viewed entry to its first reveal");
    const auto target = gamemate::GameSessions::Capture(first_window);
    check(target && target->pid == first.pid && target->created, "captured identity includes real PID and creation time");
    check(sessions.Match(*target) == std::vector<std::string>{a.id}, "actual executable selects its entry");
    auto stale = *target; ++stale.created;
    check(!gamemate::GameSessions::IsCurrent(stale), "stale creation time cannot select a reused PID");
    rejects([&] { sessions.Bind(stale, b.id); }, "stale confirmation cannot persist a binding");
    check(library->ProcessBindings().empty(), "rejected confirmation leaves persistent matches unchanged");
    check(sessions.Reveal(a.id).page == "records", "first reveal selects records");
    sessions.SetPage(a.id, "search");
    check(sessions.Reveal(a.id).page == "search", "later reveal restores the same entry page");
    ShowWindow(first_window, SW_HIDE); sessions.Refresh();
    check(state(a.id).status == "running", "losing a window does not imply that its process exited");
    ShowWindow(first_window, SW_SHOWNOACTIVATE);
    Child boot(argv[3]);
    check(WaitForSingleObject(boot.handle, 5000) == WAIT_OBJECT_0, "launcher exits independently of its game");
    DWORD child_pid = 0; GetExitCodeProcess(boot.handle, &child_pid);
    Child child; child.pid = child_pid;
    child.handle = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, child_pid);
    check(child.handle && child_pid > 4, "launcher returns a live owned game process");
    child.WaitWindow(); sessions.Refresh();
    check(state(a.id).processes == 2 && state(launcher.id).processes == 0, "launcher PID is not counted as actual game evidence");
    first.Close(); sessions.Refresh();
    check(state(a.id).status == "running" && state(a.id).processes == 1 && !state(a.id).first_reveal, "remaining game keeps the current play session after launcher and sibling exits");
    child.Close(); sessions.Refresh();
    check(state(a.id).status == "exited" && state(a.id).first_reveal, "confirmed last process exit ends the session");
    Child again(argv[1]); again.WaitWindow(); sessions.Refresh(); sessions.Reveal(a.id); sessions.SetPage(a.id, "search");
    const auto generation = state(a.id).generation;
    again.Close(); Child replacement(argv[1]); replacement.WaitWindow(); sessions.Refresh();
    check(state(a.id).generation > generation && state(a.id).first_reveal, "process replacement between snapshots starts a new session");
    Child other(argv[2]); const auto other_target = gamemate::GameSessions::Capture(other.WaitWindow()); sessions.Refresh();
    check(sessions.Match(*other_target) == std::vector<std::string>{b.id}, "same names in different installations do not share identity");
    sessions.Bind(*other_target, a.id); sessions.Refresh();
    check(sessions.Match(*other_target) == std::vector<std::string>{a.id}, "explicit correction overrides the original path rule");
    check(library->data().ReadEntry(a.id, "records") == "A records" && library->data().ReadEntry(b.id, "records") == "B records", "correction never merges entry data");
    {
      gamemate::GameSessions reopened(library); reopened.Refresh();
      check(reopened.Match(*other_target) == std::vector<std::string>{a.id}, "new session service restores the saved installation match");
      check(reopened.Reveal(a.id).page == "records", "software restart starts with a first reveal even while game remains alive");
    }
    library->Remove(a.id); sessions.Forget(a.id); sessions.Refresh();
    check(library->ProcessBindings().empty(), "entry removal cascades persistent match cleanup");
    rejects([&] { sessions.Bind(*other_target, a.id); }, "late correction cannot revive a deleted entry");
    check(sessions.Match(*other_target) == std::vector<std::string>{b.id}, "other installation rules remain after deletion");
    check(library->List().size() == 2, "observing an unimported running program never auto-adds it");
    const auto current = gamemate::GameSessions::Capture(replacement.WaitWindow());
    rejects([&] { sessions.Bind(*current, b.id); }, "an unimported foreground program cannot be bound before library import");
    const auto candidate = library->PrepareManual(current->executable);
    library->Import({candidate.id}, "Imported current game");
    const auto added = library->Find(candidate.id);
    check(added.id != a.id && library->List().size() == 3, "normal library import creates a fresh entry before companion use");
    check(!library->data().ReadEntry(added.id, "records"), "readded installation does not restore deleted records");
    Microsoft::WRL::ComPtr<IShellLinkW> link; Microsoft::WRL::ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&file)) ||
        FAILED(link->SetPath(argv[2])) || FAILED(link->SetArguments(L"--different-install"))) throw std::runtime_error("Cannot create shared launcher fixture");
    const auto shortcut = root / L"shared.lnk";
    if (FAILED(file->Save(shortcut.c_str(), TRUE))) throw std::runtime_error("Cannot save shared launcher fixture");
    const auto shared = library->PrepareManual(shortcut); library->Import({shared.id});
    library->BindProcess(b.id, other_target->executable);
    check(sessions.Match(*other_target).empty(), "an old binding does not override a newly ambiguous shared program");
    rejects([&] { sessions.Bind(*other_target, b.id); }, "shared program without installation evidence cannot be persisted");
    auto platform = *other_target; platform.executable = root / L"Steam.exe";
    library->data().WriteEntry(b.id, "recognition.platform-fixture", gamemate::CanonicalProgramPath(platform.executable));
    check(gamemate::GameSessions::IsPlatformClient(platform) && sessions.Match(platform).empty(), "platform client cannot become a game through stale metadata");
    {
      auto steam_library = std::make_shared<gamemate::GameLibrary>(root / L"steam-profile");
      const auto steam_candidate = steam_library->PrepareManual(argv[1]);
      gamemate::Statement insert(steam_library->data().database(), "INSERT INTO games(id,name,source,launch,identity,cover) VALUES(?,'Steam fixture','steam','steam://run/4242',?,'')");
      insert.Bind(1, steam_candidate.id);
      insert.Bind(2, "steam:" + gamemate::CanonicalProgramPath(std::filesystem::path(argv[1]).parent_path())); insert.Row();
      gamemate::GameSessions steam_sessions(steam_library); steam_sessions.Refresh();
      check(steam_sessions.Match(*current) == std::vector<std::string>{steam_candidate.id}, "external process under a Steam installation matches its stable entry");
      auto outside = *current;
      outside.executable = std::filesystem::path(std::filesystem::path(argv[1]).parent_path().wstring() + L"-other") / std::filesystem::path(argv[1]).filename();
      check(steam_sessions.Match(outside).empty(), "Steam directory prefix cannot match a sibling installation");
      check(steam_library->Find(steam_candidate.id).launch == "steam://run/4242", "running detection preserves the normal Steam launch entry");
    }
    check(gamemate::ClassifyAccessDenied(false, true) == gamemate::AccessStatus::PrivilegeMismatch, "non-elevated host + elevated target classifies as privilege_mismatch");
    check(gamemate::ClassifyAccessDenied(false, false) == gamemate::AccessStatus::ProtectedProcess, "non-elevated host + non-elevated denied target classifies as protected_process");
    check(gamemate::ClassifyAccessDenied(false, std::nullopt) == gamemate::AccessStatus::ProtectedProcess, "unreadable token defaults to protected_process instead of guessing elevation");
    check(gamemate::ClassifyAccessDenied(true, true) == gamemate::AccessStatus::ProtectedProcess, "elevated host + elevated denied target classifies as protected_process");
    check(gamemate::ClassifyAccessDenied(true, false) == gamemate::AccessStatus::ProtectedProcess, "elevated host + non-elevated denied target classifies as protected_process");
    check(std::string(gamemate::AccessStatusName(gamemate::AccessStatus::PrivilegeMismatch)) == "privilege_mismatch", "privilege_mismatch wire name");
    check(std::string(gamemate::AccessStatusName(gamemate::AccessStatus::ProtectedProcess)) == "protected_process", "protected_process wire name");
    check(gamemate::IsPidElevated(GetCurrentProcessId()).has_value(), "current process token elevation is readable");
    check(gamemate::IsPidElevated(GetCurrentProcessId()).value() == gamemate::IsCurrentProcessElevated(), "PID elevation probe agrees with current process elevation");
    sessions.Refresh();
    check(state(added.id).access_status == "ok" && state(added.id).access_error == 0, "accessible running fixture reports ok access_status");
    check(sessions.CheckAccess(*current).access_status == "ok", "CheckAccess reports ok on accessible owned fixture");
    {
      gamemate::CrossIntegrityMappingSecurity security;
      check(security.get() != nullptr, "cross-integrity shared-memory security descriptor builds cleanly");
      const std::wstring map_name = L"Local\\XinGameMate.SecTest." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
      HANDLE created = CreateFileMappingW(INVALID_HANDLE_VALUE, security.get(), PAGE_READWRITE, 0, 4096, map_name.c_str());
      check(created != nullptr, "CreateFileMappingW succeeds with Medium-integrity SACL + User/Admin DACL");
      HANDLE opened = created ? OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, map_name.c_str()) : nullptr;
      check(opened != nullptr, "OpenFileMappingW(FILE_MAP_ALL_ACCESS) succeeds on cross-integrity mapping");
      if (opened) CloseHandle(opened);
      if (created) CloseHandle(created);
    }
    sessions.Stop();
    std::cout << checks << " game session checks passed\n";
  } catch (const std::exception& reason) { std::cerr << "FAIL: " << reason.what() << '\n'; result = 1; }
  if (SUCCEEDED(com)) CoUninitialize();
  std::error_code cleanup_error; std::filesystem::remove_all(root, cleanup_error);
  if (cleanup_error) { std::cerr << "Temporary session fixture cleanup failed\n"; result = 1; }
  return result;
}
