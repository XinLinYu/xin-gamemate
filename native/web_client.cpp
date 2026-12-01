#include "web_client.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <utility>

#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/cef_permission_handler.h"
#include "include/cef_version.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "local_data.h"
#include "runtime.h"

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
  if (source == "xiaoheihe") return "https://www.xiaoheihe.cn/app/search/list?q=" + encoded;
  return {};
}
std::string MobileWebUserAgent() {
  return "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" +
      std::to_string(CHROME_VERSION_MAJOR) + ".0.0.0 Mobile Safari/537.36";
}
std::string NormalizeUrlForDesktopMode(const std::string& url) {
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return url;
  std::string host = CefString(&parts.host).ToString();
  std::string lower_host = host;
  std::transform(lower_host.begin(), lower_host.end(), lower_host.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  std::string path = CefString(&parts.path).ToString();
  std::string query = CefString(&parts.query).ToString();
  bool changed = false;

  if (lower_host == "m.bilibili.com") {
    if (path == "/search" || path == "/search/") {
      host = "search.bilibili.com";
      path = "/all";
    } else {
      host = "www.bilibili.com";
    }
    changed = true;
  } else if (lower_host == "m.youtube.com") {
    host = "www.youtube.com";
    changed = true;
  } else if (lower_host == "m.baidu.com") {
    host = "www.baidu.com";
    if (path == "/s" || path.ends_with("/s")) {
      path = "/s";
      if (query.starts_with("word=")) query.replace(0, 5, "wd=");
      else if (const size_t pos = query.find("&word="); pos != std::string::npos) query.replace(pos, 6, "&wd=");
    }
    changed = true;
  } else if (lower_host == "m.zhihu.com") {
    host = "www.zhihu.com";
    changed = true;
  } else if (lower_host == "m.gamersky.com") {
    host = "www.gamersky.com";
    changed = true;
  } else if (lower_host == "m.3dmgame.com") {
    host = "www.3dmgame.com";
    changed = true;
  }
  if (!changed) return url;

  CefURLParts next = parts;
  CefString(&next.spec).clear();
  CefString(&next.host) = host;
  CefString(&next.path) = path;
  CefString(&next.query) = query;
  CefString rebuilt;
  return CefCreateURL(next, rebuilt) ? rebuilt.ToString() : url;
}
int ClampGuideZoomPercent(int percent) {
  return std::clamp(percent, kMinGuideZoomPercent, kMaxGuideZoomPercent);
}
double GuideZoomLevel(int percent) {
  return std::log(static_cast<double>(ClampGuideZoomPercent(percent)) / 100.0) / std::log(1.2);
}

struct WebState {
  std::string url, title, error;
  bool loading = true;
  bool presented = false;
  bool suspended = true;
  bool restoring = false;
  std::atomic<bool> desktop_mode{true};
};

namespace {
std::string SiteName(const std::string& url) {
  CefURLParts parts;
  if (CefParseURL(url, parts)) return CefString(&parts.host).ToString();
  return "攻略网页";
}

void PauseFrame(CefRefPtr<CefFrame> frame) {
  frame->ExecuteJavaScript("document.querySelectorAll('video,audio').forEach(media=>media.pause())", frame->GetURL(), 1);
}

void PauseMedia(CefRefPtr<CefBrowser> browser) {
  std::vector<CefString> frames;
  browser->GetFrameIdentifiers(frames);
  for (const auto& id : frames) if (const auto frame = browser->GetFrameByIdentifier(id)) PauseFrame(frame);
}

void ClosePage(CefRefPtr<CefBrowser> browser) {
  if (!browser) return;
  // Allow the trusted renderer to receive its reply before an OSR page closes.
  if (!CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) {
    if (page->IsValid()) page->GetHost()->CloseBrowser(true);
  }, browser))) {
    Log("web.close_dispatch_failed");
    browser->GetHost()->CloseBrowser(true);
  }
}

class WebClient final : public CefClient, public CefRenderHandler, public CefLifeSpanHandler,
    public CefRequestHandler, public CefResourceRequestHandler, public CefLoadHandler, public CefDisplayHandler,
    public CefDownloadHandler, public CefPermissionHandler, public CefContextMenuHandler, public CefKeyboardHandler {
 public:
  WebClient(CefRefPtr<OffscreenView> surface, std::shared_ptr<WebState> state,
      std::function<void(CefRefPtr<CefBrowser>)> created, std::function<void()> closed,
      std::function<void(bool)> changed, std::function<void(const std::string&)> popup,
      std::function<int()> get_zoom, std::function<void(int)> adjust_zoom, std::function<void()> reset_zoom)
      : surface_(surface), state_(std::move(state)), created_(std::move(created)),
        closed_(std::move(closed)), changed_(std::move(changed)), open_popup_(std::move(popup)),
        get_zoom_(std::move(get_zoom)), adjust_zoom_(std::move(adjust_zoom)), reset_zoom_(std::move(reset_zoom)) {}
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, CefProcessId source, CefRefPtr<CefProcessMessage> message) override {
    return state_->presented && source == PID_RENDERER && surface_->HandleTextInputMessage(browser, message);
  }
  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override { const auto bounds = surface_->web_bounds(); rect = {0, 0, std::max(1, bounds.width), std::max(1, bounds.height)}; }
  bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& info) override { return surface_->GetScreenInfo(browser, info); }
  bool GetScreenPoint(CefRefPtr<CefBrowser> browser, int x, int y, int& sx, int& sy) override { const auto bounds = surface_->web_bounds(); return surface_->GetScreenPoint(browser, x + bounds.x, y + bounds.y, sx, sy); }
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void* pixels, int width, int height) override {
    if (state_->presented) surface_->WebPaint(type, pixels, width, height);
  }
  void OnPopupShow(CefRefPtr<CefBrowser>, bool show) override { if (state_->presented) surface_->WebPopup(show, popup_); }
  void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect& rect) override { popup_ = rect; if (state_->presented) surface_->WebPopup(true, rect); }
  void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, const CefRange&, const RectList& bounds) override { if (state_->presented && !bounds.empty()) surface_->PositionIme(bounds.back()); }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override { created_(browser); }
  void OnBeforeClose(CefRefPtr<CefBrowser>) override { closed_(); }
  bool DoClose(CefRefPtr<CefBrowser>) override { return false; }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, bool, bool) override {
    const bool blocked = !IsWebUrl(request->GetURL().ToString());
    if (blocked) state_->error = "此链接不能在内置浏览器中打开。";
    return blocked;
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString& url, const CefString&,
      CefLifeSpanHandler::WindowOpenDisposition, bool user_gesture, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override {
    if (!IsWebUrl(url.ToString())) state_->error = "已拦截打开外部应用，可继续在网页浏览。";
    else if (user_gesture && state_->presented && !state_->suspended) open_popup_(url.ToString());
    else state_->error = "已拦截网页自动弹窗。";
    return true;
  }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>, bool, bool, const CefString&, bool&) override { return this; }
  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, CefRefPtr<CefCallback>) override {
    const auto url = request->GetURL().ToString();
    if (!(IsWebUrl(url) || url.starts_with("blob:") || url.starts_with("data:"))) return RV_CANCEL;
    if (!state_->desktop_mode.load() && IsWebUrl(url)) {
      request->SetHeaderByName("User-Agent", MobileWebUserAgent(), true);
      request->SetHeaderByName("Sec-CH-UA-Mobile", "?1", true);
      request->SetHeaderByName("Sec-CH-UA-Platform", "\"Android\"", true);
    }
    return RV_CONTINUE;
  }
  void OnProtocolExecution(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>, bool& allow) override { allow = false; }
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) override { state_->error = "首发暂不提供文件下载"; return false; }
  bool OnBeforeDownload(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem>, const CefString&, CefRefPtr<CefBeforeDownloadCallback>) override { state_->error = "首发暂不提供文件下载"; return true; }
  void OnDownloadUpdated(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem>, CefRefPtr<CefDownloadItemCallback> callback) override { callback->Cancel(); }
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&, uint32_t, CefRefPtr<CefMediaAccessCallback> callback) override { callback->Continue(CEF_MEDIA_PERMISSION_NONE); return true; }
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>, uint64_t, const CefString&, uint32_t, CefRefPtr<CefPermissionPromptCallback> callback) override { callback->Continue(CEF_PERMISSION_RESULT_DENY); return true; }
  void OnBeforeContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>, CefRefPtr<CefMenuModel> model) override { model->Clear(); }
  void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool loading, bool, bool) override { state_->loading = loading; if (loading) state_->error.clear(); }
  void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, TransitionType) override {
    if (frame->IsMain()) browser->GetHost()->SetZoomLevel(GuideZoomLevel(get_zoom_ ? get_zoom_() : kDefaultGuideZoomPercent));
  }
  void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, int) override {
    if (state_->suspended || state_->restoring) PauseFrame(frame);
    if (frame->IsMain()) { state_->restoring = false; changed_(true); }
  }
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode code, const CefString&, const CefString&) override { if (frame->IsMain() && code != ERR_ABORTED) { state_->loading = false; state_->error = "网页加载失败（" + std::to_string(code) + "），请检查网络或重试。"; } }
  void OnAddressChange(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, const CefString& address) override {
    const auto url = address.ToString();
    if (frame->IsMain() && url != state_->url && IsWebUrl(url)) {
      state_->url = url; state_->title = SiteName(url); changed_(true);
    }
  }
  void OnTitleChange(CefRefPtr<CefBrowser>, const CefString& title) override {
    auto text = title.ToString16();
    if (text.empty()) return;
    if (text.size() > 160) {
      text.resize(160);
      if (text.back() >= 0xd800 && text.back() <= 0xdbff) text.pop_back();
      text += u"…";
    }
    state_->title = CefString(text).ToString();
    changed_(false);
  }
  void OnFullscreenModeChange(CefRefPtr<CefBrowser> browser, bool fullscreen) override {
    if (fullscreen && (!state_->presented || state_->suspended)) browser->GetHost()->ExitFullscreen(false);
    else if (state_->presented) surface_->SetWebFullscreen(fullscreen);
  }
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle, bool*) override {
    if (state_->presented && surface_->web_fullscreen() && event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == VK_ESCAPE) {
      browser->GetHost()->ExitFullscreen(true);
      return true;
    }
    if (state_->presented && !state_->suspended && event.type == KEYEVENT_RAWKEYDOWN &&
        (event.modifiers & EVENTFLAG_CONTROL_DOWN) && !(event.modifiers & EVENTFLAG_ALT_DOWN)) {
      if (event.windows_key_code == VK_OEM_PLUS || event.windows_key_code == VK_ADD) {
        if (adjust_zoom_) adjust_zoom_(kGuideZoomStepPercent);
        return true;
      }
      if (event.windows_key_code == VK_OEM_MINUS || event.windows_key_code == VK_SUBTRACT) {
        if (adjust_zoom_) adjust_zoom_(-kGuideZoomStepPercent);
        return true;
      }
      if (event.windows_key_code == '0' || event.windows_key_code == VK_NUMPAD0) {
        if (reset_zoom_) reset_zoom_();
        return true;
      }
    }
    return false;
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int, const CefString&) override {
    if (state_->presented) surface_->SetWebFullscreen(false);
    state_->loading = false; state_->error = "网页进程已结束，请重新加载网页。";
  }
 private:
  CefRefPtr<OffscreenView> surface_;
  std::shared_ptr<WebState> state_;
  std::function<void(CefRefPtr<CefBrowser>)> created_;
  std::function<void()> closed_;
  std::function<void(bool)> changed_;
  std::function<void(const std::string&)> open_popup_;
  std::function<int()> get_zoom_;
  std::function<void(int)> adjust_zoom_;
  std::function<void()> reset_zoom_;
  CefRect popup_;
  IMPLEMENT_REFCOUNTING(WebClient);
};
}

GuideBrowser::GuideBrowser(LocalData& data, CefRefPtr<CefRequestContext> context, HWND window,
                           CefRefPtr<OffscreenView> surface, std::function<void()> opened, std::function<void()> closed,
                           std::function<void(int)> zoom_changed)
    : data_(data), context_(context), window_(window), surface_(surface),
      opened_(std::move(opened)), closed_(std::move(closed)), zoom_changed_(std::move(zoom_changed)) {
  try {
    const auto version = data_.ReadPreference(kGuideWebZoomVersionKey, "1");
    const auto saved = data_.ReadPreference(kGuideWebZoomKey, "");
    if (saved.empty()) {
      zoom_percent_ = kDefaultGuideZoomPercent;
      if (version != "2") data_.WritePreference(kGuideWebZoomVersionKey, "2");
    } else {
      int parsed = ClampGuideZoomPercent(std::stoi(saved));
      if (version != "2" && parsed == kLegacyDefaultGuideZoomPercent) {
        parsed = kDefaultGuideZoomPercent;
        data_.WritePreference(kGuideWebZoomKey, std::to_string(parsed));
      }
      if (version != "2") data_.WritePreference(kGuideWebZoomVersionKey, "2");
      zoom_percent_ = parsed;
    }
  } catch (const std::exception&) {
    zoom_percent_ = kDefaultGuideZoomPercent;
  }
  try {
    const auto saved_mode = data_.ReadPreference(kGuideWebViewModeKey, "desktop");
    desktop_mode_ = saved_mode != "mobile";
  } catch (const std::exception&) {
    desktop_mode_ = true;
  }
  if (surface_) {
    surface_->SetWebZoomHandler([this](int delta) { AdjustZoom(delta); });
  }
}

void GuideBrowser::ApplyViewMode(CefRefPtr<CefBrowser> browser, bool desktop_mode) {
  if (!browser) return;
  auto host = browser->GetHost();
  if (!host) return;
  if (desktop_mode) {
    auto ua = CefDictionaryValue::Create();
    ua->SetString("userAgent", "");
    host->ExecuteDevToolsMethod(0, "Emulation.setUserAgentOverride", ua);
    host->ExecuteDevToolsMethod(0, "Emulation.clearDeviceMetricsOverride", nullptr);
  } else {
    auto ua = CefDictionaryValue::Create();
    ua->SetString("userAgent", MobileWebUserAgent());
    ua->SetString("platform", "Linux armv8l");
    auto meta = CefDictionaryValue::Create();
    meta->SetString("platform", "Android");
    meta->SetString("platformVersion", "14.0.0");
    meta->SetString("architecture", "");
    meta->SetString("model", "Pixel 8");
    meta->SetBool("mobile", true);
    ua->SetDictionary("userAgentMetadata", meta);
    host->ExecuteDevToolsMethod(0, "Emulation.setUserAgentOverride", ua);

    auto metrics = CefDictionaryValue::Create();
    metrics->SetInt("width", 0);
    metrics->SetInt("height", 0);
    metrics->SetDouble("deviceScaleFactor", 0.0);
    metrics->SetBool("mobile", true);
    host->ExecuteDevToolsMethod(0, "Emulation.setDeviceMetricsOverride", metrics);
  }
}

void GuideBrowser::SyncTabViewMode(Tab& tab, bool force_reload) {
  if (tab.state) tab.state->desktop_mode.store(desktop_mode_);
  if (!tab.browser) return;
  const bool changed = tab.applied_desktop_mode != desktop_mode_;
  if (!changed && !force_reload) return;
  tab.applied_desktop_mode = desktop_mode_;
  ApplyViewMode(tab.browser, desktop_mode_);
  if (desktop_mode_) {
    std::string current_url = tab.url;
    if (const auto frame = tab.browser->GetMainFrame()) {
      const auto live = frame->GetURL().ToString();
      if (IsWebUrl(live)) current_url = live;
    }
    const std::string normalized = NormalizeUrlForDesktopMode(current_url);
    if (normalized != current_url && IsWebUrl(normalized)) {
      tab.url = normalized;
      if (tab.state) tab.state->url = normalized;
      if (auto* session = Current()) {
        session->dirty = true;
        Save(entry_, *session);
      }
      tab.browser->GetMainFrame()->LoadURL(normalized);
      return;
    }
  }
  tab.browser->ReloadIgnoreCache();
}

void GuideBrowser::ToggleViewMode() {
  desktop_mode_ = !desktop_mode_;
  try {
    data_.WritePreference(kGuideWebViewModeKey, desktop_mode_ ? "desktop" : "mobile");
  } catch (const std::exception&) {
    Log("web.view_mode_save_failed");
  }
  auto* session = Current();
  auto* tab = session ? Find(session->selected) : nullptr;
  if (!tab) return;
  if (!tab->browser) {
    if (page_visible_) CreateTab(*tab);
    return;
  }
  SyncTabViewMode(*tab, true);
}

void GuideBrowser::ApplyZoomToAllTabs() {
  const double level = GuideZoomLevel(zoom_percent_);
  auto apply = [&](Session& session) {
    for (auto& tab : session.tabs) {
      if (tab.browser) tab.browser->GetHost()->SetZoomLevel(level);
    }
  };
  apply(transient_);
  for (auto& [id, session] : sessions_) apply(session);
}

void GuideBrowser::SetZoomPercent(int percent) {
  const int next = ClampGuideZoomPercent(percent);
  const bool changed = next != zoom_percent_;
  zoom_percent_ = next;
  if (changed) {
    try { data_.WritePreference(kGuideWebZoomKey, std::to_string(zoom_percent_)); }
    catch (const std::exception&) { Log("web.zoom_save_failed"); }
  }
  ApplyZoomToAllTabs();
  if (changed && zoom_changed_) zoom_changed_(zoom_percent_);
}

void GuideBrowser::AdjustZoom(int delta_percent) {
  SetZoomPercent(zoom_percent_ + delta_percent);
}

GuideBrowser::Session* GuideBrowser::Current() {
  if (entry_.empty()) return &transient_;
  const auto found = sessions_.find(entry_);
  return found == sessions_.end() ? nullptr : &found->second;
}

GuideBrowser::Tab* GuideBrowser::Find(int id) {
  if (auto* session = Current()) {
    const auto found = std::ranges::find(session->tabs, id, &Tab::id);
    if (found != session->tabs.end()) return &*found;
  }
  return nullptr;
}

void GuideBrowser::Load(Session& session) {
  try {
    if (const auto saved = data_.ReadEntry(entry_, kGuideSessionKey)) {
      const auto value = CefParseJSON(*saved, JSON_PARSER_RFC);
      const auto document = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
      const auto tabs = document ? document->GetList("tabs") : nullptr;
      if (!tabs || document->GetType("selected") != VTYPE_INT) throw std::runtime_error("攻略标签资料无法读取。");
      const int selected = document->GetInt("selected");
      if (selected < -1 || (selected < 0 ? tabs->GetSize() != 0 : static_cast<size_t>(selected) >= tabs->GetSize())) {
        throw std::runtime_error("攻略标签资料无法读取。");
      }
      std::vector<Tab> restored;
      for (size_t i = 0; i < tabs->GetSize(); ++i) {
        const auto tab = tabs->GetDictionary(i);
        if (!tab || !IsWebUrl(tab->GetString("url").ToString())) throw std::runtime_error("攻略标签资料包含无法打开的网页。");
        const auto url = tab->GetString("url").ToString();
        const auto title = tab->GetString("title").ToString();
        restored.push_back({++next_id_, url, title.empty() ? SiteName(url) : title, nullptr, nullptr, true, desktop_mode_});
      }
      session.selected = selected < 0 ? 0 : restored[selected].id;
      session.tabs = std::move(restored);
    }
    session.loaded = true;
    session.error.clear();
  } catch (const std::exception& reason) {
    session.error = reason.what();
  }
}

void GuideBrowser::Save(const std::string& id, Session& session) {
  if (id.empty() || !session.dirty) return;
  auto document = CefDictionaryValue::Create();
  auto tabs = CefListValue::Create();
  int selected = -1;
  for (size_t i = 0; i < session.tabs.size(); ++i) {
    const auto& tab = session.tabs[i];
    auto item = CefDictionaryValue::Create();
    item->SetString("url", tab.url); item->SetString("title", tab.title);
    tabs->SetDictionary(i, item);
    if (session.selected == tab.id) selected = static_cast<int>(i);
  }
  document->SetInt("selected", selected); document->SetList("tabs", tabs);
  auto value = CefValue::Create();
  value->SetDictionary(document);
  try {
    data_.WriteEntry(id, kGuideSessionKey, CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString());
    session.dirty = false;
    session.error.clear();
  } catch (const std::exception& reason) {
    session.error = std::string("攻略标签尚未保存。") + reason.what();
  }
}

void GuideBrowser::SetEntry(const std::string& id) {
  if (entry_ == id) return;
  if (auto* session = Current(); session && session->error.empty()) Save(entry_, *session);
  ClosePages();
  if (entry_.empty()) transient_.tabs.clear();
  entry_ = id;
  if (id.empty()) return;
  auto& session = sessions_[id];
  if (!session.loaded) Load(session);
}

void GuideBrowser::ForgetEntry(const std::string& id) {
  // The parent row is already gone. Never save the old session on this path.
  if (entry_ == id) { ClosePages(); entry_.clear(); }
  sessions_.erase(id);
}

void GuideBrowser::SetVisible(bool visible, bool input_blocked) {
  companion_visible_ = visible;
  input_blocked_ = input_blocked;
  Present();
}

void GuideBrowser::Present() {
  auto* session = Current();
  auto* tab = session ? Find(session->selected) : nullptr;
  const int next = tab && tab->browser && companion_visible_ && page_visible_ ? tab->id : 0;
  if (next != presented_) {
    surface_->SetWebVisible(false);
    surface_->SetWebBrowser(nullptr);
    if (auto* previous = Find(presented_); previous && previous->browser) {
      previous->state->presented = false;
      previous->state->suspended = true;
      auto host = previous->browser->GetHost();
      host->WasHidden(true);
      host->SetAudioMuted(true);
      if (host->IsFullscreen()) host->ExitFullscreen(false);
      PauseMedia(previous->browser);
    }
    presented_ = next;
    if (next) {
      surface_->SetWebBrowser(tab->browser);
      tab->state->presented = true;
      surface_->SetWebVisible(true);
      auto host = tab->browser->GetHost();
      host->NotifyScreenInfoChanged();
      host->WasHidden(false);
      host->WasResized();
      host->Invalidate(PET_VIEW);
    }
  }
  if (next && tab->state->suspended != input_blocked_) {
    tab->state->suspended = input_blocked_;
    auto host = tab->browser->GetHost();
    host->SetAudioMuted(input_blocked_);
    if (input_blocked_) {
      if (host->IsFullscreen()) host->ExitFullscreen(surface_->web_fullscreen());
      surface_->SetWebFullscreen(false);
      PauseMedia(tab->browser);
    }
  }
}

void GuideBrowser::ClosePages() {
  page_visible_ = false;
  Present();
  if (auto* session = Current()) for (auto& tab : session->tabs) {
    tab.state.reset();
    tab.restoring = true;
    ClosePage(std::exchange(tab.browser, CefRefPtr<CefBrowser>{}));
  }
}

void GuideBrowser::OpenTab(const std::string& url) {
  auto* session = Current();
  if (!session || !session->loaded) throw std::runtime_error("请先恢复当前游戏的攻略标签，再打开新网页。");
  std::string target_url = url;
  if (desktop_mode_) {
    const std::string normalized = NormalizeUrlForDesktopMode(target_url);
    if (IsWebUrl(normalized)) target_url = normalized;
  }
  session->tabs.push_back({++next_id_, target_url, SiteName(target_url), nullptr, nullptr, false, desktop_mode_});
  session->selected = next_id_;
  session->dirty = true;
  Present();
  Save(entry_, *session);
  CreateTab(session->tabs.back());
}

void GuideBrowser::OpenSourceUrl(const std::string& url) {
  if (!IsWebUrl(url)) throw std::runtime_error("此来源链接不能在内置浏览器中打开。");
  if (auto* session = Current(); session && !session->loaded) Load(*session);
  OpenTab(url);
}

void GuideBrowser::CloseTab(int id) {
  auto* session = Current();
  auto* tab = Find(id);
  if (!tab) return;
  const auto index = static_cast<size_t>(tab - session->tabs.data());
  if (session->selected == id) {
    session->selected = index + 1 < session->tabs.size() ? session->tabs[index + 1].id
        : index > 0 ? session->tabs[index - 1].id : 0;
  }
  Present();
  auto browser = tab->browser;
  session->tabs.erase(session->tabs.begin() + index);
  ClosePage(browser);
  session->dirty = true;
  Save(entry_, *session);
  if (auto* selected = Find(session->selected); page_visible_ && selected) {
    if (selected->browser) SyncTabViewMode(*selected, false);
    else CreateTab(*selected);
  }
}

void GuideBrowser::CreateTab(Tab& tab) {
  if (quitting_ || tab.state) return;
  if (!context_) throw std::runtime_error("内置浏览器初始化失败，请重新打开软件。");
  if (desktop_mode_) {
    const std::string normalized = NormalizeUrlForDesktopMode(tab.url);
    if (normalized != tab.url && IsWebUrl(normalized)) tab.url = normalized;
  }
  tab.applied_desktop_mode = desktop_mode_;
  const auto id = tab.id;
  const auto state = std::make_shared<WebState>();
  state->url = tab.url; state->title = tab.title; state->restoring = tab.restoring;
  state->desktop_mode.store(desktop_mode_);
  const auto current = [this, id, state]() -> Tab* {
    auto* found = Find(id);
    return found && found->state == state ? found : nullptr;
  };
  auto client = CefRefPtr<CefClient>(new WebClient(surface_, state,
    [this, current](CefRefPtr<CefBrowser> browser) {
      if (auto* found = current(); found && !quitting_) {
        found->browser = browser;
        browser->GetHost()->SetAudioMuted(true);
        browser->GetHost()->WasHidden(true);
        found->applied_desktop_mode = desktop_mode_;
        if (found->state) found->state->desktop_mode.store(desktop_mode_);
        ApplyViewMode(browser, desktop_mode_);
        browser->GetHost()->SetZoomLevel(GuideZoomLevel(zoom_percent_));
        Present();
      } else ClosePage(browser);
    }, [this, current]() {
      if (auto* found = current()) {
        found->state.reset(); found->browser = nullptr;
        if (presented_ == found->id) {
          surface_->SetWebBrowser(nullptr);
          surface_->SetWebVisible(false);
          presented_ = 0;
        }
      }
      closed_();
    }, [this, current, state](bool persist) {
      if (auto* found = current()) {
        auto* session = Current();
        if (found->url != state->url || found->title != state->title) {
          found->url = state->url; found->title = state->title; session->dirty = true;
        }
        if (persist && session->error.empty()) Save(entry_, *session);
      }
    }, [this, current](const std::string& url) {
      if (!current() || quitting_) return;
      try { OpenTab(url); }
      catch (const std::exception& reason) {
        if (auto* found = current(); found && found->state) found->state->error = reason.what();
      }
    }, [this]() { return zoom_percent_; },
    [this](int delta) { AdjustZoom(delta); },
    [this]() { SetZoomPercent(kDefaultGuideZoomPercent); }));
  CefWindowInfo info;
  info.SetAsWindowless(window_); info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings; settings.windowless_frame_rate = 30;
  tab.state = state;
  if (!CefBrowserHost::CreateBrowser(info, client, tab.url, settings, nullptr, context_)) {
    tab.state.reset();
    throw std::runtime_error("网页创建失败，请重新加载。");
  }
  opened_();
}

std::string GuideBrowser::Status() {
  auto result = CefDictionaryValue::Create();
  auto tabs = CefListValue::Create();
  auto* session = Current();
  auto* tab = session ? Find(session->selected) : nullptr;
  if (session) for (size_t i = 0; i < session->tabs.size(); ++i) {
    auto item = CefDictionaryValue::Create();
    item->SetInt("id", session->tabs[i].id); item->SetString("title", session->tabs[i].title);
    item->SetBool("desktop", desktop_mode_);
    tabs->SetDictionary(i, item);
  }
  result->SetList("tabs", tabs);
  result->SetInt("selected", tab ? tab->id : 0);
  result->SetBool("desktopMode", desktop_mode_);
  result->SetBool("sessionReady", session && session->loaded);
  result->SetString("storageError", session ? session->error : "");
  result->SetBool("ready", tab && tab->browser);
  result->SetBool("loading", tab && tab->state && tab->state->loading);
  result->SetString("error", tab && tab->state ? tab->state->error : "");
  result->SetBool("canBack", tab && tab->browser && tab->browser->CanGoBack());
  result->SetBool("canForward", tab && tab->browser && tab->browser->CanGoForward());
  result->SetInt("zoomPercent", zoom_percent_);
  result->SetInt("defaultZoomPercent", kDefaultGuideZoomPercent);
  auto value = CefValue::Create(); value->SetDictionary(result);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

std::string GuideBrowser::Operation(const std::string& method, CefRefPtr<CefDictionaryValue> params) {
  if (method == "browser.open") {
    OpenTab(SearchUrl(params->GetString("source").ToString(), params->GetString("query").ToString()));
  } else if (method == "browser.action") {
    const auto action = params->GetString("action").ToString();
    auto* session = Current();
    auto* tab = session ? Find(session->selected) : nullptr;
    if (action == "show" || action == "hide") {
      page_visible_ = action == "show";
      Present();
      if (page_visible_ && tab) {
        if (tab->browser) SyncTabViewMode(*tab, false);
        else CreateTab(*tab);
      }
    } else if (action == "retry") {
      if (session) {
        if (session->loaded) Save(entry_, *session);
        else Load(*session);
        if (page_visible_) if (auto* selected = Find(session->selected)) {
          if (selected->browser) SyncTabViewMode(*selected, false);
          else CreateTab(*selected);
        }
      }
    } else if (action == "close") {
      CloseTab(params->HasKey("tabId") ? params->GetInt("tabId") : session ? session->selected : 0);
    } else if (action == "select") {
      if (auto* selected = Find(params->GetInt("tabId"))) {
        if (selected->id != session->selected) {
          session->selected = selected->id; session->dirty = true;
          Present();
          Save(entry_, *session);
        }
        if (selected->browser) SyncTabViewMode(*selected, false);
        else CreateTab(*selected);
      }
    } else if (action == "zoomIn") {
      AdjustZoom(kGuideZoomStepPercent);
    } else if (action == "zoomOut") {
      AdjustZoom(-kGuideZoomStepPercent);
    } else if (action == "zoomReset") {
      SetZoomPercent(kDefaultGuideZoomPercent);
    } else if (action == "zoomSet") {
      SetZoomPercent(params->GetInt("percent"));
    } else if (action == "toggleViewMode") {
      ToggleViewMode();
    } else if (!tab) {
      throw std::runtime_error("网页尚未打开。");
    } else if (action == "reload") {
      if (tab->browser) tab->browser->Reload();
      else CreateTab(*tab);
    } else if (tab->browser) {
      if (action == "back" && tab->browser->CanGoBack()) tab->browser->GoBack();
      if (action == "forward" && tab->browser->CanGoForward()) tab->browser->GoForward();
    }
  }
  return Status();
}

void GuideBrowser::Shutdown() {
  quitting_ = true;
  if (surface_) surface_->SetWebZoomHandler(nullptr);
  for (auto& [id, session] : sessions_) Save(id, session);
  ClosePages();
}
}
