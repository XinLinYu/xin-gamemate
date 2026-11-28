#include "ai_chat.h"

#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <set>
#include <sstream>
#include <stdexcept>
#include "json_mini.h"
#include "policy.h"
#include "runtime.h"

namespace gamemate {

void AiCancelHandle::Cancel() {
  cancelled.store(true);
  std::lock_guard lock(mutex);
  if (active_request) {
    WinHttpCloseHandle(static_cast<HINTERNET>(active_request));
    active_request = nullptr;
  }
}

namespace {

struct HttpHandle {
  HINTERNET value = nullptr;
  ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};

struct WideSecretWipe {
  std::wstring& value;
  ~WideSecretWipe() {
    if (!value.empty()) SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t));
  }
};

std::string ToLowerAscii(std::string_view text) {
  std::string out(text);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::wstring Utf8ToWide(std::string_view text) {
  if (text.empty()) return {};
  const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), needed);
  return out;
}

bool IsSafeCitationUrl(std::string_view url) {
  if (url.size() < 10 || url.size() > 2048) return false;
  if (!(url.starts_with("https://") || url.starts_with("http://"))) return false;
  for (const unsigned char c : url) {
    if (c <= 0x20 || c == 0x7F) return false;
  }
  const size_t scheme_end = url.starts_with("https://") ? 8 : 7;
  const auto rest = url.substr(scheme_end);
  const auto slash = rest.find('/');
  const auto host = slash == rest.npos ? rest : rest.substr(0, slash);
  return !host.empty() && host.find('.') != host.npos;
}

void AddCitation(std::vector<SourceCitation>& out, std::set<std::string>& seen,
                 std::string_view title, std::string_view url) {
  if (!IsSafeCitationUrl(url)) return;
  const std::string normalized(url);
  if (!seen.insert(normalized).second) return;
  std::string clean_title(title);
  if (clean_title.empty()) clean_title = normalized;
  if (clean_title.size() > 240) clean_title.resize(240);
  out.push_back({std::move(clean_title), normalized});
}

void CollectAnnotations(const json::Array* annotations, std::vector<SourceCitation>& out, std::set<std::string>& seen) {
  if (!annotations) return;
  for (const auto& item : *annotations) {
    if (!item.IsObject()) continue;
    if (const auto* nested = item.Get("url_citation"); nested && nested->IsObject()) {
      AddCitation(out, seen, nested->GetString("title"), nested->GetString("url"));
    }
    if (const auto url = item.GetString("url"); !url.empty()) AddCitation(out, seen, item.GetString("title"), url);
    if (const auto link = item.GetString("link"); !link.empty()) AddCitation(out, seen, item.GetString("title"), link);
  }
}

void CollectSearchItems(const json::Array* items, std::vector<SourceCitation>& out, std::set<std::string>& seen) {
  if (!items) return;
  for (const auto& item : *items) {
    if (!item.IsObject()) continue;
    std::string url = item.GetString("url");
    if (url.empty()) url = item.GetString("link");
    if (url.empty()) url = item.GetString("href");
    if (!url.empty()) {
      std::string title = item.GetString("title");
      if (title.empty()) title = item.GetString("site_name");
      if (title.empty()) title = item.GetString("media");
      AddCitation(out, seen, title, url);
    }
  }
}

void CollectCitationsFromObject(const json::Value& obj, std::vector<SourceCitation>& out, std::set<std::string>& seen) {
  if (!obj.IsObject()) return;
  if (const auto* ann = obj.Get("annotation"); ann && ann->IsObject()) {
    if (const auto* nested = ann->Get("url_citation"); nested && nested->IsObject()) {
      AddCitation(out, seen, nested->GetString("title"), nested->GetString("url"));
    }
    if (const auto url = ann->GetString("url"); !url.empty()) AddCitation(out, seen, ann->GetString("title"), url);
  }
  if (const auto* anns = obj.Get("annotations")) CollectAnnotations(anns->AsArray(), out, seen);
  if (const auto* cits = obj.Get("citations")) CollectAnnotations(cits->AsArray(), out, seen);
  if (const auto* ws = obj.Get("web_search")) CollectSearchItems(ws->AsArray(), out, seen);
  if (const auto* sr = obj.Get("search_result")) CollectSearchItems(sr->AsArray(), out, seen);
  if (const auto* si = obj.Get("search_info"); si && si->IsObject()) {
    CollectSearchItems(si->Get("search_results") ? si->Get("search_results")->AsArray() : nullptr, out, seen);
  }
  if (const auto* output = obj.Get("output")) {
    if (const auto* arr = output->AsArray()) {
      for (const auto& entry : *arr) {
        if (!entry.IsObject()) continue;
        CollectAnnotations(entry.Get("annotations") ? entry.Get("annotations")->AsArray() : nullptr, out, seen);
        CollectSearchItems(entry.Get("results") ? entry.Get("results")->AsArray() : nullptr, out, seen);
        if (const auto* action = entry.Get("action"); action && action->IsObject()) {
          CollectSearchItems(action->Get("sources") ? action->Get("sources")->AsArray() : nullptr, out, seen);
        }
        if (const auto* content = entry.Get("content"); content && content->IsArray()) {
          for (const auto& block : *content->AsArray()) {
            if (!block.IsObject()) continue;
            CollectAnnotations(block.Get("annotations") ? block.Get("annotations")->AsArray() : nullptr, out, seen);
            CollectAnnotations(block.Get("citations") ? block.Get("citations")->AsArray() : nullptr, out, seen);
          }
        }
      }
    } else if (output->IsObject()) {
      if (const auto* si = output->Get("search_info"); si && si->IsObject()) {
        CollectSearchItems(si->Get("search_results") ? si->Get("search_results")->AsArray() : nullptr, out, seen);
      }
    }
  }
  if (const auto* resp = obj.Get("response"); resp && resp->IsObject()) {
    CollectCitationsFromObject(*resp, out, seen);
  }
  if (const auto* choices = obj.Get("choices"); choices && choices->IsArray()) {
    for (const auto& choice : *choices->AsArray()) {
      if (!choice.IsObject()) continue;
      if (const auto* delta = choice.Get("delta"); delta && delta->IsObject()) {
        CollectAnnotations(delta->Get("annotations") ? delta->Get("annotations")->AsArray() : nullptr, out, seen);
        CollectAnnotations(delta->Get("citations") ? delta->Get("citations")->AsArray() : nullptr, out, seen);
      }
      if (const auto* msg = choice.Get("message"); msg && msg->IsObject()) {
        CollectAnnotations(msg->Get("annotations") ? msg->Get("annotations")->AsArray() : nullptr, out, seen);
        CollectAnnotations(msg->Get("citations") ? msg->Get("citations")->AsArray() : nullptr, out, seen);
      }
    }
  }
}

void InspectSearchItem(const json::Value& item, bool& invoked, bool& failed) {
  if (!item.IsObject()) return;
  const auto item_type = ToLowerAscii(item.GetString("type"));
  if (item_type == "web_search_call" || item_type == "deepseek_web_search" ||
      item_type.find("web_search") != std::string::npos) {
    invoked = true;
    const auto status = ToLowerAscii(item.GetString("status"));
    if (status == "failed" || status == "error" || (item.Get("error") && !item.Get("error")->IsNull())) {
      failed = true;
    }
  }
}

void InspectSearchToolState(const json::Value& obj, bool& invoked, bool& failed) {
  if (!obj.IsObject()) return;
  const auto type = ToLowerAscii(obj.GetString("type"));
  if (type.starts_with("response.web_search_call.")) {
    invoked = true;
    if (type == "response.web_search_call.failed") failed = true;
  }
  if (const auto* item = obj.Get("item"); item && item->IsObject()) {
    InspectSearchItem(*item, invoked, failed);
  }
  if (const auto* output = obj.Get("output"); output && output->IsArray()) {
    for (const auto& entry : *output->AsArray()) InspectSearchItem(entry, invoked, failed);
  }
  if (const auto* usage = obj.Get("usage"); usage && usage->IsObject()) {
    if (const auto* tu = usage->Get("tool_usage"); tu && tu->IsObject()) {
      if (const auto* ws = tu->Get("web_search"); ws && ws->IsNumber() && ws->AsNumber() > 0) invoked = true;
      if (const auto* dws = tu->Get("deepseek_web_search"); dws && dws->IsNumber() && dws->AsNumber() > 0) invoked = true;
    }
    if (const auto* stu = usage->Get("server_tool_use"); stu && stu->IsObject()) {
      if (const auto* wsr = stu->Get("web_search_requests"); wsr && wsr->IsNumber() && wsr->AsNumber() > 0) invoked = true;
    }
  }
  if (const auto* resp = obj.Get("response"); resp && resp->IsObject()) {
    InspectSearchToolState(*resp, invoked, failed);
  }
}

std::string ExtractMessageContentText(const json::Value* content) {
  if (!content) return {};
  if (content->IsString()) return content->AsString();
  if (const auto* arr = content->AsArray()) {
    std::string out;
    for (const auto& item : *arr) {
      if (!item.IsObject()) continue;
      out += item.GetString("text");
    }
    return out;
  }
  return {};
}

std::string ExtractTextFromCompletedObject(const json::Value& root) {
  std::string text;
  if (const auto* output = root.Get("output")) {
    if (const auto* arr = output->AsArray()) {
      for (const auto& entry : *arr) {
        if (!entry.IsObject()) continue;
        if (const auto* content = entry.Get("content"); content && content->IsArray()) {
          for (const auto& block : *content->AsArray()) {
            if (!block.IsObject()) continue;
            const auto t = block.GetString("type");
            if (t == "output_text" || t == "text" || t.empty()) text += block.GetString("text");
          }
        }
      }
    } else if (output->IsObject()) {
      if (const auto* choices = output->Get("choices"); choices && choices->IsArray() && !choices->AsArray()->empty()) {
        const auto& c = (*choices->AsArray())[0];
        if (const auto* msg = c.Get("message"); msg && msg->IsObject()) text += ExtractMessageContentText(msg->Get("content"));
      } else {
        text += output->GetString("text");
      }
    }
  }
  if (text.empty()) {
    if (const auto* choices = root.Get("choices"); choices && choices->IsArray() && !choices->AsArray()->empty()) {
      const auto& c = (*choices->AsArray())[0];
      if (const auto* msg = c.Get("message"); msg && msg->IsObject()) text += ExtractMessageContentText(msg->Get("content"));
    }
  }
  return text;
}

std::string ExtractErrorSummary(const json::Value* parsed) {
  if (!parsed || !parsed->IsObject()) return {};
  std::string code;
  std::string message;
  if (const auto* err = parsed->Get("error")) {
    if (err->IsObject()) {
      code = err->GetString("code");
      if (code.empty()) code = err->GetString("type");
      message = err->GetString("message");
    } else if (err->IsString()) {
      message = err->AsString();
    }
  }
  if (const auto* resp = parsed->Get("response"); resp && resp->IsObject()) {
    if (const auto* err = resp->Get("error"); err && err->IsObject()) {
      if (code.empty()) code = err->GetString("code");
      if (message.empty()) message = err->GetString("message");
    }
  }
  if (code.empty()) code = parsed->GetString("code");
  if (message.empty()) message = parsed->GetString("message");
  if (message.empty()) message = parsed->GetString("msg");
  if (!code.empty() && !message.empty()) return code + ": " + message;
  return !message.empty() ? message : code;
}

bool LooksLikeContextOverflow(std::string_view lower_error) {
  constexpr std::string_view kSignals[] = {
      "context_length_exceeded", "maximum context length", "context length",
      "token limit", "too many tokens", "range of input length", "input is too long",
      "exceeds the maximum", "prompt is too long", "上下文长度", "超出最大长度",
  };
  for (const auto signal : kSignals) {
    if (lower_error.find(signal) != std::string_view::npos) return true;
  }
  return false;
}

bool LooksLikeVisionUnsupported(std::string_view lower_error) {
  constexpr std::string_view kSignals[] = {
      "image_url", "input_image", "multimodal", "vision", "visual",
      "does not support image", "not support image", "unsupported image",
      "image input", "cannot read image", "not a multimodal", "text-only",
      "text only", "content must be a string", "expected a string",
      "invalid content type", "unsupported content type", "unknown variant `image",
      "不支持图片", "不支持图像", "不支持多模态", "不支持视觉", "仅支持文本", "无法识别图片",
  };
  for (const auto signal : kSignals) {
    if (lower_error.find(signal) != std::string_view::npos) return true;
  }
  return false;
}

bool LooksLikeSearchError(std::string_view lower_error) {
  constexpr std::string_view kSignals[] = {
      "deepseek_web_search", "web_search", "enable_search", "search_options",
      "web search", "forced_search", "search_result", "unsupported tool",
      "tool type", "plugin", "bot_id", "联网", "搜索失败", "搜索插件", "不支持联网",
  };
  for (const auto signal : kSignals) {
    if (lower_error.find(signal) != std::string_view::npos) return true;
  }
  return false;
}

struct ParsedUrl {
  bool secure = true;
  std::wstring host;
  INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
  std::wstring path;
};

std::optional<ParsedUrl> SplitUrl(std::string_view url, bool allow_loopback_http) {
  if (!IsValidModelBaseUrl(url, allow_loopback_http)) return std::nullopt;
  ParsedUrl out;
  std::string_view rest;
  if (url.starts_with("https://")) {
    out.secure = true;
    out.port = INTERNET_DEFAULT_HTTPS_PORT;
    rest = url.substr(8);
  } else {
    out.secure = false;
    out.port = INTERNET_DEFAULT_HTTP_PORT;
    rest = url.substr(7);
  }
  const auto slash = rest.find('/');
  const auto authority = slash == rest.npos ? rest : rest.substr(0, slash);
  const auto path = slash == rest.npos ? std::string_view{"/"} : rest.substr(slash);
  std::string_view host = authority;
  if (const auto colon = authority.rfind(':'); colon != authority.npos) {
    host = authority.substr(0, colon);
    unsigned port_value = 0;
    for (const char c : authority.substr(colon + 1)) port_value = port_value * 10 + static_cast<unsigned>(c - '0');
    out.port = static_cast<INTERNET_PORT>(port_value);
  }
  out.host = Utf8ToWide(host);
  out.path = Utf8ToWide(path);
  if (out.host.empty() || out.path.empty()) return std::nullopt;
  return out;
}

std::pair<std::string, std::string> ClassifyStreamFailure(int status_code, int transport_error, bool timed_out,
                                                          std::string_view raw_error, std::string_view secret,
                                                          bool request_had_images = false) {
  if (timed_out) return {"request_failed", "模型响应超时，请检查网络或代理设置后手动重试。"};
  if (transport_error != 0 || status_code == 0) return {"search_failed", "联网检索失败：无法连接到模型服务，请检查网络、代理或服务地址后重试。"};
  const auto parsed = json::Parse(raw_error);
  const std::string summary = ScrubSecret(ExtractErrorSummary(parsed ? &*parsed : nullptr), secret);
  const std::string lower = ToLowerAscii(summary.empty() ? ScrubSecret(std::string(raw_error.substr(0, 1024)), secret) : summary);
  if (LooksLikeContextOverflow(lower)) {
    return {"context_overflow", "完整请求超出所选模型上下文容量，本次提问已停止。请更换更大上下文的模型或精简记录后重试。"};
  }
  if (status_code == 401) return {"request_failed", "API 密钥无效或鉴权失败，请前往主界面「模型配置」检查密钥。"};
  if (status_code == 402) return {"request_failed", "账户余额不足或配额已用尽，请检查服务商控制台。"};
  if (status_code == 429) return {"request_failed", "请求触发服务商频率限制（HTTP 429），请稍后手动重试。"};
  if (request_had_images && (status_code == 400 || status_code == 404 || status_code == 422) && LooksLikeVisionUnsupported(lower)) {
    return {"vision_unsupported", "当前所选模型不支持识别图片。已保留你的文字与截图，请切换支持视觉的模型（如 glm-4.5v、qwen-vl-max、deepseek-flash、doubao 等）后重试。"};
  }
  if (LooksLikeSearchError(lower)) {
    return {"search_failed", "联网检索失败：当前模型或服务商联网工具不可用，请更换支持对话内联网的模型配置后重试。"};
  }
  if (status_code >= 500) return {"search_failed", "联网检索失败：服务商接口暂时不可用（HTTP " + std::to_string(status_code) + "），请稍后手动重试。"};
  return {"request_failed", "请求未能完成（HTTP " + std::to_string(status_code) + "），请核对模型配置后重试。"};
}

constexpr int kEstimatedTokensPerImage = 768;

int EstimateMessagesTokens(const std::vector<AiChatMessage>& messages) {
  int total = 0;
  for (const auto& m : messages) {
    total += EstimateTokens(m.content) + 12 + static_cast<int>(m.images.size()) * kEstimatedTokensPerImage;
  }
  return total;
}

std::vector<AiChatMessage> BuildHistoryMessages(const std::string& summary, const std::vector<AiTurn>& turns,
                                                const LocalData* data = nullptr, const std::string& game_id = "",
                                                size_t current_image_count = 0) {
  std::vector<AiChatMessage> out;
  if (!summary.empty()) {
    out.push_back({"user", "【较早对话摘要】\n" + summary, {}});
    out.push_back({"assistant", "已了解较早对话背景，将继续结合最新游戏记录与联网攻略为你解答。", {}});
  }
  const auto selected_atts = data && !game_id.empty()
      ? SelectWindowedHistoryAttachments(turns, current_image_count, kMaxRequestImages)
      : std::vector<std::vector<AiAttachmentMeta>>(turns.size());
  for (size_t i = 0; i < turns.size(); ++i) {
    std::vector<AiChatImage> imgs;
    if (data && !game_id.empty() && i < selected_atts.size()) {
      for (const auto& meta : selected_atts[i]) {
        const auto bytes = data->ReadAttachmentBytes(game_id, meta.file);
        if (!bytes) {
          Log("ai.history_attachment_missing");
          continue;
        }
        imgs.push_back({"image/jpeg", Base64Encode(*bytes), meta.width, meta.height});
      }
    }
    out.push_back({"user", turns[i].question, std::move(imgs)});
    out.push_back({"assistant", turns[i].answer, {}});
  }
  return out;
}

}  // namespace

std::vector<std::vector<AiAttachmentMeta>> SelectWindowedHistoryAttachments(
    const std::vector<AiTurn>& unsummarized, size_t current_image_count, size_t max_total_images) {
  std::vector<std::vector<AiAttachmentMeta>> selected(unsummarized.size());
  size_t remaining = current_image_count >= max_total_images ? 0 : (max_total_images - current_image_count);
  for (size_t i = unsummarized.size(); i > 0 && remaining > 0; --i) {
    auto items = ParseAttachmentsJson(unsummarized[i - 1].attachments_json);
    if (items.empty()) continue;
    if (items.size() <= remaining) {
      remaining -= items.size();
      selected[i - 1] = std::move(items);
    } else {
      // Keep the most recent images from this turn while preserving their relative order.
      selected[i - 1].assign(items.end() - static_cast<ptrdiff_t>(remaining), items.end());
      remaining = 0;
    }
  }
  return selected;
}

std::string SerializeCitationsJson(const std::vector<SourceCitation>& sources) {
  json::Array arr;
  arr.reserve(sources.size());
  for (const auto& s : sources) {
    json::Object obj;
    obj["title"] = s.title;
    obj["url"] = s.url;
    arr.push_back(std::move(obj));
  }
  return json::Dump(arr);
}

std::string BuildGameContextPrompt(const std::string& display_name, const std::string& source_name,
                                   const std::vector<GameRecord>& records, bool force_web_search) {
  std::ostringstream out;
  out << "你是 Xin GameMate（心霖游戏伴侣）的游戏攻略助手。请结合当前游戏信息、玩家全部待办与备忘录以及实时联网检索到的可靠攻略资料，用清晰简洁的中文 Markdown 给出准确、可执行的回答。\n";
  out << "严格要求：\n"
      << "1. 涉及当前游戏的外部攻略、机制、任务流程、BOSS 打法、配装、收集位置或版本变动时，必须调用联网检索核对可靠资料后再作答。\n"
      << "2. 若玩家仅询问或整理自己已记录的待办事项与备忘录，或仅归纳、改写本对话前文已讨论的攻略内容，可直接基于当前游戏记录与对话历史准确作答，无需强行联网。\n"
      << "3. 严禁编造或猜测网页链接；仅依据真实检索到的资料引用链接。\n"
      << "4. 充分结合玩家自己的待办进度、备忘录线索以及附带的游戏截图画面（界面提示、地图位置、装备数值、任务文本等），避免给出与玩家当前进度矛盾的建议。\n";
  if (force_web_search) {
    out << "5. 【联网重答要求】玩家已明确要求本轮执行联网检索核对外部资料，请务必调用联网工具检索后再作答，切勿仅凭记忆回答。\n";
  }
  out << "\n";
  out << "【当前游戏】\n";
  out << "显示名称：" << display_name << "\n";
  if (!source_name.empty() && source_name != display_name) {
    out << "来源原始名称（检索参考）：" << source_name << "\n";
  }
  out << "\n【玩家游戏记录（完整上下文）】\n";
  if (records.empty()) {
    out << "（玩家当前尚未记录待办事项或备忘录。）\n";
  } else {
    bool has_todo = false;
    bool has_memo = false;
    for (const auto& r : records) {
      if (r.kind == "todo") has_todo = true;
      else if (r.kind == "memo") has_memo = true;
    }
    if (has_todo) {
      out << "待办事项：\n";
      for (const auto& r : records) {
        if (r.kind != "todo") continue;
        out << (r.completed ? "- [已完成] " : "- [待完成] ") << r.title << "\n";
      }
    }
    if (has_memo) {
      out << "备忘录：\n";
      for (const auto& r : records) {
        if (r.kind != "memo") continue;
        if (!r.title.empty()) out << "### " << r.title << "\n";
        out << r.body << "\n\n";
      }
    }
  }
  return out.str();
}

AiStreamRequest BuildChatStreamRequest(const ModelConfig& config, const std::string& system_prompt,
                                       const std::vector<AiChatMessage>& history, const std::string& question,
                                       bool force_web_search, const std::vector<AiChatImage>& current_images) {
  const std::string base = NormalizeModelBaseUrl(config.base_url);
  bool has_any_images = !current_images.empty();
  if (!has_any_images) {
    for (const auto& item : history) {
      if (!item.images.empty()) { has_any_images = true; break; }
    }
  }

  auto data_url = [](const AiChatImage& img) {
    return "data:" + (img.mime_type.empty() ? std::string("image/jpeg") : img.mime_type) + ";base64," + img.base64_data;
  };

  auto build_responses_messages = [&](bool include_system) {
    auto make_msg = [&](const std::string& role, const std::string& text, const std::vector<AiChatImage>& imgs) {
      if (imgs.empty()) return json::Object{{"role", role}, {"content", text}};
      json::Array blocks;
      if (!text.empty()) blocks.push_back(json::Object{{"type", "input_text"}, {"text", text}});
      for (const auto& img : imgs) {
        blocks.push_back(json::Object{{"type", "input_image"}, {"image_url", data_url(img)}});
      }
      return json::Object{{"role", role}, {"content", std::move(blocks)}};
    };
    json::Array msgs;
    if (include_system) msgs.push_back(make_msg("system", system_prompt, {}));
    for (const auto& item : history) msgs.push_back(make_msg(item.role, item.content, item.images));
    msgs.push_back(make_msg("user", question, current_images));
    return msgs;
  };

  auto build_chat_completions_messages = [&](bool include_system) {
    auto make_msg = [&](const std::string& role, const std::string& text, const std::vector<AiChatImage>& imgs) {
      if (imgs.empty()) return json::Object{{"role", role}, {"content", text}};
      json::Array blocks;
      if (!text.empty()) blocks.push_back(json::Object{{"type", "text"}, {"text", text}});
      for (const auto& img : imgs) {
        blocks.push_back(json::Object{{"type", "image_url"}, {"image_url", json::Object{{"url", data_url(img)}}}});
      }
      return json::Object{{"role", role}, {"content", std::move(blocks)}};
    };
    json::Array msgs;
    if (include_system) msgs.push_back(make_msg("system", system_prompt, {}));
    for (const auto& item : history) msgs.push_back(make_msg(item.role, item.content, item.images));
    msgs.push_back(make_msg("user", question, current_images));
    return msgs;
  };

  auto build_dashscope_multimodal_messages = [&]() {
    auto make_msg = [&](const std::string& role, const std::string& text, const std::vector<AiChatImage>& imgs) {
      json::Array blocks;
      for (const auto& img : imgs) blocks.push_back(json::Object{{"image", data_url(img)}});
      blocks.push_back(json::Object{{"text", text}});
      return json::Object{{"role", role}, {"content", std::move(blocks)}};
    };
    json::Array msgs;
    msgs.push_back(make_msg("system", system_prompt, {}));
    for (const auto& item : history) msgs.push_back(make_msg(item.role, item.content, item.images));
    msgs.push_back(make_msg("user", question, current_images));
    return msgs;
  };

  if (config.provider == "deepseek") {
    const std::string endpoint = base.ends_with("/v1") ? (base + "/responses") : (base + "/v1/responses");
    json::Object payload;
    payload["model"] = config.model;
    payload["instructions"] = system_prompt;
    payload["input"] = build_responses_messages(false);
    payload["tools"] = json::Array{json::Object{{"type", "deepseek_web_search"}}};
    payload["max_output_tokens"] = config.output_reserve;
    payload["stream"] = true;
    return {endpoint, json::Dump(payload), {}};
  }
  if (config.provider == "glm") {
    const std::string endpoint = base.ends_with("/chat/completions") ? base : (base + "/chat/completions");
    json::Object ws;
    ws["enable"] = true;
    ws["search_result"] = true;
    json::Object payload;
    payload["model"] = config.model;
    payload["messages"] = build_chat_completions_messages(true);
    payload["tools"] = json::Array{json::Object{{"type", "web_search"}, {"web_search", std::move(ws)}}};
    payload["max_tokens"] = config.output_reserve;
    payload["stream"] = true;
    return {endpoint, json::Dump(payload), {}};
  }
  if (config.provider == "qwen") {
    json::Object search_options;
    search_options["forced_search"] = force_web_search;
    search_options["enable_source"] = true;
    search_options["search_strategy"] = "turbo";
    if (base.ends_with("/compatible-mode/v1") || base.ends_with("/v1")) {
      json::Object payload;
      payload["model"] = config.model;
      payload["messages"] = build_chat_completions_messages(true);
      payload["enable_search"] = true;
      payload["search_options"] = std::move(search_options);
      payload["max_tokens"] = config.output_reserve;
      payload["stream"] = true;
      return {base + "/chat/completions", json::Dump(payload), {}};
    }
    std::string endpoint;
    if (has_any_images) {
      constexpr std::string_view kTextGenSuffix = "/api/v1/services/aigc/text-generation/generation";
      if (base.ends_with(kTextGenSuffix)) {
        endpoint = base.substr(0, base.size() - kTextGenSuffix.size()) + "/api/v1/services/aigc/multimodal-generation/generation";
      } else if (base.ends_with("/generation")) {
        endpoint = base;
      } else {
        endpoint = base + "/api/v1/services/aigc/multimodal-generation/generation";
      }
    } else {
      endpoint = base.ends_with("/generation") ? base : (base + "/api/v1/services/aigc/text-generation/generation");
    }
    json::Object input;
    input["messages"] = has_any_images ? build_dashscope_multimodal_messages() : build_chat_completions_messages(true);
    json::Object parameters;
    parameters["result_format"] = "message";
    parameters["incremental_output"] = true;
    parameters["enable_search"] = true;
    parameters["search_options"] = std::move(search_options);
    parameters["max_tokens"] = config.output_reserve;
    json::Object payload;
    payload["model"] = config.model;
    payload["input"] = std::move(input);
    payload["parameters"] = std::move(parameters);
    return {endpoint, json::Dump(payload), {{"X-DashScope-SSE", "enable"}}};
  }
  if (config.provider == "doubao") {
    const std::string endpoint = base.ends_with("/responses") ? base : (base + "/responses");
    json::Object tool;
    tool["type"] = "web_search";
    tool["limit"] = 8;
    tool["max_keyword"] = 3;
    json::Object payload;
    payload["model"] = config.model;
    payload["input"] = build_responses_messages(true);
    payload["tools"] = json::Array{std::move(tool)};
    payload["max_output_tokens"] = config.output_reserve;
    payload["stream"] = true;
    return {endpoint, json::Dump(payload), {}};
  }
  throw std::runtime_error("不支持的模型服务商。");
}

ModelHttpRequest BuildSummaryRequest(const ModelConfig& config, const std::string& existing_summary,
                                     const std::vector<AiTurn>& older_turns) {
  std::ostringstream content;
  content << "请将以下玩家与游戏攻略助手的较早对话压缩为一份精炼、客观的中文摘要，保留已讨论的关键任务、BOSS、装备选择、已尝试方案与结论，不要编造新信息，字数控制在 600 字以内。\n\n";
  if (!existing_summary.empty()) {
    content << "【已有较早摘要】\n" << existing_summary << "\n\n";
  }
  content << "【新增较早对话】\n";
  for (const auto& turn : older_turns) {
    const auto atts = ParseAttachmentsJson(turn.attachments_json);
    content << "玩家：" << turn.question;
    if (!atts.empty()) content << "（本轮附带 " << atts.size() << " 张游戏截图）";
    content << "\n助手：" << turn.answer << "\n\n";
  }

  const std::string sys = "你是对话摘要整理助手，只基于给定对话提炼事实摘要，无需联网搜索。";
  const std::string user_text = content.str();
  const int max_out = std::min(1024, config.output_reserve);
  const std::string base = NormalizeModelBaseUrl(config.base_url);

  if (config.provider == "deepseek") {
    const std::string endpoint = base.ends_with("/v1") ? (base + "/responses") : (base + "/v1/responses");
    json::Object payload;
    payload["model"] = config.model;
    payload["instructions"] = sys;
    payload["input"] = user_text;
    payload["max_output_tokens"] = max_out;
    payload["stream"] = false;
    return {endpoint, json::Dump(payload)};
  }
  if (config.provider == "glm") {
    const std::string endpoint = base.ends_with("/chat/completions") ? base : (base + "/chat/completions");
    json::Object payload;
    payload["model"] = config.model;
    payload["messages"] = json::Array{
        json::Object{{"role", "system"}, {"content", sys}},
        json::Object{{"role", "user"}, {"content", user_text}},
    };
    payload["max_tokens"] = max_out;
    payload["stream"] = false;
    return {endpoint, json::Dump(payload)};
  }
  if (config.provider == "qwen") {
    if (base.ends_with("/compatible-mode/v1") || base.ends_with("/v1")) {
      json::Object payload;
      payload["model"] = config.model;
      payload["messages"] = json::Array{
          json::Object{{"role", "system"}, {"content", sys}},
          json::Object{{"role", "user"}, {"content", user_text}},
      };
      payload["enable_search"] = false;
      payload["max_tokens"] = max_out;
      payload["stream"] = false;
      return {base + "/chat/completions", json::Dump(payload)};
    }
    const std::string endpoint = base.ends_with("/generation")
        ? base
        : (base + "/api/v1/services/aigc/text-generation/generation");
    json::Object input;
    input["messages"] = json::Array{
        json::Object{{"role", "system"}, {"content", sys}},
        json::Object{{"role", "user"}, {"content", user_text}},
    };
    json::Object parameters;
    parameters["result_format"] = "message";
    parameters["enable_search"] = false;
    parameters["max_tokens"] = max_out;
    json::Object payload;
    payload["model"] = config.model;
    payload["input"] = std::move(input);
    payload["parameters"] = std::move(parameters);
    return {endpoint, json::Dump(payload)};
  }
  if (config.provider == "doubao") {
    const std::string endpoint = base.ends_with("/responses") ? base : (base + "/responses");
    json::Object payload;
    payload["model"] = config.model;
    payload["input"] = json::Array{
        json::Object{{"role", "system"}, {"content", sys}},
        json::Object{{"role", "user"}, {"content", user_text}},
    };
    payload["max_output_tokens"] = max_out;
    payload["stream"] = false;
    return {endpoint, json::Dump(payload)};
  }
  throw std::runtime_error("不支持的模型服务商。");
}

std::string ExtractSummaryText(std::string_view provider_id, const ModelHttpResponse& response) {
  (void)provider_id;
  if (response.cancelled || response.timed_out || response.transport_error != 0 || response.status_code < 200 || response.status_code >= 300) {
    return {};
  }
  const auto parsed = json::Parse(response.body);
  if (!parsed || !parsed->IsObject()) return {};
  if (parsed->Get("error") && !parsed->Get("error")->IsNull()) return {};
  auto text = ExtractTextFromCompletedObject(*parsed);
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n')) text.erase(text.begin());
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) text.pop_back();
  return text;
}

AiStreamResult SendAiStreamPost(const AiStreamRequest& request, std::string_view api_key,
                                const std::shared_ptr<AiCancelHandle>& cancel, bool allow_loopback_http,
                                const AiStreamChunkCallback& on_chunk) {
  AiStreamResult result;
  if (cancel && cancel->cancelled.load()) { result.cancelled = true; return result; }
  const auto parts = SplitUrl(request.url, allow_loopback_http);
  if (!parts) { result.transport_error = ERROR_INVALID_PARAMETER; return result; }

  const std::wstring agent = Utf8ToWide("XinGameMate/" + std::string(kVersion));
  HttpHandle session{WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
  if (!session.value) { result.transport_error = static_cast<int>(GetLastError()); return result; }
  WinHttpSetTimeouts(session.value, 5000, 10000, 15000, 90000);

  HttpHandle connection{WinHttpConnect(session.value, parts->host.c_str(), parts->port, 0)};
  if (!connection.value) { result.transport_error = static_cast<int>(GetLastError()); return result; }

  const DWORD flags = parts->secure ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET req = WinHttpOpenRequest(connection.value, L"POST", parts->path.c_str(), nullptr,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!req) { result.transport_error = static_cast<int>(GetLastError()); return result; }

  struct RequestGuard {
    std::shared_ptr<AiCancelHandle> cancel;
    HINTERNET req;
    ~RequestGuard() {
      if (cancel) {
        std::lock_guard lock(cancel->mutex);
        if (cancel->active_request == req) {
          WinHttpCloseHandle(req);
          cancel->active_request = nullptr;
        }
      } else if (req) {
        WinHttpCloseHandle(req);
      }
    }
  } guard{cancel, req};

  if (cancel) {
    std::lock_guard lock(cancel->mutex);
    if (cancel->cancelled.load()) {
      WinHttpCloseHandle(req);
      guard.req = nullptr;
      result.cancelled = true;
      return result;
    }
    cancel->active_request = req;
  }

  DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
  if (!WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) {
    result.transport_error = static_cast<int>(GetLastError());
    return result;
  }

  std::wstring headers = L"Content-Type: application/json\r\nAccept: text/event-stream, application/json\r\nAuthorization: Bearer ";
  headers += Utf8ToWide(api_key);
  headers += L"\r\n";
  for (const auto& [k, v] : request.extra_headers) {
    headers += Utf8ToWide(k) + L": " + Utf8ToWide(v) + L"\r\n";
  }
  WideSecretWipe wipe{headers};

  if (cancel && cancel->cancelled.load()) { result.cancelled = true; return result; }
  if (!WinHttpSendRequest(req, headers.c_str(), static_cast<DWORD>(headers.size()),
                          const_cast<char*>(request.body.data()), static_cast<DWORD>(request.body.size()),
                          static_cast<DWORD>(request.body.size()), 0) ||
      !WinHttpReceiveResponse(req, nullptr)) {
    const DWORD err = GetLastError();
    if (cancel && cancel->cancelled.load()) result.cancelled = true;
    else if (err == ERROR_WINHTTP_TIMEOUT) result.timed_out = true;
    else result.transport_error = static_cast<int>(err);
    return result;
  }

  DWORD status = 0;
  DWORD status_size = sizeof(status);
  if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) {
    result.transport_error = static_cast<int>(GetLastError());
    return result;
  }
  result.status_code = static_cast<int>(status);

  constexpr size_t kMaxErrorBytes = 256 * 1024;
  constexpr size_t kMaxStreamBytes = 16 * 1024 * 1024;
  size_t total_read = 0;
  char buffer[16384];
  while (!(cancel && cancel->cancelled.load())) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(req, &available)) {
      const DWORD err = GetLastError();
      if (cancel && cancel->cancelled.load()) result.cancelled = true;
      else if (err == ERROR_WINHTTP_TIMEOUT) result.timed_out = true;
      else result.transport_error = static_cast<int>(err);
      return result;
    }
    if (available == 0) break;
    const DWORD to_read = std::min<DWORD>(available, static_cast<DWORD>(sizeof(buffer)));
    DWORD read = 0;
    if (!WinHttpReadData(req, buffer, to_read, &read)) {
      const DWORD err = GetLastError();
      if (cancel && cancel->cancelled.load()) result.cancelled = true;
      else if (err == ERROR_WINHTTP_TIMEOUT) result.timed_out = true;
      else result.transport_error = static_cast<int>(err);
      return result;
    }
    if (read == 0) break;
    total_read += read;
    if (result.status_code < 200 || result.status_code >= 300) {
      if (result.raw_body.size() < kMaxErrorBytes) {
        result.raw_body.append(buffer, std::min<size_t>(read, kMaxErrorBytes - result.raw_body.size()));
      }
    } else {
      if (total_read > kMaxStreamBytes) {
        result.transport_error = ERROR_INSUFFICIENT_BUFFER;
        return result;
      }
      if (on_chunk) on_chunk(std::string_view(buffer, read));
    }
  }
  if (cancel && cancel->cancelled.load()) result.cancelled = true;
  return result;
}

AiChatService::AiChatService(LocalData& data, bool allow_loopback_http, AiUpdateNotifier notifier,
                             AiStreamTransport stream_transport, ModelHttpTransport summary_transport)
    : data_(data),
      allow_loopback_http_(allow_loopback_http),
      notifier_(std::move(notifier)),
      stream_transport_(std::move(stream_transport)),
      summary_transport_(std::move(summary_transport)) {}

AiChatService::~AiChatService() { Shutdown(); }

void AiChatService::ReapFinishedLocked() {
  for (auto& t : retired_) if (t.joinable()) t.join();
  retired_.clear();
}

ModelConfig AiChatService::ResolveModelConfig(const std::string& requested_model_id, const std::string& conversation_model_id) {
  std::string target_id = requested_model_id;
  if (target_id.empty()) target_id = conversation_model_id;
  if (target_id.empty()) target_id = data_.DefaultModelConfigId();
  if (target_id.empty()) {
    throw std::runtime_error("尚未选择可用的大模型配置，请先在主界面「模型配置」中添加并设为默认，或在上方下拉框中选择模型。");
  }
  const auto config = data_.FindModelConfig(target_id);
  if (!config) throw std::runtime_error("所选的模型配置已不存在，请重新选择模型。");
  if (!config->has_credential) throw std::runtime_error("该模型尚未保存 API 密钥，请前往主界面「模型配置」补充。");
  if (config->verify_status == "no_web_search") {
    throw std::runtime_error("当前模型配置已被标记为「不支持联网」，请更换支持对话内联网检索的模型配置。");
  }
  return *config;
}

AiSendResult AiChatService::SendQuestion(const GameEntry& game, const std::string& conversation_id,
                                         const std::string& question, const std::string& requested_model_id,
                                         const std::vector<EncodedImage>& attachments) {
  if (shutting_down_.load()) throw std::runtime_error("程序正在退出，无法发送新问题。");
  if (attachments.size() > static_cast<size_t>(kMaxTurnAttachments)) {
    throw std::runtime_error("单轮提问最多附带 5 张截图。");
  }
  std::optional<AiConversation> conv;
  if (!conversation_id.empty()) {
    conv = data_.FindConversation(game.id, conversation_id);
    if (!conv) throw std::runtime_error("这组对话已不存在，请新建对话或刷新后重试。");
  }
  const auto model = ResolveModelConfig(requested_model_id, conv ? conv->model_config_id : "");

  if (conv) {
    std::lock_guard lock(mutex_);
    if (jobs_.contains(conv->id)) throw std::runtime_error("当前对话正在生成回答，请等待完成或先点击停止生成。");
  } else {
    conv = data_.CreateConversation(game.id, "", model.id);
  }
  if (conv->model_config_id != model.id) {
    data_.SetConversationModel(game.id, conv->id, model.id);
    conv->model_config_id = model.id;
  }

  std::string effective_question = question;
  const bool blank_question = effective_question.find_first_not_of(" \t\r\n") == std::string::npos;
  if (blank_question && !attachments.empty()) {
    effective_question = "请结合截图内容为我解答。";
  }

  std::vector<AiAttachmentMeta> saved_attachments;
  saved_attachments.reserve(attachments.size());
  try {
    for (const auto& img : attachments) {
      saved_attachments.push_back(data_.SaveAttachmentFile(game.id, img));
    }
  } catch (...) {
    if (!saved_attachments.empty()) data_.DeleteAttachmentFiles(game.id, saved_attachments);
    throw;
  }

  AiTurn draft;
  draft.question = effective_question;
  draft.attachments_json = SerializeAttachmentsJson(saved_attachments);
  draft.status = "streaming";
  draft.stage = "preparing";
  draft.provider = model.provider;
  draft.model = model.model;
  draft.model_name = model.name;
  AiTurn turn;
  try {
    turn = data_.CreateTurn(game.id, conv->id, std::move(draft));
  } catch (...) {
    if (!saved_attachments.empty()) data_.DeleteAttachmentFiles(game.id, saved_attachments);
    throw;
  }
  conv = data_.FindConversation(game.id, conv->id);
  LaunchJob(game, *conv, turn, model);
  return {*conv, turn};
}

AiSendResult AiChatService::RetryTurn(const GameEntry& game, const std::string& conversation_id,
                                      const std::string& turn_id, const std::string& requested_model_id,
                                      bool force_web_search) {
  if (shutting_down_.load()) throw std::runtime_error("程序正在退出，无法重试提问。");
  const auto conv = data_.FindConversation(game.id, conversation_id);
  if (!conv) throw std::runtime_error("这组对话已不存在。");
  const auto model = ResolveModelConfig(requested_model_id, conv->model_config_id);
  {
    std::lock_guard lock(mutex_);
    if (jobs_.contains(conv->id)) throw std::runtime_error("当前对话正在生成回答，请先等待完成或停止生成。");
  }
  if (conv->model_config_id != model.id) {
    data_.SetConversationModel(game.id, conv->id, model.id);
  }
  const auto turn = data_.ResetTurnForRetry(game.id, conv->id, turn_id, model.provider, model.model, model.name, force_web_search);
  const auto updated_conv = *data_.FindConversation(game.id, conv->id);
  LaunchJob(game, updated_conv, turn, model, force_web_search);
  return {updated_conv, turn};
}

void AiChatService::LaunchJob(const GameEntry& game, const AiConversation& conversation, const AiTurn& turn,
                              const ModelConfig& model_snapshot, bool force_web_search) {
  auto job = std::make_shared<ActiveJob>();
  job->game_id = game.id;
  job->conversation_id = conversation.id;
  job->turn_id = turn.id;
  {
    std::lock_guard lock(mutex_);
    ReapFinishedLocked();
    if (jobs_.contains(conversation.id)) throw std::runtime_error("当前对话正在生成回答。");
    jobs_[conversation.id] = job;
    job->worker = std::thread([this, game, conv_id = conversation.id, turn_id = turn.id,
                               question = turn.question, model_snapshot, cancel = job->cancel, force_web_search]() {
      RunWorker(game, conv_id, turn_id, question, model_snapshot, cancel, force_web_search);
      {
        std::lock_guard guard(mutex_);
        const auto it = jobs_.find(conv_id);
        if (it != jobs_.end() && it->second->cancel == cancel) {
          if (it->second->worker.joinable()) retired_.push_back(std::move(it->second->worker));
          jobs_.erase(it);
        }
      }
      if (notifier_ && !shutting_down_.load()) notifier_(game.id, conv_id);
    });
  }
  if (notifier_) notifier_(game.id, conversation.id);
}

bool AiChatService::StopConversation(const std::string& conversation_id) {
  std::shared_ptr<ActiveJob> target;
  {
    std::lock_guard lock(mutex_);
    const auto it = jobs_.find(conversation_id);
    if (it != jobs_.end()) target = it->second;
  }
  if (!target) return false;
  target->cancel->Cancel();
  return true;
}

void AiChatService::CancelForGame(const std::string& game_id) {
  std::vector<std::shared_ptr<ActiveJob>> targets;
  {
    std::lock_guard lock(mutex_);
    for (const auto& [id, job] : jobs_) {
      if (job->game_id == game_id) targets.push_back(job);
    }
  }
  for (const auto& job : targets) job->cancel->Cancel();
}

bool AiChatService::IsGenerating(const std::string& conversation_id) const {
  std::lock_guard lock(mutex_);
  return jobs_.contains(conversation_id);
}

void AiChatService::Shutdown() {
  shutting_down_.store(true);
  std::vector<std::shared_ptr<ActiveJob>> active;
  std::vector<std::thread> to_join;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, job] : jobs_) active.push_back(job);
  }
  for (const auto& job : active) job->cancel->Cancel();
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, job] : jobs_) {
      if (job->worker.joinable()) to_join.push_back(std::move(job->worker));
    }
    jobs_.clear();
    for (auto& t : retired_) if (t.joinable()) to_join.push_back(std::move(t));
    retired_.clear();
  }
  for (auto& t : to_join) if (t.joinable()) t.join();
}

void AiChatService::WaitAllForTests() {
  while (true) {
    std::thread worker;
    {
      std::lock_guard lock(mutex_);
      if (!jobs_.empty()) {
        auto it = jobs_.begin();
        if (it->second->worker.joinable()) worker = std::move(it->second->worker);
        jobs_.erase(it);
      } else if (!retired_.empty()) {
        worker = std::move(retired_.back());
        retired_.pop_back();
      } else {
        break;
      }
    }
    if (worker.joinable()) worker.join();
  }
}

void AiChatService::RunWorker(GameEntry game, std::string conversation_id, std::string turn_id, std::string question,
                              ModelConfig model_snapshot, std::shared_ptr<AiCancelHandle> cancel,
                              bool force_web_search) {
  auto notify = [&]() {
    if (notifier_) notifier_(game.id, conversation_id);
  };
  auto persist = [&](const std::string& status, const std::string& stage,
                     const std::string& answer, const std::string& reasoning,
                     const std::vector<SourceCitation>& sources,
                     const std::string& error_code, const std::string& error_message,
                     bool skipped_history_images = false) -> bool {
    try {
      const bool ok = data_.UpdateTurnProgress(game.id, conversation_id, turn_id, status, stage,
                                               answer, reasoning, SerializeCitationsJson(sources),
                                               error_code, error_message, skipped_history_images);
      if (ok) notify();
      return ok;
    } catch (const std::exception&) {
      Log("ai.turn_persist_failed");
      return false;
    }
  };

  try {
    // Capture credential once at start so deleting the ModelConfig mid-flight lets this request finish on its snapshot.
    std::string secret_snapshot;
    struct SecretWipe { std::string& s; ~SecretWipe() { if (!s.empty()) SecureZeroMemory(s.data(), s.size()); } } wipe_secret{secret_snapshot};
    data_.UseCredential(ModelCredentialId(model_snapshot.id), [&](std::string_view secret) {
      secret_snapshot = std::string(secret);
    });

    // 1. Read complete game records (including completed todos), conversation state, and current turn attachments.
    const auto records = data_.ReadRecords(game.id);
    const auto conv = data_.FindConversation(game.id, conversation_id);
    if (!conv) return;
    const auto all_turns = data_.ListTurns(game.id, conversation_id);
    const auto current_turn = data_.FindTurn(game.id, conversation_id, turn_id);
    if (!current_turn) return;

    const auto current_metas = ParseAttachmentsJson(current_turn->attachments_json);
    std::vector<AiChatImage> current_images;
    current_images.reserve(current_metas.size());
    for (const auto& meta : current_metas) {
      const auto bytes = data_.ReadAttachmentBytes(game.id, meta.file);
      if (!bytes) {
        persist("failed", "", "", "", {}, "attachment_missing",
                "本轮附带的截图文件已丢失，无法重试。请重新截图后再提问。");
        return;
      }
      current_images.push_back({"image/jpeg", Base64Encode(*bytes), meta.width, meta.height});
    }

    const std::string system_prompt = BuildGameContextPrompt(game.name, game.source_name, records, force_web_search);
    const int input_budget = std::max(1024, model_snapshot.context_window - model_snapshot.output_reserve);
    const int search_reserve = std::clamp(input_budget / 6, 1024, 6144);
    const int base_tokens = EstimateTokens(system_prompt) + EstimateTokens(question) + 48 +
                            static_cast<int>(current_images.size()) * kEstimatedTokensPerImage;

    // Rule Q27: If full game records + system + current question alone exceed model budget, stop without sending.
    if (base_tokens + search_reserve > input_budget) {
      persist("failed", "", "", "", {}, "records_too_large",
              "当前游戏的完整待办、备忘录或本轮截图已超出所选模型的可用上下文容量，本次提问未发送。请更换更大上下文的模型，或精简部分记录与截图后重试。");
      return;
    }

    // Collect ONLY chronologically preceding completed turns (excluding current turn, failed, and interrupted turns).
    std::vector<AiTurn> completed_turns;
    for (const auto& t : all_turns) {
      if (t.id == turn_id) break;
      if (t.status == "completed") completed_turns.push_back(t);
    }

    std::string active_summary = conv->summary;
    std::vector<AiTurn> unsummarized;
    if (!conv->summary_through_turn_id.empty()) {
      bool passed = false;
      for (const auto& t : completed_turns) {
        if (passed) unsummarized.push_back(t);
        else if (t.id == conv->summary_through_turn_id) passed = true;
      }
      if (!passed) {
        // Fallback if summary marker was somehow not found.
        active_summary.clear();
        unsummarized = completed_turns;
      }
    } else {
      unsummarized = completed_turns;
    }

    auto history_msgs = BuildHistoryMessages(active_summary, unsummarized, &data_, game.id, current_images.size());
    if (base_tokens + EstimateMessagesTokens(history_msgs) + search_reserve > input_budget) {
      // On-demand summarization: keep 2..4 most recent turns verbatim (converging by remaining budget).
      size_t keep_recent = 0;
      const int summary_allowance = std::min(1200, std::max(300, (input_budget - base_tokens - search_reserve) / 3));
      for (size_t candidate : {size_t{4}, size_t{3}, size_t{2}}) {
        if (unsummarized.size() <= candidate) continue;
        std::vector<AiTurn> recent(unsummarized.end() - static_cast<ptrdiff_t>(candidate), unsummarized.end());
        if (base_tokens + summary_allowance +
            EstimateMessagesTokens(BuildHistoryMessages("", recent, &data_, game.id, current_images.size())) +
            search_reserve <= input_budget) {
          keep_recent = candidate;
          break;
        }
      }
      if (keep_recent == 0 && unsummarized.size() > 1) {
        std::vector<AiTurn> recent_one(unsummarized.end() - 1, unsummarized.end());
        if (base_tokens + summary_allowance +
            EstimateMessagesTokens(BuildHistoryMessages("", recent_one, &data_, game.id, current_images.size())) +
            search_reserve <= input_budget) {
          keep_recent = 1;
        }
      }

      const size_t to_summarize_count = unsummarized.size() > keep_recent ? (unsummarized.size() - keep_recent) : 0;
      if (to_summarize_count == 0) {
        persist("failed", "", "", "", {}, "context_overflow",
                "整理历史后，完整请求与输出预留仍超出所选模型上下文容量。请更换更大上下文的模型或精简游戏记录后重试。");
        return;
      }

      if (cancel->cancelled.load()) {
        persist("interrupted", "", "", "", {}, "interrupted", "本次回答在准备阶段已中断，可点击重试。");
        return;
      }
      if (!persist("streaming", "summarizing", "", "", {}, "", "")) return;

      std::vector<AiTurn> older(unsummarized.begin(), unsummarized.begin() + static_cast<ptrdiff_t>(to_summarize_count));
      std::vector<AiTurn> recent(unsummarized.begin() + static_cast<ptrdiff_t>(to_summarize_count), unsummarized.end());
      const auto summary_req = BuildSummaryRequest(model_snapshot, active_summary, older);
      ModelHttpResponse summary_resp = summary_transport_
          ? summary_transport_(summary_req, secret_snapshot, cancel->cancelled, allow_loopback_http_)
          : SendModelHttpPost(summary_req, secret_snapshot, cancel->cancelled, allow_loopback_http_);
      const std::string generated_summary = ExtractSummaryText(model_snapshot.provider, summary_resp);

      if (cancel->cancelled.load()) {
        persist("interrupted", "", "", "", {}, "interrupted", "本次回答在整理历史摘要阶段已中断，可点击重试。");
        return;
      }
      if (generated_summary.empty()) {
        persist("failed", "", "", "", {}, "summary_failed",
                "历史对话摘要生成失败，本次提问已停止。原有对话记录与旧摘要已完整保留，请手动重试或更换模型。");
        return;
      }

      // Persist updated summary (never modifies raw turns).
      if (!data_.SaveConversationSummary(game.id, conversation_id, generated_summary, older.back().id)) {
        return;
      }
      active_summary = generated_summary;
      unsummarized = std::move(recent);
      history_msgs = BuildHistoryMessages(active_summary, unsummarized, &data_, game.id, current_images.size());

      if (base_tokens + EstimateMessagesTokens(history_msgs) + search_reserve > input_budget) {
        persist("failed", "", "", "", {}, "context_overflow",
                "整理历史摘要后，完整请求与输出预留仍超出所选模型上下文容量。请更换更大上下文的模型或精简游戏记录后重试。");
        return;
      }
    }

    if (cancel->cancelled.load()) {
      persist("interrupted", "", "", "", {}, "interrupted", "本次回答在联网检索阶段已中断，可点击重试。");
      return;
    }

    bool has_history_images = false;
    for (const auto& m : history_msgs) {
      if (!m.images.empty()) { has_history_images = true; break; }
    }

    // 2. Execute real-time streaming request with built-in web search & vision-unsupported fallback (ADR 0011 / ADR 0012).
    if (!persist("streaming", "searching", "", "", {}, "", "")) return;

    struct StreamAttemptOutcome {
      bool done = false;
      bool retry_without_history_images = false;
    };

    auto run_stream_attempt = [&](const AiStreamRequest& stream_req, bool req_had_images,
                                  bool allow_skip_history_retry, bool skipped_history_images) -> StreamAttemptOutcome {
      std::string buffered_answer;
      std::string buffered_reasoning;
      std::vector<SourceCitation> verified_sources;
      std::set<std::string> seen_urls;
      bool search_invoked = false;
      bool search_failed = false;
      bool flushed_answer = false;
      bool saw_sse = false;
      std::string sse_line_buf;
      std::string raw_non_sse;
      std::string stream_error_payload;
      std::string current_event;
      auto last_flush = std::chrono::steady_clock::now();

      auto maybe_flush = [&](bool force) {
        if (search_failed && verified_sources.empty()) return;
        const bool has_text = !buffered_answer.empty();
        if (!has_text && buffered_reasoning.empty() && verified_sources.empty()) return;
        const bool first_answer_token = !flushed_answer && has_text;
        const auto now = std::chrono::steady_clock::now();
        if (!force && !first_answer_token && now - last_flush < std::chrono::milliseconds(100)) return;
        last_flush = now;
        if (has_text) flushed_answer = true;
        persist("streaming", has_text ? "answering" : "searching", buffered_answer, buffered_reasoning,
                verified_sources, "", "", skipped_history_images);
      };

      auto process_json_event = [&](const json::Value& obj) {
        if (!obj.IsObject()) return;
        const auto type = obj.GetString("type");
        if (type == "error" || type == "response.failed" || (obj.Get("error") && !obj.Get("error")->IsNull())) {
          stream_error_payload = json::Dump(obj);
          return;
        }

        const size_t before_sources = verified_sources.size();
        InspectSearchToolState(obj, search_invoked, search_failed);
        CollectCitationsFromObject(obj, verified_sources, seen_urls);

        if (type == "response.output_text.delta") {
          buffered_answer += obj.GetString("delta");
        } else if (type == "response.reasoning_text.delta" || type == "response.reasoning_summary_text.delta") {
          buffered_reasoning += obj.GetString("delta");
        } else if (type == "response.completed" || type == "response.done") {
          if (buffered_answer.empty()) {
            if (const auto* resp = obj.Get("response"); resp && resp->IsObject()) {
              buffered_answer = ExtractTextFromCompletedObject(*resp);
            } else {
              buffered_answer = ExtractTextFromCompletedObject(obj);
            }
          }
        } else {
          if (const auto* choices = obj.Get("choices"); choices && choices->IsArray()) {
            for (const auto& choice : *choices->AsArray()) {
              if (!choice.IsObject()) continue;
              if (const auto* delta = choice.Get("delta"); delta && delta->IsObject()) {
                buffered_answer += ExtractMessageContentText(delta->Get("content"));
                buffered_reasoning += delta->GetString("reasoning_content");
              } else if (const auto* msg = choice.Get("message"); msg && msg->IsObject() && buffered_answer.empty()) {
                buffered_answer += ExtractMessageContentText(msg->Get("content"));
                buffered_reasoning += msg->GetString("reasoning_content");
              }
            }
          }
          // Qwen DashScope native SSE chunk (both text-generation string content & multimodal-generation array content)
          if (const auto* output = obj.Get("output"); output && output->IsObject()) {
            if (const auto* choices = output->Get("choices"); choices && choices->IsArray()) {
              for (const auto& choice : *choices->AsArray()) {
                if (!choice.IsObject()) continue;
                if (const auto* msg = choice.Get("message"); msg && msg->IsObject()) {
                  buffered_answer += ExtractMessageContentText(msg->Get("content"));
                  buffered_reasoning += msg->GetString("reasoning_content");
                }
              }
            }
          }
        }

        maybe_flush(verified_sources.size() > before_sources);
      };

      auto on_chunk = [&](std::string_view chunk) {
        if (cancel->cancelled.load()) return;
        if (!saw_sse && raw_non_sse.size() < 2 * 1024 * 1024) raw_non_sse.append(chunk);
        sse_line_buf.append(chunk);
        size_t newline = 0;
        while ((newline = sse_line_buf.find('\n')) != std::string::npos) {
          std::string line = sse_line_buf.substr(0, newline);
          sse_line_buf.erase(0, newline + 1);
          if (!line.empty() && line.back() == '\r') line.pop_back();
          if (line.empty()) { current_event.clear(); continue; }
          if (line.starts_with("event:")) { current_event = line.substr(6); continue; }
          if (line.starts_with("data:")) {
            saw_sse = true;
            std::string_view payload(line.data() + 5, line.size() - 5);
            while (!payload.empty() && payload.front() == ' ') payload.remove_prefix(1);
            if (payload.empty() || payload == "[DONE]") continue;
            if (const auto parsed = json::Parse(payload)) process_json_event(*parsed);
          }
        }
      };

      Log("ai.chat_started");
      AiStreamResult stream_result = stream_transport_
          ? stream_transport_(stream_req, secret_snapshot, cancel, allow_loopback_http_, on_chunk)
          : SendAiStreamPost(stream_req, secret_snapshot, cancel, allow_loopback_http_, on_chunk);

      if (!cancel->cancelled.load() && stream_result.status_code >= 200 && stream_result.status_code < 300) {
        if (!sse_line_buf.empty() && sse_line_buf.starts_with("data:")) {
          on_chunk("\n");
        } else if (!saw_sse && !raw_non_sse.empty()) {
          if (const auto parsed = json::Parse(raw_non_sse)) {
            process_json_event(*parsed);
            if (buffered_answer.empty()) buffered_answer = ExtractTextFromCompletedObject(*parsed);
          }
        }
      }

      if (cancel->cancelled.load() || stream_result.cancelled) {
        Log("ai.chat_interrupted");
        if (flushed_answer && !buffered_answer.empty()) {
          persist("interrupted", "", buffered_answer, buffered_reasoning, verified_sources,
                  "interrupted", "回答已中断，已保留中断前收到的内容。", skipped_history_images);
        } else {
          persist("interrupted", "", "", "", {},
                  "interrupted", "回答在联网检索阶段已中断，可点击重试。", skipped_history_images);
        }
        return {true, false};
      }

      if (stream_result.timed_out || stream_result.transport_error != 0 ||
          stream_result.status_code < 200 || stream_result.status_code >= 300 || !stream_error_payload.empty()) {
        const int effective_status = !stream_error_payload.empty() && stream_result.status_code == 200 ? 400 : stream_result.status_code;
        const auto& err_body = !stream_error_payload.empty() ? stream_error_payload : stream_result.raw_body;
        const auto [code, msg] = ClassifyStreamFailure(effective_status, stream_result.transport_error,
                                                       stream_result.timed_out, err_body, secret_snapshot, req_had_images);
        if (code == "vision_unsupported" && allow_skip_history_retry) {
          Log("ai.chat_retry_skip_history_images");
          return {false, true};
        }
        Log("ai.chat_failed", effective_status);
        persist("failed", "", "", "", {}, code, msg, skipped_history_images);
        return {true, false};
      }

      if (search_failed && verified_sources.empty()) {
        Log("ai.chat_search_failed");
        persist("failed", "", "", "", {}, "search_failed",
                "联网检索失败：服务端联网工具未能获取有效结果，请稍后手动重试。", skipped_history_images);
        return {true, false};
      }

      if ((search_invoked || force_web_search) && verified_sources.empty()) {
        Log("ai.chat_no_sources");
        persist("failed", "", "", "", {}, "no_sources",
                force_web_search
                    ? "本次联网重答未获取到外部来源引用，请调整问题关键词后重试，或更换支持强制联网的模型配置。"
                    : "未找到相关资料。请调整问题关键词后手动重试，或更换支持对话内联网的模型配置。",
                skipped_history_images);
        return {true, false};
      }

      auto trimmed_answer = buffered_answer;
      while (!trimmed_answer.empty() && (trimmed_answer.front() == ' ' || trimmed_answer.front() == '\t' || trimmed_answer.front() == '\r' || trimmed_answer.front() == '\n')) {
        trimmed_answer.erase(trimmed_answer.begin());
      }
      if (trimmed_answer.empty()) {
        persist("failed", "", "", "", {}, "empty_answer", "模型未返回有效回答内容，请手动重试。", skipped_history_images);
        return {true, false};
      }

      Log("ai.chat_completed", static_cast<int>(verified_sources.size()));
      persist("completed", "", buffered_answer, buffered_reasoning, verified_sources, "", "", skipped_history_images);
      return {true, false};
    };

    const bool initial_has_images = !current_images.empty() || has_history_images;
    const auto stream_req = BuildChatStreamRequest(model_snapshot, system_prompt, history_msgs, question,
                                                   force_web_search, current_images);
    const auto first_outcome = run_stream_attempt(stream_req, initial_has_images,
                                                  current_images.empty() && has_history_images, false);
    if (!first_outcome.done && first_outcome.retry_without_history_images && !cancel->cancelled.load()) {
      for (auto& m : history_msgs) m.images.clear();
      const auto text_only_req = BuildChatStreamRequest(model_snapshot, system_prompt, history_msgs, question,
                                                        force_web_search, {});
      run_stream_attempt(text_only_req, false, false, true);
    }
  } catch (const std::exception& reason) {
    Log("ai.chat_exception");
    persist("failed", "", "", "", {}, "request_failed", reason.what());
  }
}

}  // namespace gamemate
