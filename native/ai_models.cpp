#include "ai_models.h"

#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>
#include <stdexcept>
#include "json_mini.h"
#include "policy.h"
#include "runtime.h"

namespace gamemate {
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

std::string CurrentUtcIso8601() {
  SYSTEMTIME st{};
  GetSystemTime(&st);
  char buffer[32]{};
  std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
  return buffer;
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
  const std::string normalized_url(url);
  if (!seen.insert(normalized_url).second) return;
  std::string clean_title(title);
  if (clean_title.empty()) clean_title = normalized_url;
  if (clean_title.size() > 240) clean_title.resize(240);
  out.push_back({std::move(clean_title), normalized_url});
}

void CollectAnnotations(const json::Array* annotations, std::vector<SourceCitation>& out, std::set<std::string>& seen) {
  if (!annotations) return;
  for (const auto& item : *annotations) {
    if (!item.IsObject()) continue;
    const auto* nested = item.Get("url_citation");
    if (nested && nested->IsObject()) {
      AddCitation(out, seen, nested->GetString("title"), nested->GetString("url"));
    }
    const auto url = item.GetString("url");
    if (!url.empty()) {
      AddCitation(out, seen, item.GetString("title"), url);
    }
    const auto link = item.GetString("link");
    if (!link.empty()) {
      AddCitation(out, seen, item.GetString("title"), link);
    }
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

std::vector<SourceCitation> ExtractCitations(std::string_view provider_id, const json::Value& root) {
  std::vector<SourceCitation> sources;
  std::set<std::string> seen;

  // Responses API shape (DeepSeek / Doubao / Qwen Responses)
  if (const auto* output = root.Get("output")) {
    if (const auto* output_array = output->AsArray()) {
      for (const auto& entry : *output_array) {
        if (!entry.IsObject()) continue;
        CollectAnnotations(entry.Get("annotations") ? entry.Get("annotations")->AsArray() : nullptr, sources, seen);
        CollectSearchItems(entry.Get("results") ? entry.Get("results")->AsArray() : nullptr, sources, seen);
        if (const auto* action = entry.Get("action")) {
          CollectSearchItems(action->Get("sources") ? action->Get("sources")->AsArray() : nullptr, sources, seen);
        }
        if (const auto* content = entry.Get("content"); content && content->IsArray()) {
          for (const auto& block : *content->AsArray()) {
            if (!block.IsObject()) continue;
            CollectAnnotations(block.Get("annotations") ? block.Get("annotations")->AsArray() : nullptr, sources, seen);
            CollectAnnotations(block.Get("citations") ? block.Get("citations")->AsArray() : nullptr, sources, seen);
          }
        }
      }
    } else if (output->IsObject()) {
      // Qwen DashScope native shape: output.search_info.search_results
      if (const auto* search_info = output->Get("search_info"); search_info && search_info->IsObject()) {
        CollectSearchItems(search_info->Get("search_results") ? search_info->Get("search_results")->AsArray() : nullptr, sources, seen);
      }
    }
  }

  // Top-level search result containers (GLM web_search / search_result, DeepSeek citations, Qwen search_info)
  if (const auto* web_search = root.Get("web_search")) {
    CollectSearchItems(web_search->AsArray(), sources, seen);
  }
  if (const auto* search_result = root.Get("search_result")) {
    CollectSearchItems(search_result->AsArray(), sources, seen);
  }
  if (const auto* citations = root.Get("citations")) {
    CollectAnnotations(citations->AsArray(), sources, seen);
  }
  if (const auto* search_info = root.Get("search_info"); search_info && search_info->IsObject()) {
    CollectSearchItems(search_info->Get("search_results") ? search_info->Get("search_results")->AsArray() : nullptr, sources, seen);
  }

  // Chat Completions choices[].message.annotations / citations
  if (const auto* choices = root.Get("choices"); choices && choices->IsArray()) {
    for (const auto& choice : *choices->AsArray()) {
      if (!choice.IsObject()) continue;
      if (const auto* message = choice.Get("message"); message && message->IsObject()) {
        CollectAnnotations(message->Get("annotations") ? message->Get("annotations")->AsArray() : nullptr, sources, seen);
        CollectAnnotations(message->Get("citations") ? message->Get("citations")->AsArray() : nullptr, sources, seen);
      }
    }
  }

  (void)provider_id;
  return sources;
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
  if (code.empty()) code = parsed->GetString("code");
  if (message.empty()) message = parsed->GetString("message");
  if (message.empty()) message = parsed->GetString("msg");
  if (!code.empty() && !message.empty()) return code + ": " + message;
  return !message.empty() ? message : code;
}

bool LooksLikeUnsupportedWebSearch(std::string_view lower_error) {
  constexpr std::string_view kSignals[] = {
      "deepseek_web_search", "web_search", "enable_search", "search_options",
      "web search", "forced_search", "search_result", "unsupported tool",
      "tool type", "tools is not supported", "tools are not supported",
      "does not support tools", "not support web", "plugin", "bot_id",
      "联网", "搜索插件", "不支持搜索", "不支持联网",
  };
  for (const auto signal : kSignals) {
    if (lower_error.find(signal) != std::string_view::npos) return true;
  }
  return false;
}

bool LooksLikeAuthError(std::string_view lower_error) {
  constexpr std::string_view kSignals[] = {
      "invalid_api_key", "invalid api key", "unauthorized", "authentication",
      "api key", "invalid token", "access denied", "signature", "密钥无效", "鉴权",
  };
  for (const auto signal : kSignals) {
    if (lower_error.find(signal) != std::string_view::npos) return true;
  }
  return false;
}

bool LooksLikeBalanceError(std::string_view lower_error) {
  constexpr std::string_view kSignals[] = {
      "insufficient_balance", "insufficient balance", "insufficient quota",
      "arrears", "overdue", "余额不足", "欠费", "配额",
  };
  for (const auto signal : kSignals) {
    if (lower_error.find(signal) != std::string_view::npos) return true;
  }
  return false;
}

std::string UnsupportedSearchMessage(std::string_view provider_id) {
  if (provider_id == "deepseek") {
    return "当前模型不支持 DeepSeek 服务端内置联网工具，请改选支持内置联网的模型（如 deepseek-flash / deepseek-v4-pro）。";
  }
  if (provider_id == "doubao") {
    return "当前模型或火山方舟控制台尚未开通联网搜索插件（web_search），请在方舟控制台启用后再测试。";
  }
  if (provider_id == "qwen") {
    return "当前模型或端点不支持阿里云百炼联网搜索（enable_search / enable_source），请改用官方原生地址与支持联网的模型。";
  }
  if (provider_id == "glm") {
    return "当前模型或端点不支持智谱 BigModel 对话内 web_search 工具，请核对通用 PaaS 端点与模型权限。";
  }
  return "当前配置不支持所需的对话内联网检索能力，请更换支持联网的模型或检查服务商权限。";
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

}  // namespace

const std::vector<ProviderSpec>& ProviderCatalog() {
  static const std::vector<ProviderSpec> kCatalog = {
      {
          "deepseek",
          "DeepSeek",
          "https://api.deepseek.com",
          {
              {"official", "官方默认", "https://api.deepseek.com"},
          },
          {
              {"deepseek-flash", "deepseek-flash（支持内置联网与识图）", 128000, 8192, "支持 Responses 服务端内置 deepseek_web_search 与截图识图"},
              {"deepseek-v4-pro", "deepseek-v4-pro（支持内置联网）", 128000, 8192, "支持服务端内置联网与复杂攻略推理"},
          },
          "例如 deepseek-flash 或 deepseek-v4-pro",
          "官方默认 https://api.deepseek.com（走 Responses 接口；不支持内置联网的纯对话模型将被标为不支持联网）",
          "仅支持服务端内置联网工具的模型可用，不自动转走另行按次计费的独立搜索接口。",
      },
      {
          "glm",
          "GLM（智谱 BigModel）",
          "https://open.bigmodel.cn/api/paas/v4",
          {
              {"paas", "通用 PaaS 端点", "https://open.bigmodel.cn/api/paas/v4"},
          },
          {
              {"glm-4-plus", "glm-4-plus", 128000, 4096, "通用 PaaS 支持 web_search 工具与来源回传"},
              {"glm-4.5", "glm-4.5", 128000, 8192, "新一代通用模型，支持对话内联网搜索"},
              {"glm-4.5v", "glm-4.5v（支持视觉识图）", 65536, 8192, "智谱视觉推理模型，支持截图提问与对话内联网"},
              {"glm-4v-plus", "glm-4v-plus（支持视觉识图）", 16384, 4096, "智谱多模态视觉模型，适合游戏画面截图提问"},
              {"glm-4-air", "glm-4-air", 128000, 4096, "响应较快，适合轻量游戏攻略问答"},
          },
          "例如 glm-4-plus、glm-4.5、glm-4.5v 或 glm-4v-plus",
          "请使用通用 PaaS 端点 https://open.bigmodel.cn/api/paas/v4（其他套餐端点协议可能不等价）",
          "通过对话内 web_search 工具（开启 search_result）获取真实来源引用。",
      },
      {
          "qwen",
          "Qwen（阿里云百炼）",
          "https://dashscope.aliyuncs.com",
          {
              {"cn-beijing", "中国内地（北京）", "https://dashscope.aliyuncs.com"},
              {"intl-sg", "国际（新加坡）", "https://dashscope-intl.aliyuncs.com"},
          },
          {
              {"qwen-plus", "qwen-plus", 131072, 8192, "均衡推荐，支持强制联网搜索与来源列表"},
              {"qwen-max", "qwen-max", 32768, 8192, "旗舰通用模型，支持强制联网搜索与来源列表"},
              {"qwen-vl-max", "qwen-vl-max（支持视觉识图）", 32768, 8192, "视觉旗舰模型，支持截图提问（自动切换多模态接口）与联网检索"},
              {"qwen-vl-plus", "qwen-vl-plus（支持视觉识图）", 32768, 8192, "视觉均衡模型，支持截图提问与联网检索"},
              {"qwen-turbo", "qwen-turbo", 131072, 8192, "高速响应，支持强制联网搜索与来源列表"},
          },
          "例如 qwen-plus、qwen-max、qwen-vl-max 或 qwen-vl-plus",
          "密钥需与所选地域一致；默认走百炼原生接口以确保返回完整搜索来源列表",
          "原生协议强制启用联网（forced_search）并要求回传来源列表（enable_source）。",
      },
      {
          "doubao",
          "Doubao（火山方舟）",
          "https://ark.cn-beijing.volces.com/api/v3",
          {
              {"cn-beijing", "中国内地（北京）", "https://ark.cn-beijing.volces.com/api/v3"},
          },
          {
              {"doubao-seed-1-6-250615", "doubao-seed-1-6-250615（支持联网与识图）", 128000, 8192, "支持方舟 Responses API 联网内容插件与截图识图"},
          },
          "填写模型 ID 或方舟接入点 ID（如 ep-2026...）",
          "默认 https://ark.cn-beijing.volces.com/api/v3（需先在火山方舟控制台开通联网内容插件）",
          "通过方舟 Responses API 的 web_search 工具与 url_citation 获取真实来源引用。",
      },
  };
  return kCatalog;
}

const ProviderSpec* FindProviderSpec(std::string_view provider_id) {
  for (const auto& spec : ProviderCatalog()) {
    if (spec.id == provider_id) return &spec;
  }
  return nullptr;
}

bool IsOfficialProviderBaseUrl(std::string_view provider_id, std::string_view base_url) {
  const auto* spec = FindProviderSpec(provider_id);
  if (!spec) return false;
  const auto normalized = ToLowerAscii(NormalizeModelBaseUrl(base_url));
  for (const auto& region : spec->regions) {
    if (normalized == ToLowerAscii(NormalizeModelBaseUrl(region.base_url))) return true;
  }
  return false;
}

int EstimateTokens(std::string_view utf8_text) {
  if (utf8_text.empty()) return 0;
  double total = 0.0;
  size_t index = 0;
  while (index < utf8_text.size()) {
    const unsigned char lead = static_cast<unsigned char>(utf8_text[index]);
    if (lead < 0x80) {
      total += (std::isalnum(lead) || std::isspace(lead)) ? 0.35 : 0.55;
      ++index;
    } else {
      // Conservative estimate for CJK / multi-byte UTF-8 characters.
      size_t width = 1;
      if ((lead & 0xE0) == 0xC0) width = 2;
      else if ((lead & 0xF0) == 0xE0) width = 3;
      else if ((lead & 0xF8) == 0xF0) width = 4;
      index += std::min(width, utf8_text.size() - index);
      total += 1.5;
    }
  }
  return static_cast<int>(std::ceil(total));
}

std::string ScrubSecret(std::string text, std::string_view secret) {
  if (secret.empty() || text.empty()) return text;
  size_t pos = 0;
  while ((pos = text.find(secret, pos)) != std::string::npos) {
    text.replace(pos, secret.size(), "[REDACTED]");
    pos += 10;
  }
  return text;
}

ModelHttpRequest BuildModelProbeRequest(const ModelConfig& config) {
  const std::string base = NormalizeModelBaseUrl(config.base_url);
  if (config.provider == "deepseek") {
    const std::string endpoint = base.ends_with("/v1") ? (base + "/responses") : (base + "/v1/responses");
    json::Object payload;
    payload["model"] = config.model;
    payload["instructions"] = "You must use web search and answer in one concise sentence with citations.";
    payload["input"] = "Elden Ring official release date";
    payload["tools"] = json::Array{json::Object{{"type", "deepseek_web_search"}}};
    payload["max_output_tokens"] = 128;
    payload["stream"] = false;
    return {endpoint, json::Dump(payload)};
  }
  if (config.provider == "glm") {
    const std::string endpoint = base.ends_with("/chat/completions") ? base : (base + "/chat/completions");
    json::Object web_search;
    web_search["enable"] = true;
    web_search["search_result"] = true;
    json::Object payload;
    payload["model"] = config.model;
    payload["messages"] = json::Array{
        json::Object{{"role", "system"}, {"content", "请使用联网搜索并用一句话简要回答。"}},
        json::Object{{"role", "user"}, {"content", "艾尔登法环正式发售日期"}},
    };
    payload["tools"] = json::Array{json::Object{{"type", "web_search"}, {"web_search", std::move(web_search)}}};
    payload["max_tokens"] = 128;
    payload["stream"] = false;
    return {endpoint, json::Dump(payload)};
  }
  if (config.provider == "qwen") {
    json::Object search_options;
    search_options["forced_search"] = true;
    search_options["enable_source"] = true;
    search_options["search_strategy"] = "turbo";
    if (base.ends_with("/compatible-mode/v1") || base.ends_with("/v1")) {
      const std::string endpoint = base + "/chat/completions";
      json::Object payload;
      payload["model"] = config.model;
      payload["messages"] = json::Array{
          json::Object{{"role", "system"}, {"content", "请使用联网搜索并用一句话简要回答。"}},
          json::Object{{"role", "user"}, {"content", "艾尔登法环正式发售日期"}},
      };
      payload["enable_search"] = true;
      payload["search_options"] = std::move(search_options);
      payload["max_tokens"] = 128;
      payload["stream"] = false;
      return {endpoint, json::Dump(payload)};
    }
    const std::string endpoint = base.ends_with("/generation")
        ? base
        : (base + "/api/v1/services/aigc/text-generation/generation");
    json::Object input;
    input["messages"] = json::Array{
        json::Object{{"role", "system"}, {"content", "请使用联网搜索并用一句话简要回答。"}},
        json::Object{{"role", "user"}, {"content", "艾尔登法环正式发售日期"}},
    };
    json::Object parameters;
    parameters["result_format"] = "message";
    parameters["enable_search"] = true;
    parameters["search_options"] = std::move(search_options);
    parameters["max_tokens"] = 128;
    json::Object payload;
    payload["model"] = config.model;
    payload["input"] = std::move(input);
    payload["parameters"] = std::move(parameters);
    return {endpoint, json::Dump(payload)};
  }
  if (config.provider == "doubao") {
    const std::string endpoint = base.ends_with("/responses") ? base : (base + "/responses");
    json::Object tool;
    tool["type"] = "web_search";
    tool["limit"] = 5;
    tool["max_keyword"] = 2;
    json::Object payload;
    payload["model"] = config.model;
    payload["input"] = json::Array{
        json::Object{{"role", "system"}, {"content", "请使用联网搜索并用一句话简要回答。"}},
        json::Object{{"role", "user"}, {"content", "艾尔登法环正式发售日期"}},
    };
    payload["tools"] = json::Array{std::move(tool)};
    payload["max_output_tokens"] = 128;
    payload["stream"] = false;
    return {endpoint, json::Dump(payload)};
  }
  throw std::runtime_error("不支持的模型服务商。");
}

ModelProbeResult EvaluateModelProbeResponse(std::string_view provider_id, const ModelHttpResponse& response,
                                            std::string_view secret_to_scrub) {
  if (response.cancelled) {
    return {"failed", "连接测试已取消。", {}};
  }
  if (response.timed_out) {
    return {"failed", "连接测试超时，请检查网络连接、代理设置或服务地址后重试。", {}};
  }
  if (response.transport_error != 0 || response.status_code == 0) {
    return {"failed", "无法连接到服务地址，请检查网络、代理设置或服务地址是否正确。", {}};
  }

  const auto parsed = json::Parse(response.body);
  const std::string raw_error = ScrubSecret(ExtractErrorSummary(parsed ? &*parsed : nullptr), secret_to_scrub);
  const std::string lower_error = ToLowerAscii(raw_error);
  const std::string lower_body = ToLowerAscii(ScrubSecret(response.body.size() > 1024 ? response.body.substr(0, 1024) : response.body, secret_to_scrub));

  if (response.status_code == 401 || LooksLikeAuthError(lower_error)) {
    return {"failed", "API 密钥无效或鉴权失败，请检查密钥是否与当前服务商和地域匹配。", {}};
  }
  if (response.status_code == 402 || LooksLikeBalanceError(lower_error)) {
    return {"failed", "账户余额不足或配额已用尽，请前往服务商控制台检查。", {}};
  }
  if (response.status_code == 429) {
    return {"failed", "请求触发服务商频率限制（HTTP 429），请稍后重试。", {}};
  }
  if (response.status_code >= 400) {
    if (LooksLikeUnsupportedWebSearch(lower_error) || LooksLikeUnsupportedWebSearch(lower_body)) {
      return {"no_web_search", UnsupportedSearchMessage(provider_id), {}};
    }
    if (response.status_code == 403) {
      return {"failed", "没有访问该模型或接口的权限（HTTP 403），请核对密钥权限与所属地域。", {}};
    }
    if (response.status_code == 404) {
      return {"failed", "服务地址或模型标识不存在（HTTP 404），请核对服务地址与模型／接入点 ID。", {}};
    }
    if (response.status_code >= 500) {
      return {"failed", "服务商接口暂时不可用（HTTP " + std::to_string(response.status_code) + "），请稍后重试。", {}};
    }
    return {"failed", "模型请求被服务商拒绝（HTTP " + std::to_string(response.status_code) + "），请核对模型 ID 与服务商协议是否匹配。", {}};
  }

  if (!parsed || !parsed->IsObject()) {
    return {"failed", "服务返回了非预期响应，请核对服务地址是否与所选服务商协议匹配。", {}};
  }
  if (parsed->Get("error") && !parsed->Get("error")->IsNull()) {
    if (LooksLikeUnsupportedWebSearch(lower_error)) {
      return {"no_web_search", UnsupportedSearchMessage(provider_id), {}};
    }
    return {"failed", "服务返回业务错误，请核对密钥权限、模型标识与联网服务状态。", {}};
  }

  auto sources = ExtractCitations(provider_id, *parsed);
  if (sources.empty()) {
    return {"no_web_search", "基础接口已连通，但未返回任何真实联网来源引用；当前模型、端点或权限可能不支持对话内联网检索。", {}};
  }
  return {
      "verified",
      "连接正常，已验证鉴权与对话内联网检索（返回 " + std::to_string(sources.size()) + " 条真实来源引用）。",
      std::move(sources),
  };
}

ModelHttpResponse SendModelHttpPost(const ModelHttpRequest& request, std::string_view api_key,
                                    const std::atomic<bool>& cancelled, bool allow_loopback_http) {
  ModelHttpResponse result;
  if (cancelled.load()) { result.cancelled = true; return result; }
  const auto parts = SplitUrl(request.url, allow_loopback_http);
  if (!parts) { result.transport_error = ERROR_INVALID_PARAMETER; return result; }

  const std::wstring agent = Utf8ToWide("XinGameMate/" + std::string(kVersion));
  HttpHandle session{WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
  if (!session.value) { result.transport_error = static_cast<int>(GetLastError()); return result; }
  WinHttpSetTimeouts(session.value, 5000, 8000, 10000, 35000);

  HttpHandle connection{WinHttpConnect(session.value, parts->host.c_str(), parts->port, 0)};
  if (!connection.value) { result.transport_error = static_cast<int>(GetLastError()); return result; }

  const DWORD flags = parts->secure ? WINHTTP_FLAG_SECURE : 0;
  HttpHandle req{WinHttpOpenRequest(connection.value, L"POST", parts->path.c_str(), nullptr,
                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags)};
  if (!req.value) { result.transport_error = static_cast<int>(GetLastError()); return result; }

  // Never follow redirects or attach cookies so API credentials never leave the configured origin.
  DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
  if (!WinHttpSetOption(req.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) {
    result.transport_error = static_cast<int>(GetLastError());
    return result;
  }

  std::wstring headers = L"Content-Type: application/json\r\nAccept: application/json\r\nAuthorization: Bearer ";
  headers += Utf8ToWide(api_key);
  headers += L"\r\n";
  WideSecretWipe wipe{headers};

  if (cancelled.load()) { result.cancelled = true; return result; }
  if (!WinHttpSendRequest(req.value, headers.c_str(), static_cast<DWORD>(headers.size()),
                          const_cast<char*>(request.body.data()), static_cast<DWORD>(request.body.size()),
                          static_cast<DWORD>(request.body.size()), 0) ||
      !WinHttpReceiveResponse(req.value, nullptr)) {
    const DWORD err = GetLastError();
    if (cancelled.load()) result.cancelled = true;
    else if (err == ERROR_WINHTTP_TIMEOUT) result.timed_out = true;
    else result.transport_error = static_cast<int>(err);
    return result;
  }

  DWORD status = 0;
  DWORD status_size = sizeof(status);
  if (!WinHttpQueryHeaders(req.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) {
    result.transport_error = static_cast<int>(GetLastError());
    return result;
  }
  result.status_code = static_cast<int>(status);

  constexpr size_t kMaxResponseBytes = 2 * 1024 * 1024;
  char buffer[16384];
  while (!cancelled.load()) {
    DWORD read = 0;
    if (!WinHttpReadData(req.value, buffer, sizeof(buffer), &read)) {
      const DWORD err = GetLastError();
      if (cancelled.load()) result.cancelled = true;
      else if (err == ERROR_WINHTTP_TIMEOUT) result.timed_out = true;
      else result.transport_error = static_cast<int>(err);
      return result;
    }
    if (read == 0) break;
    if (result.body.size() + read > kMaxResponseBytes) {
      result.transport_error = ERROR_INSUFFICIENT_BUFFER;
      return result;
    }
    result.body.append(buffer, read);
  }
  if (cancelled.load()) result.cancelled = true;
  return result;
}

ModelTestOutcome TestSavedModelConfig(LocalData& data, const std::string& config_id,
                                      const std::atomic<bool>& cancelled, bool allow_loopback_http,
                                      const ModelHttpTransport& transport) {
  const auto snapshot = data.FindModelConfig(config_id);
  if (!snapshot) throw std::runtime_error("该模型配置不存在，请刷新列表后重试。");
  if (!snapshot->has_credential) throw std::runtime_error("尚未保存 API 密钥，请先编辑并保存密钥。");

  const auto request = BuildModelProbeRequest(*snapshot);
  Log("models.test_started");
  ModelProbeResult probe;
  data.UseCredential(ModelCredentialId(snapshot->id), [&](std::string_view secret) {
    const auto response = transport
        ? transport(request, secret, cancelled, allow_loopback_http)
        : SendModelHttpPost(request, secret, cancelled, allow_loopback_http);
    probe = EvaluateModelProbeResponse(snapshot->provider, response, secret);
  });
  Log("models.test_finished", probe.status == "verified" ? 200 : (probe.status == "no_web_search" ? 422 : 500));

  ModelTestOutcome outcome;
  outcome.probe = std::move(probe);
  if (cancelled.load()) {
    outcome.stale = true;
    return outcome;
  }

  const bool persisted = data.UpdateModelVerification(
      snapshot->id, snapshot->config_revision, outcome.probe.status,
      outcome.probe.message, CurrentUtcIso8601());
  outcome.stale = !persisted;
  if (persisted) outcome.updated = data.FindModelConfig(snapshot->id);
  return outcome;
}

}  // namespace gamemate
