#include <windows.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include "ai_models.h"
#include "json_mini.h"
#include "local_data.h"
#include "runtime.h"

namespace {
std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), {}};
}
}  // namespace

int main() {
  const auto temporary = std::filesystem::temp_directory_path();
  const auto root = temporary / (L"gamemate-ai-models-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  int checks = 0;
  auto check = [&](bool condition, const char* name) {
    ++checks;
    if (!condition) throw std::runtime_error(name);
  };
  int result = 0;
  try {
    std::filesystem::create_directories(root);
    gamemate::SetLogFile(root / L"host.log");

    // 1. JSON parser & serializer tests.
    {
      const auto parsed = gamemate::json::Parse(R"({"text":"中文\n\"quoted\"\u0041\ud83c\udfae","arr":[1,true,null,{"k":"v"}]})");
      check(parsed.has_value() && parsed->IsObject(), "json parses valid nested object");
      check(parsed->GetString("text").find("中文\n\"quoted\"A") == 0, "json decodes unicode escapes and surrogate pairs");
      check(!gamemate::json::Parse("{\"broken\":").has_value(), "json rejects truncated input");
      check(!gamemate::json::Parse("{\"a\":1} trailing").has_value(), "json rejects trailing garbage");
      gamemate::json::Object obj;
      obj["b"] = true;
      obj["n"] = 128000;
      obj["s"] = "line1\nline2";
      const auto dumped = gamemate::json::Dump(obj);
      const auto roundtrip = gamemate::json::Parse(dumped);
      check(roundtrip.has_value() && roundtrip->Get("n")->AsInt() == 128000 && roundtrip->GetString("s") == "line1\nline2", "json round-trips cleanly");
    }

    // 2. Provider catalog & URL recognition.
    {
      const auto& catalog = gamemate::ProviderCatalog();
      check(catalog.size() == 4, "catalog defines all 4 initial providers");
      for (const char* id : {"deepseek", "glm", "qwen", "doubao"}) {
        const auto* spec = gamemate::FindProviderSpec(id);
        check(spec != nullptr && !spec->default_base_url.empty() && !spec->recommended_models.empty(), "provider spec has default URL and recommended models");
        check(gamemate::IsOfficialProviderBaseUrl(id, spec->default_base_url), "default base URL recognized as official");
        check(!gamemate::IsOfficialProviderBaseUrl(id, "https://custom-proxy.example.com/v1"), "custom proxy recognized as non-official");
      }
      check(gamemate::IsOfficialProviderBaseUrl("qwen", "https://dashscope-intl.aliyuncs.com/"), "Qwen Singapore region recognized as official");
      const auto* glm_spec = gamemate::FindProviderSpec("glm");
      const auto* qwen_spec = gamemate::FindProviderSpec("qwen");
      bool has_glm_vision = false, has_qwen_vision = false;
      for (const auto& m : glm_spec->recommended_models) if (m.id == "glm-4.5v" || m.id == "glm-4v-plus") has_glm_vision = true;
      for (const auto& m : qwen_spec->recommended_models) if (m.id == "qwen-vl-max" || m.id == "qwen-vl-plus") has_qwen_vision = true;
      check(has_glm_vision, "GLM catalog exposes official vision model presets");
      check(has_qwen_vision, "Qwen catalog exposes official vision model presets");
      check(gamemate::FindProviderSpec("unknown") == nullptr, "unknown provider returns null");
    }

    // 3. Conservative token estimation & secret scrubbing.
    {
      check(gamemate::EstimateTokens("") == 0, "empty text estimates 0 tokens");
      const int en = gamemate::EstimateTokens("Elden Ring Margit boss guide phase 2");
      const int zh = gamemate::EstimateTokens("艾尔登法环玛尔基特二阶段打法攻略");
      check(en >= 10 && en <= 30, "ASCII token estimation stays conservative");
      check(zh >= 20 && zh <= 35, "CJK token estimation stays conservative");
      const std::string leaked = "Error for key sk-live-secret-12345 repeated sk-live-secret-12345";
      const std::string scrubbed = gamemate::ScrubSecret(leaked, "sk-live-secret-12345");
      check(scrubbed.find("sk-live-secret-12345") == std::string::npos && scrubbed.find("[REDACTED]") != std::string::npos, "secret scrubbing removes all occurrences");
    }

    // 4. Exact probe request payloads for all 4 providers.
    {
      const auto ds = gamemate::BuildModelProbeRequest({"", "DS", "deepseek", "deepseek-flash", "https://api.deepseek.com", 128000, 8192});
      const auto ds_json = gamemate::json::Parse(ds.body);
      check(ds.url == "https://api.deepseek.com/v1/responses", "DeepSeek probe targets Responses API");
      check(ds_json && ds_json->GetString("model") == "deepseek-flash" &&
            (*ds_json->Get("tools")->AsArray())[0].GetString("type") == "deepseek_web_search", "DeepSeek probe enables deepseek_web_search");

      const auto glm = gamemate::BuildModelProbeRequest({"", "GLM", "glm", "glm-4-plus", "https://open.bigmodel.cn/api/paas/v4", 128000, 4096});
      const auto glm_json = gamemate::json::Parse(glm.body);
      check(glm.url == "https://open.bigmodel.cn/api/paas/v4/chat/completions", "GLM probe targets BigModel chat completions");
      check(glm_json && (*glm_json->Get("tools")->AsArray())[0].Get("web_search")->Get("search_result")->AsBool(), "GLM probe enables search_result citations");

      const auto qwen = gamemate::BuildModelProbeRequest({"", "Qwen", "qwen", "qwen-plus", "https://dashscope.aliyuncs.com", 131072, 8192});
      const auto qwen_json = gamemate::json::Parse(qwen.body);
      check(qwen.url == "https://dashscope.aliyuncs.com/api/v1/services/aigc/text-generation/generation", "Qwen default probe targets DashScope native API");
      check(qwen_json && qwen_json->Get("parameters")->Get("enable_search")->AsBool() &&
            qwen_json->Get("parameters")->Get("search_options")->Get("forced_search")->AsBool() &&
            qwen_json->Get("parameters")->Get("search_options")->Get("enable_source")->AsBool(), "Qwen probe enables forced_search and enable_source");

      const auto qwen_compat = gamemate::BuildModelProbeRequest({"", "Qwen Compat", "qwen", "qwen-plus", "https://dashscope.aliyuncs.com/compatible-mode/v1", 131072, 8192});
      check(qwen_compat.url == "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions", "Qwen compatible base URL maps cleanly");

      const auto doubao = gamemate::BuildModelProbeRequest({"", "Doubao", "doubao", "ep-20261126-test", "https://ark.cn-beijing.volces.com/api/v3", 128000, 8192});
      const auto doubao_json = gamemate::json::Parse(doubao.body);
      check(doubao.url == "https://ark.cn-beijing.volces.com/api/v3/responses", "Doubao probe targets Ark Responses API");
      check(doubao_json && doubao_json->GetString("model") == "ep-20261126-test" &&
            (*doubao_json->Get("tools")->AsArray())[0].GetString("type") == "web_search", "Doubao probe preserves endpoint ID and enables web_search");
    }

    // 5. Response classification & citation extraction across all 4 providers.
    {
      const auto ds_ok = gamemate::EvaluateModelProbeResponse("deepseek", {200, 0, false, false,
          R"({"output":[{"type":"message","content":[{"type":"output_text","text":"2022-02-25","annotations":[{"type":"url_citation","url":"https://en.bandainamcoent.eu/elden-ring","title":"Elden Ring"}]}]}]})"}, "sk-secret");
      check(ds_ok.status == "verified" && ds_ok.sources.size() == 1, "DeepSeek citation verifies web search");

      const auto ds_unsupported = gamemate::EvaluateModelProbeResponse("deepseek", {400, 0, false, false,
          R"({"error":{"code":"invalid_request_error","message":"tool deepseek_web_search is not supported for model deepseek-chat"}})"}, "sk-secret");
      check(ds_unsupported.status == "no_web_search", "DeepSeek unsupported built-in web search maps to no_web_search");

      const auto glm_ok = gamemate::EvaluateModelProbeResponse("glm", {200, 0, false, false,
          R"({"choices":[{"message":{"content":"2022年2月25日"}}],"web_search":[{"title":"艾尔登法环百科","link":"https://zh.wikipedia.org/wiki/Elden_Ring"}]})"}, "sk-secret");
      check(glm_ok.status == "verified" && glm_ok.sources.size() == 1, "GLM web_search array verifies web search");

      const auto qwen_ok = gamemate::EvaluateModelProbeResponse("qwen", {200, 0, false, false,
          R"({"output":{"choices":[{"message":{"content":"2022年2月25日"}}],"search_info":{"search_results":[{"title":"Steam Elden Ring","url":"https://store.steampowered.com/app/1245620/"}]}}})"}, "sk-secret");
      check(qwen_ok.status == "verified" && qwen_ok.sources.size() == 1, "Qwen DashScope search_info verifies web search");

      const auto doubao_ok = gamemate::EvaluateModelProbeResponse("doubao", {200, 0, false, false,
          R"({"output":[{"type":"web_search_call","status":"completed"},{"type":"message","content":[{"type":"output_text","text":"2022年2月25日","annotations":[{"type":"url_citation","url":"https://www.eldenring.jp/","title":"ELDEN RING Official"}]}]}]})"}, "sk-secret");
      check(doubao_ok.status == "verified" && doubao_ok.sources.size() == 1, "Doubao Responses url_citation verifies web search");

      const auto doubao_no_plugin = gamemate::EvaluateModelProbeResponse("doubao", {403, 0, false, false,
          R"({"error":{"code":"PluginNotActivated","message":"web_search plugin is not enabled in console"}})"}, "sk-secret");
      check(doubao_no_plugin.status == "no_web_search", "Doubao unactivated plugin maps to no_web_search");

      const auto zero_sources = gamemate::EvaluateModelProbeResponse("deepseek", {200, 0, false, false,
          R"json({"output":[{"type":"message","content":[{"type":"output_text","text":"2022-02-25","annotations":[{"type":"url_citation","url":"javascript:alert(1)","title":"bad"}]}]}]})json"}, "sk-secret");
      check(zero_sources.status == "no_web_search" && zero_sources.sources.empty(), "HTTP 200 without safe http(s) sources maps to no_web_search");

      const auto auth_fail = gamemate::EvaluateModelProbeResponse("qwen", {401, 0, false, false,
          R"({"error":{"code":"InvalidApiKey","message":"Invalid API key sk-top-secret-999"}})"}, "sk-top-secret-999");
      check(auth_fail.status == "failed" && auth_fail.message.find("sk-top-secret-999") == std::string::npos, "HTTP 401 maps to failed without leaking secret");

      const auto balance_fail = gamemate::EvaluateModelProbeResponse("deepseek", {402, 0, false, false,
          R"({"error":{"message":"Insufficient Balance"}})"}, "sk-secret");
      check(balance_fail.status == "failed", "HTTP 402 maps to failed");

      const auto net_fail = gamemate::EvaluateModelProbeResponse("glm", {0, 12007, false, false, ""}, "sk-secret");
      check(net_fail.status == "failed", "transport failure maps to failed");

      const auto timeout_fail = gamemate::EvaluateModelProbeResponse("glm", {0, 0, false, true, ""}, "sk-secret");
      check(timeout_fail.status == "failed" && timeout_fail.message.find("超时") != std::string::npos, "timeout reports timeout message");
    }

    // 6. End-to-end LocalData + DPAPI + optimistic revision stale protection.
    {
      gamemate::LocalData data(root / L"profile");
      const std::string key = "sk-ai-models-dpapi-live-fixture-20261126";
      auto cfg = data.SaveModelConfig({"", "DeepSeek Test", "deepseek", "deepseek-flash", "https://api.deepseek.com", 128000, 8192}, key);
      std::atomic<bool> cancelled{false};
      std::string observed_key;
      const auto verified = gamemate::TestSavedModelConfig(data, cfg.id, cancelled, false,
          [&](const gamemate::ModelHttpRequest& req, std::string_view api_key, const std::atomic<bool>&, bool) {
            observed_key = std::string(api_key);
            check(req.url == "https://api.deepseek.com/v1/responses", "TestSavedModelConfig builds provider request");
            return gamemate::ModelHttpResponse{200, 0, false, false,
                R"({"output":[{"type":"message","content":[{"type":"output_text","text":"ok","annotations":[{"type":"url_citation","url":"https://example.com/guide","title":"Guide"}]}]}]})"};
          });
      check(observed_key == key, "DPAPI credential decrypted strictly during transport call");
      check(!verified.stale && verified.updated && verified.updated->verify_status == "verified", "verification persists when revision matches");

      // Concurrent modification during an in-flight test must mark the old test stale without clobbering reset state.
      const auto stale = gamemate::TestSavedModelConfig(data, cfg.id, cancelled, false,
          [&](const gamemate::ModelHttpRequest&, std::string_view, const std::atomic<bool>&, bool) {
            auto edited = *data.FindModelConfig(cfg.id);
            edited.model = "deepseek-v4-pro";
            data.SaveModelConfig(edited, std::nullopt);
            return gamemate::ModelHttpResponse{200, 0, false, false,
                R"({"output":[{"type":"message","content":[{"type":"output_text","text":"ok","annotations":[{"type":"url_citation","url":"https://example.com/stale","title":"Stale"}]}]}]})"};
          });
      check(stale.stale && !stale.updated.has_value(), "concurrent edit marks in-flight test result stale");
      check(data.FindModelConfig(cfg.id)->verify_status == "unverified", "stale test does not clobber unverified state after edit");

      check(ReadFile(root / L"host.log").find(key) == std::string::npos, "host log never contains model API key");
      check(ReadFile(root / L"profile" / L"library.sqlite3").find(key) == std::string::npos, "SQLite file never contains plaintext model API key");
    }

    std::cout << checks << " AI model checks passed\n";
  } catch (const std::exception& reason) {
    std::cerr << "FAIL: " << reason.what() << '\n';
    result = 1;
  }
  std::error_code error;
  std::filesystem::remove_all(root, error);
  if (error) { std::cerr << "Temporary fixture cleanup failed\n"; result = 1; }
  return result;
}
