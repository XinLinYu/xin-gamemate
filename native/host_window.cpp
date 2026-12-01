#include "host_window.h"

#include <algorithm>
#include <dwmapi.h>
#include <stdexcept>
#include <windowsx.h>
#include "include/cef_app.h"
#include "policy.h"
#include "runtime.h"
#include "game_library.h"
#include "local_data.h"
#include "frameless_dialog.h"

namespace gamemate {
namespace {
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kQuitMessage = WM_APP + 2;
constexpr UINT kRefreshHitTestingMessage = WM_APP + 3;
constexpr UINT_PTR kUiReadyTimer = 1;
constexpr UINT kOpenCommand = 101;
constexpr UINT kExitCommand = 102;
constexpr UINT kCompanionCommand = 103, kEntryCommand = 104, kHideCompanionCommand = 105;
constexpr wchar_t kChildOriginalProc[] = L"XinGameMate.OriginalWindowProc";
constexpr wchar_t kChildHost[] = L"XinGameMate.HostWindow";

HICON LoadAppIcon(int size) {
  // Resource 101 is embedded in the staged CEF bootstrap by set-app-icon.ps1.
  HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
                                           IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
  if (!icon) Log("window.icon_load_failed", static_cast<int>(GetLastError()));
  return icon;
}
}

HostWindow::HostWindow(std::shared_ptr<GameLibrary> library, std::function<void()> quit,
                       std::function<void()> closed, bool companion)
    : companion_(companion), library_(std::move(library)), quit_(std::move(quit)), closed_(std::move(closed)) {}

HostWindow::~HostWindow() {
  RemoveTray();
  UpdateChildHitTesting(false);
  if (hwnd_) DestroyWindow(hwnd_);
  if (instance_) UnregisterClassW(companion_ ? L"XinGameMate.CompanionWindow" : L"XinGameMate.MainWindow", instance_);
  if (background_) DeleteObject(background_);
  if (icon_) DestroyIcon(icon_);
  if (small_icon_) DestroyIcon(small_icon_);
  if (draggable_region_) DeleteObject(draggable_region_);
}

bool HostWindow::Create(HINSTANCE instance) {
  instance_ = instance;
  {
    draggable_region_ = CreateRectRgn(0, 0, 0, 0);
    if (!draggable_region_) { Log("window.drag_region_failed", static_cast<int>(GetLastError())); return false; }
  }
  const UINT dpi = GetDpiForSystem();
  icon_ = LoadAppIcon(GetSystemMetricsForDpi(SM_CXICON, dpi));
  small_icon_ = LoadAppIcon(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
  if (!icon_ || !small_icon_) return false;
  const bool light_theme = library_->Preference(companion_ ? "companionThemeResolved" : "mainThemeResolved", "dark") == "light";
  WNDCLASSEXW window_class{sizeof(window_class)};
  window_class.style = CS_DBLCLKS;
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = instance;
  window_class.hIcon = icon_;
  window_class.hIconSm = small_icon_;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  background_ = CreateSolidBrush(light_theme ? RGB(245, 247, 251) : RGB(9, 12, 18));
  window_class.hbrBackground = background_;
  window_class.lpszClassName = companion_ ? L"XinGameMate.CompanionWindow" : L"XinGameMate.MainWindow";
  if (!RegisterClassExW(&window_class)) {
    Log("window.register_failed", static_cast<int>(GetLastError()));
    return false;
  }
  POINT cursor{};
  GetCursorPos(&cursor);
  MONITORINFO monitor{sizeof(monitor)};
  GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor);
  RECT initial{};
  if (companion_) {
    initial = DefaultCompanionBounds(monitor.rcWork, static_cast<int>(dpi), false);
  } else {
    const int width = std::min(MulDiv(1280, dpi, 96), static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
    const int height = std::min(MulDiv(1000, dpi, 96), static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
    const int left = monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2;
    const int top = monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2;
    initial = {left, top, left + width, top + height};
  }
  hwnd_ = CreateWindowExW(companion_ ? WS_EX_TOPMOST | WS_EX_LAYERED : 0, window_class.lpszClassName, L"Xin GameMate", (WS_OVERLAPPEDWINDOW & ~WS_CAPTION) | WS_POPUP | WS_CLIPCHILDREN,
                         initial.left, initial.top, initial.right - initial.left, initial.bottom - initial.top,
                         nullptr, nullptr, instance, this);
  if (!hwnd_) { Log("window.create_failed", static_cast<int>(GetLastError())); return false; }
  placement_dpi_ = GetDpiForWindow(hwnd_);
  if (companion_) { surface_ = new OffscreenView(hwnd_); ApplyOpacity(); }
  const BOOL dark = light_theme ? FALSE : TRUE;
  DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  {
    const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    const MARGINS frame{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd_, &frame);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  }
  taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
  graceful_quit_ = RegisterWindowMessageW(L"XinGameMate.GracefulQuit");
  if (!companion_ && graceful_quit_) {
    // Allow a standard-privilege installer/uninstaller to gracefully close an elevated session.
    ChangeWindowMessageFilterEx(hwnd_, graceful_quit_, MSGFLT_ALLOW, nullptr);
  }
  if (!companion_) AddTray();
  if (!companion_) Show();
  Log("window.created");
  return true;
}

void HostWindow::AddTray() {
  NOTIFYICONDATAW data{sizeof(data)};
  data.hWnd = hwnd_;
  data.uID = 1;
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  data.uCallbackMessage = kTrayMessage;
  data.hIcon = small_icon_;
  wcscpy_s(data.szTip, L"Xin GameMate — 双击打开主界面");
  tray_available_ = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
  if (tray_available_) {
    data.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &data);
  } else {
    Log("tray.unavailable", static_cast<int>(GetLastError()));
    if (!IsWindowVisible(hwnd_)) Show();
  }
}

void HostWindow::RemoveTray() {
  if (!tray_available_) return;
  NOTIFYICONDATAW data{sizeof(data)};
  data.hWnd = hwnd_;
  data.uID = 1;
  Shell_NotifyIconW(NIM_DELETE, &data);
  tray_available_ = false;
}

bool HostWindow::ShowTrayNotification(const std::wstring& title, const std::wstring& body) {
  if (companion_ || !tray_available_ || !hwnd_ || exiting_) return false;
  NOTIFYICONDATAW data{sizeof(data)};
  data.hWnd = hwnd_;
  data.uID = 1;
  data.uFlags = NIF_INFO;
  data.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
  wcsncpy_s(data.szInfoTitle, title.c_str(), _TRUNCATE);
  wcsncpy_s(data.szInfo, body.c_str(), _TRUNCATE);
  return Shell_NotifyIconW(NIM_MODIFY, &data) != FALSE;
}

void HostWindow::TrayCommand(UINT command) {
  if (companion_ || exiting_) return;
  if (command == kOpenCommand) Show();
  else if (command == kExitCommand) RequestQuit();
  else if (tray_action_) {
    if (command == kCompanionCommand) tray_action_("show");
    else if (command == kEntryCommand) tray_action_("entry");
    else if (command == kHideCompanionCommand) tray_action_("hide");
  }
}

void HostWindow::Show() {
  if (companion_ && !game_visible_) return;
  if (collapsed_ && collapse_requested_) { collapse_requested_(false); return; }
  if (companion_) {
    const auto foreground = GetForegroundWindow();
    if (foreground && foreground != hwnd_) return_focus_ = foreground;
    SetInteractive(true, false);
    if (game_target_ || !desktop_fixture_) { if (shown_) shown_(); ShowWindow(hwnd_, SW_HIDE); return; }
  }
  if (shown_) shown_();
  ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(hwnd_);
  if (browser_) browser_->GetHost()->SetFocus(true);
  Log("window.shown");
}

void HostWindow::SetGameVisible(bool visible) {
  game_visible_ = visible;
  if (companion_ && !visible) ShowWindow(hwnd_, SW_HIDE);
}

bool HostWindow::Hide() {
  if ((!tray_available_ && !companion_) || (companion_ && can_hide_ && !can_hide_()) || exiting_) return false;
  ShowWindow(hwnd_, SW_HIDE);
  if (hidden_) hidden_();
  Log("window.hidden");
  return true;
}

void HostWindow::Minimize() {
  if (companion_ && collapse_requested_) collapse_requested_(true);
  else ShowWindow(hwnd_, SW_MINIMIZE);
}

void HostWindow::SetCollapsed(bool collapsed) {
  if (!companion_ || collapsed_ == collapsed || exiting_) return;
  RECT previous{}; GetWindowRect(hwnd_, &previous);
  const auto style = GetWindowLongPtrW(hwnd_, GWL_STYLE), ex_style = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
  if (collapsed) { expanded_bounds_ = previous; expanded_style_ = style; expanded_ex_style_ = ex_style; }
  const auto set_style = [&](int index, LONG_PTR value) {
    SetLastError(ERROR_SUCCESS);
    return SetWindowLongPtrW(hwnd_, index, value) != 0 || GetLastError() == ERROR_SUCCESS;
  };
  collapsed_ = collapsed;
  if (surface_) surface_->SetCollapsed(collapsed);
  const int size = MulDiv(44, static_cast<int>(CompanionDpi()), 96);
  const POINT offset = EffectiveEntryOffset();
  const RECT bounds = collapsed ? RECT{previous.left + offset.x, previous.top + offset.y, previous.left + offset.x + size, previous.top + offset.y + size} : expanded_bounds_;
  const auto next_ex_style = collapsed ? (ex_style | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW : expanded_ex_style_;
  if (!set_style(GWL_STYLE, collapsed ? (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP : expanded_style_) ||
      !set_style(GWL_EXSTYLE, next_ex_style) ||
      !SetWindowPos(hwnd_, collapsed || (next_ex_style & WS_EX_TOPMOST) ? HWND_TOPMOST : HWND_NOTOPMOST,
                    bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_FRAMECHANGED | SWP_NOACTIVATE)) {
    const auto error = GetLastError();
    collapsed_ = !collapsed;
    set_style(GWL_STYLE, style); set_style(GWL_EXSTYLE, ex_style);
    if (surface_) surface_->SetCollapsed(collapsed_);
    SetWindowPos(hwnd_, ex_style & WS_EX_TOPMOST ? HWND_TOPMOST : HWND_NOTOPMOST, previous.left, previous.top,
                 previous.right - previous.left, previous.bottom - previous.top, SWP_FRAMECHANGED | SWP_NOACTIVATE);
    Log("companion.collapse_failed", error);
    throw std::runtime_error("无法调整伴侣窗口，请重试。");
  }
  if (!collapsed) ResizeBrowser();
  if (!collapsed) RepairBounds();
  SetInteractive(true, false);
  ApplyOpacity();
  ExecuteUiScript(collapsed
      ? "window.dispatchEvent(new CustomEvent('gamemate-companion-state',{detail:{collapsed:true}}));"
      : "window.dispatchEvent(new CustomEvent('gamemate-companion-state',{detail:{collapsed:false}}));");
}

void HostWindow::SetSessionPage(const std::string& page) {
  ExecuteUiScript(page == "search"
      ? "window.dispatchEvent(new CustomEvent('gamemate-session-page',{detail:{page:'search'}}));"
      : page == "ai" ? "window.dispatchEvent(new CustomEvent('gamemate-session-page',{detail:{page:'ai'}}));"
      : "window.dispatchEvent(new CustomEvent('gamemate-session-page',{detail:{page:'records'}}));");
}
void HostWindow::SetAssociation(const std::string& token) {
  if (!token.empty() && !IsEntryId(token)) return;
  const auto script = "window.dispatchEvent(new CustomEvent('gamemate-association',{detail:{token:'" + token + "'}}));";
  ExecuteUiScript(script.c_str());
}

void HostWindow::RecordsChanged(const std::string& id, bool removed) {
  if (!IsEntryId(id)) return;
  const auto script = "window.dispatchEvent(new CustomEvent('gamemate-records-changed',{detail:{id:'" + id + "',removed:" + (removed ? "true" : "false") + "}}));";
  ExecuteUiScript(script.c_str());
}
void HostWindow::LibraryChanged(bool metadata_failed, bool metadata_complete) {
  const auto script = std::string("window.dispatchEvent(new CustomEvent('gamemate-library-changed',{detail:{metadataFailed:") +
      (metadata_failed ? "true" : "false") + ",metadataComplete:" + (metadata_complete ? "true" : "false") + "}}));";
  ExecuteUiScript(script.c_str());
}
void HostWindow::ModelsChanged() {
  ExecuteUiScript("window.dispatchEvent(new CustomEvent('gamemate-models-changed'));");
}
void HostWindow::AiChanged(const std::string& game_id, const std::string& conversation_id) {
  if (!IsEntryId(game_id)) return;
  if (!conversation_id.empty() && !IsEntryId(conversation_id)) return;
  const auto script = "window.dispatchEvent(new CustomEvent('gamemate-ai-changed',{detail:{gameId:'" + game_id +
      "',conversationId:'" + conversation_id + "'}}));";
  ExecuteUiScript(script.c_str());
}
void HostWindow::BrowserZoomChanged(int percent) {
  const auto script = "window.dispatchEvent(new CustomEvent('gamemate-browser-zoom',{detail:{zoomPercent:" +
      std::to_string(percent) + "}}));";
  ExecuteUiScript(script.c_str());
}
void HostWindow::UpdateChanged() {
  ExecuteUiScript("window.dispatchEvent(new Event('gamemate-update-changed'));");
}

void HostWindow::ReportWindowError(const char* event) {
  Log(event, GetLastError());
  ExecuteUiScript("window.dispatchEvent(new Event('gamemate-window-error'));");
}
void HostWindow::SavePlacementSafely() {
  try { SavePlacement(); }
  catch (const std::exception&) { settings_error_ = "窗口设置未能保存，当前调整仍保留，请重试保存。"; ReportWindowError("companion.settings_save_failed"); }
}
void HostWindow::SelectEntry(const std::string& id) {
  if (entry_id_ == id) return;
  if (!entry_id_.empty()) SavePlacement();
  settings_error_.clear();
  CompanionSettings next;
  if (!id.empty()) {
    if (const auto value = library_->data().ReadEntry(id, "window.settings")) {
      const auto decoded = DecodeCompanionSettings(*value);
      if (decoded) next = *decoded;
      else { settings_error_ = "原窗口设置无法读取，已采用默认位置；请重试保存。"; Log("companion.settings_invalid"); }
    }
  }
  if (collapsed_) SetCollapsed(false);
  entry_id_ = id; settings_ = next;
  RestorePlacement(); ApplyOpacity();
}
void HostWindow::ForgetEntry(const std::string& id) { if (entry_id_ == id) { entry_id_.clear(); settings_ = {}; settings_error_.clear(); } }
UINT HostWindow::CompanionDpi() const {
  if (companion_ && game_target_ && IsWindow(game_target_)) {
    const UINT target_dpi = GetDpiForWindow(game_target_);
    if (target_dpi >= 48) return target_dpi;
  }
  const UINT self_dpi = hwnd_ ? GetDpiForWindow(hwnd_) : GetDpiForSystem();
  return self_dpi >= 48 ? self_dpi : 96;
}
POINT HostWindow::EffectiveEntryOffset() const {
  if (minimize_bounds_known_) return entry_offset_;
  const int dpi = static_cast<int>(CompanionDpi());
  const LONG width = game_target_
      ? (game_bounds_.right - game_bounds_.left)
      : (expanded_bounds_.right - expanded_bounds_.left);
  if (width <= 0) return {0, 0};
  const LONG x = std::max(0L, width - MulDiv(54, dpi, 96));
  const LONG y = MulDiv(10, dpi, 96);
  return {x, y};
}
void HostWindow::SavePlacement() {
  if (!companion_ || entry_id_.empty()) return;
  const int dpi = static_cast<int>(CompanionDpi());
  if (game_target_) {
    RECT area{};
    if (GetClientRect(game_target_, &area) && area.right > 0 && area.bottom > 0) {
      settings_.game = CaptureGamePlacement(game_bounds_, area);
    }
  } else {
    RECT bounds = expanded_bounds_;
    if (!collapsed_) GetWindowRect(hwnd_, &bounds);
    settings_.desktop = {bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, dpi, true};
  }
  library_->data().WriteEntry(entry_id_, "window.settings", EncodeCompanionSettings(settings_));
  settings_.migrated_legacy_default = false;
  settings_error_.clear();
}
void HostWindow::ApplyOpacity() {
  if (!companion_ || !hwnd_) return;
  if (!SetLayeredWindowAttributes(hwnd_, 0, static_cast<BYTE>(MulDiv(collapsed_ ? 100 : settings_.opacity, 255, 100)), LWA_ALPHA))
    throw std::runtime_error("无法应用窗口透明度，请重试。");
}
void HostWindow::SetOpacity(int opacity) {
  if (opacity < 30 || opacity > 100) throw std::runtime_error("可见度必须在 30% 至 100% 之间。");
  const int previous = settings_.opacity;
  settings_.opacity = opacity;
  try { ApplyOpacity(); SavePlacement(); }
  catch (...) { settings_.opacity = previous; ApplyOpacity(); throw; }
}
void HostWindow::SetInteractive(bool interactive, bool activate) {
  if (!companion_) return;
  const LONG_PTR previous_style = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
  LONG_PTR style = previous_style;
  style = interactive || collapsed_ ? style & ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE) : style | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
  SetLastError(ERROR_SUCCESS);
  if (!SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, style) && GetLastError()) throw std::runtime_error("无法切换伴侣操作模式，请重试。");
  if (activate && desktop_fixture_ && !game_target_ && !collapsed_) {
    const HWND foreground = GetForegroundWindow();
    if (!interactive && foreground == hwnd_ && IsWindow(return_focus_) && !SetForegroundWindow(return_focus_)) {
      SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, previous_style);
      throw std::runtime_error("Windows 未允许交回原窗口焦点，伴侣保持操作模式。请切回游戏后重试。");
    }
    if (interactive && !interactive_ && IsWindowVisible(hwnd_)) {
      if (foreground && foreground != hwnd_) return_focus_ = foreground;
      if (!SetForegroundWindow(hwnd_)) { SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, previous_style); throw std::runtime_error("Windows 未允许切回伴侣，请点击伴侣后重试。"); }
      if (browser_) browser_->GetHost()->SetFocus(true);
    }
  }
  interactive_ = interactive;
  if (surface_) surface_->SetInteraction(interactive || collapsed_);
  ExecuteUiScript(interactive ? "window.dispatchEvent(new CustomEvent('gamemate-mode-state',{detail:{interactive:true}}));" : "window.dispatchEvent(new CustomEvent('gamemate-mode-state',{detail:{interactive:false}}));");
}
void HostWindow::RestorePlacement() {
  if (!companion_ || !hwnd_) return;
  if (game_target_) {
    const int dpi = static_cast<int>(CompanionDpi());
    last_game_dpi_ = static_cast<UINT>(dpi);
    if (surface_) surface_->SetTargetWindow(game_target_);
    RECT area{};
    if (GetClientRect(game_target_, &area) && area.right > 0 && area.bottom > 0) {
      last_game_area_ = area;
      SetGameBounds(RestoreGameBounds(settings_.game, area, dpi), settings_.migrated_legacy_default);
    } else {
      SetGameBounds({24, 24, 24 + MulDiv(kDefaultCompanionWidthDip, dpi, 96), 24 + MulDiv(kDefaultCompanionHeightDip, dpi, 96)}, false);
    }
    return;
  }
  if (surface_) surface_->SetTargetWindow(nullptr);
  RECT current{}; GetWindowRect(hwnd_, &current);
  const auto& p = settings_.desktop;
  RECT bounds = p.saved ? RECT{p.left, p.top, p.left + p.width, p.top + p.height} : current;
  MONITORINFO monitor{sizeof(monitor)};
  if (!GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor)) throw std::runtime_error("无法读取显示区域，请重试。");
  const int dpi = static_cast<int>(CompanionDpi());
  if (p.saved) {
    bounds.right = bounds.left + MulDiv(p.width, dpi, p.dpi);
    bounds.bottom = bounds.top + MulDiv(p.height, dpi, p.dpi);
    bounds = FitCompanionBounds(bounds, monitor.rcWork, MulDiv(kMinCompanionWidthDip, dpi, 96), MulDiv(kMinCompanionHeightDip, dpi, 96));
  } else {
    bounds = DefaultCompanionBounds(monitor.rcWork, dpi, false);
  }
  expanded_bounds_ = bounds;
  if (collapsed_) {
    const LONG size = MulDiv(44, dpi, 96);
    const POINT offset = EffectiveEntryOffset();
    bounds.left += offset.x; bounds.top += offset.y; bounds.right = bounds.left + size; bounds.bottom = bounds.top + size;
  }
  if (!SetWindowPos(hwnd_, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE))
    throw std::runtime_error("无法恢复伴侣窗口位置，请重试。");
  if (settings_.migrated_legacy_default) SavePlacementSafely();
}
void HostWindow::ResetDefaultPlacement() {
  if (!companion_ || !hwnd_ || collapsed_) return;
  if (game_target_) {
    RECT area{};
    if (!GetClientRect(game_target_, &area) || area.right <= 0 || area.bottom <= 0) return;
    last_game_area_ = area;
    const int dpi = static_cast<int>(CompanionDpi());
    last_game_dpi_ = static_cast<UINT>(dpi);
    SetGameBounds(DefaultCompanionBounds(area, dpi, true), true);
    ResizeBrowser();
    return;
  }
  RECT current{}; GetWindowRect(hwnd_, &current);
  MONITORINFO monitor{sizeof(monitor)};
  if (!GetMonitorInfoW(MonitorFromRect(&current, MONITOR_DEFAULTTONEAREST), &monitor)) return;
  const int dpi = static_cast<int>(CompanionDpi());
  const RECT bounds = DefaultCompanionBounds(monitor.rcWork, dpi, false);
  expanded_bounds_ = bounds;
  SetWindowPos(hwnd_, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE);
  ResizeBrowser();
  SavePlacementSafely();
}
void HostWindow::RepairBounds() {
  if (!companion_ || !hwnd_) return;
  if (game_target_) {
    RECT area{};
    if (GetClientRect(game_target_, &area) && area.right > 0 && area.bottom > 0) {
      const UINT dpi = CompanionDpi();
      const bool area_changed = area.right != last_game_area_.right || area.bottom != last_game_area_.bottom;
      const bool dpi_changed = dpi != last_game_dpi_;
      if (area_changed && !drag_hit_) {
        last_game_area_ = area;
        last_game_dpi_ = dpi;
        if (surface_) surface_->SetTargetWindow(game_target_);
        SetGameBounds(RestoreGameBounds(settings_.game, area, static_cast<int>(dpi)), false);
        ResizeBrowser();
        return;
      }
      if (dpi_changed) {
        last_game_dpi_ = dpi;
        if (surface_) surface_->SetTargetWindow(game_target_);
        SetGameBounds(game_bounds_, false);
        ResizeBrowser();
        return;
      }
    }
    SetGameBounds(game_bounds_, false);
    return;
  }
  RECT bounds{}; GetWindowRect(hwnd_, &bounds);
  MONITORINFO monitor{sizeof(monitor)};
  if (!GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor)) return;
  const UINT dpi = CompanionDpi();
  const int size = MulDiv(44, dpi, 96);
  bounds = FitCompanionBounds(bounds, monitor.rcWork,
                              collapsed_ ? size : MulDiv(kMinCompanionWidthDip, dpi, 96),
                              collapsed_ ? size : MulDiv(kMinCompanionHeightDip, dpi, 96));
  SetWindowPos(hwnd_, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE);
  if (collapsed_) {
    const LONG width = expanded_bounds_.right - expanded_bounds_.left, height = expanded_bounds_.bottom - expanded_bounds_.top;
    const POINT offset = EffectiveEntryOffset();
    expanded_bounds_ = {bounds.left - offset.x, bounds.top - offset.y, bounds.left - offset.x + width, bounds.top - offset.y + height};
  }
}
void HostWindow::SetGameTarget(HWND target) {
  if (game_target_ == target) return;
  SavePlacementSafely();
  game_target_ = target; drag_hit_ = 0;
  last_game_area_ = {}; last_game_dpi_ = 0;
  last_caption_click_tick_ = 0; caption_drag_moved_ = false;
  if (surface_) surface_->SetTargetWindow(target);
  RestorePlacement();
}
void HostWindow::SetGameBounds(RECT bounds, bool save) {
  if (!game_target_) return;
  RECT area{};
  if (!GetClientRect(game_target_, &area) || area.right <= 0 || area.bottom <= 0) return;
  const UINT dpi = CompanionDpi();
  if (surface_) surface_->SetTargetWindow(game_target_);
  game_bounds_ = FitCompanionBounds(bounds, area, MulDiv(kMinCompanionWidthDip, dpi, 96), MulDiv(kMinCompanionHeightDip, dpi, 96));
  if (collapsed_) {
    const LONG width = game_bounds_.right - game_bounds_.left, height = game_bounds_.bottom - game_bounds_.top, size = MulDiv(44, dpi, 96);
    const POINT offset = EffectiveEntryOffset();
    game_bounds_.left = std::clamp(bounds.left + offset.x, 0L, std::max(0L, area.right - size)) - offset.x;
    game_bounds_.top = std::clamp(bounds.top + offset.y, 0L, std::max(0L, area.bottom - size)) - offset.y;
    game_bounds_.right = game_bounds_.left + width; game_bounds_.bottom = game_bounds_.top + height;
  }
  RECT outer{0, 0, game_bounds_.right - game_bounds_.left, game_bounds_.bottom - game_bounds_.top};
  POINT origin{game_bounds_.left, game_bounds_.top}; ClientToScreen(game_target_, &origin);
  expanded_bounds_ = {origin.x + outer.left, origin.y + outer.top, origin.x + outer.right, origin.y + outer.bottom};
  RECT current{}; GetWindowRect(hwnd_, &current);
  if (!collapsed_ && !EqualRect(&current, &expanded_bounds_)) SetWindowPos(hwnd_, HWND_TOPMOST, expanded_bounds_.left, expanded_bounds_.top, outer.right - outer.left, outer.bottom - outer.top, SWP_NOACTIVATE);
  if (save) SavePlacementSafely();
}
RECT HostWindow::PresentationBounds() const {
  RECT bounds = game_bounds_;
  if (collapsed_) {
    const POINT offset = EffectiveEntryOffset();
    OffsetRect(&bounds, offset.x, offset.y);
    const LONG size = MulDiv(44, static_cast<int>(CompanionDpi()), 96);
    bounds.right = bounds.left + size; bounds.bottom = bounds.top + size;
  }
  return bounds;
}
void HostWindow::SetMinimizeBounds(CefRect bounds) {
  if (collapsed_) return;
  const int dpi = static_cast<int>(CompanionDpi());
  entry_offset_ = {MulDiv(bounds.x * 2 + bounds.width - 44, dpi, 192), MulDiv(bounds.y * 2 + bounds.height - 44, dpi, 192)};
  minimize_bounds_known_ = true;
}
int HostWindow::CompanionHitTest(POINT point) const {
  const UINT dpi = CompanionDpi();
  const int width = game_bounds_.right - game_bounds_.left, height = game_bounds_.bottom - game_bounds_.top;
  if (const int edge_hit = overlay::EdgeHitTest(point.x, point.y, width, height, dpi)) return edge_hit;
  if (surface_ && surface_->web_fullscreen()) return 0;
  return draggable_region_ && PtInRegion(draggable_region_, MulDiv(point.x, 96, static_cast<int>(dpi)), MulDiv(point.y, 96, static_cast<int>(dpi))) ? HTCAPTION : 0;
}
bool HostWindow::HandleOverlayInput(const overlay::Input& input) {
  if (input.message == overlay::kMoveEntry) {
    RECT bounds = game_bounds_; const auto shown = PresentationBounds(); OffsetRect(&bounds, input.x - shown.left, input.y - shown.top); SetGameBounds(bounds, input.wparam != 0); return true;
  }
  if (input.message == overlay::kCaptureLost) { if (drag_hit_) { drag_hit_ = 0; ResizeBrowser(); SavePlacementSafely(); } return false; }
  if ((input.message == WM_LBUTTONDOWN || input.message == WM_LBUTTONDBLCLK) && interactive_ && !collapsed_) {
    const int hit = CompanionHitTest({input.x, input.y});
    if (hit == HTCAPTION) {
      const ULONGLONG now = GetTickCount64();
      const POINT client_pt{GET_X_LPARAM(input.lparam), GET_Y_LPARAM(input.lparam)};
      const bool within_time = last_caption_click_tick_ != 0 && (now - last_caption_click_tick_) <= GetDoubleClickTime();
      const bool within_dist = std::abs(client_pt.x - last_caption_click_pos_.x) <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                               std::abs(client_pt.y - last_caption_click_pos_.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
      if (input.message == WM_LBUTTONDBLCLK || (within_time && within_dist)) {
        drag_hit_ = 0;
        last_caption_click_tick_ = 0;
        caption_drag_moved_ = false;
        ResetDefaultPlacement();
        return true;
      }
      last_caption_click_tick_ = now;
      last_caption_click_pos_ = client_pt;
      caption_drag_moved_ = false;
    } else if (hit != 0) {
      last_caption_click_tick_ = 0;
    }
    drag_hit_ = hit;
    if (drag_hit_) { drag_start_ = {GET_X_LPARAM(input.lparam), GET_Y_LPARAM(input.lparam)}; drag_bounds_ = game_bounds_; return true; }
  }
  if (!drag_hit_) return false;
  if (input.message == WM_MOUSEMOVE || input.message == WM_LBUTTONUP) {
    const LONG dx = GET_X_LPARAM(input.lparam) - drag_start_.x, dy = GET_Y_LPARAM(input.lparam) - drag_start_.y;
    if (drag_hit_ == HTCAPTION && (std::abs(dx) > 3 || std::abs(dy) > 3)) {
      caption_drag_moved_ = true;
      last_caption_click_tick_ = 0;
    }
    RECT bounds = drag_bounds_;
    if (drag_hit_ == HTCAPTION) {
      OffsetRect(&bounds, dx, dy);
    } else {
      RECT area{};
      if (game_target_ && GetClientRect(game_target_, &area) && area.right > 0 && area.bottom > 0) {
        const UINT dpi = CompanionDpi();
        const LONG max_w = std::min<LONG>(overlay::kMaxWidth, std::max(1L, area.right - area.left));
        const LONG max_h = std::min<LONG>(overlay::kMaxHeight, std::max(1L, area.bottom - area.top));
        const LONG min_w = std::min<LONG>(MulDiv(kMinCompanionWidthDip, dpi, 96), max_w);
        const LONG min_h = std::min<LONG>(MulDiv(kMinCompanionHeightDip, dpi, 96), max_h);
        if (drag_hit_ == HTLEFT || drag_hit_ == HTTOPLEFT || drag_hit_ == HTBOTTOMLEFT) {
          bounds.left = std::clamp(drag_bounds_.left + dx, std::max(area.left, drag_bounds_.right - max_w), drag_bounds_.right - min_w);
        }
        if (drag_hit_ == HTRIGHT || drag_hit_ == HTTOPRIGHT || drag_hit_ == HTBOTTOMRIGHT) {
          bounds.right = std::clamp(drag_bounds_.right + dx, drag_bounds_.left + min_w, std::min(area.right, drag_bounds_.left + max_w));
        }
        if (drag_hit_ == HTTOP || drag_hit_ == HTTOPLEFT || drag_hit_ == HTTOPRIGHT) {
          bounds.top = std::clamp(drag_bounds_.top + dy, std::max(area.top, drag_bounds_.bottom - max_h), drag_bounds_.bottom - min_h);
        }
        if (drag_hit_ == HTBOTTOM || drag_hit_ == HTBOTTOMLEFT || drag_hit_ == HTBOTTOMRIGHT) {
          bounds.bottom = std::clamp(drag_bounds_.bottom + dy, drag_bounds_.top + min_h, std::min(area.bottom, drag_bounds_.top + max_h));
        }
      } else {
        if (drag_hit_ == HTLEFT || drag_hit_ == HTTOPLEFT || drag_hit_ == HTBOTTOMLEFT) bounds.left += dx;
        if (drag_hit_ == HTRIGHT || drag_hit_ == HTTOPRIGHT || drag_hit_ == HTBOTTOMRIGHT) bounds.right += dx;
        if (drag_hit_ == HTTOP || drag_hit_ == HTTOPLEFT || drag_hit_ == HTTOPRIGHT) bounds.top += dy;
        if (drag_hit_ == HTBOTTOM || drag_hit_ == HTBOTTOMLEFT || drag_hit_ == HTBOTTOMRIGHT) bounds.bottom += dy;
      }
    }
    SetGameBounds(bounds, false);
  }
  if (input.message == WM_LBUTTONUP) { drag_hit_ = 0; ResizeBrowser(); SavePlacementSafely(); }
  return true;
}
bool HostWindow::HandleEntryMouse(UINT message, WPARAM, LPARAM lparam) {
  if (!collapsed_ || game_target_) return false;
  if (message == WM_LBUTTONDOWN) {
    GetCursorPos(&drag_start_); GetWindowRect(hwnd_, &drag_bounds_); entry_pressed_ = true; entry_dragged_ = false; SetCapture(hwnd_); return true;
  }
  if (entry_pressed_ && message == WM_MOUSEMOVE) {
    POINT point{}; GetCursorPos(&point);
    const LONG dx = point.x - drag_start_.x, dy = point.y - drag_start_.y;
    if (std::abs(dx) + std::abs(dy) >= MulDiv(5, GetDpiForWindow(hwnd_), 96)) entry_dragged_ = true;
    if (entry_dragged_) SetWindowPos(hwnd_, HWND_TOPMOST, drag_bounds_.left + dx, drag_bounds_.top + dy, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    return true;
  }
  if (entry_pressed_ && message == WM_LBUTTONUP) {
    entry_pressed_ = false; ReleaseCapture();
    if (entry_dragged_) { RepairBounds(); SavePlacementSafely(); }
    else if (collapse_requested_) collapse_requested_(false);
    return true;
  }
  if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE) entry_pressed_ = false;
  if (message == WM_RBUTTONDOWN) return true;
  if (message == WM_CONTEXTMENU || message == WM_RBUTTONUP) {
    HMENU menu = CreatePopupMenu(); AppendMenuW(menu, MF_STRING, 1, L"隐藏悬浮入口");
    POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    if (message == WM_RBUTTONUP) ClientToScreen(hwnd_, &point);
    else if (point.x == -1 && point.y == -1) GetCursorPos(&point);
    SetForegroundWindow(hwnd_); const UINT action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, hwnd_, nullptr); DestroyMenu(menu);
    if (action == 1 && !Hide()) ReportWindowError("companion.hide_failed");
    return true;
  }
  return false;
}

void HostWindow::ToggleMaximize() { ShowWindow(hwnd_, maximized() ? SW_RESTORE : SW_MAXIMIZE); }

void HostWindow::ResolveClose(const std::string& action, bool remember) {
  if (companion_ || !close_dialog_open_) throw std::logic_error("当前没有待确认的关闭操作。");
  if (action == "cancel") { close_dialog_open_ = false; return; }
  if (action == "hide" && !tray_available_) throw std::logic_error("托盘暂不可用，窗口保持可见。请选择彻底退出或取消。");
  if (remember) library_->SetPreference("closeAction", action);
  if (action == "hide") Hide();
  else PostMessageW(hwnd_, kQuitMessage, 0, 0);
  close_dialog_open_ = false;
}

void HostWindow::SetDraggableRegions(const std::vector<CefDraggableRegion>& regions) {
  if (!draggable_region_) return;
  SetRectRgn(draggable_region_, 0, 0, 0, 0);
  for (const auto& region : regions) {
    const auto& bounds = region.bounds;
    HRGN part = CreateRectRgn(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height);
    CombineRgn(draggable_region_, draggable_region_, part, region.draggable ? RGN_OR : RGN_DIFF);
    DeleteObject(part);
  }
  if (!companion_) UpdateChildHitTesting(true);
}

void HostWindow::BrowserCreated(CefRefPtr<CefBrowser> browser) {
  browser_ = browser;
  if (surface_) surface_->SetBrowser(browser);
  ResizeBrowser();
  UpdateChildHitTesting(true);
  if (!pending_url_.empty()) browser_->GetMainFrame()->LoadURL(pending_url_);
  if (exiting_) browser_->GetHost()->CloseBrowser(false);
}

void HostWindow::BrowserClosing() { exiting_ = true; }

void HostWindow::BrowserClosed() {
  if (hwnd_) KillTimer(hwnd_, kUiReadyTimer);
  ui_ready_ = false;
  close_dialog_open_ = false;
  UpdateChildHitTesting(false);
  browser_ = nullptr;
  if (surface_) { surface_->SetBrowser(nullptr); if (hwnd_) DestroyWindow(hwnd_); }
  RemoveTray();
  Log("browser.closed");
  closed_();
}

void HostWindow::ResizeBrowser() {
  if (!browser_ || collapsed_) return;
  if (surface_) { surface_->Resize(); return; }
  RECT bounds{};
  GetClientRect(hwnd_, &bounds);
  SetWindowPos(browser_->GetHost()->GetWindowHandle(), nullptr, 0, 0, bounds.right, bounds.bottom,
               SWP_NOZORDER | SWP_NOACTIVATE);
}

void HostWindow::RequestQuit() {
  quit_();
}

void HostWindow::CloseBrowser() {
  if (exiting_) return;
  exiting_ = true;
  Log("app.quit_requested");
  if (browser_) {
    Log("browser.close_requested", static_cast<int>(browser_->GetHost()->GetRuntimeStyle()));
    browser_->GetHost()->CloseBrowser(false);
    Log("browser.close_dispatched");
  }
  // If browser creation is still pending, BrowserCreated completes the close.
}

void HostWindow::Navigate(const std::string& url, const std::wstring& title, bool show) {
  pending_url_ = url;
  SetWindowTextW(hwnd_, title.c_str());
  if (browser_) browser_->GetMainFrame()->LoadURL(url);
  if (show) Show();
}

void HostWindow::ConfirmClose() {
  if (exiting_ || close_dialog_open_) return;
  if (companion_) { if (!close_requested_ || !close_requested_()) Minimize(); return; }
  std::string action = "ask";
  try { action = library_->Preference("closeAction", "ask"); }
  catch (...) { Log("settings.close_action_unavailable"); }
  if (action == "hide" && tray_available_) { Hide(); return; }
  if (action == "quit") { RequestQuit(); return; }
  close_dialog_open_ = true;
  const char* request = tray_available_
      ? "window.dispatchEvent(new CustomEvent('gamemate-close-request',{detail:{trayAvailable:true}}));"
      : "window.dispatchEvent(new CustomEvent('gamemate-close-request',{detail:{trayAvailable:false}}));";
  if (ExecuteUiScript(request)) {
    Show();
    Log("window.close_confirmation_requested");
    return;
  }
  const int choice = FramelessMessageBox(hwnd_, tray_available_
      ? L"隐藏到系统托盘后，进入游戏仍可随时唤出伴侣。\n\n“是”隐藏到托盘，“否”彻底退出。"
      : L"系统托盘暂不可用，是否彻底退出 Xin GameMate？",
      L"关闭 Xin GameMate", tray_available_ ? MB_YESNOCANCEL : MB_YESNO);
  close_dialog_open_ = false;
  if (tray_available_ && choice == IDYES) Hide();
  else if ((tray_available_ && choice == IDNO) || (!tray_available_ && choice == IDYES)) RequestQuit();
}

void HostWindow::ApplyTheme(bool light) {
  if (!hwnd_) return;
  const BOOL dark = light ? FALSE : TRUE;
  DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  HBRUSH next = CreateSolidBrush(light ? RGB(245, 247, 251) : RGB(9, 12, 18));
  if (!next) return;
  SetClassLongPtrW(hwnd_, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(next));
  if (background_) DeleteObject(background_);
  background_ = next;
  InvalidateRect(hwnd_, nullptr, TRUE);
}

void HostWindow::ShowLoadFailure(int code) {
  if (exiting_) return;
  ui_ready_ = false;
  close_dialog_open_ = false;
  KillTimer(hwnd_, kUiReadyTimer);
  Log("ui.load_failed", code);
  Show();
  const int choice = FramelessMessageBox(hwnd_, L"本地界面未能正常显示。\n\n选择“重试”重新加载；选择“取消”退出程序。", L"Xin GameMate", MB_RETRYCANCEL);
  if (choice == IDRETRY && browser_) browser_->Reload();
  else RequestQuit();
}

void HostWindow::UiLoading() {
  ui_ready_ = false;
  close_dialog_open_ = false;
  if (draggable_region_) SetRectRgn(draggable_region_, 0, 0, 0, 0);
  SetTimer(hwnd_, kUiReadyTimer, 30000, nullptr);
}

void HostWindow::UiReady() { ui_ready_ = true; KillTimer(hwnd_, kUiReadyTimer); }

bool HostWindow::ExecuteUiScript(const char* script) {
  if (!ui_ready_ || exiting_ || !browser_) return false;
  const auto frame = browser_->GetMainFrame();
  if (!frame || !frame->IsMain() || !IsTrustedDocument(frame->GetURL().ToString())) return false;
  frame->ExecuteJavaScript(script, kUiUrl, 1);
  return true;
}

void HostWindow::NotifyWindowState() {
  const bool current = maximized();
  if (last_maximized_ == current) return;
  last_maximized_ = current;
  ExecuteUiScript(current
      ? "window.dispatchEvent(new CustomEvent('gamemate-window-state',{detail:{maximized:true}}));"
      : "window.dispatchEvent(new CustomEvent('gamemate-window-state',{detail:{maximized:false}}));");
}

LRESULT HostWindow::HitTest(POINT screen_point) const {
  RECT bounds{};
  GetWindowRect(hwnd_, &bounds);
  if (!PtInRect(&bounds, screen_point)) return HTNOWHERE;
  if (!maximized()) {
    const UINT dpi = CompanionDpi();
    if (companion_) {
      if (const int edge_hit = overlay::EdgeHitTest(
              screen_point.x - bounds.left, screen_point.y - bounds.top,
              bounds.right - bounds.left, bounds.bottom - bounds.top, dpi)) {
        return edge_hit;
      }
    } else {
      const int border_x = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
      const int border_y = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
      const bool left = screen_point.x < bounds.left + border_x;
      const bool right = screen_point.x >= bounds.right - border_x;
      const bool top = screen_point.y < bounds.top + border_y;
      const bool bottom = screen_point.y >= bounds.bottom - border_y;
      if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
      if (bottom) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
      if (left) return HTLEFT;
      if (right) return HTRIGHT;
    }
  }
  if (surface_ && surface_->web_fullscreen()) return HTCLIENT;
  ScreenToClient(hwnd_, &screen_point);
  if (companion_) { const int dpi = static_cast<int>(CompanionDpi()); screen_point.x = MulDiv(screen_point.x, 96, dpi); screen_point.y = MulDiv(screen_point.y, 96, dpi); }
  return draggable_region_ && PtInRegion(draggable_region_, screen_point.x, screen_point.y) ? HTCAPTION : HTCLIENT;
}

void HostWindow::UpdateChildHitTesting(bool install) {
  if (companion_ || !hwnd_) return;
  struct Context { HostWindow* owner; bool install; bool failed = false; DWORD error = ERROR_SUCCESS; } context{this, install};
  EnumChildWindows(hwnd_, [](HWND child, LPARAM value) -> BOOL {
    auto& current = *reinterpret_cast<Context*>(value);
    const auto previous = reinterpret_cast<WNDPROC>(GetPropW(child, kChildOriginalProc));
    if (current.install) {
      if (previous) return TRUE;
      const LONG_PTR original = GetWindowLongPtrW(child, GWLP_WNDPROC);
      if (!SetPropW(child, kChildHost, current.owner) ||
          !SetPropW(child, kChildOriginalProc, reinterpret_cast<HANDLE>(original))) {
        current.failed = true;
        current.error = GetLastError();
        RemovePropW(child, kChildHost);
        RemovePropW(child, kChildOriginalProc);
        return TRUE;
      }
      SetLastError(ERROR_SUCCESS);
      const LONG_PTR replaced = SetWindowLongPtrW(child, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ChildWindowProc));
      if (!replaced && GetLastError() != ERROR_SUCCESS) {
        current.failed = true;
        current.error = GetLastError();
        RemovePropW(child, kChildHost);
        RemovePropW(child, kChildOriginalProc);
      } else SetPropW(child, kChildOriginalProc, reinterpret_cast<HANDLE>(replaced));
    } else if (previous) {
      // Preserve any newer subclass that still delegates to our procedure.
      if (GetWindowLongPtrW(child, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(ChildWindowProc)) {
        SetLastError(ERROR_SUCCESS);
        const LONG_PTR replaced = SetWindowLongPtrW(child, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(previous));
        if (!replaced && GetLastError() != ERROR_SUCCESS) {
          current.failed = true;
          current.error = GetLastError();
        } else RemovePropW(child, kChildOriginalProc);
      }
      RemovePropW(child, kChildHost);
    }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&context));
  if (context.failed && !child_hit_test_failed_) Log("window.child_hit_test_failed", static_cast<int>(context.error));
  child_hit_test_failed_ = context.failed;
}

LRESULT CALLBACK HostWindow::ChildWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  const auto previous = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kChildOriginalProc));
  auto* self = reinterpret_cast<HostWindow*>(GetPropW(hwnd, kChildHost));
  if (!previous) return DefWindowProcW(hwnd, message, wparam, lparam);
  if (message == WM_NCHITTEST && self) {
    const LRESULT hit = CallWindowProcW(previous, hwnd, message, wparam, lparam);
    if (hit == HTCLIENT) {
      const LRESULT frame_hit = self->HitTest({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
      if (frame_hit != HTCLIENT && frame_hit != HTNOWHERE) return HTTRANSPARENT;
    }
    return hit;
  }
  if (message == WM_PARENTNOTIFY && LOWORD(wparam) == WM_CREATE && self)
    PostMessageW(self->hwnd_, kRefreshHitTestingMessage, 0, 0);
  if (message == WM_NCDESTROY) {
    RemovePropW(hwnd, kChildHost);
    RemovePropW(hwnd, kChildOriginalProc);
  }
  return CallWindowProcW(previous, hwnd, message, wparam, lparam);
}

LRESULT CALLBACK HostWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* self = reinterpret_cast<HostWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    self = static_cast<HostWindow*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
  LRESULT result = 0;
  try { result = self->HandleMessage(message, wparam, lparam); }
  catch (const std::exception&) { self->ReportWindowError("window.operation_failed"); }
  if (message == WM_NCDESTROY) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    self->hwnd_ = nullptr;
  }
  return result;
}

LRESULT HostWindow::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  if (taskbar_created_ && message == taskbar_created_) { if (!companion_) AddTray(); return 0; }
  if (!companion_ && graceful_quit_ && message == graceful_quit_) {
    Log("window.graceful_quit_received");
    RequestQuit();
    return 1;
  }
  if (companion_ && HandleEntryMouse(message, wparam, lparam)) return 0;
  LRESULT surface_result = 0;
  if (surface_ && surface_->HandleMessage(message, wparam, lparam, surface_result)) return surface_result;
  switch (message) {
    case WM_PAINT:
      if (surface_) { PAINTSTRUCT paint{}; const auto dc = BeginPaint(hwnd_, &paint); surface_->Paint(dc); EndPaint(hwnd_, &paint); return 0; }
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_PRINTCLIENT:
      if (surface_) { surface_->Paint(reinterpret_cast<HDC>(wparam)); return 0; }
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_ERASEBKGND:
      if (surface_) return 1;
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_NCCALCSIZE:
      return 0;
    case WM_NCACTIVATE:
      return DefWindowProcW(hwnd_, message, wparam, -1);
    case WM_NCPAINT:
      return 0;
    case WM_STYLECHANGING:
      if (wparam == GWL_STYLE) reinterpret_cast<STYLESTRUCT*>(lparam)->styleNew &= ~WS_CAPTION;
      return 0;
    case WM_NCHITTEST:
      if (collapsed_) return HTCLIENT;
      return HitTest({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
    case WM_NCLBUTTONDBLCLK:
      if (companion_ && wparam == HTCAPTION) {
        ResetDefaultPlacement();
        return 0;
      }
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_SYSCOMMAND:
      if ((wparam & 0xfff0) == SC_MOVE || (wparam & 0xfff0) == SC_SIZE) {
        CefScopedSetNestableTasksAllowed allowed;
        return DefWindowProcW(hwnd_, message, wparam, lparam);
      }
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_PARENTNOTIFY:
      if (LOWORD(wparam) == WM_CREATE) UpdateChildHitTesting(true);
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_SIZE: ResizeBrowser(); if (!companion_) NotifyWindowState(); return 0;
    case WM_SETFOCUS: if (browser_) browser_->GetHost()->SetFocus(true); return 0;
    case WM_GETMINMAXINFO: {
      auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
      const UINT dpi = CompanionDpi();
      if (collapsed_) { const LONG size = MulDiv(44, dpi, 96); limits->ptMinTrackSize = limits->ptMaxTrackSize = {size, size}; return 0; }
      limits->ptMinTrackSize = {MulDiv(companion_ ? kMinCompanionWidthDip : 640, dpi, 96), MulDiv(companion_ ? kMinCompanionHeightDip : 460, dpi, 96)};
      if (companion_) limits->ptMaxTrackSize = {overlay::kMaxWidth, overlay::kMaxHeight};
      if (companion_ && !game_target_) {
        MONITORINFO monitor{sizeof(monitor)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor)) {
          limits->ptMaxPosition = {monitor.rcWork.left - monitor.rcMonitor.left, monitor.rcWork.top - monitor.rcMonitor.top};
          limits->ptMaxSize = {std::min<LONG>(overlay::kMaxWidth, monitor.rcWork.right - monitor.rcWork.left), std::min<LONG>(overlay::kMaxHeight, monitor.rcWork.bottom - monitor.rcWork.top)};
          limits->ptMinTrackSize.x = std::min(limits->ptMinTrackSize.x, limits->ptMaxSize.x);
          limits->ptMinTrackSize.y = std::min(limits->ptMinTrackSize.y, limits->ptMaxSize.y);
        }
      }
      if (!companion_) {
        MONITORINFO monitor{sizeof(monitor)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor)) {
          limits->ptMaxPosition = {monitor.rcWork.left - monitor.rcMonitor.left, monitor.rcWork.top - monitor.rcMonitor.top};
          limits->ptMaxSize = {monitor.rcWork.right - monitor.rcWork.left, monitor.rcWork.bottom - monitor.rcWork.top};
        }
      }
      return 0;
    }
    case WM_DPICHANGED: {
      const auto* suggested = reinterpret_cast<RECT*>(lparam);
      const UINT previous_dpi = placement_dpi_; placement_dpi_ = HIWORD(wparam);
      if (companion_ && collapsed_ && !game_target_) {
        const LONG width = MulDiv(expanded_bounds_.right - expanded_bounds_.left, placement_dpi_, previous_dpi);
        const LONG height = MulDiv(expanded_bounds_.bottom - expanded_bounds_.top, placement_dpi_, previous_dpi);
        expanded_bounds_ = {suggested->left, suggested->top, suggested->left + width, suggested->top + height};
      }
      if (!(companion_ && game_target_)) {
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
      } else if (surface_) {
        surface_->SetTargetWindow(game_target_);
      }
      if (companion_) { RepairBounds(); ResizeBrowser(); }
      return 0;
    }
    case WM_EXITSIZEMOVE: if (companion_) { RepairBounds(); ResizeBrowser(); SavePlacementSafely(); } return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE: if (companion_) RepairBounds(); return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_CLOSE: {
      // Use CEF's destruction state when it sends the approved second close.
      const bool ready = exiting_ && browser_ && browser_->GetHost()->TryCloseBrowser();
      Log("window.close_received", ready ? 1 : 0);
      if (ready) {
        return DefWindowProcW(hwnd_, message, wparam, lparam);
      }
      ConfirmClose();
      return 0;
    }
    case WM_DESTROY:
      Log("window.destroyed");
      KillTimer(hwnd_, kUiReadyTimer);
      UpdateChildHitTesting(false);
      RemoveTray();
      return 0;
    case WM_TIMER:
      if (wparam == kUiReadyTimer) ShowLoadFailure(-1);
      return 0;
    case kQuitMessage: RequestQuit(); return 0;
    case kRefreshHitTestingMessage: if (!exiting_) UpdateChildHitTesting(true); return 0;
    case WM_QUERYENDSESSION: RequestQuit(); return TRUE;
    case WM_COMMAND: TrayCommand(LOWORD(wparam)); return 0;
    case kTrayMessage: {
      const UINT event = LOWORD(lparam);
      if (event == WM_LBUTTONDBLCLK || event == NIN_SELECT || event == NIN_KEYSELECT) { Show(); return 0; }
      if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, kOpenCommand, L"打开主界面");
        AppendMenuW(menu, MF_STRING, kCompanionCommand, L"显示伴侣窗口");
        AppendMenuW(menu, MF_STRING, kEntryCommand, L"显示悬浮入口");
        AppendMenuW(menu, MF_STRING, kHideCompanionCommand, L"隐藏伴侣与入口");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kExitCommand, L"彻底退出");
        POINT position{};
        GetCursorPos(&position);
        SetForegroundWindow(hwnd_);
        const UINT action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, position.x, position.y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        TrayCommand(action);
      }
      return 0;
    }
    default: return DefWindowProcW(hwnd_, message, wparam, lparam);
  }
}
}
