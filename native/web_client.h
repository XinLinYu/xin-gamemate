#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "include/cef_client.h"
#include "offscreen_view.h"

namespace gamemate {
class LocalData;
struct WebState;
inline constexpr char kGuideSessionKey[] = "browser.guide-session";
inline constexpr char kGuideWebZoomKey[] = "guideWebZoomPercent";
inline constexpr char kGuideWebZoomVersionKey[] = "guideWebZoomVersion";
inline constexpr char kGuideWebViewModeKey[] = "guideWebViewMode";
inline constexpr int kLegacyDefaultGuideZoomPercent = 90;
inline constexpr int kDefaultGuideZoomPercent = 100;
inline constexpr int kMinGuideZoomPercent = 60;
inline constexpr int kMaxGuideZoomPercent = 150;
inline constexpr int kGuideZoomStepPercent = 10;
bool IsWebUrl(const std::string& url);
std::string SearchUrl(const std::string& source, const std::string& query);
std::string MobileWebUserAgent();
std::string NormalizeUrlForDesktopMode(const std::string& url);
int ClampGuideZoomPercent(int percent);
double GuideZoomLevel(int percent);

// CEF UI thread only. One entry's pages are live; other entries keep only their
// guide session. The request context belongs to the app, not to an entry.
class GuideBrowser {
 public:
  GuideBrowser(LocalData& data, CefRefPtr<CefRequestContext> context, HWND window,
               CefRefPtr<OffscreenView> surface, std::function<void()> opened, std::function<void()> closed,
               std::function<void(int)> zoom_changed = nullptr);
  void SetEntry(const std::string& id);
  void ForgetEntry(const std::string& id);
  void SetVisible(bool visible, bool input_blocked);
  void OpenSourceUrl(const std::string& url);
  void SetZoomPercent(int percent);
  void AdjustZoom(int delta_percent);
  int zoom_percent() const { return zoom_percent_; }
  void Shutdown();
  std::string Operation(const std::string& method, CefRefPtr<CefDictionaryValue> params);

 private:
  struct Tab {
    int id;
    std::string url, title;
    CefRefPtr<CefBrowser> browser;
    std::shared_ptr<WebState> state;
    bool restoring = false;
    bool applied_desktop_mode = true;
  };
  struct Session {
    std::vector<Tab> tabs;
    int selected = 0;
    bool loaded = false;
    bool dirty = false;
    std::string error;
  };
  Session* Current();
  Tab* Find(int id);
  void Load(Session& session);
  void Save(const std::string& id, Session& session);
  void ApplyZoomToAllTabs();
  void ApplyViewMode(CefRefPtr<CefBrowser> browser, bool desktop_mode);
  void SyncTabViewMode(Tab& tab, bool force_reload);
  void ToggleViewMode();
  std::string Status();
  void OpenTab(const std::string& url);
  void CloseTab(int id);
  void CreateTab(Tab& tab);
  void Present();
  void ClosePages();

  LocalData& data_;
  CefRefPtr<CefRequestContext> context_;
  HWND window_;
  CefRefPtr<OffscreenView> surface_;
  std::function<void()> opened_, closed_;
  std::function<void(int)> zoom_changed_;
  Session transient_{{}, 0, true};
  std::map<std::string, Session> sessions_;
  std::string entry_;
  int next_id_ = 0;
  int presented_ = 0;
  int zoom_percent_ = kDefaultGuideZoomPercent;
  bool desktop_mode_ = true;
  bool companion_visible_ = false, page_visible_ = false, input_blocked_ = false;
  bool quitting_ = false;
};
}
