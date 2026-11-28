#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include "ai_attachments.h"
#include "ai_models.h"
#include "game_library.h"
#include "local_data.h"

namespace gamemate {

struct AiChatImage {
  std::string mime_type = "image/jpeg";
  std::string base64_data;
  int width = 0;
  int height = 0;
};

struct AiChatMessage {
  std::string role;     // "system" | "user" | "assistant"
  std::string content;
  std::vector<AiChatImage> images;
};

struct AiStreamRequest {
  std::string url;
  std::string body;
  std::vector<std::pair<std::string, std::string>> extra_headers;
};

struct AiStreamResult {
  int status_code = 0;
  int transport_error = 0;
  bool cancelled = false;
  bool timed_out = false;
  std::string raw_body;  // populated for HTTP errors or non-SSE fallback
};

struct AiCancelHandle {
  std::atomic<bool> cancelled{false};
  std::mutex mutex;
  void* active_request = nullptr;  // HINTERNET guarded by mutex for instant abort

  void Cancel();
};

using AiStreamChunkCallback = std::function<void(std::string_view chunk)>;

using AiStreamTransport = std::function<AiStreamResult(
    const AiStreamRequest& request, std::string_view api_key,
    const std::shared_ptr<AiCancelHandle>& cancel, bool allow_loopback_http,
    const AiStreamChunkCallback& on_chunk)>;

using AiUpdateNotifier = std::function<void(const std::string& game_id, const std::string& conversation_id)>;

struct AiSendResult {
  AiConversation conversation;
  AiTurn turn;
};

// Pure helpers exposed for deterministic unit testing.
std::string BuildGameContextPrompt(const std::string& display_name, const std::string& source_name,
                                   const std::vector<GameRecord>& records, bool force_web_search = false);
std::vector<std::vector<AiAttachmentMeta>> SelectWindowedHistoryAttachments(
    const std::vector<AiTurn>& unsummarized, size_t current_image_count,
    size_t max_total_images = kMaxRequestImages);
AiStreamRequest BuildChatStreamRequest(const ModelConfig& config, const std::string& system_prompt,
                                       const std::vector<AiChatMessage>& history, const std::string& question,
                                       bool force_web_search = false,
                                       const std::vector<AiChatImage>& current_images = {});
ModelHttpRequest BuildSummaryRequest(const ModelConfig& config, const std::string& existing_summary,
                                     const std::vector<AiTurn>& older_turns);
std::string ExtractSummaryText(std::string_view provider_id, const ModelHttpResponse& response);
std::string SerializeCitationsJson(const std::vector<SourceCitation>& sources);

AiStreamResult SendAiStreamPost(const AiStreamRequest& request, std::string_view api_key,
                                const std::shared_ptr<AiCancelHandle>& cancel, bool allow_loopback_http,
                                const AiStreamChunkCallback& on_chunk);

// Manages background streaming AI requests across games & conversation groups.
// Thread-safe: one active request per conversation; different conversations & entries run concurrently.
class AiChatService {
 public:
  AiChatService(LocalData& data, bool allow_loopback_http, AiUpdateNotifier notifier,
                AiStreamTransport stream_transport = nullptr, ModelHttpTransport summary_transport = nullptr);
  ~AiChatService();
  AiChatService(const AiChatService&) = delete;
  AiChatService& operator=(const AiChatService&) = delete;

  AiSendResult SendQuestion(const GameEntry& game, const std::string& conversation_id,
                            const std::string& question, const std::string& requested_model_id,
                            const std::vector<EncodedImage>& attachments = {});
  AiSendResult RetryTurn(const GameEntry& game, const std::string& conversation_id,
                         const std::string& turn_id, const std::string& requested_model_id,
                         bool force_web_search = false);
  bool StopConversation(const std::string& conversation_id);
  void CancelForGame(const std::string& game_id);
  bool IsGenerating(const std::string& conversation_id) const;
  void Shutdown();
  void WaitAllForTests();

 private:
  struct ActiveJob {
    std::string game_id;
    std::string conversation_id;
    std::string turn_id;
    std::shared_ptr<AiCancelHandle> cancel = std::make_shared<AiCancelHandle>();
    std::thread worker;
  };

  ModelConfig ResolveModelConfig(const std::string& requested_model_id, const std::string& conversation_model_id);
  void LaunchJob(const GameEntry& game, const AiConversation& conversation, const AiTurn& turn,
                 const ModelConfig& model_snapshot, bool force_web_search = false);
  void RunWorker(GameEntry game, std::string conversation_id, std::string turn_id, std::string question,
                 ModelConfig model_snapshot, std::shared_ptr<AiCancelHandle> cancel, bool force_web_search = false);
  void ReapFinishedLocked();

  LocalData& data_;
  bool allow_loopback_http_ = false;
  AiUpdateNotifier notifier_;
  AiStreamTransport stream_transport_;
  ModelHttpTransport summary_transport_;
  mutable std::mutex mutex_;
  std::map<std::string, std::shared_ptr<ActiveJob>> jobs_;
  std::vector<std::thread> retired_;
  std::atomic<bool> shutting_down_{false};
};

}  // namespace gamemate
