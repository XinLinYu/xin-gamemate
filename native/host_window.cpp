#include "host_window.h"

#include <algorithm>
#include <dwmapi.h>
#include <stdexcept>
#include <windowsx.h>
#include "include/cef_app.h"
#include "policy.h"
#include "runtime.h"
#include "game_library.h"

namespace gamemate {
namespace {
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kQuitMessage = WM_APP + 2;
constexpr UINT kRefreshHitTestingMessage = WM_APP + 3;
constexpr UINT_PTR kUiReadyTimer = 1;
constexpr UINT kOpenCommand = 101;
constexpr UINT kExitCommand = 102;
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
  if (!companion_) {
    draggable_region_ = CreateRectRgn(0, 0, 0, 0);
    if (!draggable_region_) { Log("window.drag_region_failed", static_cast<int>(GetLastError())); return false; }
  }
  const UINT dpi = GetDpiForSystem();
  icon_ = LoadAppIcon(GetSystemMetricsForDpi(SM_CXICON, dpi));
  small_icon_ = LoadAppIcon(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
  if (!icon_ || !small_icon_) return false;
  WNDCLASSEXW window_class{sizeof(window_class)};
  if (!companion_) window_class.style = CS_DBLCLKS;
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = instance;
  window_class.hIcon = icon_;
  window_class.hIconSm = small_icon_;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  background_ = CreateSolidBrush(RGB(244, 246, 249));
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
  const int width = std::min(MulDiv(companion_ ? 640 : 1120, dpi, 96), static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
  const int height = std::min(MulDiv(companion_ ? 480 : 760, dpi, 96), static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
  hwnd_ = CreateWindowExW(0, window_class.lpszClassName, L"Xin GameMate", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                         monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2,
                         monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2,
                         width, height, nullptr, nullptr, instance, this);
  if (!hwnd_) { Log("window.create_failed", static_cast<int>(GetLastError())); return false; }
  if (companion_) surface_ = new OffscreenView(hwnd_);
  const BOOL dark = FALSE;
  DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  if (!companion_) {
    const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    const MARGINS frame{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd_, &frame);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  }
  taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
  if (!companion_) AddTray();
  Show();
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

void HostWindow::Show() {
  if (collapsed_ && collapse_requested_) { collapse_requested_(false); return; }
  if (surface_) surface_->SetInteraction(true);
  if (shown_) shown_();
  ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(hwnd_);
  if (browser_) browser_->GetHost()->SetFocus(true);
  Log("window.shown");
}

bool HostWindow::Hide() {
  if ((!tray_available_ && !companion_) || exiting_) return false;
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
  const int size = MulDiv(44, GetDpiForWindow(hwnd_), 96);
  const RECT bounds = collapsed ? RECT{previous.left, previous.top, previous.left + size, previous.top + size} : expanded_bounds_;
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
  ExecuteUiScript(collapsed
      ? "window.dispatchEvent(new CustomEvent('gamemate-companion-state',{detail:{collapsed:true}}));"
      : "window.dispatchEvent(new CustomEvent('gamemate-companion-state',{detail:{collapsed:false}}));");
}

void HostWindow::SetSessionPage(const std::string& page) {
  ExecuteUiScript(page == "search"
      ? "window.dispatchEvent(new CustomEvent('gamemate-session-page',{detail:{page:'search'}}));"
      : "window.dispatchEvent(new CustomEvent('gamemate-session-page',{detail:{page:'records'}}));");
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
  if (companion_ || !draggable_region_) return;
  SetRectRgn(draggable_region_, 0, 0, 0, 0);
  for (const auto& region : regions) {
    const auto& bounds = region.bounds;
    HRGN part = CreateRectRgn(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height);
    CombineRgn(draggable_region_, draggable_region_, part, region.draggable ? RGN_OR : RGN_DIFF);
    DeleteObject(part);
  }
  UpdateChildHitTesting(true);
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

void HostWindow::Navigate(const std::string& url, const std::wstring& title) {
  pending_url_ = url;
  SetWindowTextW(hwnd_, title.c_str());
  if (browser_) browser_->GetMainFrame()->LoadURL(url);
  Show();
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
  const int choice = MessageBoxW(hwnd_, tray_available_
      ? L"是否隐藏到系统托盘？\n\n选择“是”：隐藏窗口，可从托盘恢复。\n选择“否”：彻底退出 Xin GameMate。\n选择“取消”：继续使用。"
      : L"系统托盘暂不可用，无法隐藏窗口。\n\n是否彻底退出 Xin GameMate？",
      L"关闭 Xin GameMate", tray_available_ ? MB_YESNOCANCEL : MB_YESNO);
  close_dialog_open_ = false;
  if (tray_available_ && choice == IDYES) Hide();
  else if ((tray_available_ && choice == IDNO) || (!tray_available_ && choice == IDYES)) RequestQuit();
}

void HostWindow::ShowLoadFailure(int code) {
  if (exiting_) return;
  ui_ready_ = false;
  close_dialog_open_ = false;
  KillTimer(hwnd_, kUiReadyTimer);
  Log("ui.load_failed", code);
  Show();
  const int choice = MessageBoxW(hwnd_, L"本地界面未能正常显示。\n\n选择“重试”重新加载；选择“取消”退出程序。", L"Xin GameMate", MB_RETRYCANCEL);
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
    const UINT dpi = GetDpiForWindow(hwnd_);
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
  ScreenToClient(hwnd_, &screen_point);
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
  const LRESULT result = self->HandleMessage(message, wparam, lparam);
  if (message == WM_NCDESTROY) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    self->hwnd_ = nullptr;
  }
  return result;
}

LRESULT HostWindow::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  if (taskbar_created_ && message == taskbar_created_) { AddTray(); return 0; }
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
      if (!companion_ && wparam) return 0;
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_NCHITTEST:
      if (!companion_) return HitTest({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
      return DefWindowProcW(hwnd_, message, wparam, lparam);
    case WM_SYSCOMMAND:
      if (!companion_ && ((wparam & 0xfff0) == SC_MOVE || (wparam & 0xfff0) == SC_SIZE)) {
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
      const UINT dpi = GetDpiForWindow(hwnd_);
      if (collapsed_) { const LONG size = MulDiv(44, dpi, 96); limits->ptMinTrackSize = limits->ptMaxTrackSize = {size, size}; return 0; }
      limits->ptMinTrackSize = {MulDiv(companion_ ? 400 : 640, dpi, 96), MulDiv(460, dpi, 96)};
      if (companion_) limits->ptMaxTrackSize = {overlay::kMaxWidth, overlay::kMaxHeight};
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
      SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                   suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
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
    case kTrayMessage: {
      const UINT event = LOWORD(lparam);
      if (event == WM_LBUTTONDBLCLK || event == NIN_SELECT || event == NIN_KEYSELECT) { Show(); return 0; }
      if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, kOpenCommand, L"打开主界面");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kExitCommand, L"彻底退出");
        POINT position{};
        GetCursorPos(&position);
        SetForegroundWindow(hwnd_);
        const UINT action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, position.x, position.y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        if (action == kOpenCommand) Show();
        else if (action == kExitCommand) RequestQuit();
      }
      return 0;
    }
    default: return DefWindowProcW(hwnd_, message, wparam, lparam);
  }
}
}
