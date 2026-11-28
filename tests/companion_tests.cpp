#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <iostream>
#include <string>
#include <vector>
#include "companion_settings.h"
#include "frameless_dialog.h"

using namespace gamemate;
namespace {
bool dialog_seen = false, dialog_caption = false;
void CALLBACK CheckDialog(HWND, UINT, UINT_PTR, DWORD) {
  EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
    wchar_t name[32]{}; GetClassNameW(window, name, 32);
    if (wcscmp(name, L"#32770") || !IsWindowVisible(window)) return TRUE;
    dialog_seen = true;
    SendMessageW(window, WM_NCACTIVATE, FALSE, 0); SendMessageW(window, WM_NCACTIVATE, TRUE, 0);
    dialog_caption = (GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) != 0;
    PostMessageW(window, WM_COMMAND, IDCANCEL, 0);
    return TRUE;
  }, 0);
}
HWND FindHost(DWORD pid, const wchar_t* name) {
  struct Search { DWORD pid; const wchar_t* name; HWND window = nullptr; } search{pid, name};
  EnumWindows([](HWND window, LPARAM data) -> BOOL {
    auto& search = *reinterpret_cast<Search*>(data); DWORD owner = 0; GetWindowThreadProcessId(window, &owner);
    wchar_t name[128]{}; GetClassNameW(window, name, 128);
    if (owner == search.pid && wcscmp(name, search.name) == 0) { search.window = window; return FALSE; }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&search));
  return search.window;
}
void PrintRect(const RECT& r) { std::cout << "{\"x\":" << r.left << ",\"y\":" << r.top << ",\"width\":" << r.right-r.left << ",\"height\":" << r.bottom-r.top << '}'; }
bool FocusTarget(HWND window) {
  MSG message{}; PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
  const DWORD current = GetCurrentThreadId(), target = GetWindowThreadProcessId(window, nullptr), foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
  const bool target_attached = target && target != current && AttachThreadInput(current, target, TRUE);
  const bool foreground_attached = foreground && foreground != current && foreground != target && AttachThreadInput(current, foreground, TRUE);
  BringWindowToTop(window); SetForegroundWindow(window); SetFocus(window);
  if (foreground_attached) AttachThreadInput(current, foreground, FALSE);
  if (target_attached) AttachThreadInput(current, target, FALSE);
  return GetAncestor(GetForegroundWindow(), GA_ROOT) == window;
}
}
int main(int argc, char** argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (argc >= 3 && (std::string(argv[1]) == "--probe" || std::string(argv[1]) == "--occupy" || std::string(argv[1]) == "--hotkey")) {
    const auto shortcut = ParseShortcut(argv[2]); if (!shortcut) return 2;
    if (std::string(argv[1]) == "--hotkey") {
      std::vector<INPUT> keys;
      const auto add = [&](WORD code, bool up) { INPUT input{}; input.type = INPUT_KEYBOARD; input.ki.wVk = code; input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0; keys.push_back(input); };
      for (const auto [flag, code] : {std::pair{MOD_CONTROL, VK_CONTROL}, {MOD_ALT, VK_MENU}, {MOD_SHIFT, VK_SHIFT}, {MOD_WIN, VK_LWIN}}) if (shortcut->modifiers & flag) add(static_cast<WORD>(code), false);
      add(static_cast<WORD>(shortcut->key), false); add(static_cast<WORD>(shortcut->key), true);
      for (const auto [flag, code] : {std::pair{MOD_WIN, VK_LWIN}, {MOD_SHIFT, VK_SHIFT}, {MOD_ALT, VK_MENU}, {MOD_CONTROL, VK_CONTROL}}) if (shortcut->modifiers & flag) add(static_cast<WORD>(code), true);
      return SendInput(static_cast<UINT>(keys.size()), keys.data(), sizeof(INPUT)) == keys.size() ? 0 : 3;
    }
    if (!RegisterHotKey(nullptr, 10, shortcut->modifiers | MOD_NOREPEAT, shortcut->key)) return 1;
    if (std::string(argv[1]) == "--occupy") { std::cout << "ready" << std::endl; std::cin.get(); }
    UnregisterHotKey(nullptr, 10); return 0;
  }
  if (argc >= 4 && std::string(argv[1]) == "--window") {
    const DWORD pid = std::stoul(argv[2]);
    const HWND window = FindHost(pid, L"XinGameMate.CompanionWindow"), main = FindHost(pid, L"XinGameMate.MainWindow");
    if (!window || !main) return 2;
    const std::string action = argv[3];
    if (action == "hittest" && argc == 6) {
      POINT point{std::stoi(argv[4]), std::stoi(argv[5])}; ClientToScreen(window, &point);
      std::cout << "{\"hit\":" << SendMessageW(window, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y)) << "}\n"; return 0;
    }
    if (action == "focus-main") {
      if (!FocusTarget(main)) return 3;
    } else if (action == "activate") {
      SendMessageW(window, WM_NCACTIVATE, FALSE, 0); SendMessageW(window, WM_NCACTIVATE, TRUE, 0);
      RedrawWindow(window, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
      SendMessageW(main, WM_NCACTIVATE, FALSE, 0); SendMessageW(main, WM_NCACTIVATE, TRUE, 0);
      RedrawWindow(main, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    } else if (action == "click-entry") {
      if (!FocusTarget(window)) return 3;
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
      SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(20, 20));
    } else if (action == "move" && argc == 8) {
      if (!SetWindowPos(window, nullptr, std::stoi(argv[4]), std::stoi(argv[5]), std::stoi(argv[6]), std::stoi(argv[7]), SWP_NOZORDER | SWP_NOACTIVATE)) return 3;
      SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    } else if (action == "tray" && argc == 5) { SendMessageW(main, WM_COMMAND, std::stoul(argv[4]), 0); }
    else if (action != "snapshot") return 2;
    RECT bounds{}, client{}; GetWindowRect(window, &bounds); GetClientRect(window, &client);
    MONITORINFO monitor{sizeof(monitor)}; GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
    BYTE alpha = 0; DWORD flags = 0; GetLayeredWindowAttributes(window, nullptr, &alpha, &flags);
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    std::cout << "{\"mainVisible\":" << (IsWindowVisible(main) ? "true" : "false") << ",\"visible\":" << (IsWindowVisible(window) ? "true" : "false")
      << ",\"caption\":" << ((GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) ? "true" : "false")
      << ",\"mainCaption\":" << ((GetWindowLongPtrW(main, GWL_STYLE) & WS_CAPTION) ? "true" : "false")
      << ",\"mainForeground\":" << (GetAncestor(GetForegroundWindow(), GA_ROOT) == main ? "true" : "false")
      << ",\"transparent\":" << ((style & WS_EX_TRANSPARENT) ? "true" : "false") << ",\"topmost\":" << ((style & WS_EX_TOPMOST) ? "true" : "false")
      << ",\"alpha\":" << static_cast<unsigned>(alpha) << ",\"dpi\":" << GetDpiForWindow(window) << ",\"bounds\":"; PrintRect(bounds);
    std::cout << ",\"client\":"; PrintRect(client); std::cout << ",\"work\":"; PrintRect(monitor.rcWork); std::cout << "}\n"; return 0;
  }
  if (argc != 1) return 2;
  int checks = 0, failures = 0;
  const auto check = [&](bool condition, const char* name) { ++checks; if (!condition) { ++failures; std::cerr << name << '\n'; } };
  auto timer = SetTimer(nullptr, 0, 50, CheckDialog);
  const auto answer = FramelessMessageBox(nullptr, L"Frameless dialog verification", L"Xin GameMate", MB_OKCANCEL);
  KillTimer(nullptr, timer);
  check(dialog_seen && !dialog_caption && answer == IDCANCEL, "native fallback dialog stays frameless and retains cancellation");
  const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  Microsoft::WRL::ComPtr<IFileOpenDialog> picker;
  if (SUCCEEDED(com) && SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picker)))) {
    dialog_seen = false; dialog_caption = false;
    timer = SetTimer(nullptr, 0, 50, CheckDialog);
    HRESULT result;
    { const FramelessDialog chrome; result = picker->Show(nullptr); }
    KillTimer(nullptr, timer);
    check(dialog_seen && !dialog_caption && result == HRESULT_FROM_WIN32(ERROR_CANCELLED), "native file picker stays frameless and retains cancellation");
  } else check(false, "native file picker can be created");
  picker.Reset();
  if (SUCCEEDED(com)) CoUninitialize();
  for (const char* shortcut : {"Ctrl+Alt+0", "Ctrl+Alt+Space", "Ctrl+Alt+M", "Shift+F2", "Win+Ctrl+9", "Alt+PageDown", "Ctrl+ArrowLeft", "Ctrl+F24"}) check(ParseShortcut(shortcut).has_value(), shortcut);
  for (const char* shortcut : {"", "A", "Ctrl", "Ctrl+Ctrl+A", "Ctrl+Alt+", "Ctrl+F12", "Ctrl+F25", "Ctrl+F01", "Meta+A", "Ctrl+é", "Ctrl+Space+M"}) check(!ParseShortcut(shortcut), shortcut);
  check(SameShortcut(*ParseShortcut("Ctrl+Alt+0"), *ParseShortcut("Alt+Ctrl+0")), "modifier order has no effect on identity");
  {
    const auto toggle = ParseShortcut("Ctrl+Alt+0");
    const auto mode = ParseShortcut("Ctrl+Alt+M");
    RawHotkeyTracker tracker;
    // Bare '0' never triggers.
    check(tracker.Process('0', 0x0B, RI_KEY_MAKE, toggle, mode) == 0, "bare 0 does not trigger toggle");
    check(tracker.Process('0', 0x0B, RI_KEY_BREAK, toggle, mode) == 0, "0 release resets latch");
    // Left Ctrl + Left Alt + 0 triggers once, suppresses auto-repeat, resets on release.
    check(tracker.Process(VK_CONTROL, 0x1D, RI_KEY_MAKE, toggle, mode) == 0, "left ctrl down");
    check(tracker.Process(VK_MENU, 0x38, RI_KEY_MAKE, toggle, mode) == 0, "left alt down");
    check(tracker.Process('0', 0x0B, RI_KEY_MAKE, toggle, mode) == 1, "Ctrl+Alt+0 raw input triggers toggle");
    check(tracker.Process('0', 0x0B, RI_KEY_MAKE, toggle, mode) == 0, "held Ctrl+Alt+0 repeat is deduplicated");
    check(tracker.Process('0', 0x0B, RI_KEY_BREAK, toggle, mode) == 0, "0 release clears repeat latch");
    check(tracker.Process('M', 0x32, RI_KEY_MAKE, toggle, mode) == 2, "Ctrl+Alt+M raw input triggers mode toggle");
    check(tracker.Process('M', 0x32, RI_KEY_BREAK, toggle, mode) == 0, "M release clears latch");
    // Extra Shift modifier prevents false match.
    check(tracker.Process(VK_SHIFT, 0x2A, RI_KEY_MAKE, toggle, mode) == 0, "left shift down");
    check(tracker.Process('0', 0x0B, RI_KEY_MAKE, toggle, mode) == 0, "Ctrl+Alt+Shift+0 does not match Ctrl+Alt+0");
    check(tracker.Process('0', 0x0B, RI_KEY_BREAK, toggle, mode) == 0, "0 break after extra shift");
    check(tracker.Process(VK_SHIFT, 0x2A, RI_KEY_BREAK, toggle, mode) == 0, "left shift up");
    // Right Ctrl held while Left Ctrl released keeps Ctrl active.
    check(tracker.Process(VK_CONTROL, 0x1D, RI_KEY_MAKE | RI_KEY_E0, toggle, mode) == 0, "right ctrl down");
    check(tracker.Process(VK_CONTROL, 0x1D, RI_KEY_BREAK, toggle, mode) == 0, "left ctrl up keeps right ctrl");
    check(tracker.Process('0', 0x0B, RI_KEY_MAKE, toggle, mode) == 1, "Right Ctrl + Left Alt + 0 triggers toggle");
    check(tracker.Process('0', 0x0B, RI_KEY_BREAK, toggle, mode) == 0, "0 up");
    // ReconcileReleased clears missed modifier keyups after UAC/desktop switch.
    tracker.ReconcileReleased(false, false, false, false);
    check(tracker.Modifiers() == 0 && tracker.Process('0', 0x0B, RI_KEY_MAKE, toggle, mode) == 0,
          "reconciling released modifiers prevents stuck shortcut state");
  }
  const RECT work{-1920, 0, 0, 1080};
  auto bounds = FitCompanionBounds({5000, -5000, 5640, -4520}, work);
  check(bounds.left == -640 && bounds.top == 0 && bounds.right == 0 && bounds.bottom == 480, "missing monitor restores inside nearest work area");
  bounds = FitCompanionBounds({-9999, -9999, 9999, 9999}, {0, 0, 320, 200});
  check(bounds.left == 0 && bounds.top == 0 && bounds.right == 320 && bounds.bottom == 200, "small work area overrides minimum size");
  bounds = FitCompanionBounds({0, 0, 9000, 9000}, {0, 0, 12000, 12000}, 3200, 2400);
  check(bounds.right == overlay::kMaxWidth && bounds.bottom == overlay::kMaxHeight, "high DPI cannot exceed frame channel capacity");
  bounds = DefaultCompanionBounds({0, 0, 1920, 1080}, 96, true);
  check(bounds.right - bounds.left == 960 && bounds.bottom - bounds.top == 640 && bounds.left == 480 && bounds.top == 220, "1080p game default centers 960x640");
  bounds = DefaultCompanionBounds({0, 0, 2560, 1440}, 120, true);
  check(bounds.right - bounds.left == 1200 && bounds.bottom - bounds.top == 800, "1440p 125% DPI game default scales 960x640 DIP");
  bounds = DefaultCompanionBounds({0, 0, 1280, 720}, 96, true);
  check(bounds.right - bounds.left == 921 && bounds.bottom - bounds.top == 561, "720p game default caps proportionally to game area");
  CompanionSettings settings; settings.desktop = {-800, 50, 700, 500, 144, true}; settings.game = {120, 90, 600, 400, 96, true}; settings.opacity = 35;
  const auto encoded = EncodeCompanionSettings(settings);
  const auto restored = DecodeCompanionSettings(encoded);
  check(restored && EncodeCompanionSettings(*restored) == encoded, "desktop and game settings round trip independently");
  const auto migrated = DecodeCompanionSettings("1 85 1 24 24 640 480 96 1 24 24 800 600 120");
  check(migrated && migrated->opacity == 85 && migrated->migrated_legacy_default && !migrated->desktop.saved && !migrated->game.saved &&
        migrated->desktop.width == 960 && migrated->game.width == 960, "v1 legacy 640x480 defaults upgrade once to new default");
  const auto kept_v1_custom = DecodeCompanionSettings("1 90 1 100 100 720 520 96 1 50 60 800 500 96");
  check(kept_v1_custom && !kept_v1_custom->migrated_legacy_default && kept_v1_custom->desktop.saved && kept_v1_custom->desktop.width == 720 &&
        kept_v1_custom->game.saved && kept_v1_custom->game.width == 800, "v1 custom resized placements remain untouched");
  CompanionSettings v2_small; v2_small.game = {40, 40, 640, 480, 96, true}; v2_small.desktop = {40, 40, 640, 480, 96, true};
  const auto kept_v2_small = DecodeCompanionSettings(EncodeCompanionSettings(v2_small));
  check(kept_v2_small && !kept_v2_small->migrated_legacy_default && kept_v2_small->game.saved && kept_v2_small->game.width == 640, "v2 intentional 640x480 is never re-upgraded");
  for (const char* invalid : {"", "1 0", "1 101", "3 100 0 24 24 640 480 96 0 24 24 640 480 96", "1 100 0 0 0 640 480 0 0 0 0 640 480 96"}) check(!DecodeCompanionSettings(invalid), "malformed window settings are rejected");
  check(!DecodeCompanionSettings(encoded + " trailing"), "extra fields are rejected");
  std::cout << checks << " companion checks, " << failures << " failures\n"; return failures ? 1 : 0;
}
