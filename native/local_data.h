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
  // Complete entry context, including completed todos; never filters or truncates.
  std::vector<GameRecord> ReadRecords(const std::string& id);
  GameRecord SaveRecord(const std::string& id, GameRecord record);
  void RemoveRecord(const std::string& id, const std::string& record_id, int revision);
  bool HasCredential(const std::string& id);
  void SaveCredential(const std::string& id, std::string_view secret);
  void RemoveCredential(const std::string& id);
  // Plaintext is available only inside a native operation and is wiped on exit.
  void UseCredential(const std::string& id, const std::function<void(std::string_view)>& operation);

 private:
  void RequireEntry(const std::string& id);
  sqlite3* database_ = nullptr;
  std::filesystem::path root_;
  std::recursive_mutex mutex_;
};
}  // namespace gamemate
