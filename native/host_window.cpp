#include "host_window.h"

#include <algorithm>
#include <dwmapi.h>
#include "include/cef_app.h"
#include "runtime.h"
#include "game_library.h"

namespace gamemate {
namespace {
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kQuitMessage = WM_APP + 2;
constexpr UINT_PTR kUiReadyTimer = 1;
constexpr UINT kOpenCommand = 101;
constexpr UINT kExitCommand = 102;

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
  if (hwnd_) DestroyWindow(hwnd_);
  if (instance_) UnregisterClassW(companion_ ? L"XinGameMate.CompanionWindow" : L"XinGameMate.MainWindow", instance_);
  if (background_) DeleteObject(background_);
  if (icon_) DestroyIcon(icon_);
  if (small_icon_) DestroyIcon(small_icon_);
}

bool HostWindow::Create(HINSTANCE instance) {
  instance_ = instance;
  const UINT dpi = GetDpiForSystem();
  icon_ = LoadAppIcon(GetSystemMetricsForDpi(SM_CXICON, dpi));
  small_icon_ = LoadAppIcon(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
  if (!icon_ || !small_icon_) return false;
  WNDCLASSEXW window_class{sizeof(window_class)};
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
  const BOOL dark = FALSE;
  DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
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
  ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(hwnd_);
  if (browser_) browser_->GetHost()->SetFocus(true);
  Log("window.shown");
}

bool HostWindow::Hide() {
  if ((!tray_available_ && !companion_) || exiting_) return false;
  ShowWindow(hwnd_, SW_HIDE);
  Log("window.hidden");
  return true;
}

void HostWindow::BrowserCreated(CefRefPtr<CefBrowser> browser) {
  browser_ = browser;
  ResizeBrowser();
  if (!pending_url_.empty()) browser_->GetMainFrame()->LoadURL(pending_url_);
  if (exiting_) browser_->GetHost()->CloseBrowser(false);
}

void HostWindow::BrowserClosing() { exiting_ = true; }

void HostWindow::BrowserClosed() {
  if (hwnd_) KillTimer(hwnd_, kUiReadyTimer);
  browser_ = nullptr;
  RemoveTray();
  Log("browser.closed");
  closed_();
}

void HostWindow::ResizeBrowser() {
  if (!browser_) return;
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
  if (companion_) { Hide(); return; }
  std::string action = "ask";
  try { action = library_->Preference("closeAction", "ask"); }
  catch (...) { Log("settings.close_action_unavailable"); }
  if (action == "hide" && tray_available_) { Hide(); return; }
  if (action == "quit") { RequestQuit(); return; }
  close_dialog_open_ = true;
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
  KillTimer(hwnd_, kUiReadyTimer);
  Log("ui.load_failed", code);
  Show();
  const int choice = MessageBoxW(hwnd_, L"本地界面未能正常显示。\n\n选择“重试”重新加载；选择“取消”退出程序。", L"Xin GameMate", MB_RETRYCANCEL);
  if (choice == IDRETRY && browser_) browser_->Reload();
  else RequestQuit();
}

void HostWindow::UiLoading() { SetTimer(hwnd_, kUiReadyTimer, 10000, nullptr); }
void HostWindow::UiReady() { KillTimer(hwnd_, kUiReadyTimer); }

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
  switch (message) {
    case WM_SIZE: ResizeBrowser(); return 0;
    case WM_SETFOCUS: if (browser_) browser_->GetHost()->SetFocus(true); return 0;
    case WM_GETMINMAXINFO: {
      auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
      const UINT dpi = GetDpiForWindow(hwnd_);
      limits->ptMinTrackSize = {MulDiv(companion_ ? 400 : 640, dpi, 96), MulDiv(460, dpi, 96)};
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
      RemoveTray();
      return 0;
    case WM_TIMER:
      if (wparam == kUiReadyTimer) ShowLoadFailure(-1);
      return 0;
    case kQuitMessage: RequestQuit(); return 0;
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
