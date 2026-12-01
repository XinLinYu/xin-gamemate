#pragma once

#include <filesystem>
#include <memory>
#include <map>
#include <set>
#include "compatibility.h"
#include "game_sessions.h"
#include "include/cef_app.h"
#include "include/cef_thread.h"
#include "include/wrapper/cef_message_router.h"

namespace gamemate {
class HostWindow;
class GameLibrary;
class GuideBrowser;
class OverlaySession;
class VulkanIntegration;
class AiChatService;
class DraftAttachmentStore;
class AppUpdater;

class ShellApp final : public CefApp,
                       public CefBrowserProcessHandler,
                       public CefRenderProcessHandler {
 public:
  ShellApp();
  void Configure(HINSTANCE instance, std::filesystem::path assets, std::filesystem::path data, bool test_mode,
                 std::string update_url_override = {}, bool update_dry_run = false);
  void ReleaseWindow();
  void RequestQuit();
  bool OpenCompanion(const std::string& id, bool reveal = true);
  void ForgetCompanion(const std::string& id);
  void RecordsChanged(const std::string& id, bool removed = false);
  void LibraryChanged(bool metadata_failed = false, bool metadata_complete = false);
  void ModelsChanged();
  void AiChanged(const std::string& game_id, const std::string& conversation_id = "");
  void UpdateChanged();
  std::string UpdateStatusJson() const;
  void TriggerUpdateCheck(bool manual);
  std::string InstallReadyUpdate();
  void ScheduleQuitAfterRelaunch();
  std::string AiOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params);
  void ValidateCompanionAiTarget(HostWindow& owner, const std::string& game_id) const;
  HWND CaptureTargetWindow() const;
  OverlaySession* overlay() const { return overlay_.get(); }
  std::shared_ptr<DraftAttachmentStore> drafts() const { return drafts_; }
  void CancelAiForGame(const std::string& game_id);
  void StartMetadata(bool scan = false);
  CefRefPtr<CefTaskRunner> LaunchRunner();
  CefRefPtr<CefTaskRunner> AiRunner();
  bool test_mode() const { return test_mode_; }
  const std::filesystem::path& assets_dir() const { return assets_; }
  const std::filesystem::path& data_dir() const { return data_; }
  std::shared_ptr<std::atomic<bool>> ai_cancelled() const { return ai_cancelled_; }
  void PrepareGameLaunch();
  std::string CompanionOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params);
  std::string SessionOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params);
  std::string SoftwareSettings();
  void SetSoftwareSetting(const std::string& key, const std::string& value);
  void OnBeforeCommandLineProcessing(const CefString& process_type, CefRefPtr<CefCommandLine> command_line) override;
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
  std::unique_ptr<GuideBrowser> guide_;
  std::unique_ptr<OverlaySession> overlay_;
  std::shared_ptr<VulkanIntegration> vulkan_;
  std::unique_ptr<AiChatService> ai_chat_;
  std::shared_ptr<DraftAttachmentStore> drafts_;
  std::unique_ptr<AppUpdater> updater_;
  std::string update_url_override_;
  bool update_dry_run_ = false;
  bool web_companion_visible_ = false;
  CefRefPtr<CefThread> launch_thread_;
  CefRefPtr<CefThread> metadata_thread_;
  CefRefPtr<CefThread> ai_thread_;
  std::shared_ptr<std::atomic<bool>> metadata_cancelled_ = std::make_shared<std::atomic<bool>>(false);
  std::shared_ptr<std::atomic<bool>> ai_cancelled_ = std::make_shared<std::atomic<bool>>(false);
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
  void SetWebVisible(bool visible);
  void CollapseCompanion(bool collapsed);
  void TrayCompanion(const std::string& action);
  void NotifyPrivilegeMismatch(const std::string& entry_id, DWORD pid);
  void NotifyVulkanRestart(const std::string& entry_id, DWORD pid);
  void RecordGameCompatibility(const std::string& entry_id, const CompatibilityObservation& obs);
  std::set<std::pair<std::string, DWORD>> privilege_notified_;
  std::set<std::pair<std::string, DWORD>> vulkan_restart_notified_;
  CefRefPtr<CefMessageRouterRendererSide> renderer_router_;
  std::set<int> trusted_browsers_;
  IMPLEMENT_REFCOUNTING(ShellApp);
};
}
