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
#include "ai_attachments.h"
#include "ai_models.h"
#include "ai_chat.h"
#include "frameless_dialog.h"
#include "overlay_session.h"
#include "vulkan_integration.h"
#include "web_client.h"
#include "app_updater.h"
#include "compatibility.h"
#include "process_privilege.h"

namespace gamemate {
namespace {
struct StaleCompanionLayout : std::runtime_error {
  StaleCompanionLayout() : std::runtime_error("伴侣窗口尺寸已变化。") {}
};

CefMessageRouterConfig RouterConfig() {
  CefMessageRouterConfig config;
  config.js_query_function = "gamemateQuery";
  config.js_cancel_function = "gamemateQueryCancel";
  return config;
}

class MemoryReadHandler final : public CefReadHandler {
 public:
  explicit MemoryReadHandler(std::vector<uint8_t> data) : data_(std::move(data)) {}
  size_t Read(void* ptr, size_t size, size_t n) override {
    if (!ptr || size == 0 || n == 0 || offset_ >= data_.size()) return 0;
    const size_t avail_items = (data_.size() - offset_) / size;
    const size_t count = std::min(n, avail_items);
    if (count > 0) {
      std::memcpy(ptr, data_.data() + offset_, count * size);
      offset_ += count * size;
    }
    return count;
  }
  int Seek(int64_t offset, int whence) override {
    int64_t next = 0;
    if (whence == SEEK_SET) next = offset;
    else if (whence == SEEK_CUR) next = static_cast<int64_t>(offset_) + offset;
    else if (whence == SEEK_END) next = static_cast<int64_t>(data_.size()) + offset;
    else return -1;
    if (next < 0 || next > static_cast<int64_t>(data_.size())) return -1;
    offset_ = static_cast<size_t>(next);
    return 0;
  }
  int64_t Tell() override { return static_cast<int64_t>(offset_); }
  int Eof() override { return offset_ >= data_.size() ? 1 : 0; }
  bool MayBlock() override { return false; }

 private:
  std::vector<uint8_t> data_;
  size_t offset_ = 0;
  IMPLEMENT_REFCOUNTING(MemoryReadHandler);
};

class AssetFactory final : public CefSchemeHandlerFactory {
 public:
  AssetFactory(std::filesystem::path root, std::filesystem::path covers,
               std::filesystem::path attachments, std::shared_ptr<DraftAttachmentStore> drafts)
      : root_(std::move(root)), covers_(std::move(covers)),
        attachments_(std::move(attachments)), drafts_(std::move(drafts)) {}
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                                       const CefString&, CefRefPtr<CefRequest> request) override {
    CEF_REQUIRE_IO_THREAD();
    const auto relative = AssetPath(request->GetURL().ToString());
    if (!relative || request->GetMethod() != "GET") return nullptr;
    CefResponse::HeaderMap headers{
      {"Content-Security-Policy", "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; font-src 'self'; connect-src 'none'; object-src 'none'; frame-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"},
      {"X-Content-Type-Options", "nosniff"},
      {"Referrer-Policy", "no-referrer"},
      {"Cache-Control", "no-store"},
    };
    if (relative->starts_with("assets/ai-drafts/")) {
      if (!drafts_) return nullptr;
      const auto suffix = relative->substr(17);
      if (suffix.size() != 40 || !IsEntryId(suffix.substr(0, 36)) || !suffix.ends_with(".jpg")) return nullptr;
      const auto draft = drafts_->Get(suffix.substr(0, 36));
      if (!draft || draft->image.jpeg.empty()) return nullptr;
      auto stream = CefStreamReader::CreateForHandler(new MemoryReadHandler(draft->image.jpeg));
      return stream ? new CefStreamResourceHandler(200, "OK", "image/jpeg", headers, stream) : nullptr;
    }
    std::error_code error;
    const bool cover = relative->starts_with("assets/covers/");
    const bool attachment = relative->starts_with("assets/ai-attachments/");
    std::string suffix;
    std::filesystem::path base_dir;
    if (cover) {
      suffix = relative->substr(14);
      if (suffix.size() != 40 || !IsEntryId(suffix.substr(0, 36)) || !(suffix.ends_with(".jpg") || suffix.ends_with(".png"))) return nullptr;
      base_dir = covers_;
    } else if (attachment) {
      suffix = relative->substr(22);
      if (suffix.size() != 77 || suffix[36] != '/' ||
          !IsEntryId(suffix.substr(0, 36)) || !IsEntryId(suffix.substr(37, 36)) || !suffix.ends_with(".jpg")) return nullptr;
      base_dir = attachments_;
    } else {
      suffix = *relative;
      base_dir = root_;
    }
    const auto base = std::filesystem::canonical(base_dir, error);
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
    return new CefStreamResourceHandler(200, "OK", mime, headers, stream);
  }
 private:
  const std::filesystem::path root_;
  const std::filesystem::path covers_;
  const std::filesystem::path attachments_;
  std::shared_ptr<DraftAttachmentStore> drafts_;
  IMPLEMENT_REFCOUNTING(AssetFactory);
};

CefRefPtr<CefDictionaryValue> EntryJson(const GameEntry& entry, LocalData* data = nullptr) {
  auto result = CefDictionaryValue::Create();
  result->SetString("id", entry.id);
  result->SetString("name", entry.name);
  result->SetString("source", entry.source);
  result->SetString("cover", entry.cover.empty() ? "" : "/assets/covers/" + entry.cover + "?v=" + entry.metadata_at);
  result->SetBool("imported", entry.imported);
  result->SetBool("pinned", entry.pin_order > 0);
  // Observed per-entry local compatibility verdict (defaults to "unverified" until observed).
  std::string compat_status = "unverified";
  if (entry.imported && data) {
    try {
      compat_status = ResolveCompatibility(data->ReadEntry(entry.id, kCompatibilityDataKey), kVersion).status;
    } catch (...) {}
  }
  result->SetString("compatibility", compat_status);
  return result;
}

std::string EntriesJson(const std::vector<GameEntry>& entries, LocalData* data = nullptr) {
  auto list = CefListValue::Create();
  for (size_t index = 0; index < entries.size(); ++index) list->SetDictionary(index, EntryJson(entries[index], data));
  auto value = CefValue::Create();
  value->SetList(list);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

CefRefPtr<CefDictionaryValue> ModelConfigJson(const ModelConfig& config, const std::string& default_id) {
  auto item = CefDictionaryValue::Create();
  item->SetString("id", config.id);
  item->SetString("name", config.name);
  item->SetString("provider", config.provider);
  item->SetString("model", config.model);
  item->SetString("baseUrl", config.base_url);
  item->SetInt("contextWindow", config.context_window);
  item->SetInt("outputReserve", config.output_reserve);
  item->SetString("verifyStatus", config.verify_status);
  item->SetString("verifyMessage", config.verify_message);
  item->SetString("verifiedAt", config.verified_at);
  item->SetBool("hasCredential", config.has_credential);
  item->SetBool("isDefault", !default_id.empty() && config.id == default_id);
  item->SetBool("customBaseUrl", !IsOfficialProviderBaseUrl(config.provider, config.base_url));
  return item;
}

std::string ModelsListJson(LocalData& data) {
  const auto default_id = data.DefaultModelConfigId();
  const auto items = data.ListModelConfigs();
  auto list = CefListValue::Create();
  for (size_t index = 0; index < items.size(); ++index) list->SetDictionary(index, ModelConfigJson(items[index], default_id));
  auto root = CefDictionaryValue::Create();
  root->SetString("defaultId", default_id);
  root->SetList("items", list);
  auto value = CefValue::Create();
  value->SetDictionary(root);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

std::string ProvidersCatalogJson() {
  const auto& catalog = ProviderCatalog();
  auto providers = CefListValue::Create();
  for (size_t i = 0; i < catalog.size(); ++i) {
    const auto& spec = catalog[i];
    auto item = CefDictionaryValue::Create();
    item->SetString("id", spec.id);
    item->SetString("label", spec.label);
    item->SetString("defaultBaseUrl", spec.default_base_url);
    item->SetString("modelPlaceholder", spec.model_placeholder);
    item->SetString("baseUrlHint", spec.base_url_hint);
    item->SetString("webSearchNote", spec.web_search_note);
    auto regions = CefListValue::Create();
    for (size_t r = 0; r < spec.regions.size(); ++r) {
      auto region = CefDictionaryValue::Create();
      region->SetString("id", spec.regions[r].id);
      region->SetString("label", spec.regions[r].label);
      region->SetString("baseUrl", spec.regions[r].base_url);
      regions->SetDictionary(r, region);
    }
    item->SetList("regions", regions);
    auto models = CefListValue::Create();
    for (size_t m = 0; m < spec.recommended_models.size(); ++m) {
      auto preset = CefDictionaryValue::Create();
      preset->SetString("id", spec.recommended_models[m].id);
      preset->SetString("label", spec.recommended_models[m].label);
      preset->SetInt("contextWindow", spec.recommended_models[m].context_window);
      preset->SetInt("outputReserve", spec.recommended_models[m].output_reserve);
      preset->SetString("note", spec.recommended_models[m].note);
      models->SetDictionary(m, preset);
    }
    item->SetList("recommendedModels", models);
    providers->SetDictionary(i, item);
  }
  auto value = CefValue::Create();
  value->SetList(providers);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

CefRefPtr<CefDictionaryValue> AiConversationJson(const AiConversation& conv, bool generating) {
  auto item = CefDictionaryValue::Create();
  item->SetString("id", conv.id);
  item->SetString("gameId", conv.game_id);
  item->SetString("title", conv.title);
  item->SetString("modelConfigId", conv.model_config_id);
  item->SetBool("hasSummary", !conv.summary.empty());
  item->SetString("summaryThroughTurnId", conv.summary_through_turn_id);
  item->SetString("createdAt", conv.created_at);
  item->SetString("updatedAt", conv.updated_at);
  item->SetInt("turnCount", conv.turn_count);
  item->SetBool("generating", generating);
  return item;
}

CefRefPtr<CefDictionaryValue> DraftAttachmentJson(const DraftAttachment& draft, const std::string& source = "") {
  auto item = CefDictionaryValue::Create();
  item->SetString("draftId", draft.id);
  item->SetString("url", "/assets/ai-drafts/" + draft.id + ".jpg");
  item->SetInt("width", draft.image.width);
  item->SetInt("height", draft.image.height);
  item->SetInt("bytes", static_cast<int>(draft.image.jpeg.size()));
  if (!source.empty()) item->SetString("source", source);
  return item;
}

CefRefPtr<CefDictionaryValue> AiTurnJson(const AiTurn& turn) {
  auto item = CefDictionaryValue::Create();
  item->SetString("id", turn.id);
  item->SetString("conversationId", turn.conversation_id);
  item->SetString("gameId", turn.game_id);
  item->SetString("question", turn.question);
  item->SetString("answer", turn.answer);
  item->SetString("reasoning", turn.reasoning);
  auto sources = CefListValue::Create();
  if (!turn.sources_json.empty()) {
    const auto parsed = CefParseJSON(turn.sources_json, JSON_PARSER_RFC);
    if (parsed && parsed->GetType() == VTYPE_LIST) sources = parsed->GetList()->Copy();
  }
  item->SetList("sources", sources);
  auto attachments = CefListValue::Create();
  const auto metas = ParseAttachmentsJson(turn.attachments_json);
  for (size_t i = 0; i < metas.size(); ++i) {
    auto att = CefDictionaryValue::Create();
    att->SetString("id", metas[i].id);
    att->SetString("url", "/assets/ai-attachments/" + turn.game_id + "/" + metas[i].file);
    att->SetInt("width", metas[i].width);
    att->SetInt("height", metas[i].height);
    att->SetInt("bytes", metas[i].bytes);
    attachments->SetDictionary(i, att);
  }
  item->SetList("attachments", attachments);
  item->SetBool("skippedHistoryImages", turn.skipped_history_images);
  item->SetString("status", turn.status);
  item->SetString("stage", turn.stage);
  item->SetString("errorCode", turn.error_code);
  item->SetString("errorMessage", turn.error_message);
  item->SetString("provider", turn.provider);
  item->SetString("model", turn.model);
  item->SetString("modelName", turn.model_name);
  item->SetString("createdAt", turn.created_at);
  item->SetString("updatedAt", turn.updated_at);
  return item;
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
      const auto key = params->GetString("key").ToString();
      if (!IsEntryId(id) || params->GetType("key") != VTYPE_STRING || !IsDataKey(key) ||
          key.starts_with("recognition.") || key.starts_with("compatibility.") || key == "window.settings" || key == kGuideSessionKey) return false;
      if (method == "data.read") return params->GetSize() == 2;
      return params->GetSize() == 3 && params->GetType("value") == VTYPE_STRING && params->GetString("value").ToString().size() <= 49152;
    }
    if (!IsDataKey(id) || id.starts_with("model.")) return false;
    if (method != "credentials.save") return params->GetSize() == 1;
    return params->GetSize() == 2 && params->GetType("secret") == VTYPE_STRING && !params->GetString("secret").empty() && params->GetString("secret").ToString().size() <= 16384;
  }
  if (method.starts_with("models.")) {
    if (method == "models.providers" || method == "models.list") return request->GetSize() == 2;
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    if (method == "models.remove" || method == "models.test") {
      return params->GetSize() == 1 && params->GetType("id") == VTYPE_STRING && IsEntryId(params->GetString("id").ToString());
    }
    if (method == "models.setDefault") {
      if (params->GetSize() != 1 || params->GetType("id") != VTYPE_STRING) return false;
      const auto id = params->GetString("id").ToString();
      return id.empty() || IsEntryId(id);
    }
    if (method == "models.save") {
      size_t expected = 6;
      if (params->GetType("name") != VTYPE_STRING || params->GetType("provider") != VTYPE_STRING ||
          params->GetType("model") != VTYPE_STRING || params->GetType("baseUrl") != VTYPE_STRING ||
          params->GetType("contextWindow") != VTYPE_INT || params->GetType("outputReserve") != VTYPE_INT) return false;
      if (!IsModelProvider(params->GetString("provider").ToString())) return false;
      if (params->GetString("name").ToString().size() > 160 || params->GetString("model").ToString().size() > 240 ||
          params->GetString("baseUrl").ToString().size() > 512) return false;
      if (params->HasKey("id")) {
        ++expected;
        if (params->GetType("id") != VTYPE_STRING) return false;
        const auto id = params->GetString("id").ToString();
        if (!id.empty() && !IsEntryId(id)) return false;
      }
      if (params->HasKey("secret")) {
        ++expected;
        if (params->GetType("secret") != VTYPE_STRING || params->GetString("secret").ToString().size() > 16384) return false;
      }
      if (params->HasKey("setDefault")) {
        ++expected;
        if (params->GetType("setDefault") != VTYPE_BOOL) return false;
      }
      return params->GetSize() == expected;
    }
    return false;
  }
  if (method.starts_with("ai.")) {
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    if (params->GetType("gameId") != VTYPE_STRING || !IsEntryId(params->GetString("gameId").ToString())) return false;
    if (method == "ai.conversations") return params->GetSize() == 1;
    if (method == "ai.turns" || method == "ai.stop" || method == "ai.deleteConversation") {
      return params->GetSize() == 2 && params->GetType("conversationId") == VTYPE_STRING &&
          IsEntryId(params->GetString("conversationId").ToString());
    }
    if (method == "ai.create") {
      size_t expected = 1;
      if (params->HasKey("title")) {
        ++expected;
        if (params->GetType("title") != VTYPE_STRING || params->GetString("title").ToString().size() > 240) return false;
      }
      if (params->HasKey("modelConfigId")) {
        ++expected;
        if (params->GetType("modelConfigId") != VTYPE_STRING) return false;
        const auto mid = params->GetString("modelConfigId").ToString();
        if (!mid.empty() && !IsEntryId(mid)) return false;
      }
      return params->GetSize() == expected;
    }
    if (method == "ai.rename") {
      return params->GetSize() == 3 && params->GetType("conversationId") == VTYPE_STRING &&
          IsEntryId(params->GetString("conversationId").ToString()) &&
          params->GetType("title") == VTYPE_STRING && params->GetString("title").ToString().size() <= 240;
    }
    if (method == "ai.selectModel") {
      if (params->GetSize() != 3 || params->GetType("conversationId") != VTYPE_STRING ||
          !IsEntryId(params->GetString("conversationId").ToString()) ||
          params->GetType("modelConfigId") != VTYPE_STRING) return false;
      const auto mid = params->GetString("modelConfigId").ToString();
      return mid.empty() || IsEntryId(mid);
    }
    if (method == "ai.send") {
      size_t expected = 2;
      if (params->GetType("question") != VTYPE_STRING) return false;
      const auto q = params->GetString("question").ToString();
      if (q.size() > 16000) return false;
      size_t draft_count = 0;
      if (params->HasKey("draftIds")) {
        ++expected;
        if (params->GetType("draftIds") != VTYPE_LIST) return false;
        const auto ids = params->GetList("draftIds");
        if (ids->GetSize() > static_cast<size_t>(kMaxTurnAttachments)) return false;
        draft_count = ids->GetSize();
        for (size_t i = 0; i < draft_count; ++i) {
          if (ids->GetType(i) != VTYPE_STRING || !IsEntryId(ids->GetString(i).ToString())) return false;
        }
      }
      if (q.empty() && draft_count == 0) return false;
      if (params->HasKey("conversationId")) {
        ++expected;
        if (params->GetType("conversationId") != VTYPE_STRING) return false;
        const auto cid = params->GetString("conversationId").ToString();
        if (!cid.empty() && !IsEntryId(cid)) return false;
      }
      if (params->HasKey("modelConfigId")) {
        ++expected;
        if (params->GetType("modelConfigId") != VTYPE_STRING) return false;
        const auto mid = params->GetString("modelConfigId").ToString();
        if (!mid.empty() && !IsEntryId(mid)) return false;
      }
      return params->GetSize() == expected;
    }
    if (method == "ai.captureScreen") {
      return params->GetSize() == 1;
    }
    if (method == "ai.stageImage") {
      if (params->GetSize() != 2 || params->GetType("dataBase64") != VTYPE_STRING) return false;
      const auto b64 = params->GetString("dataBase64").ToString();
      return !b64.empty() && b64.size() <= 16 * 1024 * 1024;
    }
    if (method == "ai.cropDraft") {
      if (params->GetSize() != 6 || params->GetType("draftId") != VTYPE_STRING ||
          !IsEntryId(params->GetString("draftId").ToString())) return false;
      for (const auto* key : {"x", "y", "width", "height"}) {
        if (params->GetType(key) != VTYPE_INT) return false;
      }
      return params->GetInt("x") >= 0 && params->GetInt("y") >= 0 &&
             params->GetInt("width") >= kMinCropDimension && params->GetInt("height") >= kMinCropDimension &&
             params->GetInt("width") <= 16384 && params->GetInt("height") <= 16384;
    }
    if (method == "ai.discardDraft") {
      return params->GetSize() == 2 && params->GetType("draftId") == VTYPE_STRING &&
             IsEntryId(params->GetString("draftId").ToString());
    }
    if (method == "ai.restoreTurnAttachments") {
      return params->GetSize() == 3 &&
             params->GetType("conversationId") == VTYPE_STRING && IsEntryId(params->GetString("conversationId").ToString()) &&
             params->GetType("turnId") == VTYPE_STRING && IsEntryId(params->GetString("turnId").ToString());
    }
    if (method == "ai.retry") {
      size_t expected = 3;
      if (params->GetType("conversationId") != VTYPE_STRING || !IsEntryId(params->GetString("conversationId").ToString()) ||
          params->GetType("turnId") != VTYPE_STRING || !IsEntryId(params->GetString("turnId").ToString())) return false;
      if (params->HasKey("modelConfigId")) {
        ++expected;
        if (params->GetType("modelConfigId") != VTYPE_STRING) return false;
        const auto mid = params->GetString("modelConfigId").ToString();
        if (!mid.empty() && !IsEntryId(mid)) return false;
      }
      if (params->HasKey("forceWebSearch")) {
        ++expected;
        if (params->GetType("forceWebSearch") != VTYPE_BOOL) return false;
      }
      return params->GetSize() == expected;
    }
    if (method == "ai.openSource") {
      if (params->GetSize() != 2 || params->GetType("url") != VTYPE_STRING) return false;
      const auto url = params->GetString("url").ToString();
      return !url.empty() && url.size() <= 2048 && IsWebUrl(url);
    }
    return false;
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
  if (method.starts_with("browser.") || method == "overlay.mode" || method == "window.layout") {
    if (method == "browser.status" && request->GetSize() == 2) return true;
    if (request->GetSize() != 3 || request->GetType("params") != VTYPE_DICTIONARY) return false;
    const auto params = request->GetDictionary("params");
    const bool bound = method.starts_with("browser.") && params->HasKey("entryId");
    if (bound && (params->GetType("entryId") != VTYPE_STRING || !IsEntryId(params->GetString("entryId").ToString()))) return false;
    const auto count = params->GetSize() - (bound ? 1 : 0);
    if (method == "browser.status") return count == 0;
    if (method == "browser.open") return count == 2 && params->GetType("source") == VTYPE_STRING && params->GetType("query") == VTYPE_STRING &&
        !SearchUrl(params->GetString("source").ToString(), "").empty() && !params->GetString("query").empty() && params->GetString("query").length() <= 1000;
    if (method == "browser.action") {
      if (params->GetType("action") != VTYPE_STRING) return false;
      const auto action = params->GetString("action").ToString();
      if (action == "select" || (action == "close" && count == 2)) {
        return bound && count == 2 && params->GetType("tabId") == VTYPE_INT && params->GetInt("tabId") > 0;
      }
      if (action == "zoomSet") {
        return count == 2 && params->GetType("percent") == VTYPE_INT &&
            params->GetInt("percent") >= kMinGuideZoomPercent && params->GetInt("percent") <= kMaxGuideZoomPercent;
      }
      return count == 1 && (action == "back" || action == "forward" || action == "reload" ||
          action == "close" || action == "show" || action == "hide" || action == "retry" ||
          action == "zoomIn" || action == "zoomOut" || action == "zoomReset" ||
          action == "toggleViewMode");
    }
    if (method == "overlay.mode") return count == 1 && params->GetType("interactive") == VTYPE_BOOL;
    if (count != 4) return false;
    const int max_coord = std::max(overlay::kMaxWidth, overlay::kMaxHeight);
    for (const auto* key : {"x", "y", "width", "height"}) if (params->GetType(key) != VTYPE_INT || params->GetInt(key) < 0 || params->GetInt(key) > max_coord) return false;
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
    const bool large_image_upload = json.size() > 65536 && json.size() <= 16 * 1024 * 1024 + 4096 &&
                                    json.find("\"ai.stageImage\"") != std::string::npos;
    const auto request_value = (json.size() <= 65536 || large_image_upload) ? CefParseJSON(json, JSON_PARSER_RFC) : nullptr;
    const auto dictionary = request_value && request_value->GetType() == VTYPE_DICTIONARY ? request_value->GetDictionary() : nullptr;
    if (!dictionary || dictionary->GetType("version") != VTYPE_INT ||
        dictionary->GetInt("version") != 1 || dictionary->GetType("method") != VTYPE_STRING ||
        (large_image_upload && dictionary->GetString("method").ToString() != "ai.stageImage") ||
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
    if (owner_.surface() && (method == "models.save" || method == "models.remove" || method == "models.setDefault" || method == "models.test")) {
      Log("bridge.denied_models_context"); callback->Failure(403, "请从主界面管理大模型配置。"); return true;
    }
    if (owner_.surface() && (method == "app.openLicenses" || method == "app.openLogs" || method == "app.relaunchElevated")) {
      Log("bridge.denied_about_context"); callback->Failure(403, "请从主界面执行此系统操作。"); return true;
    }
    if (owner_.surface() && method.starts_with("update.")) {
      Log("bridge.denied_update_context"); callback->Failure(403, "请从主界面检查或安装软件更新。"); return true;
    }
    if (!owner_.surface() && (method == "ai.create" || method == "ai.rename" || method == "ai.selectModel" ||
        method == "ai.send" || method == "ai.retry" || method == "ai.stop" || method == "ai.openSource" ||
        method == "ai.captureScreen" || method == "ai.stageImage" || method == "ai.cropDraft" ||
        method == "ai.discardDraft" || method == "ai.restoreTurnAttachments")) {
      Log("bridge.denied_ai_context"); callback->Failure(403, "请从游戏内伴侣窗口发起或管理 AI 问答。"); return true;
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
      result->SetBool("elevated", IsCurrentProcessElevated());
      auto output = CefValue::Create();
      output->SetDictionary(result);
      callback->Success(CefWriteJSON(output, JSON_WRITER_DEFAULT));
    } else if (method == "app.relaunchElevated") {
      if (IsCurrentProcessElevated()) {
        callback->Success("{\"relaunching\":false,\"alreadyElevated\":true,\"cancelled\":false}");
      } else if (app_.test_mode()) {
        callback->Success("{\"relaunching\":false,\"alreadyElevated\":false,\"cancelled\":true}");
      } else {
        const auto runner = app_.LaunchRunner();
        const DWORD current_pid = GetCurrentProcessId();
        const HWND owner_hwnd = owner_.handle();
        pending_[query_id] = callback;
        callback = nullptr;
        CefRefPtr<ShellClient> self = this;
        if (!runner->PostTask(CefCreateClosureTask(base::BindOnce([](CefRefPtr<ShellClient> self,
            HWND owner_hwnd, DWORD current_pid, int64_t query_id) {
          wchar_t exe[32768]{};
          const DWORD len = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
          bool dispatched = false;
          bool cancelled = false;
          std::string error;
          if (!len || len >= std::size(exe)) {
            error = "无法确定程序路径，请手动右键 Xin GameMate 选择「以管理员身份运行」。";
          } else {
            const std::wstring params = L"--do-not-de-elevate --gamemate-wait-pid=" + std::to_wstring(current_pid);
            SHELLEXECUTEINFOW req{sizeof(req)};
            req.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
            req.hwnd = owner_hwnd;
            req.lpVerb = L"runas";
            req.lpFile = exe;
            req.lpParameters = params.c_str();
            req.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&req)) {
              dispatched = true;
              Log("app.relaunch_elevated_dispatched");
            } else {
              const DWORD code = GetLastError();
              if (code == ERROR_CANCELLED) {
                cancelled = true;
                Log("app.relaunch_elevated_cancelled");
              } else {
                Log("app.relaunch_elevated_failed", static_cast<int>(code));
                error = "无法以管理员身份重启，请检查系统权限设置或手动右键程序选择「以管理员身份运行」。";
              }
            }
          }
          CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id,
              bool dispatched, bool cancelled, std::string error) {
            auto pending = self->pending_.extract(query_id);
            if (!pending.empty()) {
              if (!error.empty()) pending.mapped()->Failure(500, error);
              else {
                auto res = CefDictionaryValue::Create();
                res->SetBool("relaunching", dispatched);
                res->SetBool("alreadyElevated", false);
                res->SetBool("cancelled", cancelled);
                auto val = CefValue::Create();
                val->SetDictionary(res);
                pending.mapped()->Success(CefWriteJSON(val, JSON_WRITER_DEFAULT));
              }
            }
            if (dispatched) self->app_.ScheduleQuitAfterRelaunch();
          }, self, query_id, dispatched, cancelled, std::move(error)));
        }, self, owner_hwnd, current_pid, query_id)))) {
          auto pending = pending_.extract(query_id);
          if (!pending.empty()) pending.mapped()->Failure(500, "无法发起管理员重启，请重试。");
        }
      }
    } else if (method == "app.openLicenses" || method == "app.openLogs") {
      std::error_code ec;
      const auto directory = method == "app.openLicenses" ? (app_.assets_dir().parent_path() / L"licenses") : (app_.data_dir() / L"logs");
      if (method == "app.openLogs") std::filesystem::create_directories(directory, ec);
      if (!std::filesystem::is_directory(directory, ec)) {
        callback->Failure(404, method == "app.openLicenses" ? "未找到开源许可目录，请恢复安装文件或重新安装。" : "未找到日志目录。");
      } else {
        SHELLEXECUTEINFOW open_req{sizeof(open_req)};
        open_req.hwnd = owner_.handle();
        open_req.lpVerb = L"open";
        open_req.lpFile = directory.c_str();
        open_req.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&open_req)) {
          Log(method == "app.openLicenses" ? "app.licenses_open_failed" : "app.logs_open_failed", static_cast<int>(GetLastError()));
          callback->Failure(500, "无法打开目录，请检查系统权限后重试。");
        } else {
          callback->Success("{}");
        }
      }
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
        if (entry) output->SetDictionary(EntryJson(*entry, &library_->data()));
        else output->SetNull();
        if (error.empty()) pending.mapped()->Success(CefWriteJSON(output, JSON_WRITER_DEFAULT));
        else pending.mapped()->Failure(500, error);
      }
    } else if (method == "library.list") {
      callback->Success(EntriesJson(library_->List(), &library_->data()));
    } else if (method == "library.import") {
      const auto params = dictionary->GetDictionary("params");
      const auto values = params->GetList("ids");
      std::vector<std::string> ids;
      for (size_t index = 0; index < values->GetSize(); ++index) ids.push_back(values->GetString(index).ToString());
      callback->Success(EntriesJson(library_->Import(ids, params->HasKey("name") ? params->GetString("name").ToString() : ""), &library_->data()));
      app_.LibraryChanged(); app_.StartMetadata();
    } else if (method == "library.rename" || method == "library.pin") {
      const auto params = dictionary->GetDictionary("params");
      const auto id = params->GetString("id").ToString();
      if (method == "library.rename") library_->Rename(id, params->GetString("name").ToString());
      else library_->Pin(id, params->GetBool("pinned"));
      callback->Success(EntriesJson(library_->List(), &library_->data())); app_.LibraryChanged();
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
      const auto compat = ResolveCompatibility(library_->data().ReadEntry(entry.id, kCompatibilityDataKey), kVersion);
      auto details = EntryJson(entry, &library_->data());
      details->SetString("launchEntry", entry.launch);
      details->SetString("compatibility", compat.status);
      details->SetString("compatibilityReason", compat.reason);
      details->SetString("compatibilityConditions", compat.conditions);
      auto value = CefValue::Create();
      value->SetDictionary(details);
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    } else if (method == "library.remove") {
      const auto id = dictionary->GetDictionary("params")->GetString("id").ToString();
      app_.CancelAiForGame(id);
      library_->Remove(id);
      app_.ForgetCompanion(id);
      app_.RecordsChanged(id, true);
      app_.AiChanged(id, "");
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
    } else if (method.starts_with("models.")) {
      if (method == "models.providers") {
        callback->Success(ProvidersCatalogJson());
      } else if (method == "models.list") {
        callback->Success(ModelsListJson(library_->data()));
      } else if (method == "models.save") {
        const auto params = dictionary->GetDictionary("params");
        ModelConfig input;
        if (params->HasKey("id")) input.id = params->GetString("id").ToString();
        input.name = params->GetString("name").ToString();
        input.provider = params->GetString("provider").ToString();
        input.model = params->GetString("model").ToString();
        input.base_url = params->GetString("baseUrl").ToString();
        input.context_window = params->GetInt("contextWindow");
        input.output_reserve = params->GetInt("outputReserve");
        std::string secret;
        bool has_new_secret = false;
        if (params->HasKey("secret")) {
          secret = params->GetString("secret").ToString();
          params->Remove("secret");
          has_new_secret = !secret.empty();
        }
        struct Wipe { std::string& text; ~Wipe() { if (!text.empty()) SecureZeroMemory(text.data(), text.size()); } } wipe{secret};
        const auto saved = library_->data().SaveModelConfig(
            std::move(input),
            has_new_secret ? std::optional<std::string_view>(secret) : std::nullopt,
            app_.test_mode());
        if (params->HasKey("setDefault") && params->GetBool("setDefault")) {
          library_->data().SetDefaultModelConfigId(saved.id);
        }
        const auto default_id = library_->data().DefaultModelConfigId();
        const auto items = library_->data().ListModelConfigs();
        auto list = CefListValue::Create();
        for (size_t index = 0; index < items.size(); ++index) list->SetDictionary(index, ModelConfigJson(items[index], default_id));
        auto root = CefDictionaryValue::Create();
        root->SetDictionary("saved", ModelConfigJson(saved, default_id));
        root->SetString("defaultId", default_id);
        root->SetList("items", list);
        auto value = CefValue::Create();
        value->SetDictionary(root);
        callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
        app_.ModelsChanged();
      } else if (method == "models.remove") {
        const auto id = dictionary->GetDictionary("params")->GetString("id").ToString();
        library_->data().RemoveModelConfig(id);
        callback->Success(ModelsListJson(library_->data()));
        app_.ModelsChanged();
      } else if (method == "models.setDefault") {
        const auto id = dictionary->GetDictionary("params")->GetString("id").ToString();
        library_->data().SetDefaultModelConfigId(id);
        callback->Success(ModelsListJson(library_->data()));
        app_.ModelsChanged();
      } else if (method == "models.test") {
        const auto id = dictionary->GetDictionary("params")->GetString("id").ToString();
        const auto runner = app_.AiRunner();
        const auto cancelled = std::make_shared<std::atomic<bool>>(false);
        const auto app_cancelled = app_.ai_cancelled();
        const bool allow_loopback = app_.test_mode();
        launches_[query_id] = cancelled;
        pending_[query_id] = callback;
        callback = nullptr;
        CefRefPtr<ShellClient> self = this;
        if (!runner->PostTask(CefCreateClosureTask(base::BindOnce([](CefRefPtr<ShellClient> self,
            std::shared_ptr<GameLibrary> library, int64_t query_id, std::string id,
            std::shared_ptr<std::atomic<bool>> cancelled, std::shared_ptr<std::atomic<bool>> app_cancelled,
            bool allow_loopback) {
          std::string error;
          ModelTestOutcome outcome;
          if (cancelled->load() || app_cancelled->load()) {
            outcome.stale = true;
            outcome.probe = {"failed", "连接测试已取消。", {}};
          } else {
            try {
              outcome = TestSavedModelConfig(library->data(), id, *cancelled, allow_loopback);
            } catch (const std::exception& reason) {
              error = reason.what();
              Log("models.test_failed");
            }
          }
          CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id,
              ModelTestOutcome outcome, std::string error) {
            self->launches_.erase(query_id);
            auto pending = self->pending_.extract(query_id);
            if (pending.empty()) return;
            if (!error.empty()) { pending.mapped()->Failure(500, error); return; }
            if (self->owner_.exiting()) { pending.mapped()->Failure(409, "程序正在退出。"); return; }
            const auto default_id = self->library_->data().DefaultModelConfigId();
            auto root = CefDictionaryValue::Create();
            if (outcome.updated) root->SetDictionary("item", ModelConfigJson(*outcome.updated, default_id));
            else root->SetNull("item");
            root->SetString("status", outcome.probe.status);
            root->SetString("message", outcome.probe.message);
            root->SetInt("sourceCount", static_cast<int>(outcome.probe.sources.size()));
            root->SetBool("stale", outcome.stale);
            auto value = CefValue::Create();
            value->SetDictionary(root);
            pending.mapped()->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
            if (!outcome.stale) self->app_.ModelsChanged();
          }, self, query_id, std::move(outcome), std::move(error)));
        }, self, library_, query_id, id, cancelled, app_cancelled, allow_loopback)))) {
          launches_.erase(query_id);
          auto pending = pending_.extract(query_id);
          if (!pending.empty()) pending.mapped()->Failure(500, "无法启动模型连接测试，请重试。");
        }
      }
    } else if (method == "ai.captureScreen" || method == "ai.stageImage" || method == "ai.cropDraft") {
      const auto params = dictionary->GetDictionary("params");
      const auto game_id = params->GetString("gameId").ToString();
      app_.ValidateCompanionAiTarget(owner_, game_id);
      const auto runner = app_.AiRunner();
      const auto drafts = app_.drafts();
      const HWND fallback_window = method == "ai.captureScreen" ? app_.CaptureTargetWindow() : nullptr;
      const std::string data_b64 = method == "ai.stageImage" ? params->GetString("dataBase64").ToString() : "";
      const std::string draft_id = method == "ai.cropDraft" ? params->GetString("draftId").ToString() : "";
      const int crop_x = method == "ai.cropDraft" ? params->GetInt("x") : 0;
      const int crop_y = method == "ai.cropDraft" ? params->GetInt("y") : 0;
      const int crop_w = method == "ai.cropDraft" ? params->GetInt("width") : 0;
      const int crop_h = method == "ai.cropDraft" ? params->GetInt("height") : 0;
      pending_[query_id] = callback;
      callback = nullptr;
      CefRefPtr<ShellClient> self = this;
      if (!runner->PostTask(CefCreateClosureTask(base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id,
          std::string method, std::string game_id, std::shared_ptr<DraftAttachmentStore> drafts,
          HWND fallback_window, std::string data_b64, std::string draft_id,
          int crop_x, int crop_y, int crop_w, int crop_h) {
        std::string payload_json;
        std::string error;
        try {
          if (!drafts) throw std::runtime_error("截图暂存服务未就绪。");
          DraftAttachment stored;
          std::string source;
          if (method == "ai.captureScreen") {
            auto* overlay = self->app_.overlay();
            if (!overlay) throw std::runtime_error("覆盖层服务未就绪，请稍后重试。");
            auto captured = overlay->CaptureGameFrame(fallback_window);
            source = captured.source;
            stored = drafts->Put(game_id, std::move(captured.image));
          } else if (method == "ai.stageImage") {
            const auto decoded = Base64Decode(data_b64, kMaxUploadInputBytes);
            if (!decoded) throw std::runtime_error("剪贴板图片格式无效或体积超过 12 MB 上限。");
            auto encoded = NormalizeImageBytesToJpeg(*decoded);
            source = "clipboard";
            stored = drafts->Put(game_id, std::move(encoded));
          } else {
            const auto existing = drafts->GetForGame(game_id, draft_id);
            if (!existing) throw std::runtime_error("原截图草稿已失效，请重新截取。");
            auto cropped = CropJpeg(existing->image.jpeg, crop_x, crop_y, crop_w, crop_h);
            source = "crop";
            stored = drafts->Put(game_id, std::move(cropped));
          }
          auto val = CefValue::Create();
          val->SetDictionary(DraftAttachmentJson(stored, source));
          payload_json = CefWriteJSON(val, JSON_WRITER_DEFAULT).ToString();
        } catch (const std::exception& reason) {
          error = reason.what();
          Log("ai.image_op_failed");
        }
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellClient> self, int64_t query_id,
            std::string payload_json, std::string error) {
          auto pending = self->pending_.extract(query_id);
          if (pending.empty()) return;
          if (self->owner_.exiting()) { pending.mapped()->Failure(409, "程序正在退出。"); return; }
          if (!error.empty()) pending.mapped()->Failure(500, error);
          else pending.mapped()->Success(payload_json);
        }, self, query_id, std::move(payload_json), std::move(error)));
      }, self, query_id, method, game_id, drafts, fallback_window, std::move(data_b64), draft_id,
         crop_x, crop_y, crop_w, crop_h)))) {
        auto pending = pending_.extract(query_id);
        if (!pending.empty()) pending.mapped()->Failure(500, "无法启动截图处理任务，请重试。");
      }
    } else if (method.starts_with("ai.")) {
      callback->Success(app_.AiOperation(owner_, method, dictionary->GetDictionary("params")));
    } else if (method == "settings.get") {
      callback->Success(app_.SoftwareSettings());
    } else if (method.starts_with("browser.") || method.starts_with("overlay.") || method == "window.opacity" || method == "window.layout") {
      callback->Success(app_.CompanionOperation(owner_, method, dictionary->GetDictionary("params")));
    } else if (method == "settings.set") {
      const auto params = dictionary->GetDictionary("params");
      app_.SetSoftwareSetting(params->GetString("key").ToString(), params->GetString("value").ToString());
      callback->Success("{}");
    } else if (method == "update.status") {
      callback->Success(app_.UpdateStatusJson());
    } else if (method == "update.check") {
      app_.TriggerUpdateCheck(true);
      callback->Success(app_.UpdateStatusJson());
    } else if (method == "update.install") {
      callback->Success(app_.InstallReadyUpdate());
    }
    } catch (const StaleCompanionLayout& reason) { if (callback) callback->Failure(409, reason.what()); }
    catch (const RecordConflict& reason) { Log("records.conflict"); if (callback) callback->Failure(409, reason.what()); }
    catch (const std::exception& reason) { Log("bridge.operation_failed"); if (callback) callback->Failure(500, reason.what()); }
    return true;
  }
  void OnQueryCanceled(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int64_t query_id) override {
    const auto launch = launches_.find(query_id);
    if (launch != launches_.end()) { launch->second->store(true); launches_.erase(launch); }
    pending_.erase(query_id);
  }
  void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, int status) override {
    // Replacing the initial companion page can cancel a committed navigation.
    if (frame->IsMain() && status != ERR_ABORTED) {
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
void ShellApp::ModelsChanged() {
  if (window_) window_->ModelsChanged();
  if (companion_) companion_->ModelsChanged();
}
void ShellApp::AiChanged(const std::string& game_id, const std::string& conversation_id) {
  if (window_) window_->AiChanged(game_id, conversation_id);
  if (companion_) companion_->AiChanged(game_id, conversation_id);
}
void ShellApp::UpdateChanged() {
  if (window_) window_->UpdateChanged();
}
std::string ShellApp::UpdateStatusJson() const {
  auto result = CefDictionaryValue::Create();
  if (!updater_) {
    result->SetString("status", "idle");
    result->SetString("currentVersion", kVersion);
    result->SetString("latestVersion", "");
    result->SetString("releaseName", "");
    result->SetString("releaseNotes", "");
    result->SetString("publishedAt", "");
    result->SetString("releaseUrl", "");
    result->SetString("installerName", "");
    result->SetString("sha256", "");
    result->SetDouble("downloadedBytes", 0);
    result->SetDouble("totalBytes", 0);
    result->SetInt("progressPercent", 0);
    result->SetBool("installedBuild", false);
    result->SetBool("manual", false);
    result->SetString("checkedAt", "");
    result->SetString("error", "");
  } else {
    const auto snap = updater_->Snapshot();
    result->SetString("status", snap.status);
    result->SetString("currentVersion", snap.current_version);
    result->SetString("latestVersion", snap.latest_version);
    result->SetString("releaseName", snap.release_name);
    result->SetString("releaseNotes", snap.release_notes);
    result->SetString("publishedAt", snap.published_at);
    result->SetString("releaseUrl", snap.release_url);
    result->SetString("installerName", snap.installer_name);
    result->SetString("sha256", snap.sha256);
    result->SetDouble("downloadedBytes", static_cast<double>(snap.downloaded_bytes));
    result->SetDouble("totalBytes", static_cast<double>(snap.total_bytes));
    result->SetInt("progressPercent", snap.progress_percent);
    result->SetBool("installedBuild", snap.installed_build);
    result->SetBool("manual", snap.manual);
    result->SetString("checkedAt", snap.checked_at);
    result->SetString("error", snap.error);
  }
  auto value = CefValue::Create();
  value->SetDictionary(result);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}
void ShellApp::TriggerUpdateCheck(bool manual) {
  if (quitting_ || !updater_) return;
  updater_->CheckAsync(manual);
}
std::string ShellApp::InstallReadyUpdate() {
  if (quitting_ || !updater_) throw std::runtime_error("程序正在退出。");
  const bool dry_run = test_mode_ && update_dry_run_;
  const auto launched = updater_->LaunchReadyInstaller(dry_run);
  auto result = CefDictionaryValue::Create();
  result->SetBool("launched", true);
  result->SetBool("dryRun", dry_run);
  result->SetString("installerName", CefString(launched.filename().wstring()));
  auto value = CefValue::Create();
  value->SetDictionary(result);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}
void ShellApp::ScheduleQuitAfterRelaunch() {
  if (quitting_) return;
  CefRefPtr<ShellApp> app(this);
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<ShellApp> self) {
    if (!self->quitting_) self->RequestQuit();
  }, app), 120);
}
void ShellApp::NotifyPrivilegeMismatch(const std::string& entry_id, DWORD pid) {
  if (quitting_ || test_mode_ || !window_ || !pid) return;
  const auto key = std::make_pair(entry_id, pid);
  if (privilege_notified_.contains(key)) return;
  if (privilege_notified_.size() >= 64) privilege_notified_.erase(privilege_notified_.begin());
  privilege_notified_.insert(key);
  std::wstring display = L"当前游戏";
  if (!entry_id.empty() && library_) {
    try {
      const auto entry = library_->Find(entry_id);
      const auto wide = CefString(entry.name).ToWString();
      if (!wide.empty()) display = L"「" + wide + L"」";
    } catch (...) {}
  }
  const std::wstring body = display + L"正以管理员权限运行，普通权限的 Xin GameMate 无法显示悬浮入口。请以普通权限重启 Steam／游戏，或在主界面点击「以管理员身份重启」。";
  if (window_->ShowTrayNotification(L"游戏权限不匹配 · 伴侣暂未接入", body)) {
    Log("session.privilege_notified", static_cast<int>(pid));
  }
}
void ShellApp::NotifyVulkanRestart(const std::string& entry_id, DWORD pid) {
  if (quitting_ || test_mode_ || !window_ || !pid) return;
  const auto key = std::make_pair(entry_id, pid);
  if (vulkan_restart_notified_.contains(key)) return;
  if (vulkan_restart_notified_.size() >= 64) vulkan_restart_notified_.erase(vulkan_restart_notified_.begin());
  vulkan_restart_notified_.insert(key);
  std::wstring display = L"当前游戏";
  if (!entry_id.empty() && library_) {
    try {
      const auto entry = library_->Find(entry_id);
      const auto wide = CefString(entry.name).ToWString();
      if (!wide.empty()) display = L"「" + wide + L"」";
    } catch (...) {}
  }
  const std::wstring body = L"已为" + display + L"准备好 Vulkan 伴侣配置，正常退出并重开一次游戏即可在画面内显示悬浮入口。";
  if (window_->ShowTrayNotification(L"Vulkan 伴侣配置已就绪，请重开游戏一次", body)) {
    Log("session.vulkan_restart_notified", static_cast<int>(pid));
  }
}
void ShellApp::RecordGameCompatibility(const std::string& entry_id, const CompatibilityObservation& obs) {
  if (quitting_ || entry_id.empty() || !library_) return;
  try {
    const auto existing = library_->data().ReadEntry(entry_id, kCompatibilityDataKey);
    const auto merged = MergeCompatibilityObservation(existing, obs, kVersion);
    if (!merged) return;
    library_->data().WriteEntry(entry_id, kCompatibilityDataKey, *merged);
    Log("compatibility.updated entry=" + entry_id + " kind=" +
        (obs.kind == CompatibilityObservationKind::Presented ? "verified" : "unsupported") +
        " api=" + std::to_string(obs.api) + " arch=" + obs.arch + " reason=" + obs.reason_code);
    LibraryChanged();
  } catch (const std::exception&) {
    Log("compatibility.write_failed");
  }
}
void ShellApp::CancelAiForGame(const std::string& game_id) {
  if (ai_chat_) ai_chat_->CancelForGame(game_id);
  if (drafts_) drafts_->ClearForGame(game_id);
}
void ShellApp::ValidateCompanionAiTarget(HostWindow& owner, const std::string& game_id) const {
  if (quitting_ || !ai_chat_) throw std::runtime_error("程序正在退出。");
  if (!owner.surface() || &owner != companion_.get()) throw std::runtime_error("请从游戏内伴侣窗口发起或管理 AI 问答。");
  if (game_id != companion_id_) throw std::runtime_error("游戏条目已切换，请在当前游戏条目操作 AI 问答。");
}
HWND ShellApp::CaptureTargetWindow() const {
  if (active_target_ && GameSessions::IsCurrent(*active_target_)) return active_target_->window;
  if (!companion_id_.empty() && sessions_) {
    if (const auto target = sessions_->TargetFor(companion_id_)) return target->window;
  }
  return nullptr;
}
std::string ShellApp::AiOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params) {
  if (quitting_ || !ai_chat_) throw std::runtime_error("程序正在退出。");
  const auto game_id = params->GetString("gameId").ToString();
  const bool companion_call = owner.surface() && &owner == companion_.get();
  if (method != "ai.conversations" && method != "ai.turns" && method != "ai.deleteConversation") {
    if (!companion_call) throw std::runtime_error("请从游戏内伴侣窗口发起或管理 AI 问答。");
    if (game_id != companion_id_) throw std::runtime_error("游戏条目已切换，请在当前游戏条目操作 AI 问答。");
  } else if (companion_call && game_id != companion_id_) {
    throw std::runtime_error("游戏条目已切换，请刷新后重试。");
  }

  auto value = CefValue::Create();
  if (method == "ai.conversations") {
    const auto conversations = library_->data().ListConversations(game_id);
    auto list = CefListValue::Create();
    for (size_t index = 0; index < conversations.size(); ++index) {
      list->SetDictionary(index, AiConversationJson(conversations[index], ai_chat_->IsGenerating(conversations[index].id)));
    }
    value->SetList(list);
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.turns") {
    const auto turns = library_->data().ListTurns(game_id, params->GetString("conversationId").ToString());
    auto list = CefListValue::Create();
    for (size_t index = 0; index < turns.size(); ++index) list->SetDictionary(index, AiTurnJson(turns[index]));
    value->SetList(list);
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.create") {
    std::string title = params->HasKey("title") ? params->GetString("title").ToString() : "";
    std::string model_id = params->HasKey("modelConfigId") ? params->GetString("modelConfigId").ToString() : "";
    if (model_id.empty()) model_id = library_->data().DefaultModelConfigId();
    else if (!library_->data().FindModelConfig(model_id)) throw std::runtime_error("所选的模型配置已不存在。");
    const auto created = library_->data().CreateConversation(game_id, std::move(title), model_id);
    AiChanged(game_id, created.id);
    value->SetDictionary(AiConversationJson(created, false));
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.rename") {
    const auto conv_id = params->GetString("conversationId").ToString();
    const auto updated = library_->data().RenameConversation(game_id, conv_id, params->GetString("title").ToString());
    AiChanged(game_id, conv_id);
    value->SetDictionary(AiConversationJson(updated, ai_chat_->IsGenerating(conv_id)));
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.selectModel") {
    const auto conv_id = params->GetString("conversationId").ToString();
    const auto model_id = params->GetString("modelConfigId").ToString();
    if (!model_id.empty() && !library_->data().FindModelConfig(model_id)) {
      throw std::runtime_error("所选的模型配置已不存在，请重新选择。");
    }
    library_->data().SetConversationModel(game_id, conv_id, model_id);
    AiChanged(game_id, conv_id);
    return "{}";
  }
  if (method == "ai.send") {
    const auto entry = library_->Find(game_id);
    const std::string conv_id = params->HasKey("conversationId") ? params->GetString("conversationId").ToString() : "";
    const std::string model_id = params->HasKey("modelConfigId") ? params->GetString("modelConfigId").ToString() : "";
    std::vector<EncodedImage> attachments;
    std::vector<std::string> draft_ids;
    if (params->HasKey("draftIds")) {
      const auto list = params->GetList("draftIds");
      if (list->GetSize() > static_cast<size_t>(kMaxTurnAttachments)) {
        throw std::runtime_error("单轮提问最多附带 5 张截图。");
      }
      attachments.reserve(list->GetSize());
      for (size_t i = 0; i < list->GetSize(); ++i) {
        const auto did = list->GetString(i).ToString();
        const auto found = drafts_ ? drafts_->GetForGame(game_id, did) : std::nullopt;
        if (!found) throw std::runtime_error("有待发送的截图草稿已失效，请移除后重新截取或粘贴。");
        attachments.push_back(found->image);
        draft_ids.push_back(did);
      }
    }
    const auto result = ai_chat_->SendQuestion(entry, conv_id, params->GetString("question").ToString(), model_id, attachments);
    if (drafts_) {
      for (const auto& did : draft_ids) drafts_->Remove(game_id, did);
    }
    auto root = CefDictionaryValue::Create();
    root->SetDictionary("conversation", AiConversationJson(result.conversation, ai_chat_->IsGenerating(result.conversation.id)));
    root->SetDictionary("turn", AiTurnJson(result.turn));
    value->SetDictionary(root);
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.discardDraft") {
    const auto did = params->GetString("draftId").ToString();
    if (drafts_) drafts_->Remove(game_id, did);
    return "{}";
  }
  if (method == "ai.restoreTurnAttachments") {
    const auto conv_id = params->GetString("conversationId").ToString();
    const auto turn_id = params->GetString("turnId").ToString();
    const auto turn = library_->data().FindTurn(game_id, conv_id, turn_id);
    if (!turn) throw std::runtime_error("这条问答记录已不存在。");
    const auto metas = ParseAttachmentsJson(turn->attachments_json);
    auto list = CefListValue::Create();
    for (const auto& meta : metas) {
      const auto bytes = library_->data().ReadAttachmentBytes(game_id, meta.file);
      if (!bytes || !drafts_) continue;
      const auto stored = drafts_->Put(game_id, {*bytes, meta.width, meta.height});
      list->SetDictionary(list->GetSize(), DraftAttachmentJson(stored, "restored"));
    }
    value->SetList(list);
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.retry") {
    const auto entry = library_->Find(game_id);
    const auto conv_id = params->GetString("conversationId").ToString();
    const auto turn_id = params->GetString("turnId").ToString();
    const std::string model_id = params->HasKey("modelConfigId") ? params->GetString("modelConfigId").ToString() : "";
    const bool force_web_search = params->HasKey("forceWebSearch") && params->GetBool("forceWebSearch");
    const auto result = ai_chat_->RetryTurn(entry, conv_id, turn_id, model_id, force_web_search);
    auto root = CefDictionaryValue::Create();
    root->SetDictionary("conversation", AiConversationJson(result.conversation, ai_chat_->IsGenerating(result.conversation.id)));
    root->SetDictionary("turn", AiTurnJson(result.turn));
    value->SetDictionary(root);
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.stop") {
    const auto conv_id = params->GetString("conversationId").ToString();
    const bool stopped = ai_chat_->StopConversation(conv_id);
    auto root = CefDictionaryValue::Create();
    root->SetBool("stopped", stopped);
    value->SetDictionary(root);
    return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (method == "ai.deleteConversation") {
    const auto conv_id = params->GetString("conversationId").ToString();
    ai_chat_->StopConversation(conv_id);
    library_->data().RemoveConversation(game_id, conv_id);
    AiChanged(game_id, conv_id);
    return "{}";
  }
  if (method == "ai.openSource") {
    const auto url = params->GetString("url").ToString();
    if (!library_->data().HasVerifiedCitationUrl(game_id, url)) {
      throw std::runtime_error("只能打开当前游戏 AI 回答中已验证的来源链接。");
    }
    if (!guide_) throw std::runtime_error("攻略网页尚未就绪，请重试。");
    guide_->OpenSourceUrl(url);
    return "{\"opened\":true}";
  }
  throw std::runtime_error("无法识别此 AI 操作。");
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

void ShellApp::Configure(HINSTANCE instance, std::filesystem::path assets, std::filesystem::path data, bool test_mode,
                         std::string update_url_override, bool update_dry_run) {
  instance_ = instance;
  assets_ = std::move(assets);
  data_ = std::move(data);
  test_mode_ = test_mode;
  update_url_override_ = std::move(update_url_override);
  update_dry_run_ = update_dry_run;
}
void ShellApp::ReleaseWindow() {
  *metadata_cancelled_ = true;
  *ai_cancelled_ = true;
  if (updater_) { updater_->Shutdown(); updater_.reset(); }
  ai_chat_.reset();
  drafts_.reset();
  if (metadata_thread_) { metadata_thread_->Stop(); metadata_thread_ = nullptr; }
  if (ai_thread_) { ai_thread_->Stop(); ai_thread_ = nullptr; }
  if (session_poll_alive_) *session_poll_alive_ = false;
  if (sessions_) sessions_->Stop();
  if (launch_thread_) { launch_thread_->Stop(); launch_thread_ = nullptr; }
  overlay_.reset(); guide_.reset(); companion_.reset(); window_.reset(); context_ = nullptr; vulkan_.reset(); sessions_.reset(); library_.reset();
}

CefRefPtr<CefTaskRunner> ShellApp::LaunchRunner() {
  CEF_REQUIRE_UI_THREAD();
  if (!launch_thread_) launch_thread_ = CefThread::CreateThread("GameMate launch", TP_NORMAL, ML_TYPE_UI, true, COM_INIT_MODE_STA);
  if (!launch_thread_) throw std::runtime_error("无法创建游戏启动任务，请重试。");
  return launch_thread_->GetTaskRunner();
}
CefRefPtr<CefTaskRunner> ShellApp::AiRunner() {
  CEF_REQUIRE_UI_THREAD();
  if (!ai_thread_) ai_thread_ = CefThread::CreateThread("GameMate AI", TP_NORMAL, ML_TYPE_DEFAULT, true, COM_INIT_MODE_NONE);
  if (!ai_thread_) throw std::runtime_error("无法创建模型测试任务，请重试。");
  return ai_thread_->GetTaskRunner();
}
void ShellApp::PrepareGameLaunch() { if (vulkan_) vulkan_->Refresh(); }

void ShellApp::OnContextInitialized() {
  CEF_REQUIRE_UI_THREAD();
  try { library_ = std::make_shared<GameLibrary>(data_); }
  catch (const std::exception& reason) {
    FramelessMessageBox(nullptr, CefString(reason.what()).ToWString().c_str(), L"Xin GameMate", MB_OK | MB_ICONERROR);
    CefQuitMessageLoop(); return;
  }
  drafts_ = std::make_shared<DraftAttachmentStore>();
  ai_chat_ = std::make_unique<AiChatService>(
      library_->data(), test_mode_,
      [this](const std::string& game_id, const std::string& conversation_id) {
        CefRefPtr<ShellApp> app(this);
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellApp> self, std::string g, std::string c) {
          if (!self->quitting_) self->AiChanged(g, c);
        }, app, game_id, conversation_id));
      });
  window_ = std::make_unique<HostWindow>(library_, [this]() { RequestQuit(); }, [this]() { BrowserClosed(); });
  if (!window_->Create(instance_)) {
    FramelessMessageBox(nullptr, L"主窗口创建失败，请查看 host.log。", L"Xin GameMate", MB_OK);
    CefQuitMessageLoop();
    return;
  }
  CefRequestContextSettings context_settings;
  CefString(&context_settings.cache_path) = (data_ / L"cef" / L"ui").wstring();
  context_ = CefRequestContext::CreateContext(context_settings, nullptr);
  if (!context_ || !context_->RegisterSchemeHandlerFactory("https", "app.xin-gamemate.invalid",
      new AssetFactory(assets_, data_ / L"covers", data_ / L"ai-attachments", drafts_))) {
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
  sessions_->SetDetectAmbientSteam(!test_mode_);
  vulkan_ = std::make_shared<VulkanIntegration>(library_, sessions_, data_, test_mode_);
  session_poll_alive_ = std::make_shared<std::atomic<bool>>(true);
  overlay_->SetRevealHandler([this](HWND target) { return RevealForeground(target); });
  overlay_->SetForegroundHandler([this](HWND foreground) { UpdateForeground(foreground); });
  overlay_->SetRawTargetCheck([this](HWND target) {
    if (quitting_ || !sessions_) return false;
    const auto captured = GameSessions::Capture(target);
    if (!captured || GameSessions::IsPlatformClient(*captured)) return false;
    return !sessions_->Match(*captured, false).empty();
  });
  overlay_->SetVulkanRestartHandler([this](const std::string& entry_id, DWORD pid) {
    NotifyVulkanRestart(entry_id, pid);
  });
  overlay_->SetCompatibilityHandler([this](const std::string& entry_id, const CompatibilityObservation& obs) {
    RecordGameCompatibility(entry_id, obs);
  });
  PollSessions();
  window_->SetTrayHandler([this](const std::string& action) { TrayCompanion(action); });
  if (EnsureCompanion(std::string(kUiUrl) + "#entry")) {
    overlay_->Select(*companion_, GameEntry{});
    CollapseCompanion(true);
  }
  const bool allow_loopback_update = test_mode_ && !update_url_override_.empty();
  updater_ = std::make_unique<AppUpdater>(
      data_, assets_.parent_path(), kVersion, allow_loopback_update, update_url_override_,
      [this]() {
        CefRefPtr<ShellApp> app(this);
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellApp> self) {
          if (!self->quitting_) self->UpdateChanged();
        }, app));
      });
  if (!test_mode_ || allow_loopback_update) {
    CefRefPtr<ShellApp> app(this);
    const int64_t delay_ms = allow_loopback_update ? 300 : 3000;
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<ShellApp> self) {
      if (!self->quitting_ && self->updater_) self->updater_->CheckAsync(false);
    }, app), delay_ms);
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
  if (changing && overlay_ && !overlay_->Follows(*active_target_)) overlay_->Stop();
  const auto url = std::string(kUiUrl) + "#companion/" + id;
  if (!EnsureCompanion(url)) return false;
  guide_->SetEntry(id);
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
    CefRequestContextSettings web_settings;
    CefString(&web_settings.cache_path) = (data_ / L"cef" / L"web").wstring();
    guide_ = std::make_unique<GuideBrowser>(library_->data(), CefRequestContext::CreateContext(web_settings, nullptr),
        companion_->handle(), companion_->surface(), [this]() { ++browser_count_; }, [this]() { BrowserClosed(); },
        [this](int percent) { if (companion_ && !quitting_) companion_->BrowserZoomChanged(percent); });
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
  CancelAiForGame(id);
  sessions_->Forget(id);
  companion_visibility_.erase(id);
  std::erase_if(privilege_notified_, [&](const auto& item) { return item.first == id; });
  std::erase_if(vulkan_restart_notified_, [&](const auto& item) { return item.first == id; });
  active_target_.reset();
  pending_token_.clear(); pending_target_.reset(); association_previous_id_.clear();
  if (companion_) companion_->SetAssociation("");
  if (companion_) companion_->ForgetEntry(id);
  if (guide_) guide_->ForgetEntry(id);
  if (companion_ && companion_id_ == id) { if (overlay_) overlay_->Stop(); companion_->Hide(); companion_id_.clear(); }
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
      for (const auto& session : sessions->States()) {
        if (session.id == self->companion_id_) current_exited = session.status == "exited";
        if (session.access_status == "privilege_mismatch" && session.access_pid) {
          self->NotifyPrivilegeMismatch(session.id, session.access_pid);
        } else if (session.access_status == "protected_process" && session.access_pid) {
          self->RecordGameCompatibility(session.id, {CompatibilityObservationKind::DeterministicUnsupported, 0, "", IsCurrentProcessElevated(), "protected_process", ""});
        }
      }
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
  const auto access = sessions_->CheckAccess(*target);
  if (access.access_status == "privilege_mismatch") {
    Log("overlay.privilege_mismatch entry=" + access.entry_id + " pid=" + std::to_string(target->pid),
        static_cast<int>(access.error ? access.error : ERROR_ACCESS_DENIED));
    NotifyPrivilegeMismatch(access.entry_id, target->pid);
    throw std::runtime_error("当前游戏正以管理员权限运行，普通权限的 Xin GameMate 无法接入。请以普通权限重启 Steam／游戏，或在主界面点击「以管理员身份重启」。");
  }
  if (access.access_status == "protected_process") {
    Log("overlay.access_denied entry=" + access.entry_id + " pid=" + std::to_string(target->pid),
        static_cast<int>(access.error ? access.error : ERROR_ACCESS_DENIED));
    RecordGameCompatibility(access.entry_id, {CompatibilityObservationKind::DeterministicUnsupported, 0, "", IsCurrentProcessElevated(), "protected_process", ""});
    throw std::runtime_error("当前游戏进程拒绝访问（可能受系统或反作弊保护限制），暂无法接入游戏内伴侣。");
  }
  const auto matches = sessions_->Match(*target);
  if (matches.size() == 1) {
    if (companion_ && companion_id_ == matches[0]) {
      active_target_ = target;
      overlay_->SetRevealTarget(*target);
      return true;
    }
    active_target_ = target;
    if (!OpenCompanion(matches[0], false)) throw std::runtime_error("无法打开游戏伴侣，请重新唤出。");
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
    guide_->SetEntry(""); overlay_->Stop(); companion_id_.clear(); companion_->SelectEntry("");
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
      item->SetString("accessStatus", scan_error.empty() ? session.access_status : "ok");
      item->SetInt("accessError", scan_error.empty() ? static_cast<int>(session.access_error) : 0);
      item->SetInt("processes", static_cast<int>(session.processes)); item->SetInt("generation", static_cast<int>(session.generation));
      item->SetBool("firstReveal", session.first_reveal); item->SetString("page", session.page);
      entries->SetDictionary(entries->GetSize(), item);
    }
    result->SetList("entries", entries); result->SetString("error", scan_error);
    result->SetString("currentId", companion_id_);
    result->SetString("associationToken", pending_token_);
    result->SetBool("canCorrect", (active_target_ && GameSessions::IsCurrent(*active_target_)) || (!companion_id_.empty() && sessions_->TargetFor(companion_id_).has_value()));
    result->SetBool("steamElevated", sessions_->steam_elevated());
    result->SetBool("hostElevated", GameSessions::HostElevated());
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
      if (!target) throw std::runtime_error("请切回实际游戏，按 " + library_->Preference("toggleShortcut", "Ctrl+Alt+0") + " 唤出后再关联。");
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
  if ((key == "toggleShortcut" || key == "modeShortcut") && overlay_) {
    overlay_->SetShortcut(key, value);
    return;
  }
  library_->SetPreference(key, value);
  if (key == "mainThemeResolved" && window_) window_->ApplyTheme(value == "light");
  if (key == "companionThemeResolved") {
    const bool light = value == "light";
    if (companion_) companion_->ApplyTheme(light);
    if (overlay_) overlay_->SetLightTheme(light);
  }
}

void ShellApp::SetWebVisible(bool visible) {
  web_companion_visible_ = visible;
  if (guide_) guide_->SetVisible(visible, !pending_token_.empty());
}

std::string ShellApp::CompanionOperation(HostWindow& owner, const std::string& method, CefRefPtr<CefDictionaryValue> params) {
  if (method == "overlay.status" && (&owner == window_.get() || &owner == companion_.get())) {
    auto status = CefParseJSON(overlay_->Status(), JSON_PARSER_RFC)->GetDictionary();
    status->SetString("vulkanError", vulkan_ ? vulkan_->error() : "");
    auto value = CefValue::Create(); value->SetDictionary(status); return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  }
  if (!owner.surface() || &owner != companion_.get()) throw std::runtime_error("请从游戏伴侣中操作网页和覆盖模式。");
  if (method.starts_with("browser.") && params && params->HasKey("entryId") && params->GetString("entryId") != companion_id_) {
    throw std::runtime_error("游戏条目已切换，请在当前条目操作攻略标签。");
  }
  if (method == "overlay.mode") { overlay_->SetMode(params->GetBool("interactive")); return "{}"; }
  if (method == "window.opacity") {
    if (companion_id_.empty() || params->GetString("id") != companion_id_) throw std::runtime_error("游戏条目已切换，窗口设置未写入。请重新打开窗口设置。");
    owner.SetOpacity(params->GetInt("opacity")); return "{}";
  }
  if (method == "browser.bounds" || method == "window.layout") {
    CefRect rect{params->GetInt("x"), params->GetInt("y"), params->GetInt("width"), params->GetInt("height")};
    CefRect view; owner.surface()->GetViewRect(nullptr, view);
    // During a native resize CEF can report the previous layout before repaint.
    if (rect.x + rect.width > view.width || rect.y + rect.height > view.height) throw StaleCompanionLayout();
    if (method == "window.layout") owner.SetMinimizeBounds(rect);
    else owner.surface()->SetWebBounds(rect);
    return "{}";
  }
  return guide_->Operation(method, params);
}

void ShellApp::RequestQuit() {
  if (quitting_) return;
  if (companion_) { try { companion_->SavePlacement(); } catch (const std::exception&) { Log("companion.settings_exit_save_failed"); } }
  quitting_ = true;
  *metadata_cancelled_ = true;
  *ai_cancelled_ = true;
  if (ai_chat_) ai_chat_->Shutdown();
  if (updater_) updater_->Shutdown();
  if (session_poll_alive_) *session_poll_alive_ = false;
  if (sessions_) sessions_->Stop();
  pending_token_.clear(); pending_target_.reset(); active_target_.reset();
  if (guide_) guide_->Shutdown();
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

void ShellApp::OnBeforeCommandLineProcessing(const CefString& process_type,
                                             CefRefPtr<CefCommandLine> command_line) {
  if (process_type.empty() && IsCurrentProcessElevated() && command_line) {
    // Chromium 138+ auto-de-elevates elevated browser processes (exit code 38) unless opted out.
    // Appending here preserves command_line_args_disabled = true while honoring explicit elevation.
    command_line->AppendSwitch("do-not-de-elevate");
  }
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
