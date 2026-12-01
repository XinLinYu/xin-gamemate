#pragma once

#include <windows.h>
#include <shellapi.h>
#include <functional>
#include <memory>
#include <vector>
#include "include/cef_browser.h"
#include "offscreen_view.h"
#include "companion_settings.h"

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
  void SetGameVisible(bool visible);
  void SelectEntry(const std::string& id);
  void ForgetEntry(const std::string& id);
  void SavePlacement();
  void SetOpacity(int opacity);
  void SetInteractive(bool interactive, bool activate = true);
  void SetGameTarget(HWND target);
  void SetDesktopFixture(bool enabled) { desktop_fixture_ = enabled; }
  bool desktop_fixture() const { return desktop_fixture_; }
  UINT CompanionDpi() const;
  RECT GameBounds() const { return game_bounds_; }
  RECT PresentationBounds() const;
  void SetMinimizeBounds(CefRect bounds);
  void SetGameBounds(RECT bounds, bool save);
  void ResetDefaultPlacement();
  bool HandleOverlayInput(const overlay::Input& input);
  void RepairBounds();
  const CompanionSettings& settings() const { return settings_; }
  const std::string& settings_error() const { return settings_error_; }
  void ToggleMaximize();
  void ApplyTheme(bool light);
  void ResolveClose(const std::string& action, bool remember);
  void SetDraggableRegions(const std::vector<CefDraggableRegion>& regions);
  void RequestQuit();
  void CloseBrowser();
  void Navigate(const std::string& url, const std::wstring& title, bool show = true);
  void SetSessionPage(const std::string& page);
  void SetAssociation(const std::string& token);
  void RecordsChanged(const std::string& id, bool removed = false);
  void LibraryChanged(bool metadata_failed = false, bool metadata_complete = false);
  void ModelsChanged();
  void AiChanged(const std::string& game_id, const std::string& conversation_id = "");
  void BrowserZoomChanged(int percent);
  void UpdateChanged();
  bool ShowTrayNotification(const std::wstring& title, const std::wstring& body);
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
  void SetCanHideHandler(std::function<bool()> handler) { can_hide_ = std::move(handler); }
  void SetTrayHandler(std::function<void(const std::string&)> handler) { tray_action_ = std::move(handler); }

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
  void RestorePlacement();
  void ApplyOpacity();
  void ReportWindowError(const char* event);
  void SavePlacementSafely();
  int CompanionHitTest(POINT point) const;
  POINT EffectiveEntryOffset() const;
  bool HandleEntryMouse(UINT message, WPARAM wparam, LPARAM lparam);
  void TrayCommand(UINT command);
  HWND hwnd_ = nullptr;
  HINSTANCE instance_ = nullptr;
  HBRUSH background_ = nullptr;
  HICON icon_ = nullptr;
  HICON small_icon_ = nullptr;
  HRGN draggable_region_ = nullptr;
  UINT taskbar_created_ = 0;
  UINT graceful_quit_ = 0;
  bool tray_available_ = false;
  bool exiting_ = false;
  bool close_dialog_open_ = false;
  bool companion_ = false;
  bool collapsed_ = false;
  bool game_visible_ = false;
  bool desktop_fixture_ = false;
  RECT expanded_bounds_{};
  LONG_PTR expanded_style_ = 0, expanded_ex_style_ = 0;
  HWND game_target_ = nullptr, return_focus_ = nullptr;
  RECT game_bounds_{24, 24, 24 + kDefaultCompanionWidthDip, 24 + kDefaultCompanionHeightDip}, drag_bounds_{};
  RECT last_game_area_{};
  UINT last_game_dpi_ = 0;
  POINT drag_start_{};
  POINT entry_offset_{};
  bool minimize_bounds_known_ = false;
  ULONGLONG last_caption_click_tick_ = 0;
  POINT last_caption_click_pos_{};
  bool caption_drag_moved_ = false;
  int drag_hit_ = 0;
  bool entry_pressed_ = false, entry_dragged_ = false;
  bool interactive_ = true;
  UINT placement_dpi_ = 96;
  std::string entry_id_, settings_error_;
  CompanionSettings settings_;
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
  std::function<bool()> can_hide_;
  std::function<void(const std::string&)> tray_action_;
};
}
