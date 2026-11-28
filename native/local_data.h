#pragma once

#include <windows.h>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "ai_attachments.h"

struct sqlite3;
struct sqlite3_stmt;

namespace gamemate {
// Shared prepared statements keep SQL diagnostics free of user data.
class Statement {
 public:
  Statement(sqlite3* database, const char* sql);
  ~Statement();
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;
  void Bind(int position, std::string_view text);
  void BindBlob(int position, const BYTE* data, size_t size);
  bool Row();
  std::string Text(int column) const;
  int Number(int column) const;
  std::vector<BYTE> Blob(int column) const;

 private:
  [[noreturn]] void Fail();
  sqlite3* database_;
  sqlite3_stmt* value_ = nullptr;
};

void Execute(sqlite3* database, const char* sql);

struct GameRecord {
  std::string id, kind, title, body;
  bool completed = false;
  int revision = 0;
};

struct ModelConfig {
  std::string id;
  std::string name;
  std::string provider;
  std::string model;
  std::string base_url;
  int context_window = 128000;
  int output_reserve = 4096;
  std::string verify_status = "unverified";
  std::string verify_message;
  std::string verified_at;
  int config_revision = 1;
  bool has_credential = false;
};

struct AiConversation {
  std::string id;
  std::string game_id;
  std::string title;
  std::string model_config_id;
  std::string summary;
  std::string summary_through_turn_id;
  std::string created_at;
  std::string updated_at;
  int turn_count = 0;
  bool generating = false;
};

struct AiTurn {
  std::string id;
  std::string conversation_id;
  std::string game_id;
  std::string question;
  std::string answer;
  std::string reasoning;
  std::string sources_json = "[]";
  std::string attachments_json = "[]";
  bool skipped_history_images = false;
  std::string status = "streaming";   // "streaming" | "completed" | "failed" | "interrupted"
  std::string stage;                  // "preparing" | "summarizing" | "searching" | "answering" | ""
  std::string error_code;
  std::string error_message;
  std::string provider;
  std::string model;
  std::string model_name;
  std::string created_at;
  std::string updated_at;
};

inline std::string ModelCredentialId(std::string_view config_id) {
  return "model." + std::string(config_id);
}

class RecordConflict : public std::runtime_error {
 public:
  RecordConflict() : std::runtime_error("另一窗口已修改或删除这条记录。草稿已保留，请核对最新内容。") {}
};

class LocalData {
 public:
  explicit LocalData(const std::filesystem::path& root);
  ~LocalData();
  LocalData(const LocalData&) = delete;
  LocalData& operator=(const LocalData&) = delete;
  sqlite3* database() const { return database_; }
  std::recursive_mutex& mutex() { return mutex_; }

  std::optional<std::string> ReadEntry(const std::string& id, const std::string& key);
  void WriteEntry(const std::string& id, const std::string& key, const std::string& value);
  std::string ReadPreference(const std::string& key, const std::string& fallback);
  void WritePreference(const std::string& key, const std::string& value);
  // Complete entry context, including completed todos; never filters or truncates.
  std::vector<GameRecord> ReadRecords(const std::string& id);
  GameRecord SaveRecord(const std::string& id, GameRecord record);
  void RemoveRecord(const std::string& id, const std::string& record_id, int revision);
  bool HasCredential(const std::string& id);
  void SaveCredential(const std::string& id, std::string_view secret);
  void RemoveCredential(const std::string& id);
  // Plaintext is available only inside a native operation and is wiped on exit.
  void UseCredential(const std::string& id, const std::function<void(std::string_view)>& operation);

  // Shared model configurations (Module 10). Secrets are stored separately via DPAPI under "model.<id>".
  std::vector<ModelConfig> ListModelConfigs();
  std::optional<ModelConfig> FindModelConfig(const std::string& id);
  ModelConfig SaveModelConfig(ModelConfig config, std::optional<std::string_view> new_secret, bool allow_loopback_http = false);
  bool UpdateModelVerification(const std::string& id, int expected_revision, const std::string& status,
                               const std::string& message, const std::string& verified_at);
  void RemoveModelConfig(const std::string& id);
  std::string DefaultModelConfigId();
  void SetDefaultModelConfigId(const std::string& id);

  // Per-entry AI conversations & turns (Module 11). Cascaded on game entry removal.
  std::vector<AiConversation> ListConversations(const std::string& game_id);
  std::optional<AiConversation> FindConversation(const std::string& game_id, const std::string& conversation_id);
  AiConversation CreateConversation(const std::string& game_id, std::string title, const std::string& model_config_id);
  AiConversation RenameConversation(const std::string& game_id, const std::string& conversation_id, std::string title);
  void SetConversationModel(const std::string& game_id, const std::string& conversation_id, const std::string& model_config_id);
  bool SaveConversationSummary(const std::string& game_id, const std::string& conversation_id,
                               const std::string& summary, const std::string& through_turn_id);
  void RemoveConversation(const std::string& game_id, const std::string& conversation_id);

  std::vector<AiTurn> ListTurns(const std::string& game_id, const std::string& conversation_id);
  std::optional<AiTurn> FindTurn(const std::string& game_id, const std::string& conversation_id, const std::string& turn_id);
  AiTurn CreateTurn(const std::string& game_id, const std::string& conversation_id, AiTurn turn);
  AiTurn ResetTurnForRetry(const std::string& game_id, const std::string& conversation_id, const std::string& turn_id,
                           const std::string& provider, const std::string& model, const std::string& model_name,
                           bool allow_completed_without_sources = false);
  bool UpdateTurnProgress(const std::string& game_id, const std::string& conversation_id, const std::string& turn_id,
                          const std::string& status, const std::string& stage,
                          const std::string& answer, const std::string& reasoning, const std::string& sources_json,
                          const std::string& error_code, const std::string& error_message,
                          bool skipped_history_images = false);
  bool HasVerifiedCitationUrl(const std::string& game_id, std::string_view url);

  // Persisted AI screenshot attachments under %LOCALAPPDATA%\XinGameMate\ai-attachments\<game_id>\.
  std::filesystem::path AttachmentsRoot() const { return root_ / L"ai-attachments"; }
  std::filesystem::path AttachmentFilePath(const std::string& game_id, const std::string& filename) const;
  AiAttachmentMeta SaveAttachmentFile(const std::string& game_id, const EncodedImage& image);
  std::optional<std::vector<uint8_t>> ReadAttachmentBytes(const std::string& game_id, const std::string& filename) const;
  void DeleteAttachmentFiles(const std::string& game_id, const std::vector<AiAttachmentMeta>& items);
  void RemoveGameAttachments(const std::string& game_id);

 private:
  void SaveCredentialLocked(const std::string& id, std::string_view secret);
  void RequireEntry(const std::string& id);
  sqlite3* database_ = nullptr;
  std::filesystem::path root_;
  std::recursive_mutex mutex_;
};
}  // namespace gamemate
