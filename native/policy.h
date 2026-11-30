#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace gamemate {
inline constexpr char kUiOrigin[] = "https://app.xin-gamemate.invalid";
inline constexpr char kUiUrl[] = "https://app.xin-gamemate.invalid/index.html";
inline constexpr char kVersion[] = "1.2.0";

inline bool IsTrustedDocument(std::string_view url) {
  url = url.substr(0, url.find('#'));
  return url == kUiUrl;
}

inline bool IsEntryId(std::string_view id) {
  if (id.size() != 36) return false;
  for (size_t index = 0; index < id.size(); ++index) {
    if (index == 8 || index == 13 || index == 18 || index == 23) { if (id[index] != '-') return false; }
    else if (!((id[index] >= '0' && id[index] <= '9') || (id[index] >= 'a' && id[index] <= 'f') ||
               (id[index] >= 'A' && id[index] <= 'F'))) return false;
  }
  return true;
}

inline std::optional<std::string> AssetPath(std::string_view url) {
  constexpr std::string_view prefix = "https://app.xin-gamemate.invalid/";
  if (!url.starts_with(prefix)) return std::nullopt;
  auto path = url.substr(prefix.size());
  path = path.substr(0, path.find('#'));
  if (const auto query = path.find('?'); query != path.npos) {
    const auto version = path.substr(query + 1);
    if (!path.starts_with("assets/covers/") || !version.starts_with("v=") || version.size() <= 2 || version.substr(2).find_first_not_of("0123456789") != version.npos) return std::nullopt;
    path = path.substr(0, query);
  }
  if (path == "index.html") return std::string(path);
  if (!path.starts_with("assets/") || path.find("..") != path.npos ||
      path.find("//") != path.npos) return std::nullopt;
  for (const unsigned char c : path) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '/')) {
      return std::nullopt;
    }
  }
  if (path.starts_with("assets/ai-drafts/")) {
    const auto suffix = path.substr(17);
    if (suffix.size() != 40 || !IsEntryId(suffix.substr(0, 36)) || !suffix.ends_with(".jpg")) return std::nullopt;
    return std::string(path);
  }
  if (path.starts_with("assets/ai-attachments/")) {
    const auto suffix = path.substr(22);
    if (suffix.size() != 77 || suffix[36] != '/' ||
        !IsEntryId(suffix.substr(0, 36)) || !IsEntryId(suffix.substr(37, 36)) || !suffix.ends_with(".jpg")) return std::nullopt;
    return std::string(path);
  }
  if (!(path.ends_with(".js") || path.ends_with(".css") ||
        path.ends_with(".svg") || path.ends_with(".png") || path.ends_with(".jpg") || path.ends_with(".woff2"))) return std::nullopt;
  return std::string(path);
}

inline bool IsAllowedMethod(std::string_view method) {
  return method == "app.info" || method == "app.openLicenses" || method == "app.openLogs" || method == "app.relaunchElevated" || method == "window.hide" ||
         method == "window.show" || method == "window.minimize" || method == "window.toggleMaximize" ||
         method == "window.close" || method == "window.resolveClose" || method == "app.quit" || method == "library.list" ||
         method == "window.opacity" || method == "window.layout" ||
         method == "library.scanSteam" || method == "library.pickManual" || method == "library.import" ||
         method == "library.pickSteam" || method == "library.steamStatus" || method == "library.refreshSteam" ||
         method == "library.pin" || method == "library.rename" || method == "library.directory" ||
         method == "library.open" || method == "library.remove" || method == "library.get" ||
         method == "settings.get" || method == "settings.set" ||
         method == "browser.open" || method == "browser.bounds" || method == "browser.action" ||
         method == "browser.status" || method == "overlay.status" || method == "overlay.mode" ||
         method == "data.read" || method == "data.write" || method == "credentials.status" ||
         method == "records.list" || method == "records.save" || method == "records.remove" ||
         method == "credentials.save" || method == "credentials.remove" ||
         method == "models.providers" || method == "models.list" || method == "models.save" ||
         method == "models.remove" || method == "models.setDefault" || method == "models.test" ||
         method == "ai.conversations" || method == "ai.turns" || method == "ai.create" ||
         method == "ai.rename" || method == "ai.selectModel" || method == "ai.send" ||
         method == "ai.retry" || method == "ai.stop" || method == "ai.deleteConversation" ||
         method == "ai.openSource" || method == "ai.captureScreen" || method == "ai.stageImage" ||
         method == "ai.cropDraft" || method == "ai.discardDraft" || method == "ai.restoreTurnAttachments" ||
         method == "session.status" || method == "session.current" || method == "session.page" ||
         method == "session.correct" || method == "session.candidate" || method == "session.bind" ||
         method == "session.cancel" ||
         method == "update.status" || method == "update.check" || method == "update.install";
}

inline bool IsCloseResponseAction(std::string_view action) {
  return action == "cancel" || action == "hide" || action == "quit";
}

inline std::optional<std::string> SteamAssetPath(std::string_view app_id, std::string format, std::string_view file) {
  if (app_id.empty() || app_id.find_first_not_of("0123456789") != app_id.npos || file.empty()) return std::nullopt;
  constexpr std::string_view token = "${FILENAME}";
  const auto at = format.find(token);
  if (at == format.npos || format.find(token, at + token.size()) != format.npos) return std::nullopt;
  format.replace(at, token.size(), file);
  if (!format.starts_with("steam/apps/" + std::string(app_id) + "/") || format.size() > 2000 ||
      format.find("..") != format.npos || format.find("//") != format.npos) return std::nullopt;
  for (const unsigned char c : format) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
      (c >= '0' && c <= '9') || c == '/' || c == '.' || c == '_' || c == '-' || c == '?' || c == '=' || c == '&')) return std::nullopt;
  return "/store_item_assets/" + format;
}

inline bool IsDataKey(std::string_view key) {
  if (key.empty() || key.size() > 64) return false;
  for (const unsigned char c : key) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
  }
  return true;
}

inline bool IsModelProvider(std::string_view provider) {
  return provider == "deepseek" || provider == "glm" || provider == "qwen" || provider == "doubao";
}

inline bool IsSearchSource(std::string_view source) {
  return source == "baidu" || source == "bing" || source == "google" ||
         source == "bilibili" || source == "youtube" || source == "xiaoheihe";
}

inline bool IsModelVerifyStatus(std::string_view status) {
  return status == "unverified" || status == "verified" || status == "no_web_search" || status == "failed";
}

inline bool IsValidModelBaseUrl(std::string_view url, bool allow_loopback_http = false) {
  if (url.empty() || url.size() > 512) return false;
  for (const unsigned char c : url) {
    if (c <= 0x20 || c >= 0x7F) return false;
  }
  std::string_view rest;
  bool is_http = false;
  if (url.starts_with("https://")) {
    rest = url.substr(8);
  } else if (allow_loopback_http && url.starts_with("http://")) {
    rest = url.substr(7);
    is_http = true;
  } else {
    return false;
  }
  if (rest.empty() || rest.find('?') != rest.npos || rest.find('#') != rest.npos || rest.find('\\') != rest.npos) return false;
  const auto slash = rest.find('/');
  const auto authority = slash == rest.npos ? rest : rest.substr(0, slash);
  const auto path = slash == rest.npos ? std::string_view{} : rest.substr(slash);
  if (authority.empty() || authority.find('@') != authority.npos) return false;
  std::string_view host = authority;
  if (const auto colon = authority.rfind(':'); colon != authority.npos) {
    host = authority.substr(0, colon);
    const auto port_text = authority.substr(colon + 1);
    if (port_text.empty() || port_text.size() > 5 || port_text.find_first_not_of("0123456789") != port_text.npos) return false;
    unsigned port = 0;
    for (const char c : port_text) port = port * 10 + static_cast<unsigned>(c - '0');
    if (port == 0 || port > 65535) return false;
  }
  if (host.empty() || host.front() == '.' || host.back() == '.' || host.find("..") != host.npos) return false;
  for (const unsigned char c : host) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '-' || c == '.')) return false;
  }
  if (is_http && host != "127.0.0.1") return false;
  if (path.find("..") != path.npos || path.find("//") != path.npos) return false;
  return true;
}

inline std::string NormalizeModelBaseUrl(std::string_view url) {
  std::string result(url);
  while (result.size() > 8 && result.back() == '/') result.pop_back();
  return result;
}
}  // namespace gamemate
