#pragma once

#include <filesystem>
#include <memory>
#include <set>
#include "include/cef_app.h"
#include "include/cef_thread.h"
#include "include/wrapper/cef_message_router.h"

namespace gamemate {
class HostWindow;
class GameLibrary;

class ShellApp final : public CefApp,
                       public CefBrowserProcessHandler,
                       public CefRenderProcessHandler {
 public:
  ShellApp();
  void Configure(HINSTANCE instance, std::filesystem::path assets, std::filesystem::path data);
  void ReleaseWindow();
  void RequestQuit();
  bool OpenCompanion(const std::string& id);
  void ForgetCompanion(const std::string& id);
  CefRefPtr<CefTaskRunner> LaunchRunner();
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }
  void OnContextInitialized() override;
  bool OnAlreadyRunningAppRelaunch(CefRefPtr<CefCommandLine>, const CefString&) override;
  void OnWebKitInitialized() override;
  void OnBrowserCreated(CefRefPtr<CefBrowser>, CefRefPtr<CefDictionaryValue>) override;
  void OnBrowserDestroyed(CefRefPtr<CefBrowser>) override;
  void OnContextCreated(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefV8Context>) override;
  void OnContextReleased(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefV8Context>) override;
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
  CefRefPtr<CefRequestContext> context_;
  CefRefPtr<CefThread> launch_thread_;
  int browser_count_ = 0;
  bool quitting_ = false;
  bool CreateBrowserFor(HostWindow& window, const std::string& url);
  void BrowserClosed();
  CefRefPtr<CefMessageRouterRendererSide> renderer_router_;
  std::set<int> trusted_browsers_;
  IMPLEMENT_REFCOUNTING(ShellApp);
};
}
