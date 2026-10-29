#include "web_client.h"

#include <cmath>

#include "include/cef_parser.h"
#include "include/cef_permission_handler.h"
#include "include/wrapper/cef_helpers.h"

namespace gamemate {
bool IsWebUrl(const std::string& url) {
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return false;
  const auto scheme = CefString(&parts.scheme).ToString(), host = CefString(&parts.host).ToString();
  return (scheme == "http" || scheme == "https") && !host.empty() && host != "app.xin-gamemate.invalid" &&
      CefString(&parts.username).empty() && CefString(&parts.password).empty();
}
std::string SearchUrl(const std::string& source, const std::string& query) {
  const auto encoded = CefURIEncode(query, true).ToString();
  if (source == "baidu") return "https://www.baidu.com/s?wd=" + encoded;
  if (source == "bing") return "https://www.bing.com/search?q=" + encoded;
  if (source == "google") return "https://www.google.com/search?q=" + encoded;
  if (source == "bilibili") return "https://search.bilibili.com/all?keyword=" + encoded;
  if (source == "youtube") return "https://www.youtube.com/results?search_query=" + encoded;
  return {};
}
namespace {
class WebClient final : public CefClient, public CefRenderHandler, public CefLifeSpanHandler,
    public CefRequestHandler, public CefResourceRequestHandler, public CefLoadHandler,
    public CefDownloadHandler, public CefPermissionHandler, public CefContextMenuHandler {
 public:
  WebClient(CefRefPtr<OffscreenView> surface, std::shared_ptr<WebState> state,
      std::function<void(CefRefPtr<CefBrowser>)> created, std::function<void(CefRefPtr<CefBrowser>)> closed)
      : surface_(surface), state_(std::move(state)), created_(std::move(created)), closed_(std::move(closed)) {}
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, CefProcessId source, CefRefPtr<CefProcessMessage> message) override {
    return source == PID_RENDERER && surface_->HandleTextInputMessage(browser, message);
  }
  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override { const auto bounds = surface_->web_bounds(); rect = {0, 0, std::max(1, bounds.width), std::max(1, bounds.height)}; }
  bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& info) override { return surface_->GetScreenInfo(browser, info); }
  bool GetScreenPoint(CefRefPtr<CefBrowser> browser, int x, int y, int& sx, int& sy) override { const auto bounds = surface_->web_bounds(); return surface_->GetScreenPoint(browser, x + bounds.x, y + bounds.y, sx, sy); }
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void* pixels, int width, int height) override { surface_->WebPaint(type, pixels, width, height); }
  void OnPopupShow(CefRefPtr<CefBrowser>, bool show) override { surface_->WebPopup(show, popup_); }
  void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect& rect) override { popup_ = rect; surface_->WebPopup(true, rect); }
  void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, const CefRange&, const RectList& bounds) override { if (!bounds.empty()) surface_->PositionIme(bounds.back()); }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override { created_(browser); }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override { surface_->SetWebBrowser(nullptr); closed_(browser); }
  bool DoClose(CefRefPtr<CefBrowser>) override { return false; }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, bool, bool) override {
    const bool blocked = !IsWebUrl(request->GetURL().ToString());
    if (blocked) state_->error = "此链接不能在内置浏览器中打开。";
    return blocked;
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, int, const CefString& url, const CefString&,
      CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override {
    if (IsWebUrl(url.ToString())) browser->GetMainFrame()->LoadURL(url);
    else state_->error = "已阻止网页打开外部应用。";
    return true;
  }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>, bool, bool, const CefString&, bool&) override { return this; }
  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, CefRefPtr<CefCallback>) override {
    const auto url = request->GetURL().ToString();
    return IsWebUrl(url) || url.starts_with("blob:") || url.starts_with("data:") ? RV_CONTINUE : RV_CANCEL;
  }
  void OnProtocolExecution(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>, bool& allow) override { allow = false; }
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) override { state_->error = "首发暂不提供文件下载"; return false; }
  bool OnBeforeDownload(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem>, const CefString&, CefRefPtr<CefBeforeDownloadCallback>) override { state_->error = "首发暂不提供文件下载"; return true; }
  void OnDownloadUpdated(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem>, CefRefPtr<CefDownloadItemCallback> callback) override { callback->Cancel(); }
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&, uint32_t, CefRefPtr<CefMediaAccessCallback> callback) override { callback->Continue(CEF_MEDIA_PERMISSION_NONE); return true; }
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>, uint64_t, const CefString&, uint32_t, CefRefPtr<CefPermissionPromptCallback> callback) override { callback->Continue(CEF_PERMISSION_RESULT_DENY); return true; }
  void OnBeforeContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>, CefRefPtr<CefMenuModel> model) override { model->Clear(); }
  void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool loading, bool, bool) override { state_->loading = loading; if (loading) state_->error.clear(); }
  void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, TransitionType) override { if (frame->IsMain()) browser->GetHost()->SetZoomLevel(std::log(0.9) / std::log(1.2)); }
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode code, const CefString&, const CefString&) override { if (frame->IsMain() && code != ERR_ABORTED) { state_->loading = false; state_->error = "网页加载失败（" + std::to_string(code) + "），请检查网络或重试。"; } }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int, const CefString&) override { state_->loading = false; state_->error = "网页进程已结束，请重新加载网页。"; }
 private:
  CefRefPtr<OffscreenView> surface_;
  std::shared_ptr<WebState> state_;
  std::function<void(CefRefPtr<CefBrowser>)> created_, closed_;
  CefRect popup_;
  IMPLEMENT_REFCOUNTING(WebClient);
};
}
CefRefPtr<CefClient> CreateWebClient(CefRefPtr<OffscreenView> surface, std::shared_ptr<WebState> state,
    std::function<void(CefRefPtr<CefBrowser>)> created, std::function<void(CefRefPtr<CefBrowser>)> closed) {
  return new WebClient(surface, std::move(state), std::move(created), std::move(closed));
}
}
