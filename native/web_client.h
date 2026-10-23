#pragma once

#include <functional>
#include <memory>
#include "include/cef_client.h"
#include "offscreen_view.h"

namespace gamemate {
bool IsWebUrl(const std::string& url);
std::string SearchUrl(const std::string& source, const std::string& query);
struct WebState { bool loading = false; std::string error; };
CefRefPtr<CefClient> CreateWebClient(CefRefPtr<OffscreenView> surface,
    std::shared_ptr<WebState> state, std::function<void(CefRefPtr<CefBrowser>)> created,
    std::function<void(CefRefPtr<CefBrowser>)> closed);
}
