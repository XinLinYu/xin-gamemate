#include "local_data.h"

#include "winsqlite_compat.h"
#include <dpapi.h>
#include <objbase.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include "json_mini.h"
#include "policy.h"
#include "runtime.h"

namespace gamemate {
namespace {
struct LocalBlob {
  DATA_BLOB value{};
  ~LocalBlob() {
    if (value.pbData) {
      SecureZeroMemory(value.pbData, value.cbData);
      LocalFree(value.pbData);
    }
  }
};

void RequireKey(const std::string& key) {
  if (!IsDataKey(key)) throw std::runtime_error("无法识别这份资料。");
}

std::string Trim(std::string_view input) {
  size_t start = 0;
  while (start < input.size() && (input[start] == ' ' || input[start] == '\t' || input[start] == '\r' || input[start] == '\n')) ++start;
  size_t end = input.size();
  while (end > start && (input[end - 1] == ' ' || input[end - 1] == '\t' || input[end - 1] == '\r' || input[end - 1] == '\n')) --end;
  return std::string(input.substr(start, end - start));
}

std::string NewUuid() {
  GUID guid{};
  wchar_t buffer[40]{};
  if (FAILED(CoCreateGuid(&guid)) || StringFromGUID2(guid, buffer, 40) < 38) {
    throw std::runtime_error("无法生成配置标识，请重试。");
  }
  std::string result;
  result.reserve(36);
  for (int i = 1; i <= 36; ++i) {
    result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(buffer[i]))));
  }
  return result;
}

std::string UtcNowIso8601() {
  SYSTEMTIME st{};
  GetSystemTime(&st);
  char buffer[32]{};
  std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
  return buffer;
}

std::string AutoTitleFromQuestion(std::string_view question) {
  std::string collapsed;
  bool last_space = true;
  for (const char c : question) {
    const bool space = (c == ' ' || c == '\t' || c == '\r' || c == '\n');
    if (space) {
      if (!last_space) collapsed.push_back(' ');
      last_space = true;
    } else {
      collapsed.push_back(c);
      last_space = false;
    }
  }
  while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
  if (collapsed.empty()) return "新对话";
  size_t index = 0;
  size_t chars = 0;
  constexpr size_t kMaxChars = 24;
  while (index < collapsed.size() && chars < kMaxChars) {
    const unsigned char lead = static_cast<unsigned char>(collapsed[index]);
    size_t width = 1;
    if ((lead & 0xE0) == 0xC0) width = 2;
    else if ((lead & 0xF0) == 0xE0) width = 3;
    else if ((lead & 0xF8) == 0xF0) width = 4;
    index += std::min(width, collapsed.size() - index);
    ++chars;
  }
  if (index < collapsed.size()) return collapsed.substr(0, index) + "…";
  return collapsed;
}

[[noreturn]] void CredentialFailure(const char* event) {
  Log(event, static_cast<int>(GetLastError()));
  throw std::runtime_error("无法保护或读取凭据，请使用原 Windows 用户，或重新保存密钥。");
}
}  // namespace

Statement::Statement(sqlite3* database, const char* sql) : database_(database) {
  if (sqlite3_prepare_v2(database_, sql, -1, &value_, nullptr) != SQLITE_OK) {
    sqlite3_finalize(value_);
    Fail();
  }
}
Statement::~Statement() { sqlite3_finalize(value_); }
void Statement::Bind(int position, std::string_view text) {
  if (sqlite3_bind_text(value_, position, text.data(), static_cast<int>(text.size()), SQLITE_TRANSIENT) != SQLITE_OK) Fail();
}
void Statement::BindBlob(int position, const BYTE* data, size_t size) {
  if (sqlite3_bind_blob(value_, position, data, static_cast<int>(size), SQLITE_TRANSIENT) != SQLITE_OK) Fail();
}
bool Statement::Row() {
  const int code = sqlite3_step(value_);
  if (code != SQLITE_ROW && code != SQLITE_DONE) Fail();
  return code == SQLITE_ROW;
}
std::string Statement::Text(int column) const {
  const auto* text = sqlite3_column_text(value_, column);
  return text ? std::string(reinterpret_cast<const char*>(text), sqlite3_column_bytes(value_, column)) : "";
}
int Statement::Number(int column) const { return sqlite3_column_int(value_, column); }
std::vector<BYTE> Statement::Blob(int column) const {
  const auto* data = static_cast<const BYTE*>(sqlite3_column_blob(value_, column));
  return data ? std::vector<BYTE>(data, data + sqlite3_column_bytes(value_, column)) : std::vector<BYTE>{};
}
void Statement::Fail() {
  Log("data.database_failed", sqlite3_extended_errcode(database_));
  throw std::runtime_error("本机资料暂时无法读写，请检查磁盘空间、数据目录权限或其他正在使用资料的程序后重试。");
}
void Execute(sqlite3* database, const char* sql) { Statement statement(database, sql); statement.Row(); }

LocalData::LocalData(const std::filesystem::path& root) : root_(root) {
  std::filesystem::create_directories(root_ / L"covers");
  std::filesystem::create_directories(root_ / L"ai-attachments");
  const auto path = (root_ / L"library.sqlite3").u8string();
  if (sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()), &database_,
      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
    Log("data.open_failed", database_ ? sqlite3_errcode(database_) : -1);
    sqlite3_close_v2(database_);
    database_ = nullptr;
    throw std::runtime_error("无法打开本机资料，请检查数据目录权限。");
  }
  try {
    sqlite3_busy_timeout(database_, 1500);
    Execute(database_, "PRAGMA foreign_keys=ON");
    {
      Statement foreign_keys(database_, "PRAGMA foreign_keys");
      if (!foreign_keys.Row() || foreign_keys.Number(0) != 1) throw std::runtime_error("本机资料关联约束无法启用，请更新 Windows 后重试。");
    }
    int version = 0;
    { Statement query(database_, "PRAGMA user_version"); if (query.Row()) version = query.Number(0); }
    if (version > 6) throw std::runtime_error("本机资料来自较新的软件版本，请使用新版本打开。");
    if (version < 6) {
      Execute(database_, "BEGIN IMMEDIATE");
      try {
        if (version == 0) {
          Execute(database_, "CREATE TABLE IF NOT EXISTS games(id TEXT PRIMARY KEY, name TEXT NOT NULL, source TEXT NOT NULL, launch TEXT NOT NULL, identity TEXT NOT NULL UNIQUE, cover TEXT NOT NULL DEFAULT '')");
          Execute(database_, "CREATE TABLE IF NOT EXISTS preferences(key TEXT PRIMARY KEY, value TEXT NOT NULL)");
          Execute(database_, "CREATE TABLE entry_data(game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE, key TEXT NOT NULL, value TEXT NOT NULL, PRIMARY KEY(game_id,key))");
          Execute(database_, "CREATE TABLE credentials(id TEXT PRIMARY KEY, protected BLOB NOT NULL)");
        }
        if (version < 2) Execute(database_, "CREATE TABLE game_records(game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,id TEXT NOT NULL,kind TEXT NOT NULL CHECK(kind IN ('todo','memo')),title TEXT NOT NULL,body TEXT NOT NULL,completed INTEGER NOT NULL CHECK(completed IN (0,1)),revision INTEGER NOT NULL,PRIMARY KEY(game_id,id))");
        if (version < 3) {
          Execute(database_, "ALTER TABLE games ADD COLUMN source_name TEXT NOT NULL DEFAULT ''");
          Execute(database_, "ALTER TABLE games ADD COLUMN custom_name INTEGER NOT NULL DEFAULT 0");
          Execute(database_, "ALTER TABLE games ADD COLUMN pin_order INTEGER NOT NULL DEFAULT 0");
          Execute(database_, "ALTER TABLE games ADD COLUMN metadata_at TEXT NOT NULL DEFAULT '0'");
          Execute(database_, "UPDATE games SET custom_name=1 WHERE source='manual'");
        }
        if (version < 4) {
          Execute(database_, "CREATE TABLE model_configs(id TEXT PRIMARY KEY,name TEXT NOT NULL,provider TEXT NOT NULL CHECK(provider IN ('deepseek','glm','qwen','doubao')),model TEXT NOT NULL,base_url TEXT NOT NULL,context_window INTEGER NOT NULL,output_reserve INTEGER NOT NULL,verify_status TEXT NOT NULL CHECK(verify_status IN ('unverified','verified','no_web_search','failed')) DEFAULT 'unverified',verify_message TEXT NOT NULL DEFAULT '',verified_at TEXT NOT NULL DEFAULT '',config_revision INTEGER NOT NULL DEFAULT 1)");
        }
        if (version < 5) {
          Execute(database_, "CREATE TABLE ai_conversations(id TEXT PRIMARY KEY,game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,title TEXT NOT NULL,model_config_id TEXT NOT NULL DEFAULT '',summary TEXT NOT NULL DEFAULT '',summary_through_turn_id TEXT NOT NULL DEFAULT '',created_at TEXT NOT NULL,updated_at TEXT NOT NULL)");
          Execute(database_, "CREATE TABLE ai_turns(id TEXT PRIMARY KEY,conversation_id TEXT NOT NULL REFERENCES ai_conversations(id) ON DELETE CASCADE,game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,question TEXT NOT NULL,answer TEXT NOT NULL DEFAULT '',reasoning TEXT NOT NULL DEFAULT '',sources_json TEXT NOT NULL DEFAULT '[]',status TEXT NOT NULL CHECK(status IN ('streaming','completed','failed','interrupted')),stage TEXT NOT NULL DEFAULT '',error_code TEXT NOT NULL DEFAULT '',error_message TEXT NOT NULL DEFAULT '',provider TEXT NOT NULL DEFAULT '',model TEXT NOT NULL DEFAULT '',model_name TEXT NOT NULL DEFAULT '',created_at TEXT NOT NULL,updated_at TEXT NOT NULL)");
          Execute(database_, "CREATE INDEX idx_ai_turns_conv ON ai_turns(conversation_id)");
        }
        if (version < 6) {
          Execute(database_, "ALTER TABLE ai_turns ADD COLUMN attachments_json TEXT NOT NULL DEFAULT '[]'");
          Execute(database_, "ALTER TABLE ai_turns ADD COLUMN skipped_history_images INTEGER NOT NULL DEFAULT 0");
        }
        Execute(database_, "PRAGMA user_version=6");
        Execute(database_, "COMMIT");
        Log("data.schema_ready", 6);
      } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
    }
    // Recover any interrupted streaming turns from an unclean previous exit without auto-retrying.
    Execute(database_, "UPDATE ai_turns SET status='interrupted',stage='',error_code=CASE WHEN error_code='' THEN 'interrupted' ELSE error_code END,error_message=CASE WHEN error_message='' THEN '上次退出时回答尚未完成，已保留中断前收到的内容。' ELSE error_message END WHERE status='streaming'");
  } catch (...) { sqlite3_close_v2(database_); database_ = nullptr; throw; }
}
LocalData::~LocalData() { sqlite3_close_v2(database_); }

void LocalData::RequireEntry(const std::string& id) {
  if (!IsEntryId(id)) throw std::runtime_error("无法识别游戏条目。");
  Statement query(database_, "SELECT 1 FROM games WHERE id=?"); query.Bind(1, id);
  if (!query.Row()) {
    Log("data.entry_missing");
    throw std::runtime_error("该游戏已被移除，资料未保存。请重新添加后再操作。");
  }
}

std::optional<std::string> LocalData::ReadEntry(const std::string& id, const std::string& key) {
  std::lock_guard lock(mutex_);
  RequireKey(key); RequireEntry(id);
  Statement query(database_, "SELECT value FROM entry_data WHERE game_id=? AND key=?");
  query.Bind(1, id); query.Bind(2, key);
  if (!query.Row()) return std::nullopt;
  return query.Text(0);
}

void LocalData::WriteEntry(const std::string& id, const std::string& key, const std::string& value) {
  std::lock_guard lock(mutex_);
  RequireKey(key);
  if (value.size() > 49152) throw std::runtime_error("本次保存的资料过大，请分次保存。");
  RequireEntry(id);
  // UPDATE by replacement affects only this child row; the parent is never recreated.
  Statement query(database_, "INSERT INTO entry_data(game_id,key,value) VALUES(?,?,?) ON CONFLICT(game_id,key) DO UPDATE SET value=excluded.value");
  query.Bind(1, id); query.Bind(2, key); query.Bind(3, value); query.Row();
}

std::string LocalData::ReadPreference(const std::string& key, const std::string& fallback) {
  std::lock_guard lock(mutex_);
  RequireKey(key);
  Statement query(database_, "SELECT value FROM preferences WHERE key=?");
  query.Bind(1, key);
  return query.Row() ? query.Text(0) : fallback;
}

void LocalData::WritePreference(const std::string& key, const std::string& value) {
  std::lock_guard lock(mutex_);
  RequireKey(key);
  if (value.size() > 1024) throw std::runtime_error("设置值过长，未保存。");
  Statement query(database_, "INSERT INTO preferences(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
  query.Bind(1, key); query.Bind(2, value); query.Row();
}

std::vector<GameRecord> LocalData::ReadRecords(const std::string& id) {
  std::lock_guard lock(mutex_);
  RequireEntry(id);
  Statement query(database_, "SELECT id,kind,title,body,completed,revision FROM game_records WHERE game_id=? ORDER BY rowid");
  query.Bind(1, id);
  std::vector<GameRecord> result;
  while (query.Row()) result.push_back({query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Number(4) != 0, query.Number(5)});
  return result;
}

GameRecord LocalData::SaveRecord(const std::string& id, GameRecord record) {
  if (!IsEntryId(record.id) || record.revision < 0 || (record.kind != "todo" && record.kind != "memo")) throw std::runtime_error("无法识别这条记录。");
  if (record.title.size() + record.body.size() > 49152) throw std::runtime_error("这条记录超过 48 KiB，请拆成多条记录后保存。");
  const auto blank = [](const std::string& text) { return text.find_first_not_of(" \t\r\n") == std::string::npos; };
  if ((record.kind == "todo" && (blank(record.title) || !record.body.empty())) ||
      (record.kind == "memo" && (record.completed || (blank(record.title) && blank(record.body))))) throw std::runtime_error("请填写记录内容后保存。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    RequireEntry(id);
    {
      Statement current(database_, "SELECT revision,kind FROM game_records WHERE game_id=? AND id=?");
      current.Bind(1, id); current.Bind(2, record.id);
      if (current.Row()) {
        if (current.Number(0) != record.revision || current.Text(1) != record.kind) throw RecordConflict();
      } else if (record.revision != 0) throw RecordConflict();
    }
    ++record.revision;
    Statement save(database_, "INSERT INTO game_records(game_id,id,kind,title,body,completed,revision) VALUES(?,?,?,?,?,?,?) ON CONFLICT(game_id,id) DO UPDATE SET title=excluded.title,body=excluded.body,completed=excluded.completed,revision=excluded.revision");
    save.Bind(1, id); save.Bind(2, record.id); save.Bind(3, record.kind); save.Bind(4, record.title); save.Bind(5, record.body);
    save.Bind(6, record.completed ? "1" : "0"); save.Bind(7, std::to_string(record.revision)); save.Row();
    Execute(database_, "COMMIT");
    return record;
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

void LocalData::RemoveRecord(const std::string& id, const std::string& record_id, int revision) {
  if (!IsEntryId(record_id) || revision < 1) throw std::runtime_error("无法识别这条记录。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    RequireEntry(id);
    {
      Statement current(database_, "SELECT revision FROM game_records WHERE game_id=? AND id=?");
      current.Bind(1, id); current.Bind(2, record_id);
      if (!current.Row() || current.Number(0) != revision) throw RecordConflict();
    }
    Statement remove(database_, "DELETE FROM game_records WHERE game_id=? AND id=?");
    remove.Bind(1, id); remove.Bind(2, record_id); remove.Row();
    Execute(database_, "COMMIT");
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

bool LocalData::HasCredential(const std::string& id) {
  std::lock_guard lock(mutex_); RequireKey(id);
  Statement query(database_, "SELECT 1 FROM credentials WHERE id=?"); query.Bind(1, id);
  return query.Row();
}

void LocalData::SaveCredentialLocked(const std::string& id, std::string_view secret) {
  RequireKey(id);
  if (secret.empty() || secret.size() > 16384) throw std::runtime_error("请填写有效的密钥。");
  DATA_BLOB input{static_cast<DWORD>(secret.size()), reinterpret_cast<BYTE*>(const_cast<char*>(secret.data()))};
  DATA_BLOB entropy{static_cast<DWORD>(id.size()), reinterpret_cast<BYTE*>(const_cast<char*>(id.data()))};
  LocalBlob output;
  if (!CryptProtectData(&input, L"Xin GameMate", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output.value)) CredentialFailure("credential.protect_failed");
  Statement query(database_, "INSERT INTO credentials(id,protected) VALUES(?,?) ON CONFLICT(id) DO UPDATE SET protected=excluded.protected");
  query.Bind(1, id); query.BindBlob(2, output.value.pbData, output.value.cbData); query.Row();
}

void LocalData::SaveCredential(const std::string& id, std::string_view secret) {
  std::lock_guard lock(mutex_);
  SaveCredentialLocked(id, secret);
}

void LocalData::RemoveCredential(const std::string& id) {
  std::lock_guard lock(mutex_); RequireKey(id);
  Statement query(database_, "DELETE FROM credentials WHERE id=?"); query.Bind(1, id); query.Row();
}

void LocalData::UseCredential(const std::string& id, const std::function<void(std::string_view)>& operation) {
  RequireKey(id);
  std::vector<BYTE> cipher;
  {
    std::lock_guard lock(mutex_);
    Statement query(database_, "SELECT protected FROM credentials WHERE id=?"); query.Bind(1, id);
    if (!query.Row()) throw std::runtime_error("尚未保存密钥，请先完成模型配置。");
    cipher = query.Blob(0);
  }
  DATA_BLOB input{static_cast<DWORD>(cipher.size()), cipher.data()};
  DATA_BLOB entropy{static_cast<DWORD>(id.size()), reinterpret_cast<BYTE*>(const_cast<char*>(id.data()))};
  LocalBlob output;
  if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output.value)) CredentialFailure("credential.unprotect_failed");
  operation(std::string_view(reinterpret_cast<const char*>(output.value.pbData), output.value.cbData));
}

std::vector<ModelConfig> LocalData::ListModelConfigs() {
  std::lock_guard lock(mutex_);
  Statement query(database_,
      "SELECT m.id,m.name,m.provider,m.model,m.base_url,m.context_window,m.output_reserve,"
      "m.verify_status,m.verify_message,m.verified_at,m.config_revision,"
      "CASE WHEN c.id IS NOT NULL THEN 1 ELSE 0 END "
      "FROM model_configs m LEFT JOIN credentials c ON c.id=('model.' || m.id) ORDER BY m.rowid");
  std::vector<ModelConfig> result;
  while (query.Row()) {
    result.push_back({
        query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4),
        query.Number(5), query.Number(6), query.Text(7), query.Text(8), query.Text(9),
        query.Number(10), query.Number(11) != 0,
    });
  }
  return result;
}

std::optional<ModelConfig> LocalData::FindModelConfig(const std::string& id) {
  if (!IsEntryId(id)) return std::nullopt;
  std::lock_guard lock(mutex_);
  Statement query(database_,
      "SELECT m.id,m.name,m.provider,m.model,m.base_url,m.context_window,m.output_reserve,"
      "m.verify_status,m.verify_message,m.verified_at,m.config_revision,"
      "CASE WHEN c.id IS NOT NULL THEN 1 ELSE 0 END "
      "FROM model_configs m LEFT JOIN credentials c ON c.id=('model.' || m.id) WHERE m.id=?");
  query.Bind(1, id);
  if (!query.Row()) return std::nullopt;
  return ModelConfig{
      query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4),
      query.Number(5), query.Number(6), query.Text(7), query.Text(8), query.Text(9),
      query.Number(10), query.Number(11) != 0,
  };
}

ModelConfig LocalData::SaveModelConfig(ModelConfig config, std::optional<std::string_view> new_secret, bool allow_loopback_http) {
  config.name = Trim(config.name);
  config.provider = Trim(config.provider);
  config.model = Trim(config.model);
  config.base_url = NormalizeModelBaseUrl(Trim(config.base_url));
  if (config.name.empty() || config.name.size() > 120) throw std::runtime_error("请填写 120 字节以内的配置名称。");
  if (!IsModelProvider(config.provider)) throw std::runtime_error("不支持所选的模型服务商。");
  if (config.model.empty() || config.model.size() > 200 || config.model.find('\r') != std::string::npos || config.model.find('\n') != std::string::npos) {
    throw std::runtime_error("请填写有效的模型标识或接入点 ID。");
  }
  if (!IsValidModelBaseUrl(config.base_url, allow_loopback_http)) {
    throw std::runtime_error("请填写有效的 https:// 服务地址。");
  }
  if (config.context_window < 4096 || config.context_window > 4000000) {
    throw std::runtime_error("上下文上限需在 4,096 至 4,000,000 之间。");
  }
  if (config.output_reserve < 256 || config.output_reserve > 262144 || config.output_reserve >= config.context_window) {
    throw std::runtime_error("输出预留需在 256 至 262,144 之间，且小于上下文上限。");
  }
  if (new_secret && (new_secret->empty() || new_secret->size() > 16384)) {
    throw std::runtime_error("请填写有效的 API 密钥。");
  }

  const bool creating = config.id.empty();
  if (!creating && !IsEntryId(config.id)) throw std::runtime_error("无法识别这条模型配置。");
  if (creating) {
    if (!new_secret) throw std::runtime_error("新建模型配置时请填写 API 密钥。");
    config.id = NewUuid();
  }

  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    if (creating) {
      config.verify_status = "unverified";
      config.verify_message.clear();
      config.verified_at.clear();
      config.config_revision = 1;
      Statement insert(database_,
          "INSERT INTO model_configs(id,name,provider,model,base_url,context_window,output_reserve,"
          "verify_status,verify_message,verified_at,config_revision) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
      insert.Bind(1, config.id); insert.Bind(2, config.name); insert.Bind(3, config.provider);
      insert.Bind(4, config.model); insert.Bind(5, config.base_url);
      insert.Bind(6, std::to_string(config.context_window)); insert.Bind(7, std::to_string(config.output_reserve));
      insert.Bind(8, config.verify_status); insert.Bind(9, config.verify_message);
      insert.Bind(10, config.verified_at); insert.Bind(11, std::to_string(config.config_revision));
      insert.Row();
      SaveCredentialLocked(ModelCredentialId(config.id), *new_secret);
    } else {
      std::string old_provider, old_model, old_url, old_status, old_message, old_verified_at;
      int old_revision = 1;
      {
        Statement current(database_,
            "SELECT provider,model,base_url,verify_status,verify_message,verified_at,config_revision "
            "FROM model_configs WHERE id=?");
        current.Bind(1, config.id);
        if (!current.Row()) throw std::runtime_error("该模型配置已不存在，请刷新后重试。");
        old_provider = current.Text(0); old_model = current.Text(1); old_url = current.Text(2);
        old_status = current.Text(3); old_message = current.Text(4); old_verified_at = current.Text(5);
        old_revision = current.Number(6);
      }
      const std::string cred_id = ModelCredentialId(config.id);
      if (new_secret) {
        SaveCredentialLocked(cred_id, *new_secret);
      } else {
        Statement has_cred(database_, "SELECT 1 FROM credentials WHERE id=?");
        has_cred.Bind(1, cred_id);
        if (!has_cred.Row()) throw std::runtime_error("该配置尚未保存 API 密钥，请重新填写密钥。");
      }
      const bool connection_changed = (old_provider != config.provider || old_model != config.model ||
                                       old_url != config.base_url || new_secret.has_value());
      if (connection_changed) {
        config.verify_status = "unverified";
        config.verify_message.clear();
        config.verified_at.clear();
        config.config_revision = old_revision + 1;
      } else {
        config.verify_status = old_status;
        config.verify_message = old_message;
        config.verified_at = old_verified_at;
        config.config_revision = old_revision;
      }
      Statement update(database_,
          "UPDATE model_configs SET name=?,provider=?,model=?,base_url=?,context_window=?,output_reserve=?,"
          "verify_status=?,verify_message=?,verified_at=?,config_revision=? WHERE id=?");
      update.Bind(1, config.name); update.Bind(2, config.provider); update.Bind(3, config.model);
      update.Bind(4, config.base_url); update.Bind(5, std::to_string(config.context_window));
      update.Bind(6, std::to_string(config.output_reserve)); update.Bind(7, config.verify_status);
      update.Bind(8, config.verify_message); update.Bind(9, config.verified_at);
      update.Bind(10, std::to_string(config.config_revision)); update.Bind(11, config.id);
      update.Row();
    }
    Execute(database_, "COMMIT");
    config.has_credential = true;
    Log(creating ? "models.created" : "models.updated");
    return config;
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

bool LocalData::UpdateModelVerification(const std::string& id, int expected_revision, const std::string& status,
                                        const std::string& message, const std::string& verified_at) {
  if (!IsEntryId(id) || !IsModelVerifyStatus(status)) throw std::runtime_error("无效的验证状态。");
  std::string bounded_message = message;
  if (bounded_message.size() > 400) bounded_message.resize(400);
  std::string bounded_time = verified_at;
  if (bounded_time.size() > 64) bounded_time.resize(64);
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    {
      Statement current(database_, "SELECT config_revision FROM model_configs WHERE id=?");
      current.Bind(1, id);
      if (!current.Row() || current.Number(0) != expected_revision) {
        Execute(database_, "ROLLBACK");
        return false;
      }
    }
    Statement update(database_, "UPDATE model_configs SET verify_status=?,verify_message=?,verified_at=? WHERE id=?");
    update.Bind(1, status); update.Bind(2, bounded_message); update.Bind(3, bounded_time); update.Bind(4, id);
    update.Row();
    Execute(database_, "COMMIT");
    return true;
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

void LocalData::RemoveModelConfig(const std::string& id) {
  if (!IsEntryId(id)) throw std::runtime_error("无法识别这条模型配置。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    Statement remove_config(database_, "DELETE FROM model_configs WHERE id=?");
    remove_config.Bind(1, id); remove_config.Row();
    Statement remove_cred(database_, "DELETE FROM credentials WHERE id=?");
    remove_cred.Bind(1, ModelCredentialId(id)); remove_cred.Row();
    Statement clear_default(database_, "DELETE FROM preferences WHERE key='defaultModelConfigId' AND value=?");
    clear_default.Bind(1, id); clear_default.Row();
    Statement clear_conv_model(database_, "UPDATE ai_conversations SET model_config_id='' WHERE model_config_id=?");
    clear_conv_model.Bind(1, id); clear_conv_model.Row();
    Execute(database_, "COMMIT");
    Log("models.removed");
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

std::string LocalData::DefaultModelConfigId() {
  std::lock_guard lock(mutex_);
  Statement query(database_,
      "SELECT p.value FROM preferences p JOIN model_configs m ON m.id=p.value WHERE p.key='defaultModelConfigId'");
  return query.Row() ? query.Text(0) : "";
}

void LocalData::SetDefaultModelConfigId(const std::string& id) {
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    if (id.empty()) {
      Execute(database_, "DELETE FROM preferences WHERE key='defaultModelConfigId'");
    } else {
      if (!IsEntryId(id)) throw std::runtime_error("无法识别所选的默认模型配置。");
      Statement exists(database_, "SELECT 1 FROM model_configs WHERE id=?");
      exists.Bind(1, id);
      if (!exists.Row()) throw std::runtime_error("所选的模型配置不存在，请刷新后重试。");
      Statement save(database_, "INSERT INTO preferences(key,value) VALUES('defaultModelConfigId',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
      save.Bind(1, id); save.Row();
    }
    Execute(database_, "COMMIT");
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

std::vector<AiConversation> LocalData::ListConversations(const std::string& game_id) {
  std::lock_guard lock(mutex_);
  RequireEntry(game_id);
  Statement query(database_,
      "SELECT c.id,c.game_id,c.title,c.model_config_id,c.summary,c.summary_through_turn_id,c.created_at,c.updated_at,"
      "(SELECT count(*) FROM ai_turns t WHERE t.conversation_id=c.id),"
      "(SELECT count(*) FROM ai_turns t WHERE t.conversation_id=c.id AND t.status='streaming') "
      "FROM ai_conversations c WHERE c.game_id=? ORDER BY c.updated_at DESC, c.rowid DESC");
  query.Bind(1, game_id);
  std::vector<AiConversation> result;
  while (query.Row()) {
    result.push_back({
        query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4),
        query.Text(5), query.Text(6), query.Text(7), query.Number(8), query.Number(9) > 0,
    });
  }
  return result;
}

std::optional<AiConversation> LocalData::FindConversation(const std::string& game_id, const std::string& conversation_id) {
  if (!IsEntryId(game_id) || !IsEntryId(conversation_id)) return std::nullopt;
  std::lock_guard lock(mutex_);
  Statement query(database_,
      "SELECT c.id,c.game_id,c.title,c.model_config_id,c.summary,c.summary_through_turn_id,c.created_at,c.updated_at,"
      "(SELECT count(*) FROM ai_turns t WHERE t.conversation_id=c.id),"
      "(SELECT count(*) FROM ai_turns t WHERE t.conversation_id=c.id AND t.status='streaming') "
      "FROM ai_conversations c WHERE c.game_id=? AND c.id=?");
  query.Bind(1, game_id); query.Bind(2, conversation_id);
  if (!query.Row()) return std::nullopt;
  return AiConversation{
      query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4),
      query.Text(5), query.Text(6), query.Text(7), query.Number(8), query.Number(9) > 0,
  };
}

AiConversation LocalData::CreateConversation(const std::string& game_id, std::string title, const std::string& model_config_id) {
  title = Trim(title);
  if (title.empty()) title = "新对话";
  if (title.size() > 120) throw std::runtime_error("对话名称不能超过 120 字节。");
  if (!model_config_id.empty() && !IsEntryId(model_config_id)) throw std::runtime_error("无法识别所选模型配置。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    RequireEntry(game_id);
    std::string effective_model = model_config_id;
    if (!effective_model.empty()) {
      Statement exists(database_, "SELECT 1 FROM model_configs WHERE id=?");
      exists.Bind(1, effective_model);
      if (!exists.Row()) effective_model.clear();
    }
    const std::string id = NewUuid();
    const std::string now = UtcNowIso8601();
    Statement insert(database_,
        "INSERT INTO ai_conversations(id,game_id,title,model_config_id,summary,summary_through_turn_id,created_at,updated_at) "
        "VALUES(?,?,?,?,'','',?,?)");
    insert.Bind(1, id); insert.Bind(2, game_id); insert.Bind(3, title); insert.Bind(4, effective_model);
    insert.Bind(5, now); insert.Bind(6, now);
    insert.Row();
    Execute(database_, "COMMIT");
    return {id, game_id, title, effective_model, "", "", now, now, 0, false};
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

AiConversation LocalData::RenameConversation(const std::string& game_id, const std::string& conversation_id, std::string title) {
  title = Trim(title);
  if (title.empty() || title.size() > 120) throw std::runtime_error("请填写 120 字节以内的对话名称。");
  if (!IsEntryId(conversation_id)) throw std::runtime_error("无法识别这组对话。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    RequireEntry(game_id);
    const std::string now = UtcNowIso8601();
    Statement update(database_, "UPDATE ai_conversations SET title=?,updated_at=? WHERE game_id=? AND id=?");
    update.Bind(1, title); update.Bind(2, now); update.Bind(3, game_id); update.Bind(4, conversation_id);
    update.Row();
    if (sqlite3_changes(database_) == 0) throw std::runtime_error("这组对话已不存在。");
    Execute(database_, "COMMIT");
    return *FindConversation(game_id, conversation_id);
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

void LocalData::SetConversationModel(const std::string& game_id, const std::string& conversation_id, const std::string& model_config_id) {
  if (!IsEntryId(conversation_id)) throw std::runtime_error("无法识别这组对话。");
  if (!model_config_id.empty() && !IsEntryId(model_config_id)) throw std::runtime_error("无法识别所选模型配置。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    RequireEntry(game_id);
    if (!model_config_id.empty()) {
      Statement exists(database_, "SELECT 1 FROM model_configs WHERE id=?");
      exists.Bind(1, model_config_id);
      if (!exists.Row()) throw std::runtime_error("所选模型配置不存在，请刷新后重试。");
    }
    Statement update(database_, "UPDATE ai_conversations SET model_config_id=? WHERE game_id=? AND id=?");
    update.Bind(1, model_config_id); update.Bind(2, game_id); update.Bind(3, conversation_id);
    update.Row();
    if (sqlite3_changes(database_) == 0) throw std::runtime_error("这组对话已不存在。");
    Execute(database_, "COMMIT");
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

bool LocalData::SaveConversationSummary(const std::string& game_id, const std::string& conversation_id,
                                        const std::string& summary, const std::string& through_turn_id) {
  if (!IsEntryId(game_id) || !IsEntryId(conversation_id)) return false;
  if (!through_turn_id.empty() && !IsEntryId(through_turn_id)) return false;
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    Statement update(database_, "UPDATE ai_conversations SET summary=?,summary_through_turn_id=?,updated_at=? WHERE game_id=? AND id=?");
    update.Bind(1, summary); update.Bind(2, through_turn_id); update.Bind(3, UtcNowIso8601());
    update.Bind(4, game_id); update.Bind(5, conversation_id);
    update.Row();
    const bool updated = sqlite3_changes(database_) > 0;
    Execute(database_, "COMMIT");
    return updated;
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

void LocalData::RemoveConversation(const std::string& game_id, const std::string& conversation_id) {
  if (!IsEntryId(conversation_id)) throw std::runtime_error("无法识别这组对话。");
  std::vector<AiAttachmentMeta> attachments_to_delete;
  {
    std::lock_guard lock(mutex_);
    Execute(database_, "BEGIN IMMEDIATE");
    try {
      RequireEntry(game_id);
      {
        Statement collect(database_, "SELECT attachments_json FROM ai_turns WHERE game_id=? AND conversation_id=? AND attachments_json != '[]'");
        collect.Bind(1, game_id); collect.Bind(2, conversation_id);
        while (collect.Row()) {
          auto items = ParseAttachmentsJson(collect.Text(0));
          attachments_to_delete.insert(attachments_to_delete.end(), items.begin(), items.end());
        }
      }
      Statement remove(database_, "DELETE FROM ai_conversations WHERE game_id=? AND id=?");
      remove.Bind(1, game_id); remove.Bind(2, conversation_id);
      remove.Row();
      Execute(database_, "COMMIT");
      Log("ai.conversation_removed");
    } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
  }
  if (!attachments_to_delete.empty()) {
    DeleteAttachmentFiles(game_id, attachments_to_delete);
  }
}

std::vector<AiTurn> LocalData::ListTurns(const std::string& game_id, const std::string& conversation_id) {
  if (!IsEntryId(conversation_id)) throw std::runtime_error("无法识别这组对话。");
  std::lock_guard lock(mutex_);
  RequireEntry(game_id);
  Statement exists(database_, "SELECT 1 FROM ai_conversations WHERE game_id=? AND id=?");
  exists.Bind(1, game_id); exists.Bind(2, conversation_id);
  if (!exists.Row()) throw std::runtime_error("这组对话已不存在。");
  Statement query(database_,
      "SELECT id,conversation_id,game_id,question,answer,reasoning,sources_json,attachments_json,skipped_history_images,status,stage,"
      "error_code,error_message,provider,model,model_name,created_at,updated_at "
      "FROM ai_turns WHERE game_id=? AND conversation_id=? ORDER BY rowid ASC");
  query.Bind(1, game_id); query.Bind(2, conversation_id);
  std::vector<AiTurn> result;
  while (query.Row()) {
    result.push_back({
        query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4), query.Text(5),
        query.Text(6), query.Text(7), query.Number(8) != 0, query.Text(9), query.Text(10),
        query.Text(11), query.Text(12), query.Text(13), query.Text(14), query.Text(15),
        query.Text(16), query.Text(17),
    });
  }
  return result;
}

std::optional<AiTurn> LocalData::FindTurn(const std::string& game_id, const std::string& conversation_id, const std::string& turn_id) {
  if (!IsEntryId(game_id) || !IsEntryId(conversation_id) || !IsEntryId(turn_id)) return std::nullopt;
  std::lock_guard lock(mutex_);
  Statement query(database_,
      "SELECT id,conversation_id,game_id,question,answer,reasoning,sources_json,attachments_json,skipped_history_images,status,stage,"
      "error_code,error_message,provider,model,model_name,created_at,updated_at "
      "FROM ai_turns WHERE game_id=? AND conversation_id=? AND id=?");
  query.Bind(1, game_id); query.Bind(2, conversation_id); query.Bind(3, turn_id);
  if (!query.Row()) return std::nullopt;
  return AiTurn{
      query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4), query.Text(5),
      query.Text(6), query.Text(7), query.Number(8) != 0, query.Text(9), query.Text(10),
      query.Text(11), query.Text(12), query.Text(13), query.Text(14), query.Text(15),
      query.Text(16), query.Text(17),
  };
}

AiTurn LocalData::CreateTurn(const std::string& game_id, const std::string& conversation_id, AiTurn turn) {
  turn.question = Trim(turn.question);
  if (turn.question.empty() || turn.question.size() > 16384) throw std::runtime_error("请输入 16 KiB 以内的问题内容。");
  if (!IsEntryId(conversation_id)) throw std::runtime_error("无法识别这组对话。");
  if (turn.attachments_json.empty()) turn.attachments_json = "[]";
  if (turn.attachments_json.size() > 8192) throw std::runtime_error("附件元信息过长。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    RequireEntry(game_id);
    std::string current_title;
    int existing_count = 0;
    {
      Statement conv(database_, "SELECT title,(SELECT count(*) FROM ai_turns WHERE conversation_id=ai_conversations.id) FROM ai_conversations WHERE game_id=? AND id=?");
      conv.Bind(1, game_id); conv.Bind(2, conversation_id);
      if (!conv.Row()) throw std::runtime_error("这组对话已不存在。");
      current_title = conv.Text(0);
      existing_count = conv.Number(1);
    }
    const std::string now = UtcNowIso8601();
    turn.id = NewUuid();
    turn.conversation_id = conversation_id;
    turn.game_id = game_id;
    if (turn.status.empty()) turn.status = "streaming";
    if (turn.sources_json.empty()) turn.sources_json = "[]";
    turn.created_at = now;
    turn.updated_at = now;
    Statement insert(database_,
        "INSERT INTO ai_turns(id,conversation_id,game_id,question,answer,reasoning,sources_json,attachments_json,skipped_history_images,status,stage,"
        "error_code,error_message,provider,model,model_name,created_at,updated_at) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    insert.Bind(1, turn.id); insert.Bind(2, turn.conversation_id); insert.Bind(3, turn.game_id);
    insert.Bind(4, turn.question); insert.Bind(5, turn.answer); insert.Bind(6, turn.reasoning);
    insert.Bind(7, turn.sources_json); insert.Bind(8, turn.attachments_json);
    insert.Bind(9, turn.skipped_history_images ? "1" : "0");
    insert.Bind(10, turn.status); insert.Bind(11, turn.stage);
    insert.Bind(12, turn.error_code); insert.Bind(13, turn.error_message);
    insert.Bind(14, turn.provider); insert.Bind(15, turn.model); insert.Bind(16, turn.model_name);
    insert.Bind(17, turn.created_at); insert.Bind(18, turn.updated_at);
    insert.Row();
    if (existing_count == 0 && (current_title.empty() || current_title == "新对话")) {
      Statement rename(database_, "UPDATE ai_conversations SET title=?,updated_at=? WHERE id=?");
      rename.Bind(1, AutoTitleFromQuestion(turn.question)); rename.Bind(2, now); rename.Bind(3, conversation_id);
      rename.Row();
    } else {
      Statement touch(database_, "UPDATE ai_conversations SET updated_at=? WHERE id=?");
      touch.Bind(1, now); touch.Bind(2, conversation_id);
      touch.Row();
    }
    Execute(database_, "COMMIT");
    return turn;
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

AiTurn LocalData::ResetTurnForRetry(const std::string& game_id, const std::string& conversation_id, const std::string& turn_id,
                                    const std::string& provider, const std::string& model, const std::string& model_name,
                                    bool allow_completed_without_sources) {
  if (!IsEntryId(conversation_id) || !IsEntryId(turn_id)) throw std::runtime_error("无法识别这条问答记录。");
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    RequireEntry(game_id);
    {
      Statement current(database_, "SELECT status,sources_json FROM ai_turns WHERE game_id=? AND conversation_id=? AND id=?");
      current.Bind(1, game_id); current.Bind(2, conversation_id); current.Bind(3, turn_id);
      if (!current.Row()) throw std::runtime_error("这条问答记录已不存在。");
      const auto status = current.Text(0);
      const auto sources = current.Text(1);
      const bool completed_local = allow_completed_without_sources && status == "completed" && (sources.empty() || sources == "[]");
      if (status != "failed" && status != "interrupted" && !completed_local) {
        throw std::runtime_error("只有失败、已中断或未联网的提问可以原地重试。");
      }
    }
    const std::string now = UtcNowIso8601();
    // Preserves attachments_json untouched so retried turns reuse persisted screenshots without re-capturing.
    Statement reset(database_,
        "UPDATE ai_turns SET answer='',reasoning='',sources_json='[]',skipped_history_images=0,status='streaming',stage='preparing',"
        "error_code='',error_message='',provider=?,model=?,model_name=?,updated_at=? "
        "WHERE game_id=? AND conversation_id=? AND id=?");
    reset.Bind(1, provider); reset.Bind(2, model); reset.Bind(3, model_name); reset.Bind(4, now);
    reset.Bind(5, game_id); reset.Bind(6, conversation_id); reset.Bind(7, turn_id);
    reset.Row();
    Statement touch(database_, "UPDATE ai_conversations SET updated_at=? WHERE id=?");
    touch.Bind(1, now); touch.Bind(2, conversation_id);
    touch.Row();
    Execute(database_, "COMMIT");
    return *FindTurn(game_id, conversation_id, turn_id);
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

bool LocalData::UpdateTurnProgress(const std::string& game_id, const std::string& conversation_id, const std::string& turn_id,
                                   const std::string& status, const std::string& stage,
                                   const std::string& answer, const std::string& reasoning, const std::string& sources_json,
                                   const std::string& error_code, const std::string& error_message,
                                   bool skipped_history_images) {
  if (!IsEntryId(game_id) || !IsEntryId(conversation_id) || !IsEntryId(turn_id)) return false;
  if (status != "streaming" && status != "completed" && status != "failed" && status != "interrupted") return false;
  std::lock_guard lock(mutex_);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    const std::string now = UtcNowIso8601();
    Statement update(database_,
        "UPDATE ai_turns SET status=?,stage=?,answer=?,reasoning=?,sources_json=?,error_code=?,error_message=?,skipped_history_images=?,updated_at=? "
        "WHERE game_id=? AND conversation_id=? AND id=?");
    update.Bind(1, status); update.Bind(2, stage); update.Bind(3, answer); update.Bind(4, reasoning);
    update.Bind(5, sources_json.empty() ? "[]" : sources_json);
    update.Bind(6, error_code); update.Bind(7, error_message);
    update.Bind(8, skipped_history_images ? "1" : "0");
    update.Bind(9, now);
    update.Bind(10, game_id); update.Bind(11, conversation_id); update.Bind(12, turn_id);
    update.Row();
    const bool updated = sqlite3_changes(database_) > 0;
    if (updated) {
      Statement touch(database_, "UPDATE ai_conversations SET updated_at=? WHERE id=?");
      touch.Bind(1, now); touch.Bind(2, conversation_id);
      touch.Row();
    }
    Execute(database_, "COMMIT");
    return updated;
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
}

bool LocalData::HasVerifiedCitationUrl(const std::string& game_id, std::string_view url) {
  if (!IsEntryId(game_id) || url.empty() || url.size() > 2048) return false;
  std::lock_guard lock(mutex_);
  Statement query(database_, "SELECT sources_json FROM ai_turns WHERE game_id=? AND sources_json != '[]'");
  query.Bind(1, game_id);
  while (query.Row()) {
    const auto parsed = json::Parse(query.Text(0));
    if (!parsed || !parsed->IsArray()) continue;
    for (const auto& item : *parsed->AsArray()) {
      if (item.IsObject() && item.GetString("url") == url) return true;
    }
  }
  return false;
}

std::filesystem::path LocalData::AttachmentFilePath(const std::string& game_id, const std::string& filename) const {
  if (!IsEntryId(game_id) || !IsValidAttachmentFilename(filename)) {
    throw std::runtime_error("无效的附件路径标识。");
  }
  return root_ / L"ai-attachments" / game_id / filename;
}

AiAttachmentMeta LocalData::SaveAttachmentFile(const std::string& game_id, const EncodedImage& image) {
  if (!IsEntryId(game_id) || image.jpeg.empty() || image.jpeg.size() > kMaxEncodedAttachmentBytes ||
      image.width <= 0 || image.height <= 0) {
    throw std::runtime_error("无法保存无效的截图附件。");
  }
  const std::string id = NewUuid();
  const std::string filename = id + ".jpg";
  const auto dir = root_ / L"ai-attachments" / game_id;
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) throw std::runtime_error("无法创建截图保存目录，请检查磁盘权限。");
  const auto target = dir / filename;
  auto temporary = target;
  temporary += L".pending";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(image.jpeg.data()), static_cast<std::streamsize>(image.jpeg.size()));
    if (!out) {
      std::filesystem::remove(temporary, ec);
      throw std::runtime_error("无法写入截图附件，请检查磁盘空间与权限。");
    }
  }
  if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    Log("ai.attachment_save_failed", static_cast<int>(GetLastError()));
    std::filesystem::remove(temporary, ec);
    throw std::runtime_error("无法保存截图附件，请重试。");
  }
  return {id, filename, image.width, image.height, static_cast<int>(image.jpeg.size())};
}

std::optional<std::vector<uint8_t>> LocalData::ReadAttachmentBytes(const std::string& game_id, const std::string& filename) const {
  if (!IsEntryId(game_id) || !IsValidAttachmentFilename(filename)) return std::nullopt;
  const auto path = root_ / L"ai-attachments" / game_id / filename;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) return std::nullopt;
  const auto sz = std::filesystem::file_size(path, ec);
  if (ec || sz == 0 || sz > kMaxEncodedAttachmentBytes) return std::nullopt;
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  std::vector<uint8_t> bytes(static_cast<size_t>(sz));
  in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
  if (!in) return std::nullopt;
  return bytes;
}

void LocalData::DeleteAttachmentFiles(const std::string& game_id, const std::vector<AiAttachmentMeta>& items) {
  if (!IsEntryId(game_id)) return;
  const auto dir = root_ / L"ai-attachments" / game_id;
  for (const auto& item : items) {
    if (!IsValidAttachmentFilename(item.file)) continue;
    std::error_code ec;
    std::filesystem::remove(dir / item.file, ec);
    if (ec) Log("ai.attachment_cleanup_failed", ec.value());
  }
  std::error_code ec;
  if (std::filesystem::is_directory(dir, ec) && std::filesystem::is_empty(dir, ec)) {
    std::filesystem::remove(dir, ec);
  }
}

void LocalData::RemoveGameAttachments(const std::string& game_id) {
  if (!IsEntryId(game_id)) return;
  std::error_code ec;
  const auto dir = root_ / L"ai-attachments" / game_id;
  if (std::filesystem::exists(dir, ec)) {
    std::filesystem::remove_all(dir, ec);
    if (ec) Log("ai.game_attachments_cleanup_failed", ec.value());
  }
}
}  // namespace gamemate
