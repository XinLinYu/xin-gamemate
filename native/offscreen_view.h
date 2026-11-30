#pragma once

#include <windows.h>
#include <functional>
#include <vector>
#include "include/cef_render_handler.h"
#include "include/cef_process_message.h"
#include "overlay_protocol.h"

namespace gamemate {
inline constexpr char kTextInputStateMessage[] = "XinGameMate.TextInput.v1";
class OffscreenView final : public CefRenderHandler {
 public:
  explicit OffscreenView(HWND window);
  void SetTargetWindow(HWND target);
  void SetBrowser(CefRefPtr<CefBrowser> browser);
  void SetWebBrowser(CefRefPtr<CefBrowser> browser);
  void SetWebBounds(CefRect rect);
  void SetWebVisible(bool visible);
  void SetWebFullscreen(bool fullscreen);
  void SetFrameSink(std::function<void(const void*, int, int)> sink);
  void RepublishFrame();
  void SetImeSink(std::function<void(int, int)> sink) { ime_sink_ = std::move(sink); }
  void SetWebZoomHandler(std::function<void(int)> handler) { web_zoom_handler_ = std::move(handler); }
  void SetInteraction(bool enabled);
  void SetCollapsed(bool collapsed);
  void Paint(HDC dc);
  bool HandleMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result);
  void SendInput(const overlay::Input& input);
  void Resize();
  void WebPaint(PaintElementType type, const void* pixels, int width, int height);
  void WebPopup(bool show, CefRect rect);
  CefRect web_bounds() const;
  bool web_fullscreen() const { return web_fullscreen_ && web_visible_ && !collapsed_; }
  int ui_frames() const { return ui_frames_; }
  int web_frames() const { return web_frames_; }
  bool resize_failed() const { return resize_failed_; }
  void PositionIme(const CefRect& bounds);
  bool HandleTextInputMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message);
  bool text_input_active() const { return interactive_ && input_focused_ && !collapsed_ && (web_focused_ ? web_visible_ && web_editable_ : main_editable_); }
  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override;
  bool GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo& info) override;
  bool GetScreenPoint(CefRefPtr<CefBrowser>, int x, int y, int& screen_x, int& screen_y) override;
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType, const RectList&, const void*, int, int) override;
  void OnPopupShow(CefRefPtr<CefBrowser>, bool show) override;
  void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect& rect) override;
  void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, const CefRange&, const RectList& bounds) override;

 private:
  struct Image { int width = 0, height = 0; std::vector<unsigned char> pixels; void Set(const void*, int, int); };
  void Compose();
  void CancelInput();
  bool FrameMatchesView();
  void ScheduleResizeCheck();
  CefRect ViewBounds() const;
  UINT ActiveDpi() const;
  float Scale() const;
  HWND window_;
  HWND target_window_ = nullptr;
  UINT last_target_dpi_ = 0;
  bool interactive_ = true;
  bool collapsed_ = false;
  CefRect expanded_view_;
  float expanded_scale_ = 1;
  bool web_focused_ = false;
  bool input_focused_ = false, main_editable_ = false, web_editable_ = false;
  bool web_visible_ = true;
  bool web_fullscreen_ = false;
  bool tracking_mouse_ = false;
  int ui_frames_ = 0, web_frames_ = 0;
  unsigned resize_retries_ = 0;
  bool resize_pending_ = false, resize_failed_ = false;
  CefRect web_bounds_, popup_rect_, web_popup_rect_;
  Image main_, web_, popup_, web_popup_, composed_;
  CefRefPtr<CefBrowser> browser_, web_browser_;
  CefRefPtr<CefBrowser> mouse_capture_;
  std::function<void(const void*, int, int)> sink_;
  std::function<void(int, int)> ime_sink_;
  std::function<void(int)> web_zoom_handler_;
  IMPLEMENT_REFCOUNTING(OffscreenView);
};
}
