#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "ai_chat.h"
#include "game_library.h"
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
  using namespace gamemate;
  const auto temporary = std::filesystem::temp_directory_path();
  const auto root = temporary / (L"gamemate-ai-chat-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  int checks = 0;
  auto check = [&](bool condition, const char* name) {
    ++checks;
    if (!condition) throw std::runtime_error(name);
  };
  auto rejects = [&](auto operation, const char* name) {
    bool failed = false;
    try { operation(); } catch (const std::exception&) { failed = true; }
    check(failed, name);
  };

  int exit_code = 0;
  try {
    std::filesystem::create_directories(root);
    SetLogFile(root / L"host.log");

    // 1. Prompt context tests: renamed game injects both display name & source name + full records incl. completed todos.
    {
      const std::vector<GameRecord> records = {
          {"r1", "todo", "收集3把石剑钥匙", "", false, 1},
          {"r2", "todo", "击败接肢葛瑞克", "", true, 2},
          {"r3", "memo", "赐福进度", "目前在史东薇尔城外侧城墙", false, 1},
      };
      const auto prompt = BuildGameContextPrompt("老头环·二周目", "ELDEN RING", records);
      check(prompt.find("老头环·二周目") != std::string::npos, "prompt includes display name");
      check(prompt.find("ELDEN RING") != std::string::npos, "prompt includes distinct source name");
      check(prompt.find("收集3把石剑钥匙") != std::string::npos, "prompt includes pending todo");
      check(prompt.find("击败接肢葛瑞克") != std::string::npos && prompt.find("已完成") != std::string::npos, "prompt includes completed todo");
      check(prompt.find("赐福进度") != std::string::npos && prompt.find("史东薇尔城外侧城墙") != std::string::npos, "prompt includes full memo");

      const auto same_name_prompt = BuildGameContextPrompt("Muse Dash", "Muse Dash", {});
      check(same_name_prompt.find("来源原始名称") == std::string::npos, "prompt omits source name when identical to display name");
      check(same_name_prompt.find("尚未记录待办事项或备忘录") != std::string::npos, "empty records produce clear hint instead of failing");
      check(same_name_prompt.find("无需强行联网") != std::string::npos, "prompt distinguishes direct local-records answers from external guides");
      const auto forced_prompt = BuildGameContextPrompt("Muse Dash", "Muse Dash", {}, true);
      check(forced_prompt.find("联网重答要求") != std::string::npos, "force_web_search appends explicit web-search directive");
    }

    // 2. All 4 official providers stream & summary request shapes.
    {
      auto jbool = [](const json::Value* obj, std::string_view key) {
        const auto* v = obj ? obj->Get(key) : nullptr;
        return v && v->AsBool();
      };
      const std::vector<AiChatMessage> history = {{"user", "之前的问题"}, {"assistant", "之前的回答"}};
      ModelConfig ds{"id1", "DS", "deepseek", "deepseek-flash", "https://api.deepseek.com", 128000, 8192};
      const auto ds_req = BuildChatStreamRequest(ds, "sys", history, "怎么打女武神？");
      check(ds_req.url == "https://api.deepseek.com/v1/responses", "deepseek stream URL");
      const auto ds_json = json::Parse(ds_req.body);
      check(ds_json && jbool(&*ds_json, "stream") && ds_json->Get("tools")->AsArray()->at(0).GetString("type") == "deepseek_web_search", "deepseek enables stream & deepseek_web_search");
      const auto ds_sum = BuildSummaryRequest(ds, "", {});
      const auto ds_sum_json = json::Parse(ds_sum.body);
      check(ds_sum_json && !jbool(&*ds_sum_json, "stream") && ds_sum_json->Get("tools") == nullptr, "deepseek summary turns web search OFF");

      ModelConfig glm{"id2", "GLM", "glm", "glm-4-plus", "https://open.bigmodel.cn/api/paas/v4", 128000, 4096};
      const auto glm_req = BuildChatStreamRequest(glm, "sys", history, "怎么打女武神？");
      const auto glm_json = json::Parse(glm_req.body);
      check(glm_req.url == "https://open.bigmodel.cn/api/paas/v4/chat/completions", "glm stream URL");
      check(glm_json && jbool(&*glm_json, "stream") && jbool(glm_json->Get("tools")->AsArray()->at(0).Get("web_search"), "search_result"), "glm enables stream & web_search search_result");
      const auto glm_sum = BuildSummaryRequest(glm, "", {});
      check(json::Parse(glm_sum.body)->Get("tools") == nullptr, "glm summary disables tools");

      ModelConfig qwen{"id3", "Qwen", "qwen", "qwen-plus", "https://dashscope.aliyuncs.com", 131072, 8192};
      const auto qwen_req = BuildChatStreamRequest(qwen, "sys", history, "怎么打女武神？");
      check(qwen_req.url == "https://dashscope.aliyuncs.com/api/v1/services/aigc/text-generation/generation", "qwen DashScope native URL");
      check(qwen_req.extra_headers.size() == 1 && qwen_req.extra_headers[0].first == "X-DashScope-SSE" && qwen_req.extra_headers[0].second == "enable", "qwen sets X-DashScope-SSE header");
      const auto qwen_json = json::Parse(qwen_req.body);
      check(qwen_json && jbool(qwen_json->Get("parameters"), "incremental_output") &&
            jbool(qwen_json->Get("parameters"), "enable_search") &&
            !jbool(qwen_json->Get("parameters")->Get("search_options"), "forced_search"), "qwen daily chat enables auto search (forced_search=false)");
      const auto qwen_forced = BuildChatStreamRequest(qwen, "sys", history, "怎么打女武神？", true);
      const auto qwen_forced_json = json::Parse(qwen_forced.body);
      check(qwen_forced_json && jbool(qwen_forced_json->Get("parameters")->Get("search_options"), "forced_search"), "qwen force_web_search retry sets forced_search=true");
      const auto qwen_sum = BuildSummaryRequest(qwen, "", {});
      check(jbool(json::Parse(qwen_sum.body)->Get("parameters"), "enable_search") == false, "qwen summary disables web search");

      ModelConfig doubao{"id4", "Doubao", "doubao", "ep-demo", "https://ark.cn-beijing.volces.com/api/v3", 128000, 8192};
      const auto doubao_req = BuildChatStreamRequest(doubao, "sys", history, "怎么打女武神？");
      const auto doubao_json = json::Parse(doubao_req.body);
      check(doubao_req.url == "https://ark.cn-beijing.volces.com/api/v3/responses", "doubao stream URL");
      check(doubao_json && jbool(&*doubao_json, "stream") && doubao_json->Get("tools")->AsArray()->at(0).GetString("type") == "web_search", "doubao enables stream & web_search");
      const auto doubao_sum = BuildSummaryRequest(doubao, "", {});
      check(json::Parse(doubao_sum.body)->Get("tools") == nullptr, "doubao summary disables web_search");
    }

    // Setup SQLite profile with two games & model configs.
    const auto profile = root / L"profile";
    GameLibrary library(profile);
    auto& data = library.data();
    const std::string game_a_id = "11111111-1111-4111-8111-111111111111";
    const std::string game_b_id = "22222222-2222-4222-8222-222222222222";
    Execute(data.database(), "INSERT INTO games(id,name,source,launch,identity,source_name,custom_name) VALUES('11111111-1111-4111-8111-111111111111','老头环别名','steam','steam://run/1245620','steam:1245620','ELDEN RING','老头环别名')");
    Execute(data.database(), "INSERT INTO games(id,name,source,launch,identity,source_name) VALUES('22222222-2222-4222-8222-222222222222','黑神话：悟空','manual','wukong.exe','manual:wukong','黑神话：悟空')");
    const GameEntry game_a = library.Find(game_a_id);
    const GameEntry game_b = library.Find(game_b_id);

    const std::string secret_ds = "sk-m11-deepseek-fixture-secret-20261127";
    const std::string secret_glm = "sk-m11-glm-fixture-secret-20261127";
    const std::string secret_small = "sk-m11-small-ctx-fixture-secret-20261127";

    const auto cfg_ds = data.SaveModelConfig({"", "DeepSeek 主力", "deepseek", "deepseek-flash", "https://api.deepseek.com", 128000, 8192}, secret_ds);
    const auto cfg_glm = data.SaveModelConfig({"", "GLM 备用", "glm", "glm-4-plus", "https://open.bigmodel.cn/api/paas/v4", 128000, 4096}, secret_glm);
    const auto cfg_small = data.SaveModelConfig({"", "Small Window", "glm", "glm-small", "https://open.bigmodel.cn/api/paas/v4", 4096, 1024}, secret_small);
    const auto cfg_no_web = data.SaveModelConfig({"", "No Web Search", "deepseek", "deepseek-chat", "https://api.deepseek.com", 64000, 4096}, "sk-m11-noweb");
    data.UpdateModelVerification(cfg_no_web.id, cfg_no_web.config_revision, "no_web_search", "不支持联网", "2026-11-27T00:00:00Z");
    data.SetDefaultModelConfigId(cfg_ds.id);

    data.SaveRecord(game_a_id, {"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "todo", "拿到仿身泪滴", "", true, 0});
    data.SaveRecord(game_a_id, {"bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", "memo", "配装", "双持名刀月隐+10", false, 0});

    // 3. Real-time streaming, autonomous local-context answer (0 search), search-invoked zero-cite discard,
    //    web_search_call failure, force_web_search retry, 401 secret scrub, and no_web_search rejection (ADR 0011).
    {
      int mode = 0;  // 0=realtime+cite, 1=local-context(no search), 2=search-invoked+0-cite, 3=search-failed, 4=401-echo-secret
      bool saw_realtime_stream = false;
      std::string observed_body;
      AiChatService service(
          data, true, nullptr,
          [&](const AiStreamRequest& req, std::string_view key, const std::shared_ptr<AiCancelHandle>&, bool,
              const AiStreamChunkCallback& on_chunk) -> AiStreamResult {
            observed_body = req.body;
            if (mode == 0) {
              // First send text delta BEFORE any citation -> ADR 0011 streams immediately!
              on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"第一段实时内容\"}\n\n");
              const auto convs = data.ListConversations(game_a_id);
              const auto turns = data.ListTurns(game_a_id, convs[0].id);
              if (!turns.empty() && turns.back().answer == "第一段实时内容" && turns.back().stage == "answering") {
                saw_realtime_stream = true;
              }
              on_chunk("data: {\"type\":\"response.reasoning_text.delta\",\"delta\":\"检索到官方攻略\"}\n\n");
              on_chunk("data: {\"type\":\"response.output_text.annotation.added\",\"annotation\":{\"type\":\"url_citation\",\"url\":\"https://eldenring.wiki.example/malenia\",\"title\":\"玛莲妮亚攻略\"}}\n\n");
              on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"，随后补充第二段。\"}\n\n");
              on_chunk("data: {\"type\":\"response.completed\"}\n\n");
              return {200, 0, false, false, ""};
            }
            if (mode == 1) {
              // Autonomous local-records answer: NO web_search_call invoked, valid answer text (javascript: URL still stripped!).
              on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"你的备忘录写着：双持名刀月隐+10。\"}\n\n");
              on_chunk("data: {\"type\":\"response.output_text.annotation.added\",\"annotation\":{\"type\":\"url_citation\",\"url\":\"javascript:alert(1)\",\"title\":\"Bad\"}}\n\n");
              on_chunk("data: {\"type\":\"response.completed\"}\n\n");
              return {200, 0, false, false, ""};
            }
            if (mode == 2) {
              // Model DID invoke web_search_call, yet returned zero valid citations -> must discard & fail with no_sources!
              on_chunk("data: {\"type\":\"response.output_item.added\",\"item\":{\"type\":\"web_search_call\",\"status\":\"in_progress\"}}\n\n");
              on_chunk("data: {\"type\":\"response.output_item.done\",\"item\":{\"type\":\"web_search_call\",\"status\":\"completed\"}}\n\n");
              on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"检索无果时的未核验文本\"}\n\n");
              on_chunk("data: {\"type\":\"response.completed\"}\n\n");
              return {200, 0, false, false, ""};
            }
            if (mode == 3) {
              // web_search_call explicitly failed -> search_failed & discard!
              on_chunk("data: {\"type\":\"response.output_item.done\",\"item\":{\"type\":\"web_search_call\",\"status\":\"failed\",\"error\":{\"code\":\"url_not_accessible\"}}}\n\n");
              on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"工具失败后的异常正文\"}\n\n");
              on_chunk("data: {\"type\":\"response.completed\"}\n\n");
              return {200, 0, false, false, ""};
            }
            // mode == 4: HTTP 401 echoing API key
            return {401, 0, false, false, std::string("{\"error\":{\"message\":\"Invalid key ") + std::string(key) + "\"}}"};
          });

      // Rejects no_web_search model up front.
      rejects([&] { service.SendQuestion(game_a, "", "测试", cfg_no_web.id); }, "no_web_search model blocked before sending");

      // Mode 0: real-time streaming + citation + full records + display & source name.
      mode = 0;
      const auto sent1 = service.SendQuestion(game_a, "", "玛莲妮亚二阶段怎么躲水鸟？", "");
      service.WaitAllForTests();
      check(saw_realtime_stream, "ADR 0011: streamed text renders immediately in answering stage without blocking on first citation");
      check(observed_body.find("老头环别名") != std::string::npos && observed_body.find("ELDEN RING") != std::string::npos, "request injects both display name and source name");
      check(observed_body.find("拿到仿身泪滴") != std::string::npos && observed_body.find("双持名刀月隐+10") != std::string::npos, "request attaches complete records including completed todo");
      const auto turn1 = data.FindTurn(game_a_id, sent1.conversation.id, sent1.turn.id);
      check(turn1 && turn1->status == "completed" && turn1->answer == "第一段实时内容，随后补充第二段。", "completed turn combines streamed text");
      check(turn1->reasoning == "检索到官方攻略", "reasoning text captured separately");
      check(turn1->sources_json.find("https://eldenring.wiki.example/malenia") != std::string::npos, "real citation persisted");
      check(data.HasVerifiedCitationUrl(game_a_id, "https://eldenring.wiki.example/malenia"), "verified citation URL recognized for game A");
      check(!data.HasVerifiedCitationUrl(game_b_id, "https://eldenring.wiki.example/malenia"), "game A citation URL NOT valid for game B");

      // Mode 1: autonomous non-search local-records answer completes cleanly with empty sources_json.
      mode = 1;
      const auto sent_local = service.SendQuestion(game_a, sent1.conversation.id, "我的备忘录写了什么？", "");
      service.WaitAllForTests();
      const auto turn_local = data.FindTurn(game_a_id, sent1.conversation.id, sent_local.turn.id);
      check(turn_local && turn_local->status == "completed" && turn_local->answer.find("双持名刀月隐+10") != std::string::npos && turn_local->sources_json == "[]",
            "ADR 0011: uninvoked local-context answer completes cleanly with empty sources and strips unsafe URLs");

      // Explicit forceWebSearch retry on the local-only turn fails if model STILL returns 0 citations, and injects directive!
      const auto forced_fail = service.RetryTurn(game_a, sent1.conversation.id, turn_local->id, cfg_ds.id, true);
      service.WaitAllForTests();
      const auto turn_forced_fail = data.FindTurn(game_a_id, sent1.conversation.id, forced_fail.turn.id);
      check(observed_body.find("联网重答要求") != std::string::npos && turn_forced_fail && turn_forced_fail->status == "failed" && turn_forced_fail->error_code == "no_sources",
            "forceWebSearch retry injects web-search directive and fails with no_sources if 0 citations returned");

      // Next normal turn with citations automatically resumes web-search answers!
      mode = 0;
      const auto sent_back_to_web = service.RetryTurn(game_a, sent1.conversation.id, turn_local->id, cfg_ds.id, true);
      service.WaitAllForTests();
      const auto turn_back_to_web = data.FindTurn(game_a_id, sent1.conversation.id, sent_back_to_web.turn.id);
      check(turn_back_to_web && turn_back_to_web->status == "completed" && turn_back_to_web->sources_json.find("malenia") != std::string::npos,
            "forceWebSearch retry completes with real citations in-place");

      // Mode 2: web_search_call invoked yet 0 real citations -> discards text & fails with no_sources.
      mode = 2;
      const auto sent2 = service.SendQuestion(game_a, sent1.conversation.id, "完全不存在的隐藏关", "");
      service.WaitAllForTests();
      const auto turn2 = data.FindTurn(game_a_id, sent1.conversation.id, sent2.turn.id);
      check(turn2 && turn2->status == "failed" && turn2->error_code == "no_sources" && turn2->answer.empty() && turn2->sources_json == "[]",
            "invoked web_search_call with zero real citations discards unverified text and fails with no_sources");

      // Mode 3: web_search_call failed -> fails with search_failed & discards text.
      mode = 3;
      const auto sent_sfail = service.SendQuestion(game_a, sent1.conversation.id, "联网工具故障测试", "");
      service.WaitAllForTests();
      const auto turn_sfail = data.FindTurn(game_a_id, sent1.conversation.id, sent_sfail.turn.id);
      check(turn_sfail && turn_sfail->status == "failed" && turn_sfail->error_code == "search_failed" && turn_sfail->answer.empty(),
            "failed web_search_call discards text and fails with search_failed");

      // Mode 4: 401 echoes API key -> scrubbed from error_message.
      mode = 4;
      const auto sent3 = service.SendQuestion(game_a, sent1.conversation.id, "密钥失败测试", "");
      service.WaitAllForTests();
      const auto turn3 = data.FindTurn(game_a_id, sent1.conversation.id, sent3.turn.id);
      check(turn3 && turn3->status == "failed" && turn3->error_code == "request_failed" && turn3->error_message.find("鉴权失败") != std::string::npos && turn3->error_message.find(secret_ds) == std::string::npos, "401 failure scrubs API key from persisted error message");

      // Mid-conversation model switch + in-place RetryTurn on turn2 (switched to GLM).
      mode = 0;
      const auto retried = service.RetryTurn(game_a, sent1.conversation.id, turn2->id, cfg_glm.id);
      service.WaitAllForTests();
      const auto turn2_after = data.FindTurn(game_a_id, sent1.conversation.id, turn2->id);
      const auto turn1_after = data.FindTurn(game_a_id, sent1.conversation.id, turn1->id);
      check(retried.turn.id == turn2->id && turn2_after->status == "completed" && turn2_after->provider == "glm" && turn2_after->model == "glm-4-plus", "retry updates failed turn in-place using new model");
      check(turn1_after->provider == "deepseek" && turn1_after->model == "deepseek-flash", "switching model mid-conversation preserves historical turn attribution");
      // Also verify turn3 (failed) was NOT included in retried request history!
      check(observed_body.find("密钥失败测试") == std::string::npos, "failed turns are excluded from subsequent model history");
    }

    // 4. Interruption before first text token (searching stage -> empty) vs after streaming text (preserve partial).
    {
      bool emit_text_delta = false;
      std::mutex m;
      std::condition_variable cv;
      bool chunk_sent = false;
      AiChatService service(
          data, true, nullptr,
          [&](const AiStreamRequest&, std::string_view, const std::shared_ptr<AiCancelHandle>& cancel, bool,
              const AiStreamChunkCallback& on_chunk) -> AiStreamResult {
            if (emit_text_delta) {
              on_chunk("data: {\"type\":\"response.output_text.annotation.added\",\"annotation\":{\"type\":\"url_citation\",\"url\":\"https://guide.example/part\",\"title\":\"部分攻略\"}}\n\n");
              on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"已经流式呈现的半截回答\"}\n\n");
            } else {
              on_chunk("data: {\"type\":\"response.web_search_call.searching\"}\n\n");
            }
            {
              std::lock_guard lk(m);
              chunk_sent = true;
            }
            cv.notify_all();
            while (!cancel->cancelled.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return {200, 0, true, false, ""};
          });

      // 4a: Stop BEFORE any text arrives (still searching) -> empty interrupted turn.
      emit_text_delta = false;
      chunk_sent = false;
      const auto s1 = service.SendQuestion(game_a, "", "检索阶段中断测试", cfg_ds.id);
      {
        std::unique_lock lk(m);
        cv.wait_for(lk, std::chrono::seconds(3), [&] { return chunk_sent; });
      }
      // Serial guard: second send on same active conversation throws.
      rejects([&] { service.SendQuestion(game_a, s1.conversation.id, "重复发送", cfg_ds.id); }, "same conversation blocks concurrent send");
      check(service.StopConversation(s1.conversation.id), "stop returns true for active conversation");
      service.WaitAllForTests();
      const auto t1 = data.FindTurn(game_a_id, s1.conversation.id, s1.turn.id);
      check(t1 && t1->status == "interrupted" && t1->answer.empty() && t1->sources_json == "[]", "interruption during search before first token keeps question only");

      // 4b: Stop AFTER streaming text begins -> preserve partial reply.
      emit_text_delta = true;
      chunk_sent = false;
      const auto s2 = service.SendQuestion(game_a, s1.conversation.id, "回答阶段中断测试", cfg_ds.id);
      {
        std::unique_lock lk(m);
        cv.wait_for(lk, std::chrono::seconds(3), [&] { return chunk_sent; });
      }
      service.StopConversation(s2.conversation.id);
      service.WaitAllForTests();
      const auto t2 = data.FindTurn(game_a_id, s1.conversation.id, s2.turn.id);
      check(t2 && t2->status == "interrupted" && t2->answer == "已经流式呈现的半截回答" && t2->sources_json.find("https://guide.example/part") != std::string::npos, "interruption after text begins preserves partial answer");
    }

    // 5. Long conversation on-demand summarization, summary failure preserving old summary, and records_too_large.
    {
      auto conv = data.CreateConversation(game_b_id, "长对话测试", cfg_small.id);
      // Seed 6 completed turns (~450 tokens each -> ~2700 tokens total > 2048 net budget of cfg_small).
      for (int i = 1; i <= 6; ++i) {
        AiTurn t;
        t.question = "第" + std::to_string(i) + "个任务怎么完成？" + std::string(600, 'A');
        t.answer = "第" + std::to_string(i) + "轮攻略答案：" + std::string(1200, 'B');
        t.sources_json = R"([{"title":"S","url":"https://wiki.example/wukong"}])";
        t.status = "completed";
        t.stage = "";
        t.provider = "glm";
        t.model = "glm-small";
        t.model_name = "Small Window";
        data.CreateTurn(game_b_id, conv.id, std::move(t));
      }

      int summary_calls = 0;
      int stream_calls = 0;
      bool summary_should_fail = true;
      std::string last_stream_body;
      std::string last_summary_body;

      AiChatService service(
          data, true, nullptr,
          [&](const AiStreamRequest& req, std::string_view, const std::shared_ptr<AiCancelHandle>&, bool,
              const AiStreamChunkCallback& on_chunk) -> AiStreamResult {
            ++stream_calls;
            last_stream_body = req.body;
            on_chunk("data: {\"choices\":[{\"delta\":{\"content\":\"结合摘要与近期对话的最终回答\"}}],\"web_search\":[{\"title\":\"悟空攻略\",\"link\":\"https://wiki.example/wukong-final\"}]}\n\n");
            on_chunk("data: [DONE]\n\n");
            return {200, 0, false, false, ""};
          },
          [&](const ModelHttpRequest& req, std::string_view, const std::atomic<bool>&, bool) -> ModelHttpResponse {
            ++summary_calls;
            last_summary_body = req.body;
            if (summary_should_fail) return {500, 0, false, false, "{\"error\":{\"message\":\"summary boom\"}}"};
            return {200, 0, false, false, R"({"choices":[{"message":{"content":"较早摘要：已讨论第1至第4轮主线进度与配装要点。"}}]})"};
          });

      // 5a: Summary failure stops cleanly, leaves summary empty, never sends main stream request.
      summary_should_fail = true;
      const auto fail_send = service.SendQuestion(game_b, conv.id, "第7轮问题", cfg_small.id);
      service.WaitAllForTests();
      const auto fail_turn = data.FindTurn(game_b_id, conv.id, fail_send.turn.id);
      check(summary_calls == 1 && stream_calls == 0, "summary failure aborts before main stream request");
      check(fail_turn && fail_turn->status == "failed" && fail_turn->error_code == "summary_failed", "summary failure sets error_code=summary_failed");
      check(data.FindConversation(game_b_id, conv.id)->summary.empty(), "summary failure leaves existing summary untouched");
      check(json::Parse(last_summary_body)->Get("tools") == nullptr, "summary request runs with web search OFF");

      // 5b: Summary succeeds -> persists summary without deleting raw turns, sends summary + recent turns!
      summary_should_fail = false;
      const auto ok_send = service.RetryTurn(game_b, conv.id, fail_turn->id, cfg_small.id);
      service.WaitAllForTests();
      const auto ok_turn = data.FindTurn(game_b_id, conv.id, ok_send.turn.id);
      const auto conv_after = data.FindConversation(game_b_id, conv.id);
      check(summary_calls == 2 && stream_calls == 1 && ok_turn->status == "completed", "on-demand summary allows long conversation to complete");
      check(conv_after->summary.find("较早摘要") != std::string::npos && !conv_after->summary_through_turn_id.empty(), "summary persisted on conversation");
      check(data.ListTurns(game_b_id, conv.id).size() == 7, "summarization never deletes raw turn history");
      check(last_stream_body.find("较早摘要") != std::string::npos && last_stream_body.find("第6个任务") != std::string::npos && last_stream_body.find("第1个任务") == std::string::npos, "main request carries summary plus recent verbatim turns instead of old raw turns");

      // 5c: Records too large stops before any outbound request!
      data.SaveRecord(game_b_id, {"cccccccc-cccc-4ccc-8ccc-cccccccccccc", "memo", "超大备忘录", std::string(14000, 'Z'), false, 0});
      const int prev_stream = stream_calls;
      const int prev_sum = summary_calls;
      const auto big_send = service.SendQuestion(game_b, "", "超容测试", cfg_small.id);
      service.WaitAllForTests();
      const auto big_turn = data.FindTurn(game_b_id, big_send.conversation.id, big_send.turn.id);
      check(stream_calls == prev_stream && summary_calls == prev_sum, "records_too_large stops before sending any network request");
      check(big_turn && big_turn->status == "failed" && big_turn->error_code == "records_too_large", "records_too_large error code recorded");
      data.RemoveRecord(game_b_id, "cccccccc-cccc-4ccc-8ccc-cccccccccccc", 1);
    }

    // 6. Parallel execution across different conversations & different games + mid-flight model deletion completes cleanly!
    {
      const auto cfg_ephemeral = data.SaveModelConfig({"", "即将删除的模型", "deepseek", "deepseek-flash", "https://api.deepseek.com", 128000, 8192}, "sk-m11-ephemeral-secret");
      std::mutex barrier_mtx;
      std::condition_variable barrier_cv;
      int entered = 0;
      bool release = false;

      AiChatService service(
          data, true, nullptr,
          [&](const AiStreamRequest&, std::string_view, const std::shared_ptr<AiCancelHandle>&, bool,
              const AiStreamChunkCallback& on_chunk) -> AiStreamResult {
            {
              std::unique_lock lk(barrier_mtx);
              ++entered;
              barrier_cv.notify_all();
              barrier_cv.wait_for(lk, std::chrono::seconds(4), [&] { return release; });
            }
            on_chunk("data: {\"type\":\"response.output_text.annotation.added\",\"annotation\":{\"type\":\"url_citation\",\"url\":\"https://parallel.example/ok\",\"title\":\"并发攻略\"}}\n\n");
            on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"并发请求完成\"}\n\n");
            return {200, 0, false, false, ""};
          });

      const auto p1 = service.SendQuestion(game_a, "", "并发A1", cfg_ephemeral.id);
      const auto p2 = service.SendQuestion(game_a, "", "并发A2", cfg_ds.id);
      const auto p3 = service.SendQuestion(game_b, "", "并发B1", cfg_ds.id);
      {
        std::unique_lock lk(barrier_mtx);
        check(barrier_cv.wait_for(lk, std::chrono::seconds(3), [&] { return entered == 3; }), "different conversations and different games execute concurrently");
        // Delete cfg_ephemeral WHILE p1 is in-flight!
        data.RemoveModelConfig(cfg_ephemeral.id);
        release = true;
      }
      barrier_cv.notify_all();
      service.WaitAllForTests();
      check(data.FindTurn(game_a_id, p1.conversation.id, p1.turn.id)->status == "completed", "deleting model config mid-flight lets active request finish on snapshot");
      check(data.FindTurn(game_a_id, p2.conversation.id, p2.turn.id)->status == "completed", "second parallel conversation in same game completed");
      check(data.FindTurn(game_b_id, p3.conversation.id, p3.turn.id)->status == "completed", "parallel conversation in other game completed");
    }

    // 7. Entry removal cancels active AI request and blocks late write-back.
    {
      std::mutex m;
      std::condition_variable cv;
      bool started = false;
      AiChatService service(
          data, true, nullptr,
          [&](const AiStreamRequest&, std::string_view, const std::shared_ptr<AiCancelHandle>& cancel, bool,
              const AiStreamChunkCallback& on_chunk) -> AiStreamResult {
            {
              std::lock_guard lk(m);
              started = true;
            }
            cv.notify_all();
            while (!cancel->cancelled.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            on_chunk("data: {\"type\":\"response.output_text.delta\",\"delta\":\"迟到回写\"}\n\n");
            return {200, 0, true, false, ""};
          });

      const auto s = service.SendQuestion(game_b, "", "删除条目中断测试", cfg_ds.id);
      {
        std::unique_lock lk(m);
        cv.wait_for(lk, std::chrono::seconds(3), [&] { return started; });
      }
      service.CancelForGame(game_b_id);
      library.Remove(game_b_id);
      service.WaitAllForTests();
      rejects([&] { data.ListConversations(game_b_id); }, "deleted game rejects conversation reads");
      Statement orphan_convs(data.database(), "SELECT count(*) FROM ai_conversations WHERE game_id='22222222-2222-4222-8222-222222222222'");
      check(orphan_convs.Row() && orphan_convs.Number(0) == 0, "removing entry leaves zero orphan conversations");
      Statement orphan_turns(data.database(), "SELECT count(*) FROM ai_turns WHERE game_id='22222222-2222-4222-8222-222222222222'");
      check(orphan_turns.Row() && orphan_turns.Number(0) == 0, "removing entry leaves zero orphan turns");
      Statement fk(data.database(), "SELECT count(*) FROM pragma_foreign_key_check");
      check(fk.Row() && fk.Number(0) == 0, "no foreign key violations after active removal");
    }

    // 8. Secret leak verification across SQLite & logs.
    const auto db_bytes = ReadFile(profile / L"library.sqlite3");
    const auto log_bytes = ReadFile(root / L"host.log");
    for (const auto& s : {secret_ds, secret_glm, secret_small, std::string("sk-m11-ephemeral-secret")}) {
      check(db_bytes.find(s) == std::string::npos, "SQLite never contains plaintext API key");
      check(log_bytes.find(s) == std::string::npos, "host.log never contains plaintext API key");
    }

    std::cout << checks << " AI chat checks passed\n";
  } catch (const std::exception& reason) {
    std::cerr << "FAIL: " << reason.what() << '\n';
    exit_code = 1;
  }
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  return exit_code;
}
