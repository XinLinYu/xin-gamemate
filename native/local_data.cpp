#include "local_data.h"

#include "winsqlite_compat.h"
#include <dpapi.h>
#include <stdexcept>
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
    if (version > 3) throw std::runtime_error("本机资料来自较新的软件版本，请使用新版本打开。");
    if (version < 3) {
      Execute(database_, "BEGIN IMMEDIATE");
      try {
        if (version == 0) {
          Execute(database_, "CREATE TABLE IF NOT EXISTS games(id TEXT PRIMARY KEY, name TEXT NOT NULL, source TEXT NOT NULL, launch TEXT NOT NULL, identity TEXT NOT NULL UNIQUE, cover TEXT NOT NULL DEFAULT '')");
          Execute(database_, "CREATE TABLE IF NOT EXISTS preferences(key TEXT PRIMARY KEY, value TEXT NOT NULL)");
          Execute(database_, "CREATE TABLE entry_data(game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE, key TEXT NOT NULL, value TEXT NOT NULL, PRIMARY KEY(game_id,key))");
          Execute(database_, "CREATE TABLE credentials(id TEXT PRIMARY KEY, protected BLOB NOT NULL)");
        }
        if (version < 2) Execute(database_, "CREATE TABLE game_records(game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,id TEXT NOT NULL,kind TEXT NOT NULL CHECK(kind IN ('todo','memo')),title TEXT NOT NULL,body TEXT NOT NULL,completed INTEGER NOT NULL CHECK(completed IN (0,1)),revision INTEGER NOT NULL,PRIMARY KEY(game_id,id))");
        Execute(database_, "ALTER TABLE games ADD COLUMN source_name TEXT NOT NULL DEFAULT ''");
        Execute(database_, "ALTER TABLE games ADD COLUMN custom_name INTEGER NOT NULL DEFAULT 0");
        Execute(database_, "ALTER TABLE games ADD COLUMN pin_order INTEGER NOT NULL DEFAULT 0");
        Execute(database_, "ALTER TABLE games ADD COLUMN metadata_at TEXT NOT NULL DEFAULT '0'");
        Execute(database_, "UPDATE games SET custom_name=1 WHERE source='manual'");
        Execute(database_, "PRAGMA user_version=3");
        Execute(database_, "COMMIT");
        Log("data.schema_ready", 3);
      } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
    }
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

void LocalData::SaveCredential(const std::string& id, std::string_view secret) {
  RequireKey(id);
  if (secret.empty() || secret.size() > 16384) throw std::runtime_error("请填写有效的密钥。");
  DATA_BLOB input{static_cast<DWORD>(secret.size()), reinterpret_cast<BYTE*>(const_cast<char*>(secret.data()))};
  DATA_BLOB entropy{static_cast<DWORD>(id.size()), reinterpret_cast<BYTE*>(const_cast<char*>(id.data()))};
  LocalBlob output;
  if (!CryptProtectData(&input, L"Xin GameMate", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output.value)) CredentialFailure("credential.protect_failed");
  std::lock_guard lock(mutex_);
  Statement query(database_, "INSERT INTO credentials(id,protected) VALUES(?,?) ON CONFLICT(id) DO UPDATE SET protected=excluded.protected");
  query.Bind(1, id); query.BindBlob(2, output.value.pbData, output.value.cbData); query.Row();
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
}  // namespace gamemate
