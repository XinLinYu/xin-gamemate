#include "offscreen_view.h"

#include <windowsx.h>
#include <imm.h>
#include <algorithm>
#include <cstring>
#include <cmath>
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "runtime.h"

namespace gamemate {
namespace {
uint32_t Modifiers() {
  uint32_t flags = 0;
  if (GetKeyState(VK_SHIFT) & 0x8000) flags |= EVENTFLAG_SHIFT_DOWN;
  if (GetKeyState(VK_CONTROL) & 0x8000) flags |= EVENTFLAG_CONTROL_DOWN;
  if (GetKeyState(VK_MENU) & 0x8000) flags |= EVENTFLAG_ALT_DOWN;
  if (GetKeyState(VK_CAPITAL) & 1) flags |= EVENTFLAG_CAPS_LOCK_ON;
  if (GetKeyState(VK_NUMLOCK) & 1) flags |= EVENTFLAG_NUM_LOCK_ON;
  if (GetKeyState(VK_LBUTTON) & 0x8000) flags |= EVENTFLAG_LEFT_MOUSE_BUTTON;
  if (GetKeyState(VK_RBUTTON) & 0x8000) flags |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
  if (GetKeyState(VK_MBUTTON) & 0x8000) flags |= EVENTFLAG_MIDDLE_MOUSE_BUTTON;
  return flags;
}
}
OffscreenView::OffscreenView(HWND window) : window_(window) {}
UINT OffscreenView::ActiveDpi() const {
  if (target_window_ && IsWindow(target_window_)) {
    const UINT target_dpi = GetDpiForWindow(target_window_);
    if (target_dpi >= 48) return target_dpi;
  }
  const UINT self_dpi = window_ ? GetDpiForWindow(window_) : 96u;
  return self_dpi >= 48 ? self_dpi : 96u;
}
void OffscreenView::SetTargetWindow(HWND target) {
  const UINT next_dpi = target && IsWindow(target) ? GetDpiForWindow(target) : (window_ ? GetDpiForWindow(window_) : 96u);
  const bool changed = target_window_ != target || last_target_dpi_ != next_dpi;
  target_window_ = target;
  last_target_dpi_ = next_dpi;
  if (changed && !collapsed_) Resize();
}
float OffscreenView::Scale() const { return collapsed_ ? expanded_scale_ : static_cast<float>(std::max(96u, ActiveDpi())) / 96.0f; }
void OffscreenView::Image::Set(const void* data, int w, int h) {
  if (!data || !overlay::ValidSize(w, h)) return;
  width = w; height = h; pixels.resize(static_cast<size_t>(w) * h * 4);
  std::memcpy(pixels.data(), data, pixels.size());
}
void OffscreenView::SetBrowser(CefRefPtr<CefBrowser> browser) { browser_ = browser; if (!browser) { main_editable_ = false; input_focused_ = false; } }
void OffscreenView::SetWebBrowser(CefRefPtr<CefBrowser> browser) {
  if (!browser) { web_focused_ = false; web_editable_ = false; web_fullscreen_ = false; web_ = {}; web_popup_ = {}; }
  web_browser_ = browser; Compose();
}
CefRect OffscreenView::web_bounds() const { return web_fullscreen() ? ViewBounds() : web_bounds_; }
void OffscreenView::SetWebBounds(CefRect rect) {
  web_bounds_ = rect;
  if (web_fullscreen()) return;
  web_popup_ = {};
  if (web_browser_) web_browser_->GetHost()->WasResized();
  Compose();
}
void OffscreenView::SetWebFullscreen(bool fullscreen) {
  if (web_fullscreen_ == fullscreen) return;
  web_fullscreen_ = fullscreen;
  web_ = {}; web_popup_ = {};
  if (web_browser_) {
    auto host = web_browser_->GetHost();
    if (fullscreen && interactive_) {
      if (browser_) browser_->GetHost()->SetFocus(false);
      web_focused_ = true;
      host->SetFocus(true);
    }
    host->WasResized();
    host->Invalidate(PET_VIEW);
  }
  Compose();
}
void OffscreenView::SetWebVisible(bool visible) {
  if (web_visible_ == visible) return;
  web_visible_ = visible;
  if (!visible) { CancelInput(); web_focused_ = false; web_popup_ = {}; }
  Compose();
}
void OffscreenView::SetFrameSink(std::function<void(const void*, int, int)> sink) { sink_ = std::move(sink); Compose(); }
void OffscreenView::RepublishFrame() {
  if (sink_ && !composed_.pixels.empty()) sink_(composed_.pixels.data(), composed_.width, composed_.height);
}
void OffscreenView::SetCollapsed(bool collapsed) {
  if (collapsed_ == collapsed) return;
  if (collapsed) { GetViewRect(nullptr, expanded_view_); expanded_scale_ = Scale(); CancelInput(); web_focused_ = false; popup_ = {}; web_popup_ = {}; }
  collapsed_ = collapsed;
  Compose();
}
CefRect OffscreenView::ViewBounds() const {
  if (collapsed_) return expanded_view_;
  RECT client{}; GetClientRect(window_, &client);
  const float scale = Scale();
  return {0, 0, std::max(1, static_cast<int>(client.right / scale)), std::max(1, static_cast<int>(client.bottom / scale))};
}
void OffscreenView::GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) { rect = ViewBounds(); }
bool OffscreenView::GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo& info) {
  info.device_scale_factor = Scale(); info.depth = 32; info.depth_per_component = 8;
  MONITORINFO monitor{sizeof(monitor)};
  HWND monitor_window = (target_window_ && IsWindow(target_window_)) ? target_window_ : window_;
  if (!GetMonitorInfoW(MonitorFromWindow(monitor_window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
  info.rect = {monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left, monitor.rcMonitor.bottom - monitor.rcMonitor.top};
  info.available_rect = {monitor.rcWork.left, monitor.rcWork.top, monitor.rcWork.right - monitor.rcWork.left, monitor.rcWork.bottom - monitor.rcWork.top};
  return true;
}
bool OffscreenView::GetScreenPoint(CefRefPtr<CefBrowser>, int x, int y, int& sx, int& sy) {
  POINT point{static_cast<LONG>(x * Scale()), static_cast<LONG>(y * Scale())};
  ClientToScreen(window_, &point); sx = point.x; sy = point.y; return true;
}
void OffscreenView::OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void* pixels, int width, int height) {
  CEF_REQUIRE_UI_THREAD();
  ++ui_frames_;
  (type == PET_VIEW ? main_ : popup_).Set(pixels, width, height); Compose();
  if (type == PET_VIEW && !collapsed_ && browser_) {
    if (FrameMatchesView()) { resize_retries_ = 0; resize_failed_ = false; }
    else ScheduleResizeCheck();
  }
}
bool OffscreenView::FrameMatchesView() {
  CefRect view; GetViewRect(nullptr, view);
  const auto scale = Scale();
  return main_.width == static_cast<int>(std::ceil(view.width * scale)) &&
      main_.height == static_cast<int>(std::ceil(view.height * scale));
}
void OffscreenView::ScheduleResizeCheck() {
  if (resize_pending_ || resize_failed_) return;
  resize_pending_ = true;
  CefRefPtr<OffscreenView> self = this;
  // A resize can leave a static page on an intermediate paint, with no new
  // OnPaint callback to notice that the final size has not been presented.
  if (!CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<OffscreenView> self) {
    self->resize_pending_ = false;
    if (!self->browser_ || self->collapsed_ || self->FrameMatchesView()) return;
    if (self->resize_retries_ == 3) { self->resize_failed_ = true; Log("view.resize_not_presented"); return; }
    ++self->resize_retries_;
    auto host = self->browser_->GetHost();
    host->WasResized();
    host->Invalidate(PET_VIEW);
    self->ScheduleResizeCheck();
  }, self), 100)) { resize_pending_ = false; Log("view.resize_dispatch_failed"); }
}
void OffscreenView::OnPopupShow(CefRefPtr<CefBrowser>, bool show) { if (!show) popup_ = {}; Compose(); }
void OffscreenView::OnPopupSize(CefRefPtr<CefBrowser>, const CefRect& rect) { popup_rect_ = rect; }
void OffscreenView::WebPopup(bool show, CefRect rect) { web_popup_rect_ = rect; if (!show) web_popup_ = {}; Compose(); }
void OffscreenView::WebPaint(PaintElementType type, const void* pixels, int width, int height) {
  ++web_frames_;
  (type == PET_VIEW ? web_ : web_popup_).Set(pixels, width, height); Compose();
}
void OffscreenView::Compose() {
  if (main_.pixels.empty()) return;
  composed_.width = main_.width; composed_.height = main_.height;
  composed_.pixels.assign(main_.pixels.size(), 0);
  const bool fullscreen = web_fullscreen();
  if (fullscreen) for (size_t i = 3; i < composed_.pixels.size(); i += 4) composed_.pixels[i] = 255;
  const float scale = Scale();
  const auto draw = [&](const Image& image, int x, int y, int limit_width, int limit_height) {
    const int width = std::min(image.width, limit_width), height = std::min(image.height, limit_height);
    for (int row = std::max(0, -y); row < height && row + y < composed_.height; ++row) {
      for (int col = std::max(0, -x); col < width && col + x < composed_.width; ++col) {
        const auto* source = image.pixels.data() + (static_cast<size_t>(row) * image.width + col) * 4;
        auto* target = composed_.pixels.data() + (static_cast<size_t>(row + y) * composed_.width + col + x) * 4;
        const unsigned alpha = source[3];
        for (int channel = 0; channel < 4; ++channel) target[channel] = static_cast<unsigned char>(std::min(255u, source[channel] + (target[channel] * (255 - alpha) + 127) / 255));
      }
    }
  };
  const auto bounds = web_bounds();
  const int x = static_cast<int>(bounds.x * scale), y = static_cast<int>(bounds.y * scale);
  if (!collapsed_ && web_visible_ && web_browser_ && bounds.width > 0 && bounds.height > 0) {
    draw(web_, x, y, fullscreen ? composed_.width : static_cast<int>(bounds.width * scale),
        fullscreen ? composed_.height : static_cast<int>(bounds.height * scale));
    draw(web_popup_, x + static_cast<int>(web_popup_rect_.x * scale), y + static_cast<int>(web_popup_rect_.y * scale), web_popup_.width, web_popup_.height);
  }
  if (!fullscreen) {
    draw(main_, 0, 0, main_.width, main_.height);
    draw(popup_, static_cast<int>(popup_rect_.x * scale), static_cast<int>(popup_rect_.y * scale), popup_.width, popup_.height);
  }
  InvalidateRect(window_, nullptr, FALSE);
  if (sink_) sink_(composed_.pixels.data(), composed_.width, composed_.height);
}
void OffscreenView::Paint(HDC dc) {
  if (composed_.pixels.empty()) return;
  BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = composed_.width; info.bmiHeader.biHeight = -composed_.height;
  info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
  SetDIBitsToDevice(dc, 0, 0, composed_.width, composed_.height, 0, 0, 0, composed_.height, composed_.pixels.data(), &info, DIB_RGB_COLORS);
}
void OffscreenView::Resize() {
  resize_retries_ = 0; resize_failed_ = false;
  if (browser_) {
    auto host = browser_->GetHost();
    host->NotifyScreenInfoChanged(); host->WasResized(); host->Invalidate(PET_VIEW);
    ScheduleResizeCheck();
  }
  if (web_browser_) {
    auto host = web_browser_->GetHost();
    host->NotifyScreenInfoChanged(); host->WasResized();
    if (web_fullscreen()) host->Invalidate(PET_VIEW);
  }
}
void OffscreenView::CancelInput() {
  input_focused_ = false;
  mouse_capture_ = nullptr;
  for (const auto& browser : {browser_, web_browser_}) if (browser) {
    browser->GetHost()->SendCaptureLostEvent(); browser->GetHost()->ImeCancelComposition(); browser->GetHost()->SetFocus(false);
  }
  if (GetCapture() == window_) ReleaseCapture();
}
void OffscreenView::SetInteraction(bool enabled) { interactive_ = enabled; if (!enabled) CancelInput(); }
void OffscreenView::PositionIme(const CefRect& bounds) {
  COMPOSITIONFORM form{}; form.dwStyle = CFS_POINT;
  const auto web = web_bounds();
  form.ptCurrentPos = {static_cast<LONG>((bounds.x + (web_focused_ ? web.x : 0)) * Scale()), static_cast<LONG>((bounds.y + bounds.height + (web_focused_ ? web.y : 0)) * Scale())};
  if (ime_sink_) ime_sink_(form.ptCurrentPos.x, form.ptCurrentPos.y);
  const auto context = ImmGetContext(window_); if (!context) return;
  ImmSetCompositionWindow(context, &form); ImmReleaseContext(window_, context);
}
void OffscreenView::OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, const CefRange&, const RectList& bounds) { if (!bounds.empty()) PositionIme(bounds.back()); }
bool OffscreenView::HandleTextInputMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message) {
  if (message->GetName() != kTextInputStateMessage) return false;
  const auto args = message->GetArgumentList();
  if (args->GetSize() != 5 || args->GetType(0) != VTYPE_BOOL) { Log("ime.focus_message_invalid"); return true; }
  for (size_t index = 1; index < 5; ++index) if (args->GetType(index) != VTYPE_INT) { Log("ime.focus_message_invalid"); return true; }
  const bool web = web_browser_ && browser->IsSame(web_browser_);
  if (web) web_editable_ = args->GetBool(0);
  else if (browser_ && browser->IsSame(browser_)) main_editable_ = args->GetBool(0);
  else return true;
  if (args->GetBool(0) && web == web_focused_ && ime_sink_) {
    RECT client{}; GetClientRect(window_, &client);
    const auto bounds = web_bounds();
    const int64_t offset_x = web ? static_cast<int64_t>(bounds.x * Scale()) : 0;
    const int64_t offset_y = web ? static_cast<int64_t>(bounds.y * Scale()) : 0;
    const auto x = std::clamp<int64_t>(offset_x + args->GetInt(1) + 4, 0, std::max(0L, client.right - 1));
    const auto y = std::clamp<int64_t>(offset_y + args->GetInt(2) + args->GetInt(4), 0, std::max(0L, client.bottom - 1));
    ime_sink_(static_cast<int>(x), static_cast<int>(y));
  }
  return true;
}
void OffscreenView::SendInput(const overlay::Input& input) {
  if (!interactive_ || !browser_) return;
  if (input.message == overlay::kCaptureLost) { CancelInput(); return; }
  const bool fullscreen = web_fullscreen();
  auto target = (fullscreen || web_focused_) && web_browser_ ? web_browser_ : browser_;
  if (input.message == overlay::kImeCancel) { target->GetHost()->ImeCancelComposition(); return; }
  if (input.message == overlay::kImeUpdate || input.message == overlay::kImeCommit) {
    if (input.length > std::size(input.text)) return;
    const CefString text(std::wstring(input.text, input.length));
    if (input.message == overlay::kImeCommit) target->GetHost()->ImeCommitText(text, CefRange(UINT32_MAX, UINT32_MAX), 0);
    else { CefCompositionUnderline underline; underline.range = CefRange(0, input.length); underline.color = CefColorSetARGB(255, 0, 0, 0); target->GetHost()->ImeSetComposition(text, {underline}, CefRange(UINT32_MAX, UINT32_MAX), CefRange(input.length, input.length)); }
    return;
  }
  if (input.message >= WM_KEYFIRST && input.message <= WM_KEYLAST) {
    CefKeyEvent event; event.windows_key_code = static_cast<int>(input.wparam); event.native_key_code = static_cast<int>(input.lparam);
    event.modifiers = input.modifiers; event.is_system_key = input.message == WM_SYSKEYDOWN || input.message == WM_SYSKEYUP || input.message == WM_SYSCHAR;
    event.type = input.message == WM_CHAR || input.message == WM_SYSCHAR ? KEYEVENT_CHAR : input.message == WM_KEYUP || input.message == WM_SYSKEYUP ? KEYEVENT_KEYUP : KEYEVENT_RAWKEYDOWN;
    target->GetHost()->SendKeyEvent(event); return;
  }
  CefMouseEvent event; event.x = static_cast<int>(input.x / Scale()); event.y = static_cast<int>(input.y / Scale()); event.modifiers = input.modifiers;
  const int px = input.x, py = input.y;
  const bool ui_pixel = !fullscreen && px >= 0 && py >= 0 && px < main_.width && py < main_.height && main_.pixels[(static_cast<size_t>(py) * main_.width + px) * 4 + 3] > 16;
  const auto bounds = web_bounds();
  const bool inside = web_visible_ && web_browser_ && bounds.Contains(event.x, event.y) && !ui_pixel;
  const bool click = input.message == WM_LBUTTONDOWN || input.message == WM_MBUTTONDOWN || input.message == WM_RBUTTONDOWN;
  if (click) {
    input_focused_ = true;
    web_focused_ = inside; browser_->GetHost()->SetFocus(!inside);
    if (web_browser_) web_browser_->GetHost()->SetFocus(inside);
  }
  target = mouse_capture_ ? mouse_capture_ : inside ? web_browser_ : browser_;
  if (!target) return;
  if (click) mouse_capture_ = target;
  if (target == web_browser_) { event.x -= bounds.x; event.y -= bounds.y; }
  if (input.message == WM_MOUSEWHEEL && target == web_browser_ && (input.modifiers & EVENTFLAG_CONTROL_DOWN) && web_zoom_handler_) {
    const int delta = GET_WHEEL_DELTA_WPARAM(input.wparam);
    if (delta != 0) web_zoom_handler_(delta > 0 ? 10 : -10);
    return;
  }
  if (input.message == WM_MOUSEMOVE || input.message == WM_MOUSELEAVE) target->GetHost()->SendMouseMoveEvent(event, input.message == WM_MOUSELEAVE);
  else if (input.message == WM_MOUSEWHEEL || input.message == WM_MOUSEHWHEEL) target->GetHost()->SendMouseWheelEvent(event, input.message == WM_MOUSEHWHEEL ? GET_WHEEL_DELTA_WPARAM(input.wparam) : 0, input.message == WM_MOUSEWHEEL ? GET_WHEEL_DELTA_WPARAM(input.wparam) : 0);
  else {
    const bool up = input.message == WM_LBUTTONUP || input.message == WM_MBUTTONUP || input.message == WM_RBUTTONUP;
    const bool double_click = input.message == WM_LBUTTONDBLCLK || input.message == WM_MBUTTONDBLCLK || input.message == WM_RBUTTONDBLCLK;
    if (click || up || double_click) target->GetHost()->SendMouseClickEvent(event, input.message == WM_RBUTTONDOWN || input.message == WM_RBUTTONUP || input.message == WM_RBUTTONDBLCLK ? MBT_RIGHT : input.message == WM_MBUTTONDOWN || input.message == WM_MBUTTONUP || input.message == WM_MBUTTONDBLCLK ? MBT_MIDDLE : MBT_LEFT, up, double_click ? 2 : 1);
    if (up) mouse_capture_ = nullptr;
  }
}
bool OffscreenView::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) {
  if (!browser_) return false;
  if (message == WM_KILLFOCUS || message == WM_CANCELMODE) { CancelInput(); return false; }
  if (message == WM_CAPTURECHANGED) { if (mouse_capture_) mouse_capture_->GetHost()->SendCaptureLostEvent(); mouse_capture_ = nullptr; return false; }
  if (!interactive_) return false;
  if (message == WM_SETFOCUS) { input_focused_ = true; (web_focused_ && web_browser_ ? web_browser_ : browser_)->GetHost()->SetFocus(true); return false; }
  overlay::Input input; input.message = message; input.wparam = wparam; input.lparam = lparam; input.modifiers = Modifiers();
  if (message >= WM_KEYFIRST && message <= WM_KEYLAST) { SendInput(input); result = 0; return true; }
  if (message == WM_IME_COMPOSITION) {
    const auto context = ImmGetContext(window_); if (!context) return false;
    for (auto [flag, type] : {std::pair{GCS_RESULTSTR, overlay::kImeCommit}, std::pair{GCS_COMPSTR, overlay::kImeUpdate}}) if (lparam & flag) {
      const LONG bytes = ImmGetCompositionStringW(context, flag, nullptr, 0);
      if (bytes >= 0 && bytes <= sizeof(input.text)) {
        input.length = static_cast<unsigned>(bytes / sizeof(wchar_t)); input.message = type;
        ImmGetCompositionStringW(context, flag, input.text, bytes); SendInput(input);
      }
    }
    ImmReleaseContext(window_, context); result = 0; return true;
  }
  if (message == WM_IME_ENDCOMPOSITION) { input.message = overlay::kImeCancel; SendInput(input); return false; }
  if (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST || message == WM_MOUSELEAVE) {
    input.modifiers &= ~(EVENTFLAG_LEFT_MOUSE_BUTTON | EVENTFLAG_MIDDLE_MOUSE_BUTTON | EVENTFLAG_RIGHT_MOUSE_BUTTON);
    if (wparam & MK_LBUTTON) input.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
    if (wparam & MK_MBUTTON) input.modifiers |= EVENTFLAG_MIDDLE_MOUSE_BUTTON;
    if (wparam & MK_RBUTTON) input.modifiers |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
    POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) ScreenToClient(window_, &point);
    input.x = point.x; input.y = point.y;
    if (message == WM_MOUSEMOVE && !tracking_mouse_) { TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0}; TrackMouseEvent(&track); tracking_mouse_ = true; }
    if (message == WM_MOUSELEAVE) tracking_mouse_ = false;
    if (message == WM_LBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_RBUTTONDOWN) { SetCapture(window_); SetFocus(window_); }
    SendInput(input);
    if ((message == WM_LBUTTONUP || message == WM_MBUTTONUP || message == WM_RBUTTONUP) && GetCapture() == window_) ReleaseCapture();
    result = 0; return true;
  }
  return false;
}
}
