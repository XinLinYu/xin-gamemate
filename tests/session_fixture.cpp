// A local test window with a loaded graphics runtime; it does not draw or load an overlay.
#include <windows.h>
#include <shellapi.h>
#include <filesystem>
#include <string>

namespace {
HWND FindWindowFor(DWORD pid) {
  struct Query { DWORD pid; HWND window = nullptr; } query{pid};
  EnumWindows([](HWND window, LPARAM value) -> BOOL {
    auto& query = *reinterpret_cast<Query*>(value);
    DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
    if (pid == query.pid && IsWindowVisible(window)) { query.window = window; return FALSE; }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&query));
  return query.window;
}
bool FocusTarget(HWND window) {
  MSG message{}; PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
  ShowWindow(window, SW_SHOWNOACTIVATE);
  const DWORD current = GetCurrentThreadId();
  const DWORD target = GetWindowThreadProcessId(window, nullptr);
  const DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
  const bool target_attached = target && target != current && AttachThreadInput(current, target, TRUE);
  const bool foreground_attached = foreground && foreground != current && foreground != target && AttachThreadInput(current, foreground, TRUE);
  BringWindowToTop(window); SetForegroundWindow(window); SetFocus(window);
  if (foreground_attached) AttachThreadInput(current, foreground, FALSE);
  if (target_attached) AttachThreadInput(current, target, FALSE);
  return GetAncestor(GetForegroundWindow(), GA_ROOT) == window;
}
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_CLOSE) { DestroyWindow(window); return 0; }
  if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
  return DefWindowProcW(window, message, wparam, lparam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
#ifdef SESSION_LAUNCHER
  wchar_t path[32768]{}; GetModuleFileNameW(nullptr, path, 32768);
  const auto game = std::filesystem::path(path).parent_path() / L"GameMateSessionGame.exe";
  std::wstring command = L"\"" + game.wstring() + L"\"";
  STARTUPINFOW startup{sizeof(startup)}; PROCESS_INFORMATION process{};
  if (!CreateProcessW(game.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return 1;
  const auto pid = process.dwProcessId;
  CloseHandle(process.hThread); CloseHandle(process.hProcess);
  return static_cast<int>(pid);
#else
  int count = 0; auto args = CommandLineToArgvW(GetCommandLineW(), &count);
  if (count == 4 && (std::wstring_view(args[1]) == L"--reveal" || std::wstring_view(args[1]) == L"--foreground-reveal" || std::wstring_view(args[1]) == L"--focus" || std::wstring_view(args[1]) == L"--foreground-state")) {
    const auto host = static_cast<DWORD>(wcstoul(args[2], nullptr, 10));
    const auto target = FindWindowFor(static_cast<DWORD>(wcstoul(args[3], nullptr, 10)));
    const bool foreground = std::wstring_view(args[1]) == L"--foreground-reveal";
    const bool focus_only = std::wstring_view(args[1]) == L"--focus";
    const bool focus_state = std::wstring_view(args[1]) == L"--foreground-state";
    LocalFree(args);
    if (!target) return 2;
    if (focus_state) return GetAncestor(GetForegroundWindow(), GA_ROOT) == target ? 0 : 3;
    const bool focused = FocusTarget(target);
    if (focus_only) return focused ? 0 : 3;
    HWND control = nullptr;
    while ((control = FindWindowExW(HWND_MESSAGE, control, L"XinGameMate.OverlayControl", nullptr))) {
      DWORD pid = 0; GetWindowThreadProcessId(control, &pid);
      if (pid != host) continue;
      if (foreground) {
        if (!focused) return 3;
      }
      SendMessageW(control, WM_APP + (foreground ? 68 : 67), 0, reinterpret_cast<LPARAM>(target));
      return 0;
    }
    return 4;
  }
  LocalFree(args);
  const auto graphics = LoadLibraryW(L"d3d11.dll");
  if (!graphics) return 5;
  WNDCLASSW type{}; type.hInstance = instance; type.lpfnWndProc = WindowProc; type.lpszClassName = L"GameMate.SessionFixture";
  if (!RegisterClassW(&type)) return 6;
  const auto title = L"Session fixture " + std::to_wstring(GetCurrentProcessId());
  const auto window = CreateWindowW(type.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW,
      200, 160, 420, 300, nullptr, nullptr, instance, nullptr);
  if (!window) return 7;
  ShowWindow(window, SW_SHOWNOACTIVATE);
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
  FreeLibrary(graphics);
  return 0;
#endif
}
