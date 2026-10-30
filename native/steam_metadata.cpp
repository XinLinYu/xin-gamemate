#include "steam_metadata.h"

#include <winhttp.h>
#include <algorithm>
#include <chrono>
#include <climits>
#include <map>
#include <set>
#include <stdexcept>
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "policy.h"
#include "runtime.h"

namespace gamemate {
namespace {
struct HttpHandle {
  HINTERNET value;
  ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};
using Clock = std::chrono::steady_clock;
std::string Get(HINTERNET session, const wchar_t* host, const std::string& path, size_t limit,
                const std::atomic<bool>& cancelled, Clock::time_point deadline) {
  if (cancelled.load() || Clock::now() >= deadline) throw std::runtime_error("Steam metadata cancelled or timed out");
  HttpHandle connection{WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
  const std::wstring resource(path.begin(), path.end());
  HttpHandle request{connection.value ? WinHttpOpenRequest(connection.value, L"GET", resource.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr};
  DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
  if (!request.value || !WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
      !WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.value, nullptr)) { Log("library.metadata_network_failed", GetLastError()); throw std::runtime_error("Steam metadata unavailable"); }
  DWORD status = 0, bytes = sizeof(status);
  if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes, WINHTTP_NO_HEADER_INDEX) || status != 200) {
    Log("library.metadata_http_failed", status); throw std::runtime_error("Steam metadata response failed");
  }
  std::string body; char buffer[16384];
  while (!cancelled.load() && Clock::now() < deadline) {
    DWORD read = 0;
    if (!WinHttpReadData(request.value, buffer, sizeof(buffer), &read)) { Log("library.metadata_read_failed", GetLastError()); throw std::runtime_error("Steam metadata read failed"); }
    if (!read) return body;
    if (body.size() + read > limit) throw std::runtime_error("Steam metadata exceeds size limit");
    body.append(buffer, read);
  }
  throw std::runtime_error("Steam metadata cancelled or timed out");
}
std::string Jpeg(const std::string& bytes) {
  auto image = CefImage::CreateImage();
  if (!(image->AddJPEG(1, bytes.data(), bytes.size()) || image->AddPNG(1, bytes.data(), bytes.size())) ||
      image->GetWidth() < 100 || image->GetHeight() <= image->GetWidth() || image->GetWidth() > 2400 || image->GetHeight() > 3600) throw std::runtime_error("Steam cover is not a portrait image");
  int width = 0, height = 0;
  const auto encoded = image->GetAsJPEG(1, 92, width, height);
  if (!encoded) throw std::runtime_error("Steam cover could not be decoded");
  std::string result(encoded->GetSize(), '\0'); encoded->GetData(result.data(), result.size(), 0); return result;
}
}

bool RefreshSteamMetadata(GameLibrary& library, const std::atomic<bool>& cancelled) {
  const auto targets = library.MetadataTargets();
  if (targets.empty() || cancelled.load()) return true;
  const auto agent = CefString("XinGameMate/" + std::string(kVersion)).ToWString();
  HttpHandle session{WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
  if (!session.value || !WinHttpSetTimeouts(session.value, 2000, 3000, 3000, 3000)) { Log("library.metadata_session_failed", GetLastError()); return false; }
  const auto deadline = Clock::now() + std::chrono::seconds(45);
  bool complete = true;
  for (size_t offset = 0; offset < targets.size() && !cancelled.load(); offset += 50) {
    if (Clock::now() >= deadline) return false;
    std::map<int, std::vector<GameEntry>> requested;
    auto ids = CefListValue::Create();
    for (size_t index = offset; index < targets.size() && index < offset + 50; ++index) {
      const auto& entry = targets[index];
      constexpr std::string_view prefix = "steam://run/";
      if (!entry.launch.starts_with(prefix)) continue;
      const auto text = entry.launch.substr(prefix.size());
      if (text.empty() || text.size() > 10 || text.find_first_not_of("0123456789") != text.npos) continue;
      const auto app_id = std::stoll(text);
      if (app_id <= 0 || app_id > INT_MAX) continue;
      auto id = CefDictionaryValue::Create(); id->SetInt("appid", static_cast<int>(app_id));
      ids->SetDictionary(ids->GetSize(), id); requested[static_cast<int>(app_id)].push_back(entry);
    }
    if (requested.empty()) continue;
    auto input = CefDictionaryValue::Create(), context = CefDictionaryValue::Create(), data = CefDictionaryValue::Create();
    context->SetString("language", "schinese"); context->SetString("country_code", "CN"); data->SetBool("include_assets", true);
    input->SetList("ids", ids); input->SetDictionary("context", context); input->SetDictionary("data_request", data);
    auto value = CefValue::Create(); value->SetDictionary(input);
    try {
      const auto body = Get(session.value, L"api.steampowered.com", "/IStoreBrowseService/GetItems/v1/?input_json=" + CefURIEncode(CefWriteJSON(value, JSON_WRITER_DEFAULT), true).ToString(), 4 * 1024 * 1024, cancelled, deadline);
      const auto parsed = CefParseJSON(body, JSON_PARSER_RFC);
      const auto root = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
      const auto response = root ? root->GetDictionary("response") : nullptr;
      const auto items = response ? response->GetList("store_items") : nullptr;
      if (!items) { Log("library.metadata_format_failed"); return false; }
      std::set<int> received;
      for (size_t index = 0; index < items->GetSize() && !cancelled.load(); ++index) {
        if (Clock::now() >= deadline) return false;
        const auto item = items->GetDictionary(index);
        if (!item || item->GetInt("success") != 1 || !requested.contains(item->GetInt("appid"))) { complete = false; continue; }
        const int app_id = item->GetInt("appid"); received.insert(app_id);
        const auto name = item->GetString("name").ToString();
        const auto assets = item->GetDictionary("assets");
        std::string jpeg;
        const bool missing_cover = std::any_of(requested[app_id].begin(), requested[app_id].end(), [](const GameEntry& entry) { return entry.cover.empty(); });
        if (missing_cover && assets) {
          auto file = assets->GetString("library_capsule_2x").ToString();
          if (file.empty()) file = assets->GetString("library_capsule").ToString();
          const auto path = SteamAssetPath(std::to_string(app_id), assets->GetString("asset_url_format").ToString(), file);
          if (path) {
            try { jpeg = Jpeg(Get(session.value, L"shared.fastly.steamstatic.com", *path, 12 * 1024 * 1024, cancelled, deadline)); }
            catch (const std::exception&) { Log("library.metadata_cover_failed", app_id); complete = false; }
          }
        }
        for (const auto& entry : requested[app_id]) if (!cancelled.load()) {
          try { library.ApplySteamMetadata(entry.id, name, entry.cover.empty() ? jpeg : ""); }
          catch (const std::exception&) { Log("library.metadata_save_failed"); complete = false; }
        }
      }
      if (received.size() != requested.size()) complete = false;
    } catch (const std::exception&) { return false; }
  }
  return complete;
}
}
