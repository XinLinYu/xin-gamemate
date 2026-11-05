#include "shell_app.h"

#include <objbase.h>

#include <atomic>
#include <climits>
#include <stdexcept>

#include "include/cef_client.h"
#include "include/cef_dom.h"
#include "include/cef_parser.h"
#include "include/cef_permission_handler.h"
#include "include/cef_scheme.h"
#include "include/cef_version.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_stream_resource_handler.h"
#include "host_window.h"
#include "policy.h"
#include "runtime.h"
#include "game_library.h"
#include "steam_metadata.h"
#include "local_data.h"
#include "frameless_dialog.h"
#include "overlay_session.h"
#include "vulkan_integration.h"
#include "web_client.h"

namespace gamemate {
namespace {
CefMessageRouterConfig RouterConfig() {
  CefMessageRouterConfig config;
  config.js_query_function = "gamemateQuery";
  config.js_cancel_function = "gamemateQueryCancel";
  return config;
}

class AssetFactory final : public CefSchemeHandlerFactory {
 public:
  AssetFactory(std::filesystem::path root, std::filesystem::path covers) : root_(std::move(root)), covers_(std::move(covers)) {}
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                                       const CefString&, CefRefPtr<CefRequest> request) override {
    CEF_REQUIRE_IO_THREAD();
    const auto relative = AssetPath(request->GetURL().ToString());
    if (!relative || request->GetMethod() != "GET") return nullptr;
    std::error_code error;
    const bool cover = relative->starts_with("assets/covers/");
    const auto suffix = cover ? relative->substr(14) : *relative;
    if (cover && (suffix.size() != 40 || !IsEntryId(suffix.substr(0, 36)) || !(suffix.ends_with(".jpg") || suffix.ends_with(".png")))) return nullptr;
    const auto base = std::filesystem::canonical(cover ? covers_ : root_, error);
    const auto file = std::filesystem::canonical(base / suffix, error);
    if (error || !std::filesystem::is_regular_file(file, error)) return nullptr;
    const auto within_root = file.lexically_relative(base);
    if (within_root.empty() || *within_root.begin() == "..") return nullptr;
    auto stream = CefStreamReader::CreateForFile(file.wstring());
    if (!stream) return nullptr;
    const auto extension = file.extension().string();
    const std::string mime = extension == ".html" ? "text/html" :
                             extension == ".js" ? "text/javascript" :
                             extension == ".css" ? "text/css" :
                             extension == ".svg" ? "image/svg+xml" :
                             extension == ".png" ? "image/png" : extension == ".jpg" ? "image/jpeg" : "font/woff2";
    CefResponse::HeaderMap headers{
      {"Content-Security-Policy", "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; font-src 'self'; connect-src 'none'; object-src 'none'; frame-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"},
      {"X-Content-Type-Options", "nosniff"},
      {"Referrer-Policy", "no-referrer"},
      {"Cache-Control", "no-store"},
    };
    return new CefStreamResourceHandler(200, "OK", mime, headers, stream);
  }
 private:
  const std::filesystem::path root_;
  const std::filesystem::path covers_;
  IMPLEMENT_REFCOUNTING(AssetFactory);
};

CefRefPtr<CefDictionaryValue> EntryJson(const GameEntry& entry) {
  auto result = CefDictionaryValue::Create();
  result->SetString("id", entry.id);
  result->SetString("name", entry.name);
  result->SetString("source", entry.source);
  result->SetString("cover", entry.cover.empty() ? "" : "/assets/covers/" + entry.cover + "?v=" + entry.metadata_at);
  result->SetBool("imported", entry.imported);
  result->SetBool("pinned", entry.pin_order > 0);
  // Importing or dispatching a launch is not evidence of overlay compatibility.
  result->SetString("compatibility", "unverified");
  return result;
}

std::string EntriesJson(const std::vector<GameEntry>& entries) {
  auto list = CefListValue::Create();
  for (size_t index = 0; index < entries.size(); ++index) list->SetDictionary(index, EntryJson(entries[index]));
  auto value = CefValue::Create();
  value->SetList(list);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

bool ValidParameters(const std::string& method, CefRefPtr<CefDictionaryValue> request) {
  if (method.starts_with("records.")) {
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    if (params->GetType("id") != VTYPE_STRING || !IsEntryId(params->GetString("id").ToString())) return false;
    if (method == "records.list") return params->GetSize() == 1;
    if (params->GetType("recordId") != VTYPE_STRING || !IsEntryId(params->GetString("recordId").ToString()) || params->GetType("revision") != VTYPE_INT || params->GetInt("revision") < 0 || params->GetInt("revision") == INT_MAX) return false;
    if (method == "records.remove") return params->GetSize() == 3 && params->GetInt("revision") > 0;
    return params->GetSize() == 7 && params->GetType("kind") == VTYPE_STRING && params->GetType("title") == VTYPE_STRING && params->GetType("body") == VTYPE_STRING && params->GetType("completed") == VTYPE_BOOL;
  }
  if (method.starts_with("data.") || method.starts_with("credentials.")) {
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    if (params->GetType("id") != VTYPE_STRING) return false;
    const auto id = params->GetString("id").ToString();
    if (method.starts_with("data.")) {
      if (!IsEntryId(id) || params->GetType("key") != VTYPE_STRING || !IsDataKey(params->GetString("key").ToString()) || params->GetString("key").ToString().starts_with("recognition.") || params->GetString("key") == "window.settings") return false;
      if (method == "data.read") return params->GetSize() == 2;
      return params->GetSize() == 3 && params->GetType("value") == VTYPE_STRING && params->GetString("value").ToString().size() <= 49152;
    }
    if (!IsDataKey(id)) return false;
    if (method != "credentials.save") return params->GetSize() == 1;
    return params->GetSize() == 2 && params->GetType("secret") == VTYPE_STRING && !params->GetString("secret").empty() && params->GetString("secret").ToString().size() <= 16384;
  }
  if (method.starts_with("session.")) {
    if (method == "session.status" || method == "session.current" || method == "session.correct") return request->GetSize() == 2;
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    if (method == "session.page") return params->GetSize() == 2 && params->GetType("id") == VTYPE_STRING && IsEntryId(params->GetString("id").ToString()) &&
        params->GetType("page") == VTYPE_STRING && (params->GetString("page") == "records" || params->GetString("page") == "search" || params->GetString("page") == "ai");
    if (params->GetType("token") != VTYPE_STRING || !IsEntryId(params->GetString("token").ToString())) return false;
    if (method == "session.bind") return params->GetSize() == 2 && params->GetType("id") == VTYPE_STRING && IsEntryId(params->GetString("id").ToString());
    return params->GetSize() == 1;
  }
  if (method == "browser.open" || method == "browser.bounds" || method == "browser.action" || method == "overlay.mode" || method == "window.layout") {
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    if (method == "browser.open") return params->GetSize() == 2 && params->GetType("source") == VTYPE_STRING && params->GetType("query") == VTYPE_STRING &&
        !SearchUrl(params->GetString("source").ToString(), "").empty() && !params->GetString("query").empty() && params->GetString("query").length() <= 1000;
    if (method == "browser.action") return params->GetSize() == 1 && params->GetType("action") == VTYPE_STRING &&
        (params->GetString("action") == "back" || params->GetString("action") == "forward" || params->GetString("action") == "reload" || params->GetString("action") == "close" || params->GetString("action") == "show" || params->GetString("action") == "hide");
    if (method == "overlay.mode") return params->GetSize() == 1 && params->GetType("interactive") == VTYPE_BOOL;
    if (params->GetSize() != 4) return false;
    for (const auto* key : {"x", "y", "width", "height"}) if (params->GetType(key) != VTYPE_INT || params->GetInt(key) < 0 || params->GetInt(key) > 2048) return false;
    return true;
  }
  if (method == "window.opacity") {
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    return params->GetSize() == 2 && params->GetType("id") == VTYPE_STRING && IsEntryId(params->GetString("id").ToString()) &&
        params->GetType("opacity") == VTYPE_INT && params->GetInt("opacity") >= 30 && params->GetInt("opacity") <= 100;
  }
  const bool id_method = method == "library.open" || method == "library.remove" || method == "library.get" || method == "library.directory";
  if (method == "library.pin" || method == "library.rename") {
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    if (params->GetSize() != 2 || params->GetType("id") != VTYPE_STRING || !IsEntryId(params->GetString("id").ToString())) return false;
    return method == "library.pin" ? params->GetType("pinned") == VTYPE_BOOL : params->GetType("name") == VTYPE_STRING && params->GetString("name").ToString().size() <= 480;
  }
  if (!(id_method || method == "library.import" || method == "settings.set" || method == "window.resolveClose")) return request->GetSize() == 2;
  if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
  const auto params = request->GetDictionary("params");
  if (id_method) return params->GetSize() == 1 && params->GetType("id") == VTYPE_STRING && IsEntryId(params->GetString("id").ToString());
  if (method == "settings.set") return params->GetSize() == 2 && params->GetType("key") == VTYPE_STRING && params->GetType("value") == VTYPE_STRING;
  if (method == "window.resolveClose") return params->GetSize() == 2 && params->GetType("action") == VTYPE_STRING &&
      params->GetType("remember") == VTYPE_BOOL && IsCloseResponseAction(params->GetString("action").ToString());
  if (params->GetType("ids") != VTYPE_LIST || params->GetSize() < 1 || params->GetSize() > 2) return false;
  if (params->GetSize() == 2 && (params->GetType("name") != VTYPE_STRING || params->GetString("name").ToString().size() > 480)) return false;
  const auto ids = params->GetList("ids");
  if (ids->GetSize() == 0 || ids->GetSize() > 512) return false;
  for (size_t index = 0; index < ids->GetSize(); ++index) if (ids->GetType(index) != VTYPE_STRING || !IsEntryId(ids->GetString(index).ToString())) return false;
  return true;
}

class ShellClient final : public CefClient,
                          public CefLifeSpanHandler,
                          public CefRequestHandler,
                          public CefResourceRequestHandler,
                          public CefLoadHandler,
                          public CefDownloadHandler,
                          public CefContextMenuHandler,
                          public CefPermissionHandler,
                          public CefDragHandler,
                          public CefMessageRouterBrowserSide::Handler {
 public:
  ShellClient(HostWindow& owner, ShellApp& app, std::shared_ptr<GameLibrary> library)
      : owner_(owner), app_(app), library_(std::move(library)), router_(CefMessageRouterBrowserSide::Create(RouterConfig())) {
    router_->AddHandler(this, false);
  }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
  CefRefPtr<CefDragHandler> GetDragHandler() override { return this; }
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return owner_.surface(); }
  void OnDraggableRegionsChanged(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                 const std::vector<CefDraggableRegion>& regions) override {
    CEF_REQUIRE_UI_THREAD();
    if (browser->GetIdentifier() == browser_id_ && frame->IsMain() &&
        IsTrustedDocument(frame->GetURL().ToString()) && !owner_.exiting()) owner_.SetDraggableRegions(regions);
  }
  void OnBeforeContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>,
                            CefRefPtr<CefMenuModel> model) override { model->Clear(); }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    browser_id_ = browser->GetIdentifier();
    owner_.BrowserCreated(browser);
    Log("browser.created");
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    router_->OnBeforeClose(browser);
    for (auto& [id, cancelled] : launches_) cancelled->store(true);
    launches_.clear();
    pending_.clear();
    owner_.BrowserClosed();
  }
  bool DoClose(CefRefPtr<CefBrowser>) override {
    CEF_REQUIRE_UI_THREAD();
    Log("browser.close_ready");
    owner_.BrowserClosing();
    return false;
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
                     CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
                     CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override {
    Log("ui.popup_blocked");
    return true;
  }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                       CefRefPtr<CefRequest> request, bool, bool) override {
    CEF_REQUIRE_UI_THREAD();
    if (!frame->IsMain() || !IsTrustedDocument(request->GetURL().ToString())) {
      Log("ui.navigation_blocked");
      return true;
    }
    router_->OnBeforeBrowse(browser, frame);
    owner_.UiLoading();
    return false;
  }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>, bool, bool,
      const CefString&, bool& disable_default_handling) override {
    disable_default_handling = true;
    return this;
  }
  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                                   CefRefPtr<CefRequest> request, CefRefPtr<CefCallback>) override {
    return AssetPath(request->GetURL().ToString()) && request->GetMethod() == "GET" ? RV_CONTINUE : RV_CANCEL;
  }
  void OnProtocolExecution(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>, bool& allow_os_execution) override {
    allow_os_execution = false;
  }
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) override { return false; }
  bool OnBeforeDownload(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem>, const CefString&,
                         CefRefPtr<CefBeforeDownloadCallback>) override { return true; }
  void OnDownloadUpdated(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem>,
                           CefRefPtr<CefDownloadItemCallback> callback) override { callback->Cancel(); }
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&,
                                       uint32_t, CefRefPtr<CefMediaAccessCallback> callback) override {
    callback->Continue(CEF_MEDIA_PERMISSION_NONE);
    return true;
  }
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>, uint64_t, const CefString&, uint32_t,
                               CefRefPtr<CefPermissionPromptCallback> callback) override {
    callback->Continue(CEF_PERMISSION_RESULT_DENY);
    return true;
  }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                 CefProcessId source, CefRefPtr<CefProcessMessage> message) override {
    if (source == PID_RENDERER && owner_.surface() && owner_.surface()->HandleTextInputMessage(browser, message)) return true;
    return router_->OnProcessMessageReceived(browser, frame, source, message);
  }
  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id, const CefString& request,
                 bool persistent, CefRefPtr<Callback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    if (browser->GetIdentifier() != browser_id_ || !frame->IsMain() ||
        !IsTrustedDocument(frame->GetURL().ToString()) || persistent) {
      Log("bridge.denied_context");
      callback->Failure(403, "此页面不能访问桌面程序。");
      return true;
    }
    if (owner_.exiting()) { callback->Failure(409, "程序正在退出。"); return true; }
    const auto json = request.ToString();
    const auto request_value = json.size() <= 65536 ? CefParseJSON(json, JSON_PARSER_RFC) : nullptr;
    const auto dictionary = request_value && request_value->GetType() == VTYPE_DICTIONARY ? request_value->GetDictionary() : nullptr;
    if (!dictionary || dictionary->GetType("version") != VTYPE_INT ||
        dictionary->GetInt("version") != 1 || dictionary->GetType("method") != VTYPE_STRING ||
        !IsAllowedMethod(dictionary->GetString("method").ToString()) ||
        !ValidParameters(dictionary->GetString("method").ToString(), dictionary)) {
      Log("bridge.rejected_request");
      callback->Failure(400, "无法识别此操作。");
      return true;
    }
    const auto method = dictionary->GetString("method").ToString();
    if (owner_.surface() && (method == "library.scanSteam" || method == "library.pickManual" || method == "library.pickSteam" || method == "library.refreshSteam" || method == "library.import")) {
      Log("bridge.denied_import_context"); callback->Failure(403, "请从主界面导入游戏。"); return true;
    }
    try {
    if (method == "app.info") {
      owner_.UiReady();
      auto result = CefDictionaryValue::Create();
      result->SetString("version", kVersion);
      result->SetString("cefVersion", CEF_VERSION);
      result->SetBool("trayAvailable", owner_.tray_available());
      result->SetBool("windowVisible", IsWindowVisible(owner_.handle()) != FALSE);
      result->SetBool("maximized", owner_.maximized());
      auto output = CefValue::Create();
      output->SetDictionary(result);
      callback->Success(CefWriteJSON(output, JSON_WRITER_DEFAULT));
    } else if (method == "window.hide") {
      if (!owner_.Hide()) callback->Failure(409, "托盘暂不可用，窗口保持可见。请通过关闭按钮退出。");
      else callback->Success("{}");
    } else if (method == "window.show") {
      owner_.Show();
      callback->Success("{}");
    } else if (method == "window.minimize") {
      owner_.Minimize();
      callback->Success("{}");
    } else if (method == "window.toggleMaximize") {
      owner_.ToggleMaximize();
      callback->Success("{}");
    } else if (method == "window.close") {
      callback->Success("{}");
      PostMessageW(owner_.handle(), WM_CLOSE, 0, 0);
    } else if (method == "window.resolveClose") {
      const auto params = dictionary->GetDictionary("params");
      try {
        owner_.ResolveClose(params->GetString("action").ToString(), params->GetBool("remember"));
        callback->Success("{}");
      } catch (const std::logic_error& reason) { callback->Failure(409, reason.what()); }
    } else if (method == "app.quit") {
      callback->Success("{}");
      PostMessageW(owner_.handle(), WM_APP + 2, 0, 0);
    } else if (method == "library.scanSteam") {
      ScanSteam(query_id, callback);
    } else if (method == "library.pickSteam") {
      CefSetOSModalLoop(true);
      bool selected = false;
      try { selected = library_->PickSteamLibrary(owner_.handle()); }
      catch (...) { CefSetOSModalLoop(false); throw; }
      CefSetOSModalLoop(false);
      if (selected) ScanSteam(query_id, callback);
      else callback->Success("null");
    } else if (method == "library.refreshSteam") {
      app_.StartMetadata(true); callback->Success("{}");
    } else if (method == "library.steamStatus") {
      auto result = CefDictionaryValue::Create(); auto issues = CefListValue::Create();
      const auto warnings = library_->SteamScanIssues();
      for (size_t index = 0; index < warnings.size(); ++index) issues->SetString(index, warnings[index]);
      result->SetList("issues", issues);
      const auto entries = CefParseJSON(EntriesJson(library_->SteamCandidates()), JSON_PARSER_RFC);
      result->SetList("entries", entries->GetList());
      auto value = CefValue::Create(); value->SetDictionary(result); callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    } else if (method == "library.pickManual") {
      pending_[query_id] = callback;
      callback = nullptr;
      CefSetOSModalLoop(true);
      std::optional<GameEntry> entry;
      std::string error;
      try { entry = library_->PickManual(owner_.handle()); }
      catch (const std::exception& reason) { error = reason.what(); }
      CefSetOSModalLoop(false);
      auto pending = pending_.extract(query_id);
      if (!pending.empty()) {
        auto output = CefValue::Create();
        if (entry) output->SetDictionary(EntryJson(*entry));
        else output->SetNull();
        if (error.empty()) pending.mapped()->Success(CefWriteJSON(output, JSON_WRITER_DEFAULT));
        else pending.mapped()->Failure(500, error);
      }
    } else if (method == "library.list") {
      callback->Success(EntriesJson(library_->List()));
    } else if (method == "library.import") {
      const auto params = dictionary->GetDictionary("params");
      const auto values = params->GetList("ids");
      std::vector<std::string> ids;
      for (size_t index = 0; index < values->GetSize(); ++index) ids.push_back(values->GetString(index).ToString());
      callback->Success(EntriesJson(library_->Import(ids, params->HasKey("name") ? params->GetString("name").ToString() : "")));
      app_.LibraryChanged(); app_.StartMetadata();
    } else if (method == "library.rename" || method == "library.pin") {
      const auto params = dictionary->GetDictionary("params");
      const auto id = params->GetString("id").ToString();
      if (method == "library.rename") library_->Rename(id, params->GetString("name").ToString());
      else library_->Pin(id, params->GetBool("pinned"));
      callback->Success(EntriesJson(library_->List())); app_.LibraryChanged();
    } else if (method == "library.directory") {
      library_->OpenDirectory(owner_.handle(), dictionary->GetDictionary("params")->GetString("id").ToString()); callback->Success("{}");
    } else if (method == "library.open") {
      const auto id = dictionary->GetDictionary("params")->GetString("id").ToString();
      Log("game.open_requested");
      const auto runner = app_.LaunchRunner();
      const auto cancelled = std::make_shared<std::atomic<bool>>(false);
      launches_[query_id] = cancelled;
      pending_[query_id] = callback;
      callback = nullptr;
      CefRefPtr<ShellClient> self = this;
      if (!runner->PostTask(CefCreateClosureTask(base::BindOnce([](CefRefPtr<ShellClient> self,
          std::shared_ptr<GameLibrary> library, HWND owner, int64_t query_id, std::string id,
          std::shared_ptr<std::atomic<bool>> cancelled) {
        std::string error;
        if (!cancelled->load()) {
          try { self->app_.PrepareGameLaunch(); library->Launch(owner, id); }
          catch (const std::exception& reason) { error = reason.what(); }
        }
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id, std::string error) {
          self->launches_.erase(query_id);
          auto pending = self->pending_.extract(query_id);
          if (pending.empty()) return;
          if (!error.empty()) { pending.mapped()->Failure(500, error); return; }
          if (self->owner_.exiting()) { pending.mapped()->Failure(409, "程序正在退出。"); return; }
          auto result = CefDictionaryValue::Create();
          result->SetBool("launchRequested", true);
          result->SetBool("companionVisible", false);
          result->SetString("message", "游戏启动请求已发出；进入游戏后可通过悬浮入口或快捷键打开伴侣。");
          auto value = CefValue::Create(); value->SetDictionary(result);
          pending.mapped()->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
        }, self, query_id, error));
      }, self, library_, owner_.handle(), query_id, id, cancelled)))) {
        launches_.erase(query_id);
        auto pending = pending_.extract(query_id);
        if (!pending.empty()) pending.mapped()->Failure(500, "无法发送游戏启动请求，请重试。");
      }
    } else if (method == "library.get") {
      const auto entry = library_->Find(dictionary->GetDictionary("params")->GetString("id").ToString());
      auto details = EntryJson(entry);
      details->SetString("launchEntry", entry.launch);
      details->SetString("compatibilityReason", "尚未取得这份游戏安装的完整悬浮验证结果。");
      details->SetString("compatibilityConditions", "游戏版本、图形接口、显示模式及保护状态均待验证。");
      auto value = CefValue::Create();
      value->SetDictionary(details);
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    } else if (method == "library.remove") {
      const auto id = dictionary->GetDictionary("params")->GetString("id").ToString();
      library_->Remove(id);
      app_.ForgetCompanion(id);
      app_.RecordsChanged(id, true);
      callback->Success(EntriesJson(library_->List()));
    } else if (method.starts_with("session.")) {
      callback->Success(app_.SessionOperation(owner_, method, dictionary->GetDictionary("params")));
    } else if (method.starts_with("records.")) {
      const auto params = dictionary->GetDictionary("params");
      const auto id = params->GetString("id").ToString();
      const auto record_json = [](const GameRecord& record) {
        auto item = CefDictionaryValue::Create();
        item->SetString("id", record.id); item->SetString("kind", record.kind);
        item->SetString("title", record.title); item->SetString("body", record.body);
        item->SetBool("completed", record.completed); item->SetInt("revision", record.revision);
        return item;
      };
      auto result = CefValue::Create();
      if (method == "records.list") {
        const auto records = library_->data().ReadRecords(id);
        auto list = CefListValue::Create();
        for (size_t index = 0; index < records.size(); ++index) list->SetDictionary(index, record_json(records[index]));
        result->SetList(list);
      } else if (method == "records.save") {
        const auto saved = library_->data().SaveRecord(id, {params->GetString("recordId").ToString(), params->GetString("kind").ToString(), params->GetString("title").ToString(), params->GetString("body").ToString(), params->GetBool("completed"), params->GetInt("revision")});
        result->SetDictionary(record_json(saved));
      } else {
        library_->data().RemoveRecord(id, params->GetString("recordId").ToString(), params->GetInt("revision"));
        result->SetDictionary(CefDictionaryValue::Create());
      }
      callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT));
      if (method != "records.list") app_.RecordsChanged(id);
    } else if (method.starts_with("data.")) {
      const auto params = dictionary->GetDictionary("params");
      const auto id = params->GetString("id").ToString();
      const auto key = params->GetString("key").ToString();
      if (method == "data.write") {
        library_->data().WriteEntry(id, key, params->GetString("value").ToString());
        callback->Success("{}");
      } else {
        const auto saved = library_->data().ReadEntry(id, key);
        auto result = CefDictionaryValue::Create();
        if (saved) result->SetString("value", *saved); else result->SetNull("value");
        auto value = CefValue::Create(); value->SetDictionary(result);
        callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
      }
    } else if (method.starts_with("credentials.")) {
      const auto params = dictionary->GetDictionary("params");
      const auto id = params->GetString("id").ToString();
      if (method == "credentials.status") {
        callback->Success(library_->data().HasCredential(id) ? "{\"saved\":true}" : "{\"saved\":false}");
      } else {
        if (method == "credentials.remove") library_->data().RemoveCredential(id);
        else {
          auto secret = params->GetString("secret").ToString();
          params->Remove("secret");
          struct Wipe { std::string& text; ~Wipe() { SecureZeroMemory(text.data(), text.size()); } } wipe{secret};
          library_->data().SaveCredential(id, secret);
        }
        callback->Success("{}");
      }
    } else if (method == "settings.get") {
      callback->Success(app_.SoftwareSettings());
    } else if (method.starts_with("browser.") || method.starts_with("overlay.") || method == "window.opacity" || method == "window.layout") {
      callback->Success(app_.CompanionOperation(owner_, method, dictionary->GetDictionary("params")));
    } else if (method == "settings.set") {
      const auto params = dictionary->GetDictionary("params");
      app_.SetSoftwareSetting(params->GetString("key").ToString(), params->GetString("value").ToString());
      callback->Success("{}");
    }
    } catch (const RecordConflict& reason) { Log("records.conflict"); if (callback) callback->Failure(409, reason.what()); }
    catch (const std::exception& reason) { Log("bridge.operation_failed"); if (callback) callback->Failure(500, reason.what()); }
    return true;
  }
  void OnQueryCanceled(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int64_t query_id) override {
    const auto launch = launches_.find(query_id);
    if (launch != launches_.end()) { launch->second->store(true); launches_.erase(launch); }
    pending_.erase(query_id);
  }
  void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, int status) override {
    if (frame->IsMain()) {
      Log("ui.loaded", status);
      if (status != 200) owner_.ShowLoadFailure(status);
    }
  }
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode code,
                    const CefString&, const CefString&) override {
    if (frame->IsMain() && code != ERR_ABORTED) owner_.ShowLoadFailure(code);
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus, int error_code, const CefString&) override {
    Log("renderer.terminated", error_code);
    router_->OnRenderProcessTerminated(browser);
    owner_.ShowLoadFailure(error_code);
  }

 private:
  void ScanSteam(int64_t query_id, CefRefPtr<Callback> callback) {
    pending_[query_id] = callback;
    CefRefPtr<ShellClient> self = this;
    if (!CefPostTask(TID_FILE_BACKGROUND, base::BindOnce([](CefRefPtr<ShellClient> self, std::shared_ptr<GameLibrary> library, int64_t query_id) {
      std::string result, error;
      try { result = EntriesJson(library->ScanSteam()); }
      catch (const std::exception& reason) { error = reason.what(); Log("library.scan_failed"); }
      CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id, std::string result, std::string error) {
        auto pending = self->pending_.extract(query_id);
        if (pending.empty()) return;
        if (error.empty()) { pending.mapped()->Success(result); self->app_.LibraryChanged(); self->app_.StartMetadata(); }
        else pending.mapped()->Failure(500, error);
      }, self, query_id, result, error));
    }, self, library_, query_id))) { pending_.erase(query_id); callback->Failure(500, "无法开始扫描，请重试。"); }
  }
  ~ShellClient() override { router_->RemoveHandler(this); }
  HostWindow& owner_;
  ShellApp& app_;
  std::shared_ptr<GameLibrary> library_;
  std::map<int64_t, CefRefPtr<Callback>> pending_;
  std::map<int64_t, std::shared_ptr<std::atomic<bool>>> launches_;
  int browser_id_ = -1;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  IMPLEMENT_REFCOUNTING(ShellClient);
};
}

ShellApp::ShellApp() = default;
ShellApp::~ShellApp() = default;

void ShellApp::RecordsChanged(const std::string& id, bool removed) {
  if (window_) window_->RecordsChanged(id, removed);
  if (companion_) companion_->RecordsChanged(id, removed);
}

void ShellApp::LibraryChanged(bool metadata_failed, bool metadata_complete) {
  if (window_) window_->LibraryChanged(metadata_failed, metadata_complete);
  if (companion_) companion_->LibraryChanged(metadata_failed, metadata_complete);
}
void ShellApp::StartMetadata(bool scan) {
  if (quitting_) return;
  if (metadata_running_) { metadata_pending_ = true; return; }
  if (!metadata_thread_) metadata_thread_ = CefThread::CreateThread("Steam metadata", TP_NORMAL, ML_TYPE_DEFAULT, true, COM_INIT_MODE_NONE);
  if (!metadata_thread_) throw std::runtime_error("无法创建游戏资料更新任务，请重试。");
  metadata_running_ = true;
  CefRefPtr<ShellApp> self = this;
  const auto library = library_; const auto cancelled = metadata_cancelled_;
  if (!metadata_thread_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce([](CefRefPtr<ShellApp> self, std::shared_ptr<GameLibrary> library, std::shared_ptr<std::atomic<bool>> cancelled, bool scan) {
    bool complete = false;
    try { if (scan && !cancelled->load()) library->RefreshSteamLocal(); complete = RefreshSteamMetadata(*library, *cancelled); }
    catch (const std::exception&) { Log("library.metadata_refresh_failed"); }
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellApp> self, bool complete) {
      self->metadata_running_ = false;
      if (self->quitting_) return;
      self->LibraryChanged(!complete, true);
      if (self->metadata_pending_) { self->metadata_pending_ = false; self->StartMetadata(); }
    }, self, complete));
  }, self, library, cancelled, scan)))) { metadata_running_ = false; throw std::runtime_error("无法开始游戏资料更新，请重试。"); }
}

void ShellApp::Configure(HINSTANCE instance, std::filesystem::path assets, std::filesystem::path data, bool test_mode) {
  instance_ = instance;
  assets_ = std::move(assets);
  data_ = std::move(data);
  test_mode_ = test_mode;
}
void ShellApp::ReleaseWindow() {
  *metadata_cancelled_ = true;
  if (metadata_thread_) { metadata_thread_->Stop(); metadata_thread_ = nullptr; }
  if (session_poll_alive_) *session_poll_alive_ = false;
  if (sessions_) sessions_->Stop();
  if (launch_thread_) { launch_thread_->Stop(); launch_thread_ = nullptr; }
  overlay_.reset(); companion_.reset(); window_.reset(); context_ = nullptr; web_context_ = nullptr; vulkan_.reset(); sessions_.reset(); library_.reset();
}

CefRefPtr<CefTaskRunner> ShellApp::LaunchRunner() {
  CEF_REQUIRE_UI_THREAD();
  if (!launch_thread_) launch_thread_ = CefThread::CreateThread("GameMate launch", TP_NORMAL, ML_TYPE_UI, true, COM_INIT_MODE_STA);
  if (!launch_thread_) throw std::runtime_error("无法创建游戏启动任务，请重试。");
  return launch_thread_->GetTaskRunner();
}
void ShellApp::PrepareGameLaunch() { if (vulkan_) vulkan_->Refresh(); }

void ShellApp::OnContextInitialized() {
  CEF_REQUIRE_UI_THREAD();
  try { library_ = std::make_shared<GameLibrary>(data_); }
  catch (const std::exception& reason) {
    FramelessMessageBox(nullptr, CefString(reason.what()).ToWString().c_str(), L"Xin GameMate", MB_OK | MB_ICONERROR);
    CefQuitMessageLoop(); return;
  }
  window_ = std::make_unique<HostWindow>(library_, [this]() { RequestQuit(); }, [this]() { BrowserClosed(); });
  if (!window_->Create(instance_)) {
    FramelessMessageBox(nullptr, L"主窗口创建失败，请查看 host.log。", L"Xin GameMate", MB_OK);
    CefQuitMessageLoop();
    return;
  }
  CefRequestContextSettings context_settings;
  CefString(&context_settings.cache_path) = (data_ / L"cef" / L"ui").wstring();
  context_ = CefRequestContext::CreateContext(context_settings, nullptr);
  if (!context_ || !context_->RegisterSchemeHandlerFactory("https", "app.xin-gamemate.invalid", new AssetFactory(assets_, data_ / L"covers"))) {
    Log("ui.scheme_registration_failed");
    FramelessMessageBox(window_->handle(), L"本地界面初始化失败，请查看 host.log。", L"Xin GameMate", MB_OK);
    CefQuitMessageLoop();
    return;
  }
  if (!CreateBrowserFor(*window_, kUiUrl)) {
    Log("browser.create_failed");
    FramelessMessageBox(window_->handle(), L"浏览器创建失败，请查看 host.log。", L"Xin GameMate", MB_OK);
    CefQuitMessageLoop();
  }
  overlay_ = std::make_unique<OverlaySession>(instance_, test_mode_, library_, [this](bool visible) { SetWebVisible(visible); }, [this](bool collapsed) {
    if (companion_id_.empty() && !collapsed) return;
    companion_hidden_ = false; CollapseCompanion(collapsed);
  });
  sessions_ = std::make_shared<GameSessions>(library_);
  vulkan_ = std::make_shared<VulkanIntegration>(library_, sessions_, data_, test_mode_);
  session_poll_alive_ = std::make_shared<std::atomic<bool>>(true);
  overlay_->SetRevealHandler([this](HWND target) { return RevealForeground(target); });
  overlay_->SetForegroundHandler([this](HWND foreground) { UpdateForeground(foreground); });
  PollSessions();
  web_state_ = std::make_shared<WebState>();
  CefRequestContextSettings web_settings;
  CefString(&web_settings.cache_path) = (data_ / L"cef" / L"web").wstring();
  web_context_ = CefRequestContext::CreateContext(web_settings, nullptr);
  window_->SetTrayHandler([this](const std::string& action) { TrayCompanion(action); });
  if (EnsureCompanion(std::string(kUiUrl) + "#entry")) {
    overlay_->Select(*companion_, GameEntry{});
    CollapseCompanion(true);
  }
}

bool ShellApp::CreateBrowserFor(HostWindow& window, const std::string& url) {
  RECT bounds{};
  GetClientRect(window.handle(), &bounds);
  CefWindowInfo info;
  if (window.surface()) info.SetAsWindowless(window.handle());
  else info.SetAsChild(window.handle(), CefRect(0, 0, bounds.right, bounds.bottom));
  info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings;
  settings.background_color = window.surface() ? CefColorSetARGB(0, 0, 0, 0) : CefColorSetARGB(255, 244, 246, 249);
  if (window.surface()) settings.windowless_frame_rate = 30;
  auto extra_info = CefDictionaryValue::Create();
  extra_info->SetBool("trustedUi", true);
  if (!CefBrowserHost::CreateBrowser(info, new ShellClient(window, *this, library_), url, settings, extra_info, context_)) return false;
  ++browser_count_;
  return true;
}

bool ShellApp::OpenCompanion(const std::string& id, bool reveal) {
  if (quitting_ || !active_target_ || !GameSessions::IsCurrent(*active_target_)) return false;
  const auto entry = library_->Find(id);
  pending_token_.clear(); pending_target_.reset(); association_previous_id_.clear();
  if (companion_) companion_->SetAssociation("");
  bool first = true;
  unsigned generation = 0;
  for (const auto& session : sessions_->States()) if (session.id == id) { first = session.first_reveal; generation = session.generation; }
  auto& visibility = companion_visibility_[id];
  if (visibility.generation != generation) { visibility.collapsed = true; visibility.generation = generation; }
  const bool changing = companion_id_ != id;
  if (changing) { CloseWeb(); if (overlay_ && !overlay_->Follows(*active_target_)) overlay_->Stop(); }
  const auto url = std::string(kUiUrl) + "#companion/" + id;
  if (!EnsureCompanion(url)) return false;
  companion_->SelectEntry(id);
  if (overlay_) {
    overlay_->Select(*companion_, entry);
    companion_->SetDesktopFixture(overlay_->UsesDesktopFixture(*active_target_));
    std::vector<std::filesystem::path> confirmed;
    for (const auto& binding : library_->ProcessBindings()) if (binding.game_id == id) confirmed.emplace_back(CefString(binding.executable).ToWString());
    overlay_->SetConfirmedTargets(std::move(confirmed));
  }
  companion_id_ = id; companion_hidden_ = !reveal && visibility.hidden;
  const bool foreground = CompanionForeground();
  companion_->SetGameVisible(foreground);
  overlay_->SetForeground(foreground);
  CollapseCompanion(reveal ? false : visibility.collapsed);
  if (changing) companion_->Navigate(url, CefString(entry.name + " · 游戏伴侣").ToWString(), false);
  else if (first) companion_->SetSessionPage("records");
  return true;
}

bool ShellApp::EnsureCompanion(const std::string& url) {
  if (!companion_) {
    companion_ = std::make_unique<HostWindow>(library_, [this]() { RequestQuit(); }, [this]() { BrowserClosed(); }, true);
    if (!companion_->Create(instance_) || !CreateBrowserFor(*companion_, url)) {
      companion_.reset(); Log("companion.create_failed"); return false;
    }
    companion_->SetHideHandler([this]() {
      companion_hidden_ = true;
      if (!companion_id_.empty()) companion_visibility_[companion_id_].hidden = true;
      if (overlay_) overlay_->Hide();
    });
    companion_->SetShowHandler([this]() { companion_hidden_ = false; if (overlay_) overlay_->SetCollapsed(false); SetWebVisible(true); });
    companion_->SetCollapseHandler([this](bool collapsed) {
      if (companion_id_.empty() && pending_token_.empty() && !collapsed) return;
      companion_hidden_ = false; CollapseCompanion(collapsed);
    });
    companion_->SetCanHideHandler([this]() { return window_ && (window_->tray_available() || IsWindowVisible(window_->handle())); });
    companion_->SetCloseHandler([this]() {
      if (pending_token_.empty()) {
        if (!companion_id_.empty()) return false;
        companion_->Hide(); return true;
      }
      try {
        auto params = CefDictionaryValue::Create(); params->SetString("token", pending_token_);
        SessionOperation(*companion_, "session.cancel", params);
      } catch (const std::exception&) {
        Log("session.cancel_failed");
        pending_token_.clear(); pending_target_.reset(); association_previous_id_.clear(); companion_->Hide();
      }
      return true;
    });
  }
  return true;
}

void ShellApp::ForgetCompanion(const std::string& id) {
  sessions_->Forget(id);
  companion_visibility_.erase(id);
  active_target_.reset();
  pending_token_.clear(); pending_target_.reset(); association_previous_id_.clear();
  if (companion_) companion_->SetAssociation("");
  if (companion_) companion_->ForgetEntry(id);
  if (companion_ && companion_id_ == id) { CloseWeb(); if (overlay_) overlay_->Stop(); companion_->Hide(); companion_id_.clear(); }
}

void ShellApp::PollSessions() {
  if (quitting_ || !session_poll_alive_ || !session_poll_alive_->load()) return;
  CefRefPtr<ShellApp> self = this;
  const auto sessions = sessions_;
  const auto integration = vulkan_;
  const auto alive = session_poll_alive_;
  if (!CefPostDelayedTask(TID_FILE_BACKGROUND, base::BindOnce([](CefRefPtr<ShellApp> self,
      std::shared_ptr<GameSessions> sessions, std::shared_ptr<std::atomic<bool>> alive, std::shared_ptr<VulkanIntegration> integration) {
    if (!alive->load()) return;
    sessions->Refresh();
    if (integration) integration->Refresh();
    if (!alive->load()) return;
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellApp> self, std::shared_ptr<GameSessions> sessions,
                                        std::shared_ptr<std::atomic<bool>> alive) {
      if (!alive->load() || self->quitting_) return;
      bool current_exited = false;
      for (const auto& session : sessions->States()) if (session.id == self->companion_id_) current_exited = session.status == "exited";
      if (current_exited && self->active_target_ && sessions->error().empty() && self->companion_) {
        self->active_target_.reset();
        self->companion_->SetGameVisible(false);
        if (self->overlay_) self->overlay_->Stop();
        try { self->CollapseCompanion(true); }
        catch (const std::exception&) { Log("session.collapse_failed", GetLastError()); }
      }
      try { self->UpdateForeground(GetAncestor(GetForegroundWindow(), GA_ROOT)); self->foreground_failed_ = false; }
      catch (const std::exception&) { if (!self->foreground_failed_) Log("session.foreground_failed", GetLastError()); self->foreground_failed_ = true; }
      self->PollSessions();
    }, self, sessions, alive));
  }, self, sessions, alive, integration), 750)) Log("session.poll_dispatch_failed");
}

bool ShellApp::CompanionForeground() const {
  const auto& target = pending_target_ ? pending_target_ : active_target_;
  if (!target || !GameSessions::IsCurrent(*target)) return false;
  const auto foreground = GetAncestor(GetForegroundWindow(), GA_ROOT);
  return foreground == target->window || (companion_ && foreground == companion_->handle());
}

void ShellApp::UpdateCompanionVisibility() {
  if (!companion_) return;
  const bool foreground = CompanionForeground();
  companion_->SetGameVisible(foreground);
  overlay_->SetForeground(foreground);
  const bool visible = companion_->desktop_fixture() && foreground && !companion_hidden_ && !overlay_->attached();
  if (visible != (IsWindowVisible(companion_->handle()) != FALSE))
    ShowWindow(companion_->handle(), visible ? SW_SHOWNOACTIVATE : SW_HIDE);
}

void ShellApp::UpdateForeground(HWND foreground) {
  if (quitting_) return;
  if (pending_token_.empty() && (!companion_ || foreground != companion_->handle())) {
    const auto target = GameSessions::Capture(foreground);
    if (target && (!active_target_ || target->pid != active_target_->pid || target->created != active_target_->created || target->window != active_target_->window)) {
      const auto matches = sessions_->Match(*target);
      if (matches.size() == 1) {
        bool running = false;
        for (const auto& session : sessions_->States()) if (session.id == matches[0]) running = session.status == "running";
        if (running) {
          active_target_ = target;
          if (OpenCompanion(matches[0], false)) overlay_->FollowTarget(*target);
        }
      }
    }
  }
  UpdateCompanionVisibility();
  if (active_target_ && foreground == active_target_->window && !companion_hidden_ && GameSessions::IsCurrent(*active_target_))
    overlay_->FollowTarget(*active_target_);
}

bool ShellApp::RevealForeground(HWND window) {
  if (quitting_) return false;
  DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
  if (pid == GetCurrentProcessId()) return companion_ && window == companion_->handle() && !companion_id_.empty() && CompanionForeground();
  const auto target = GameSessions::Capture(window);
  if (!target) {
    if (window && window != GetShellWindow() && window != GetDesktopWindow()) throw std::runtime_error("无法读取当前前台程序，关联未改变。请切回实际游戏后重新唤出。");
    return false;
  }
  if (GameSessions::IsPlatformClient(*target)) return false;
  const auto matches = sessions_->Match(*target);
  if (matches.size() == 1) {
    bool first = true;
    for (const auto& session : sessions_->States()) if (session.id == matches[0]) first = session.first_reveal;
    if (companion_ && companion_id_ == matches[0] && !first) { active_target_ = target; overlay_->SetRevealTarget(*target); return true; }
    active_target_ = target;
    if (!OpenCompanion(matches[0])) throw std::runtime_error("无法打开游戏伴侣，请重新唤出。");
    overlay_->SetRevealTarget(*target);
    return true;
  }
  BeginAssociation(*target);
  return false;
}

void ShellApp::BeginAssociation(const GameProcess& target) {
  if (!GameSessions::IsCurrent(target)) throw std::runtime_error("原游戏窗口已变化，请切回游戏重新唤出。");
  const auto imported = sessions_->Match(target, false);
  if (imported.empty()) throw std::runtime_error("请先在主界面导入当前游戏，再返回游戏使用伴侣。");
  const bool same_target = active_target_ && active_target_->pid == target.pid && active_target_->created == target.created && active_target_->window == target.window;
  GUID guid{}; wchar_t token[40]{};
  if (FAILED(CoCreateGuid(&guid))) throw std::runtime_error("无法准备游戏关联，请重新唤出。");
  StringFromGUID2(guid, token, 40);
  if (pending_token_.empty()) association_previous_id_ = same_target ? companion_id_ : "";
  pending_target_ = target;
  pending_token_ = CefString(std::wstring(token + 1, 36)).ToString();
  const auto url = std::string(kUiUrl) + "#entry";
  if (!EnsureCompanion(url)) throw std::runtime_error("无法打开游戏关联窗口，请重新唤出。");
  if (!same_target) {
    CloseWeb(); overlay_->Stop(); companion_id_.clear(); companion_->SelectEntry("");
    companion_->Navigate(url, L"纠正游戏识别 · Xin GameMate", false);
  }
  active_target_ = target;
  companion_->SetDesktopFixture(overlay_->UsesDesktopFixture(target));
  if (!overlay_->Follows(target)) {
    const auto entry = library_->Find(companion_id_.empty() ? imported.front() : companion_id_);
    overlay_->Select(*companion_, entry);
    std::vector<std::filesystem::path> confirmed;
    for (const auto& binding : library_->ProcessBindings()) if (binding.game_id == entry.id) confirmed.emplace_back(CefString(binding.executable).ToWString());
    overlay_->SetConfirmedTargets(std::move(confirmed)); overlay_->FollowTarget(target);
  }
  companion_hidden_ = false;
  companion_->SetGameVisible(CompanionForeground());
  overlay_->SetForeground(CompanionForeground());
  CollapseCompanion(false);
  companion_->SetAssociation(pending_token_);
  SetWebVisible(web_companion_visible_);
}

std::string ShellApp::SessionOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params) {
  if (quitting_) throw std::runtime_error("程序正在退出。");
  auto result = CefDictionaryValue::Create();
  if (method == "session.status") {
    const auto scan_error = sessions_->error();
    auto entries = CefListValue::Create();
    for (const auto& session : sessions_->States()) {
      auto item = CefDictionaryValue::Create(); item->SetString("id", session.id); item->SetString("status", scan_error.empty() ? session.status : "unconfirmed");
      item->SetInt("processes", static_cast<int>(session.processes)); item->SetInt("generation", static_cast<int>(session.generation));
      item->SetBool("firstReveal", session.first_reveal); item->SetString("page", session.page);
      entries->SetDictionary(entries->GetSize(), item);
    }
    result->SetList("entries", entries); result->SetString("error", scan_error);
    result->SetString("currentId", companion_id_);
    result->SetString("associationToken", pending_token_);
    result->SetBool("canCorrect", (active_target_ && GameSessions::IsCurrent(*active_target_)) || (!companion_id_.empty() && sessions_->TargetFor(companion_id_).has_value()));
  } else {
    if (&owner != companion_.get()) throw std::runtime_error("请从游戏伴侣中关联当前游戏。");
    if (method == "session.current") {
      if (companion_id_.empty()) throw std::runtime_error("尚未关联游戏条目。");
      result->SetString("id", companion_id_); result->SetString("page", "records");
      for (const auto& session : sessions_->States()) if (session.id == companion_id_) result->SetString("page", session.page);
    } else if (method == "session.page") {
      if (params->GetString("id") != companion_id_) throw std::runtime_error("游戏条目已切换，页面未保存。");
      sessions_->SetPage(companion_id_, params->GetString("page").ToString());
    } else if (method == "session.correct") {
      auto target = active_target_;
      if (!target || !GameSessions::IsCurrent(*target)) target = sessions_->TargetFor(companion_id_);
      if (!target) throw std::runtime_error("请切回实际游戏，按 " + library_->Preference("toggleShortcut", "Ctrl+Alt+Space") + " 唤出后再关联。");
      BeginAssociation(*target);
      result->SetString("token", pending_token_);
    } else {
      const auto token = params->GetString("token").ToString();
      if (method == "session.cancel") {
        if (token != pending_token_ || !pending_target_) {
          if (pending_token_.empty() && companion_id_.empty()) companion_->Hide();
          return "{}";
        }
        const auto previous = association_previous_id_;
        const auto previous_target = active_target_;
        bool exists = false; for (const auto& entry : library_->List()) if (entry.id == previous) exists = true;
        pending_token_.clear(); pending_target_.reset(); association_previous_id_.clear();
        companion_->SetAssociation("");
        if (exists) { active_target_ = previous_target; SetWebVisible(web_companion_visible_); }
        else companion_->Hide();
        return "{}";
      }
      if (!pending_target_ || token != pending_token_) throw std::runtime_error("此关联已失效，请切回游戏重新唤出。");
      if (method == "session.candidate") {
        if (!GameSessions::IsCurrent(*pending_target_)) throw std::runtime_error("原游戏窗口或进程已变化，请返回游戏后重新唤出。");
        result->SetString("name", CefString(pending_target_->executable.stem().wstring()));
        result->SetString("executable", CefString(pending_target_->executable.wstring()));
        result->SetBool("launcher", pending_target_->launcher); result->SetBool("platformClient", GameSessions::IsPlatformClient(*pending_target_));
        auto suggestions = CefListValue::Create();
        for (const auto& id : sessions_->Match(*pending_target_, false)) suggestions->SetString(suggestions->GetSize(), id);
        result->SetList("suggestions", suggestions);
      } else {
        const auto target = *pending_target_;
        const auto id = params->GetString("id").ToString();
        sessions_->Bind(target, id);
        pending_token_.clear(); pending_target_.reset(); association_previous_id_.clear();
        active_target_ = target;
        if (!OpenCompanion(id)) throw std::runtime_error("游戏关联已保存，但伴侣未能打开。请重新唤出。");
        if (!overlay_->Follows(target)) overlay_->FollowTarget(target);
        SetWebVisible(web_companion_visible_);
        result->SetString("id", id);
      }
    }
  }
  auto value = CefValue::Create(); value->SetDictionary(result); return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

void ShellApp::CloseWeb() {
  web_url_.clear();
  if (web_browser_ && !web_closing_) {
    web_closing_ = true; Log("web.close_requested");
    // Reply to the trusted renderer before tearing down a browser that may
    // share its renderer process. Match the host window's deferred close flow.
    const auto browser = web_browser_;
    if (!CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) { page->GetHost()->CloseBrowser(true); }, browser))) {
      Log("web.close_dispatch_failed"); browser->GetHost()->CloseBrowser(true);
    }
  }
}

void ShellApp::CollapseCompanion(bool collapsed) {
  if (!companion_ || quitting_) return;
  if (!companion_id_.empty()) { auto& state = companion_visibility_[companion_id_]; state.collapsed = collapsed; state.hidden = companion_hidden_; }
  const bool foreground = CompanionForeground();
  companion_->SetGameVisible(foreground);
  if (!collapsed && !companion_id_.empty()) {
    bool first = true;
    for (const auto& state : sessions_->States()) if (state.id == companion_id_) first = state.first_reveal;
    const auto session = sessions_->Reveal(companion_id_);
    if (first) companion_->SetSessionPage(session.page);
  }
  const bool in_game = overlay_ && overlay_->attached();
  companion_->SetCollapsed(collapsed);
  if (!collapsed) companion_->SetInteractive(true, false);
  if (overlay_) overlay_->SetForeground(foreground);
  if (overlay_) overlay_->SetCollapsed(collapsed);
  if (companion_hidden_ && overlay_) overlay_->Hide();
  if (companion_->desktop_fixture() && !in_game && !companion_hidden_ && foreground) {
    if (collapsed) ShowWindow(companion_->handle(), SW_SHOWNOACTIVATE);
    else companion_->Show();
  }
}

void ShellApp::TrayCompanion(const std::string& action) {
  if (quitting_ || !companion_) return;
  if (action == "hide") {
    if (!window_->tray_available() && !IsWindowVisible(window_->handle())) window_->Show();
    if (!companion_->Hide()) throw std::runtime_error("无法隐藏伴侣，请保留主界面后重试。");
    return;
  }
  if (companion_id_.empty() || !active_target_ || !GameSessions::IsCurrent(*active_target_)) return;
  // Restoring from the tray returns to the actual game, never the main window.
  if (!SetForegroundWindow(active_target_->window) && !CompanionForeground()) throw std::runtime_error("Windows 未允许返回游戏，请切回游戏后使用悬浮入口或快捷键。");
  if (!overlay_->Follows(*active_target_)) overlay_->FollowTarget(*active_target_);
  companion_hidden_ = false; CollapseCompanion(action == "entry");
}
std::string ShellApp::SoftwareSettings() {
  auto result = CefDictionaryValue::Create();
  result->SetString("view", library_->Preference("view", "grid")); result->SetString("closeAction", library_->Preference("closeAction", "ask"));
  if (overlay_) overlay_->WriteSettings(result);
  auto value = CefValue::Create(); value->SetDictionary(result); return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}
void ShellApp::SetSoftwareSetting(const std::string& key, const std::string& value) {
  if ((key == "toggleShortcut" || key == "modeShortcut") && overlay_) overlay_->SetShortcut(key, value);
  else library_->SetPreference(key, value);
}

void ShellApp::SetWebVisible(bool visible) {
  web_companion_visible_ = visible;
  visible = visible && web_page_visible_;
  if (companion_) companion_->surface()->SetWebVisible(visible);
  if (!web_browser_) return;
  if (web_effective_visible_ != visible) { web_effective_visible_ = visible; web_browser_->GetHost()->WasHidden(!visible); }
  const bool suspended = !visible || !pending_token_.empty();
  web_browser_->GetHost()->SetAudioMuted(suspended);
  if (suspended) {
    std::vector<CefString> frames; web_browser_->GetFrameIdentifiers(frames);
    for (const auto& id : frames) if (const auto frame = web_browser_->GetFrameByIdentifier(id)) frame->ExecuteJavaScript("document.querySelectorAll('video,audio').forEach(media=>media.pause())", frame->GetURL(), 1);
  }
}

std::string ShellApp::CompanionOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params) {
  if (method == "overlay.status" && (&owner == window_.get() || &owner == companion_.get())) {
    auto status = CefParseJSON(overlay_->Status(), JSON_PARSER_RFC)->GetDictionary();
    status->SetString("vulkanError", vulkan_ ? vulkan_->error() : "");
    auto value = CefValue::Create(); value->SetDictionary(status); return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (!owner.surface() || &owner != companion_.get()) throw std::runtime_error("请从游戏伴侣中操作网页和覆盖模式。");
  if (method == "overlay.mode") { overlay_->SetMode(params->GetBool("interactive")); return "{}"; }
  if (method == "window.opacity") {
    if (companion_id_.empty() || params->GetString("id") != companion_id_) throw std::runtime_error("游戏条目已切换，窗口设置未写入。请重新打开窗口设置。");
    owner.SetOpacity(params->GetInt("opacity")); return "{}";
  }
  if (method == "browser.bounds" || method == "window.layout") {
    CefRect rect{params->GetInt("x"), params->GetInt("y"), params->GetInt("width"), params->GetInt("height")};
    CefRect view; owner.surface()->GetViewRect(nullptr, view);
    if (rect.x + rect.width > view.width || rect.y + rect.height > view.height) throw std::runtime_error("网页显示区域已变化，请重试。");
    if (method == "window.layout") owner.SetMinimizeBounds(rect);
    else owner.surface()->SetWebBounds(rect);
    return "{}";
  }
  if (method == "browser.status") {
    auto state = CefDictionaryValue::Create(); state->SetBool("loading", web_pending_ || web_closing_ || web_state_->loading);
    state->SetString("error", web_state_->error); state->SetBool("canBack", web_browser_ && web_browser_->CanGoBack()); state->SetBool("canForward", web_browser_ && web_browser_->CanGoForward());
    auto value = CefValue::Create(); value->SetDictionary(state); return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "browser.action") {
    const auto action = params->GetString("action").ToString();
    if (action == "show" || action == "hide") { web_page_visible_ = action == "show"; SetWebVisible(web_companion_visible_); return "{}"; }
    if (action == "close") { CloseWeb(); Log("web.close_dispatched"); return "{}"; }
    if (!web_browser_) throw std::runtime_error("网页尚未打开。");
    if (action == "back" && web_browser_->CanGoBack()) web_browser_->GoBack();
    if (action == "forward" && web_browser_->CanGoForward()) web_browser_->GoForward();
    if (action == "reload") web_browser_->Reload();
    return "{}";
  }
  web_url_ = SearchUrl(params->GetString("source").ToString(), params->GetString("query").ToString());
  Log("web.open_requested");
  EnsureWebBrowser(); return "{}";
}

void ShellApp::EnsureWebBrowser() {
  if (quitting_ || web_url_.empty() || web_closing_) return;
  if (web_browser_) { web_browser_->GetHost()->SetAudioMuted(false); web_browser_->GetMainFrame()->LoadURL(web_url_); return; }
  if (web_pending_) return;
  if (!web_context_) throw std::runtime_error("内置浏览器初始化失败，请重新打开软件。");
  CefWindowInfo info; info.SetAsWindowless(companion_->handle()); info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings; settings.windowless_frame_rate = 30;
  CefRefPtr<ShellApp> self = this;
  auto client = CreateWebClient(companion_->surface(), web_state_, [self](CefRefPtr<CefBrowser> browser) {
    Log("web.created");
    self->web_pending_ = false; self->web_browser_ = browser;
    if (self->quitting_ || self->web_url_.empty()) { self->web_closing_ = true; browser->GetHost()->CloseBrowser(true); return; }
    self->companion_->surface()->SetWebBrowser(browser);
    self->web_effective_visible_ = !(self->web_companion_visible_ && self->web_page_visible_);
    self->SetWebVisible(self->web_companion_visible_);
    browser->GetMainFrame()->LoadURL(self->web_url_);
  }, [self](CefRefPtr<CefBrowser> browser) {
    Log("web.closed");
    // CEF callback proxies need not have the same C++ pointer identity. Browser
    // creation is serialized here, so this is always the sole closing instance.
    self->web_browser_ = nullptr;
    self->web_closing_ = false;
    if (!self->quitting_ && !self->web_url_.empty()) {
      if (!CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellApp> app) {
        try { app->EnsureWebBrowser(); } catch (const std::exception& reason) { app->web_state_->error = reason.what(); Log("web.reopen_failed"); }
      }, self))) { self->web_state_->error = "网页重开失败，请重试。"; Log("web.reopen_failed"); }
    }
    self->BrowserClosed();
  });
  Log("web.create_requested");
  if (!CefBrowserHost::CreateBrowser(info, client, web_url_, settings, nullptr, web_context_)) throw std::runtime_error("网页创建失败，请重试。");
  web_pending_ = true; ++browser_count_;
}

void ShellApp::RequestQuit() {
  if (quitting_) return;
  if (companion_) { try { companion_->SavePlacement(); } catch (const std::exception&) { Log("companion.settings_exit_save_failed"); } }
  quitting_ = true;
  *metadata_cancelled_ = true;
  if (session_poll_alive_) *session_poll_alive_ = false;
  if (sessions_) sessions_->Stop();
  pending_token_.clear(); pending_target_.reset(); active_target_.reset();
  CloseWeb();
  if (overlay_) overlay_->Stop();
  if (companion_) companion_->CloseBrowser();
  if (window_) window_->CloseBrowser();
}

void ShellApp::BrowserClosed() {
  if (--browser_count_ == 0) CefQuitMessageLoop();
}

bool ShellApp::OnAlreadyRunningAppRelaunch(CefRefPtr<CefCommandLine>, const CefString&) {
  CEF_REQUIRE_UI_THREAD();
  if (window_) window_->Show();
  return true;
}

void ShellApp::OnWebKitInitialized() {
  renderer_router_ = CefMessageRouterRendererSide::Create(RouterConfig());
}
void ShellApp::OnBrowserCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> extra_info) {
  if (extra_info && extra_info->GetBool("trustedUi")) trusted_browsers_.insert(browser->GetIdentifier());
}
void ShellApp::OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) { trusted_browsers_.erase(browser->GetIdentifier()); }
void ShellApp::OnFocusedNodeChanged(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefDOMNode> node) {
  if (!frame) return;
  const bool editable = node && node->IsEditable();
  const auto bounds = editable && node->IsElement() ? node->GetElementBounds() : CefRect{};
  auto message = CefProcessMessage::Create(kTextInputStateMessage);
  auto args = message->GetArgumentList();
  args->SetBool(0, editable); args->SetInt(1, bounds.x); args->SetInt(2, bounds.y); args->SetInt(3, bounds.width); args->SetInt(4, bounds.height);
  // Native focus metadata only; external pages still receive no host bridge.
  frame->SendProcessMessage(PID_BROWSER, message);
}
void ShellApp::OnContextCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (trusted_browsers_.contains(browser->GetIdentifier()) && frame->IsMain() && IsTrustedDocument(frame->GetURL().ToString())) {
    renderer_router_->OnContextCreated(browser, frame, context);
  }
}
void ShellApp::OnContextReleased(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (renderer_router_) renderer_router_->OnContextReleased(browser, frame, context);
}
bool ShellApp::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                        CefProcessId source, CefRefPtr<CefProcessMessage> message) {
  return renderer_router_ && trusted_browsers_.contains(browser->GetIdentifier()) &&
         renderer_router_->OnProcessMessageReceived(browser, frame, source, message);
}
}
