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

  // Portrait proportional default sizing across 4K, 2K, 1080p, 720p, and 21:9 ultrawide.
  const auto b4k = DefaultCompanionBounds({0, 0, 3840, 2160}, 144, true);
  const auto b2k = DefaultCompanionBounds({0, 0, 2560, 1440}, 120, true);
  const auto b1080 = DefaultCompanionBounds({0, 0, 1920, 1080}, 96, true);
  const auto b219 = DefaultCompanionBounds({0, 0, 3440, 1440}, 96, true);
  const auto b720 = DefaultCompanionBounds({0, 0, 1280, 720}, 96, true);
  check((b4k.right - b4k.left) < (b4k.bottom - b4k.top) && (b4k.bottom - b4k.top) == 1577 && (b4k.right - b4k.left) == 887 &&
        b4k.right == 3840 - MulDiv(kDefaultCompanionRightMarginDip, 144, 96), "4K game default is portrait and right-docked");
  check((b2k.bottom - b2k.top) == 1051 && (b2k.right - b2k.left) == 591 &&
        b2k.right == 2560 - MulDiv(kDefaultCompanionRightMarginDip, 120, 96), "2K 125% DPI game default matches 4K screen proportion");
  check((b1080.bottom - b1080.top) == 788 && (b1080.right - b1080.left) == 443 &&
        b1080.right == 1920 - kDefaultCompanionRightMarginDip, "1080p game default matches 4K/2K screen proportion");
  check((b219.right - b219.left) == 591 && (b219.bottom - b219.top) == 1051 &&
        b219.right == 3440 - kDefaultCompanionRightMarginDip, "21:9 ultrawide keeps portrait aspect without stretching");
  check((b720.right - b720.left) == kDefaultPortraitMinWidthDip && (b720.bottom - b720.top) == 526, "720p game default enforces minimum portrait width");

  // Proportional game placement capture and cross-resolution restore.
  const RECT area_4k{0, 0, 3840, 2160}, area_2k{0, 0, 2560, 1440}, area_uw{0, 0, 3440, 1440};
  const RECT custom_4k{2860, 220, 2860 + 920, 220 + 1620};
  const auto captured_4k = CaptureGamePlacement(custom_4k, area_4k);
  const auto restored_4k = RestoreGameBounds(captured_4k, area_4k, 144);
  check(std::abs((restored_4k.right - restored_4k.left) - 920) <= 1 && std::abs((restored_4k.bottom - restored_4k.top) - 1620) <= 1 &&
        std::abs(restored_4k.left - 2860) <= 1 && std::abs(restored_4k.top - 220) <= 1, "proportional placement round-trips accurately at same resolution");
  const auto restored_2k = RestoreGameBounds(captured_4k, area_2k, 120);
  check(std::abs((restored_2k.bottom - restored_2k.top) - 1080) <= 1 && std::abs((restored_2k.right - restored_2k.left) - 613) <= 2 &&
        restored_2k.right >= 2560 - 60 && restored_2k.right <= 2560, "4K resized placement scales cleanly to 2K while staying right-aligned");
  const auto restored_uw = RestoreGameBounds(captured_4k, area_uw, 96);
  check(std::abs((restored_uw.right - restored_uw.left) - (restored_2k.right - restored_2k.left)) <= 2 &&
        restored_uw.right >= 3440 - 90, "16:9 placement keeps aspect ratio and right alignment on 21:9 ultrawide");

  // Edge hit-testing & 5-state cursor bitmap checks.
  check(overlay::EdgeHitTest(2, 2, 440, 780, 96) == HTTOPLEFT &&
        overlay::HitTestToCursorKind(HTTOPLEFT) == overlay::kCursorSizeNWSE, "top-left corner maps to NWSE resize cursor");
  check(overlay::EdgeHitTest(438, 2, 440, 780, 96) == HTTOPRIGHT &&
        overlay::HitTestToCursorKind(HTTOPRIGHT) == overlay::kCursorSizeNESW, "top-right corner maps to NESW resize cursor");
  check(overlay::EdgeHitTest(2, 300, 440, 780, 96) == HTLEFT &&
        overlay::HitTestToCursorKind(HTLEFT) == overlay::kCursorSizeWE, "left edge maps to WE resize cursor");
  check(overlay::EdgeHitTest(200, 778, 440, 780, 96) == HTBOTTOM &&
        overlay::HitTestToCursorKind(HTBOTTOM) == overlay::kCursorSizeNS, "bottom edge maps to NS resize cursor");
  check(overlay::EdgeHitTest(200, 300, 440, 780, 96) == 0 &&
        overlay::HitTestToCursorKind(0) == overlay::kCursorArrow, "interior maps to normal arrow cursor");
  for (int kind = 0; kind < overlay::kCursorCount; ++kind) {
    unsigned char glyph[overlay::kCursorSize * overlay::kCursorSize * 4]{};
    overlay::PaintCursorGlyph(kind, glyph, overlay::kCursorSize * 4);
    int opaque = 0, transparent = 0;
    for (int i = 0; i < overlay::kCursorSize * overlay::kCursorSize; ++i) {
      if (glyph[i * 4 + 3] > 200) ++opaque;
      else if (glyph[i * 4 + 3] == 0) ++transparent;
    }
    check(opaque > 20 && transparent > 200, "software cursor glyph has both visible stroke and transparent background");
  }

  // v3 settings round-trip and one-time v1/v2 migration (resetting landscape bounds while preserving opacity).
  CompanionSettings settings;
  settings.desktop = {-800, 50, 700, 500, 144, true};
  settings.game = {7500, 6250, 9500, 4800, true};
  settings.opacity = 35;
  const auto encoded = EncodeCompanionSettings(settings);
  const auto restored = DecodeCompanionSettings(encoded);
  check(restored && EncodeCompanionSettings(*restored) == encoded, "v3 desktop and proportional game settings round trip independently");
  const auto migrated_v1 = DecodeCompanionSettings("1 85 1 24 24 640 480 96 1 24 24 800 600 120");
  check(migrated_v1 && migrated_v1->opacity == 85 && migrated_v1->migrated_legacy_default &&
        !migrated_v1->desktop.saved && !migrated_v1->game.saved, "v1 legacy landscape settings reset to portrait defaults while preserving opacity");
  const auto migrated_v2 = DecodeCompanionSettings("2 70 1 100 100 960 640 96 1 50 60 1200 800 120");
  check(migrated_v2 && migrated_v2->opacity == 70 && migrated_v2->migrated_legacy_default &&
        !migrated_v2->desktop.saved && !migrated_v2->game.saved, "v2 legacy landscape settings reset once to portrait defaults while preserving opacity");
  for (const char* invalid : {
      "",
      "1 0",
      "1 101",
      "4 100 0 24 24 440 780 96 0 7300 5625 10000 5000",
      "3 100 0 24 24 440 780 96 1 0 5625 10000 5000",
      "3 100 0 24 24 440 780 96 1 7300 5625 10001 5000",
      "1 100 0 0 0 640 480 0 0 0 0 640 480 96"}) {
    check(!DecodeCompanionSettings(invalid), "malformed window settings are rejected");
  }
  check(!DecodeCompanionSettings(encoded + " trailing"), "extra fields are rejected");
  std::cout << checks << " companion checks, " << failures << " failures\n"; return failures ? 1 : 0;
}
