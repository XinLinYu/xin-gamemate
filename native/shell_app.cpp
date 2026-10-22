#include "shell_app.h"

#include <atomic>
#include <stdexcept>

#include "include/cef_client.h"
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
    if (cover && (suffix.size() != 40 || !IsEntryId(suffix.substr(0, 36)) || !suffix.ends_with(".jpg"))) return nullptr;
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
  result->SetString("cover", entry.cover.empty() ? "" : "/assets/covers/" + entry.cover);
  result->SetBool("imported", entry.imported);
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
  const bool id_method = method == "library.open" || method == "library.remove" || method == "library.get";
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
      pending_[query_id] = callback;
      CefRefPtr<ShellClient> self = this;
      auto library = library_;
      if (!CefPostTask(TID_FILE_BACKGROUND, base::BindOnce([](CefRefPtr<ShellClient> self, std::shared_ptr<GameLibrary> library, int64_t query_id) {
        std::string result, error;
        try { result = EntriesJson(library->ScanSteam()); }
        catch (const std::exception& reason) { error = reason.what(); Log("library.scan_failed"); }
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id, std::string result, std::string error) {
          auto pending = self->pending_.extract(query_id);
          if (pending.empty()) return;
          if (error.empty()) pending.mapped()->Success(result);
          else pending.mapped()->Failure(500, error);
        }, self, query_id, result, error));
      }, self, library, query_id))) { pending_.erase(query_id); callback->Failure(500, "无法开始扫描，请重试。"); }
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
          try { library->Launch(owner, id); }
          catch (const std::exception& reason) { error = reason.what(); }
        }
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id,
                                             std::string id, std::string error) {
          self->launches_.erase(query_id);
          auto pending = self->pending_.extract(query_id);
          if (pending.empty()) return;
          if (!error.empty()) { pending.mapped()->Failure(500, error); return; }
          if (self->owner_.exiting()) { pending.mapped()->Failure(409, "程序正在退出。"); return; }
          try {
            if (!self->app_.OpenCompanion(id)) pending.mapped()->Failure(500, "游戏启动请求已发出，但伴侣窗口未能打开。请重新打开软件。");
            else pending.mapped()->Success("{\"launchRequested\":true,\"companionVisible\":true}");
          } catch (const std::exception& reason) { pending.mapped()->Failure(500, reason.what()); }
        }, self, query_id, id, error));
      }, self, library_, owner_.handle(), query_id, id, cancelled)))) {
        launches_.erase(query_id);
        auto pending = pending_.extract(query_id);
        if (!pending.empty()) pending.mapped()->Failure(500, "无法发送游戏启动请求，请重试。");
      }
    } else if (method == "library.get") {
      auto value = CefValue::Create();
      value->SetDictionary(EntryJson(library_->Find(dictionary->GetDictionary("params")->GetString("id").ToString())));
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    } else if (method == "library.remove") {
      const auto id = dictionary->GetDictionary("params")->GetString("id").ToString();
      library_->Remove(id);
      app_.ForgetCompanion(id);
      callback->Success(EntriesJson(library_->List()));
    } else if (method == "settings.get") {
      auto result = CefDictionaryValue::Create();
      result->SetString("view", library_->Preference("view", "grid"));
      result->SetString("closeAction", library_->Preference("closeAction", "ask"));
      auto value = CefValue::Create(); value->SetDictionary(result);
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    } else if (method == "settings.set") {
      const auto params = dictionary->GetDictionary("params");
      library_->SetPreference(params->GetString("key").ToString(), params->GetString("value").ToString());
      callback->Success("{}");
    }
    } catch (const std::exception& reason) { Log("bridge.operation_failed"); if (callback) callback->Failure(500, reason.what()); }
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

void ShellApp::Configure(HINSTANCE instance, std::filesystem::path assets, std::filesystem::path data) {
  instance_ = instance;
  assets_ = std::move(assets);
  data_ = std::move(data);
}
void ShellApp::ReleaseWindow() {
  if (launch_thread_) { launch_thread_->Stop(); launch_thread_ = nullptr; }
  companion_.reset(); window_.reset(); context_ = nullptr; library_.reset();
}

CefRefPtr<CefTaskRunner> ShellApp::LaunchRunner() {
  CEF_REQUIRE_UI_THREAD();
  if (!launch_thread_) launch_thread_ = CefThread::CreateThread("GameMate launch", TP_NORMAL, ML_TYPE_UI, true, COM_INIT_MODE_STA);
  if (!launch_thread_) throw std::runtime_error("无法创建游戏启动任务，请重试。");
  return launch_thread_->GetTaskRunner();
}

void ShellApp::OnContextInitialized() {
  CEF_REQUIRE_UI_THREAD();
  try { library_ = std::make_shared<GameLibrary>(data_); }
  catch (const std::exception& reason) {
    MessageBoxW(nullptr, CefString(reason.what()).ToWString().c_str(), L"Xin GameMate", MB_OK | MB_ICONERROR);
    CefQuitMessageLoop(); return;
  }
  window_ = std::make_unique<HostWindow>(library_, [this]() { RequestQuit(); }, [this]() { BrowserClosed(); });
  if (!window_->Create(instance_)) {
    MessageBoxW(nullptr, L"主窗口创建失败，请查看 host.log。", L"Xin GameMate", MB_OK);
    CefQuitMessageLoop();
    return;
  }
  CefRequestContextSettings context_settings;
  CefString(&context_settings.cache_path) = (data_ / L"cef" / L"ui").wstring();
  context_ = CefRequestContext::CreateContext(context_settings, nullptr);
  if (!context_ || !context_->RegisterSchemeHandlerFactory("https", "app.xin-gamemate.invalid", new AssetFactory(assets_, data_ / L"covers"))) {
    Log("ui.scheme_registration_failed");
    MessageBoxW(window_->handle(), L"本地界面初始化失败，请查看 host.log。", L"Xin GameMate", MB_OK);
    CefQuitMessageLoop();
    return;
  }
  if (!CreateBrowserFor(*window_, kUiUrl)) {
    Log("browser.create_failed");
    MessageBoxW(window_->handle(), L"浏览器创建失败，请查看 host.log。", L"Xin GameMate", MB_OK);
    CefQuitMessageLoop();
  }
}

bool ShellApp::CreateBrowserFor(HostWindow& window, const std::string& url) {
  RECT bounds{};
  GetClientRect(window.handle(), &bounds);
  CefWindowInfo info;
  info.SetAsChild(window.handle(), CefRect(0, 0, bounds.right, bounds.bottom));
  info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings;
  settings.background_color = CefColorSetARGB(255, 244, 246, 249);
  auto extra_info = CefDictionaryValue::Create();
  extra_info->SetBool("trustedUi", true);
  if (!CefBrowserHost::CreateBrowser(info, new ShellClient(window, *this, library_), url, settings, extra_info, context_)) return false;
  ++browser_count_;
  return true;
}

bool ShellApp::OpenCompanion(const std::string& id) {
  if (quitting_) return false;
  const auto entry = library_->Find(id);
  const auto url = std::string(kUiUrl) + "#companion/" + id;
  if (!companion_) {
    companion_ = std::make_unique<HostWindow>(library_, [this]() { RequestQuit(); }, [this]() { BrowserClosed(); }, true);
    if (!companion_->Create(instance_) || !CreateBrowserFor(*companion_, url)) {
      companion_.reset(); Log("companion.create_failed"); return false;
    }
  }
  companion_->Navigate(url, CefString(entry.name + " · 游戏伴侣").ToWString());
  companion_id_ = id;
  return true;
}

void ShellApp::ForgetCompanion(const std::string& id) {
  if (companion_ && companion_id_ == id) { companion_->Hide(); companion_id_.clear(); }
}

void ShellApp::RequestQuit() {
  if (quitting_) return;
  quitting_ = true;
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
