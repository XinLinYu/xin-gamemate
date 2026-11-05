#pragma once

#include <filesystem>
#include <memory>
#include <map>
#include <set>
#include "game_sessions.h"
#include "include/cef_app.h"
#include "include/cef_thread.h"
#include "include/wrapper/cef_message_router.h"

namespace gamemate {
class HostWindow;
class GameLibrary;
class OverlaySession;
class VulkanIntegration;
struct WebState;

class ShellApp final : public CefApp,
                       public CefBrowserProcessHandler,
                       public CefRenderProcessHandler {
 public:
  ShellApp();
  void Configure(HINSTANCE instance, std::filesystem::path assets, std::filesystem::path data, bool test_mode);
  void ReleaseWindow();
  void RequestQuit();
  bool OpenCompanion(const std::string& id, bool reveal = true);
  void ForgetCompanion(const std::string& id);
  void RecordsChanged(const std::string& id, bool removed = false);
  void LibraryChanged(bool metadata_failed = false, bool metadata_complete = false);
  void StartMetadata(bool scan = false);
  CefRefPtr<CefTaskRunner> LaunchRunner();
  void PrepareGameLaunch();
  std::string CompanionOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params);
  std::string SessionOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params);
  std::string SoftwareSettings();
  void SetSoftwareSetting(const std::string& key, const std::string& value);
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }
  void OnContextInitialized() override;
  bool OnAlreadyRunningAppRelaunch(CefRefPtr<CefCommandLine>, const CefString&) override;
  void OnWebKitInitialized() override;
  void OnBrowserCreated(CefRefPtr<CefBrowser>, CefRefPtr<CefDictionaryValue>) override;
  void OnBrowserDestroyed(CefRefPtr<CefBrowser>) override;
  void OnContextCreated(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefV8Context>) override;
  void OnContextReleased(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefV8Context>) override;
  void OnFocusedNodeChanged(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefDOMNode>) override;
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefProcessId, CefRefPtr<CefProcessMessage>) override;

 private:
  ~ShellApp() override;
  HINSTANCE instance_ = nullptr;
  std::filesystem::path assets_;
  std::filesystem::path data_;
  std::unique_ptr<HostWindow> window_;
  std::unique_ptr<HostWindow> companion_;
  std::string companion_id_;
  std::shared_ptr<GameLibrary> library_;
  std::shared_ptr<GameSessions> sessions_;
  std::shared_ptr<std::atomic<bool>> session_poll_alive_;
  std::optional<GameProcess> active_target_, pending_target_;
  std::string pending_token_, association_previous_id_;
  bool companion_hidden_ = true;
  bool foreground_failed_ = false;
  struct CompanionVisibility { bool collapsed = true; bool hidden = false; unsigned generation = 0; };
  std::map<std::string, CompanionVisibility> companion_visibility_;
  CefRefPtr<CefRequestContext> context_;
  CefRefPtr<CefRequestContext> web_context_;
  CefRefPtr<CefBrowser> web_browser_;
  std::shared_ptr<WebState> web_state_;
  std::unique_ptr<OverlaySession> overlay_;
  std::shared_ptr<VulkanIntegration> vulkan_;
  std::string web_url_;
  bool web_pending_ = false;
  bool web_closing_ = false;
  bool web_page_visible_ = true, web_companion_visible_ = false, web_effective_visible_ = false;
  CefRefPtr<CefThread> launch_thread_;
  CefRefPtr<CefThread> metadata_thread_;
  std::shared_ptr<std::atomic<bool>> metadata_cancelled_ = std::make_shared<std::atomic<bool>>(false);
  bool metadata_running_ = false, metadata_pending_ = false;
  int browser_count_ = 0;
  bool quitting_ = false;
  bool test_mode_ = false;
  bool CreateBrowserFor(HostWindow& window, const std::string& url);
  bool EnsureCompanion(const std::string& url);
  bool RevealForeground(HWND target);
  bool CompanionForeground() const;
  void UpdateForeground(HWND foreground);
  void UpdateCompanionVisibility();
  void BeginAssociation(const GameProcess& target);
  void PollSessions();
  void BrowserClosed();
  void CloseWeb();
  void EnsureWebBrowser();
  void SetWebVisible(bool visible);
  void CollapseCompanion(bool collapsed);
  void TrayCompanion(const std::string& action);
  CefRefPtr<CefMessageRouterRendererSide> renderer_router_;
  std::set<int> trusted_browsers_;
  IMPLEMENT_REFCOUNTING(ShellApp);
};
}
