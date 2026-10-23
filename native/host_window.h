#pragma once

#include <windows.h>
#include <shellapi.h>
#include <functional>
#include <memory>
#include <vector>
#include "include/cef_browser.h"
#include "offscreen_view.h"

namespace gamemate {
class GameLibrary;
class HostWindow {
 public:
  HostWindow(std::shared_ptr<GameLibrary> library, std::function<void()> quit,
             std::function<void()> closed, bool companion = false);
  ~HostWindow();
  bool Create(HINSTANCE instance);
  void BrowserCreated(CefRefPtr<CefBrowser> browser);
  void BrowserClosing();
  void BrowserClosed();
  void Show();
  bool Hide();
  void Minimize();
  void SetCollapsed(bool collapsed);
  void ToggleMaximize();
  void ResolveClose(const std::string& action, bool remember);
  void SetDraggableRegions(const std::vector<CefDraggableRegion>& regions);
  void RequestQuit();
  void CloseBrowser();
  void Navigate(const std::string& url, const std::wstring& title);
  void SetSessionPage(const std::string& page);
  void ShowLoadFailure(int code);
  void UiLoading();
  void UiReady();
  HWND handle() const { return hwnd_; }
  bool tray_available() const { return tray_available_; }
  bool exiting() const { return exiting_; }
  bool maximized() const { return IsZoomed(hwnd_) != FALSE; }
  bool collapsed() const { return collapsed_; }
  CefRefPtr<OffscreenView> surface() const { return surface_; }
  void SetHideHandler(std::function<void()> handler) { hidden_ = std::move(handler); }
  void SetShowHandler(std::function<void()> handler) { shown_ = std::move(handler); }
  void SetCollapseHandler(std::function<void(bool)> handler) { collapse_requested_ = std::move(handler); }
  void SetCloseHandler(std::function<bool()> handler) { close_requested_ = std::move(handler); }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK ChildWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HitTest(POINT screen_point) const;
  void UpdateChildHitTesting(bool install);
  bool ExecuteUiScript(const char* script);
  void NotifyWindowState();
  void AddTray();
  void RemoveTray();
  void ResizeBrowser();
  void ConfirmClose();
  HWND hwnd_ = nullptr;
  HINSTANCE instance_ = nullptr;
  HBRUSH background_ = nullptr;
  HICON icon_ = nullptr;
  HICON small_icon_ = nullptr;
  HRGN draggable_region_ = nullptr;
  UINT taskbar_created_ = 0;
  bool tray_available_ = false;
  bool exiting_ = false;
  bool close_dialog_open_ = false;
  bool companion_ = false;
  bool collapsed_ = false;
  RECT expanded_bounds_{};
  LONG_PTR expanded_style_ = 0, expanded_ex_style_ = 0;
  bool ui_ready_ = false;
  bool last_maximized_ = false;
  bool child_hit_test_failed_ = false;
  std::string pending_url_;
  std::shared_ptr<GameLibrary> library_;
  std::function<void()> quit_;
  std::function<void()> closed_;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<OffscreenView> surface_;
  std::function<void()> hidden_;
  std::function<void()> shown_;
  std::function<void(bool)> collapse_requested_;
  std::function<bool()> close_requested_;
};
}
