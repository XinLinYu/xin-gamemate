#include <windows.h>
#include "winsqlite_compat.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <atomic>
#include "game_library.h"
#include "local_data.h"
#include "runtime.h"

namespace {
void Write(const std::filesystem::path& path, const std::string& value) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream stream(path, std::ios::binary); stream << value;
}
std::string Read(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), {}};
}
struct Database {
  sqlite3* value = nullptr;
  explicit Database(const std::filesystem::path& file) {
    const auto path = file.u8string();
    if (sqlite3_open(reinterpret_cast<const char*>(path.c_str()), &value) != SQLITE_OK) {
      sqlite3_close(value); throw std::runtime_error("Cannot open test database");
    }
  }
  ~Database() { sqlite3_close(value); }
};
int Count(sqlite3* database, const char* sql) {
  gamemate::Statement query(database, sql);
  if (!query.Row()) throw std::runtime_error("Test query did not return a row");
  return query.Number(0);
}
}  // namespace

int main() {
  const auto temporary = std::filesystem::temp_directory_path();
  const auto root = temporary / (L"gamemate-data-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  if (!std::filesystem::equivalent(root.parent_path(), temporary) || !root.filename().wstring().starts_with(L"gamemate-data-tests-")) return 1;
  int checks = 0;
  auto check = [&](bool condition, const char* name) { ++checks; if (!condition) throw std::runtime_error(name); };
  auto rejects = [&](auto operation, const char* name) {
    bool failed = false; try { operation(); } catch (const std::exception&) { failed = true; }
    check(failed, name);
  };
  const std::string first = "11111111-1111-4111-8111-111111111111";
  const std::string second = "22222222-2222-4222-8222-222222222222";
  const std::string absent = "33333333-3333-4333-8333-333333333333";
  const std::string secret = "module03-native-private-fixture-20261022";
  const std::string replacement = "module03-replaced-private-fixture-20261022";
  const std::string records = "中文记录\n第二行\r\n\"quoted\" \\ unchanged";
  int result = 0;
  try {
    std::filesystem::create_directories(root);
    gamemate::SetLogFile(root / L"host.log");
    const auto profile = root / L"本机资料";
    std::filesystem::create_directories(profile);
    {
      Database legacy(profile / L"library.sqlite3");
      gamemate::Execute(legacy.value, "CREATE TABLE games(id TEXT PRIMARY KEY,name TEXT NOT NULL,source TEXT NOT NULL,launch TEXT NOT NULL,identity TEXT NOT NULL UNIQUE,cover TEXT NOT NULL DEFAULT '')");
      gamemate::Execute(legacy.value, "CREATE TABLE preferences(key TEXT PRIMARY KEY,value TEXT NOT NULL)");
      gamemate::Execute(legacy.value, "INSERT INTO games VALUES('11111111-1111-4111-8111-111111111111','Same Game','manual','unused','first','11111111-1111-4111-8111-111111111111.jpg'),('22222222-2222-4222-8222-222222222222','Same Game','steam','steam://run/2','second','')");
      gamemate::Execute(legacy.value, "INSERT INTO preferences VALUES('view','list')");
    }
    Write(profile / L"covers" / (first + ".jpg"), "test-cover");
    Write(profile / L"cef/web/shared-state" , "browser-managed-state");
    {
      gamemate::GameLibrary library(profile);
      auto& data = library.data();
      check(library.List().size() == 2, "legacy migration preserves both stable IDs");
      check(library.Preference("view", "grid") == "list", "legacy migration preserves preferences");
      check(Count(data.database(), "PRAGMA user_version") == 3, "migration records schema version");
      check(Count(data.database(), "PRAGMA foreign_keys") == 1, "foreign key enforcement is enabled");
      check(!data.ReadEntry(first, "records"), "missing entry data is an explicit empty state");
      data.WriteEntry(first, "records", records);
      data.WriteEntry(second, "records", "independent same-name game");
      check(data.ReadEntry(first, "records") == records, "Unicode and line breaks round-trip");
      check(data.ReadEntry(second, "records") == "independent same-name game", "same-name entries have isolated records");
      data.WriteEntry(first, "empty", "");
      check(data.ReadEntry(first, "empty") == "", "empty saved value differs from missing value");
      rejects([&] { data.WriteEntry(absent, "records", "late"); }, "writes cannot create parent entries");
      rejects([&] { data.ReadEntry("../private", "records"); }, "invalid entry identity is rejected");
      rejects([&] { data.WriteEntry(first, "../../private", "value"); }, "invalid data keys are rejected");
      rejects([&] { data.WriteEntry(first, "records", std::string(49153, 'x')); }, "oversized write is rejected");
      check(data.ReadEntry(first, "records") == records, "rejected write preserves the previous saved value");
      check(data.ReadRecords(first).empty(), "record collection starts empty");
      gamemate::GameRecord todo{absent, "todo", "  原始待办\n第二行  ", "", false, 0};
      todo = data.SaveRecord(first, todo);
      check(todo.revision == 1 && data.ReadRecords(first)[0].title == todo.title, "record create preserves original text");
      auto stale = todo;
      todo.completed = true;
      todo = data.SaveRecord(first, todo);
      check(todo.revision == 2 && data.ReadRecords(first)[0].completed, "todo completion advances revision and remains in full context");
      rejects([&] { data.SaveRecord(first, stale); }, "stale editor cannot overwrite another window");
      rejects([&] { data.RemoveRecord(first, stale.id, stale.revision); }, "stale delete cannot discard newer contents");
      gamemate::GameRecord memo{second, "memo", "线索", records, false, 0};
      data.SaveRecord(first, memo);
      data.SaveRecord(second, {absent, "memo", "独立记录", "另一份安装", false, 0});
      check(data.ReadRecords(first).size() == 2 && data.ReadRecords(first)[1].body == records, "memo original Unicode and CRLF are preserved");
      check(data.ReadRecords(second)[0].body == "另一份安装", "same record ID in different entries stays isolated");
      rejects([&] { data.SaveRecord(first, {first, "todo", " ", "", false, 0}); }, "blank todo rejected");
      rejects([&] { data.SaveRecord(first, {first, "memo", "", "", false, 0}); }, "empty memo rejected");
      rejects([&] { data.SaveRecord(first, {first, "memo", "title", "body", true, 0}); }, "memo cannot have a todo completion flag");
      rejects([&] { data.SaveRecord(first, {first, "todo", "action", "unexpected", false, 0}); }, "todo cannot hide content in memo body");
      rejects([&] { data.SaveRecord(first, {first, "other", "title", "", false, 0}); }, "invalid record kind rejected");
      rejects([&] { data.SaveRecord(first, {first, "memo", "title", std::string(49153, 'x'), false, 0}); }, "oversized individual record rejected");
      data.SaveRecord(first, {first, "memo", "", std::string(49152, 'x'), false, 0});
      const std::string large = "44444444-4444-4444-8444-444444444444";
      data.SaveRecord(first, {large, "memo", "", std::string(49152, 'y'), false, 0});
      size_t context_size = 0;
      for (const auto& item : data.ReadRecords(first)) context_size += item.title.size() + item.body.size();
      check(context_size > 65536 && data.ReadRecords(first).size() == 4, "complete context can exceed the bridge request limit");
      data.RemoveRecord(first, large, 1);
      data.RemoveRecord(first, first, 1);
      rejects([&] { data.SaveRecord(first, {first, "memo", "late", "result", false, 1}); }, "deleted record is not recreated by stale save");
      check(data.ReadRecords(first).size() == 2, "single delete preserves other records");
      check(!data.HasCredential("model-main"), "missing credential is distinguishable");
      rejects([&] { data.SaveCredential("model-main", ""); }, "blank credential is rejected");
      data.SaveCredential("model-main", secret);
      check(data.HasCredential("model-main"), "credential can be saved");
      bool used = false;
      data.UseCredential("model-main", [&](std::string_view value) { used = value == secret; });
      check(used, "DPAPI credential can be used by a native operation");
      rejects([&] { data.UseCredential("missing", [](std::string_view) {}); }, "missing credential use reports failure");
      rejects([&] { data.UseCredential("model-main", [](std::string_view) { throw std::runtime_error("operation failed"); }); }, "native operation failure propagates");
      data.SaveCredential("model-main", replacement);
      data.UseCredential("model-main", [&](std::string_view value) { check(value == replacement, "credential replacement takes effect"); });
      gamemate::Execute(data.database(), "INSERT INTO credentials SELECT 'swapped',protected FROM credentials WHERE id='model-main'");
      rejects([&] { data.UseCredential("swapped", [](std::string_view) {}); }, "credential ciphertext cannot be swapped to another ID");
      data.RemoveCredential("swapped");
      gamemate::Execute(data.database(), "INSERT INTO credentials VALUES('damaged',X'010203')");
      rejects([&] { data.UseCredential("damaged", [](std::string_view) {}); }, "corrupt DPAPI data reports a safe failure");
      data.RemoveCredential("damaged");
      check(Count(data.database(), "SELECT count(*) FROM credentials WHERE typeof(protected)='blob'") == 1, "credentials are stored as encrypted blobs");
    }
    {
      gamemate::GameLibrary library(profile);
      auto& data = library.data();
      check(data.ReadEntry(first, "records") == records, "entry data restores after database reopen");
      check(data.ReadEntry(second, "records") == "independent same-name game", "second same-name entry restores independently");
      check(data.ReadRecords(first).size() == 2 && data.ReadRecords(first)[0].completed && data.ReadRecords(first)[1].body == records, "record content and completion restore after reopen");
      data.UseCredential("model-main", [&](std::string_view value) { check(value == replacement, "DPAPI credential restores after reopen"); });
      gamemate::Execute(data.database(), "CREATE TRIGGER fail_delete BEFORE DELETE ON entry_data BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
      rejects([&] { library.Remove(first); }, "failed child deletion aborts parent removal");
      check(library.Find(first).id == first && data.ReadEntry(first, "records") == records, "failed deletion rolls back all related changes");
      check(std::filesystem::exists(profile / L"covers" / (first + ".jpg")), "failed deletion preserves the cover");
      gamemate::Execute(data.database(), "DROP TRIGGER fail_delete");
      Database writer(profile / L"library.sqlite3");
      gamemate::Execute(writer.value, "BEGIN IMMEDIATE");
      rejects([&] { data.WriteEntry(first, "records", "locked"); }, "busy database reports a write failure");
      rejects([&] { data.SaveRecord(first, {absent, "todo", "locked", "", false, 2}); }, "busy record save fails without losing saved content");
      gamemate::Execute(writer.value, "ROLLBACK");
      check(data.ReadEntry(first, "records") == records, "failed save preserves saved contents");
      check(data.ReadRecords(first)[0].title == "  原始待办\n第二行  ", "failed record save preserves original contents");

      std::atomic<bool> start = false;
      std::atomic<int> errors = 0;
      std::thread late([&] {
        while (!start.load()) std::this_thread::yield();
        for (int index = 0; index < 40; ++index) {
          try { data.WriteEntry(first, "late-result", "result"); }
          catch (const std::exception&) { ++errors; }
        }
      });
      start = true;
      library.Remove(first);
      late.join();
      check(Count(data.database(), "SELECT count(*) FROM entry_data WHERE game_id='11111111-1111-4111-8111-111111111111'") == 0, "delete and concurrent callbacks never leave orphan data");
      rejects([&] { data.WriteEntry(first, "late-result", "late"); }, "late write after deletion is rejected");
      rejects([&] { data.ReadEntry(first, "records"); }, "deleted game cannot be read as a live empty entry");
      check(Count(data.database(), "SELECT count(*) FROM game_records WHERE game_id='11111111-1111-4111-8111-111111111111'") == 0, "entry removal cascades to typed records");
      rejects([&] { data.SaveRecord(first, {absent, "todo", "late", "", false, 2}); }, "late record save cannot recreate a deleted game");
      check(data.ReadRecords(second).size() == 1, "entry removal preserves other game's typed records");
      check(library.List().size() == 1 && library.Find(second).id == second, "removal preserves the other same-name entry");
      check(data.ReadEntry(second, "records") == "independent same-name game", "removal preserves other entry data");
      check(library.Preference("view", "grid") == "list", "removal preserves shared settings");
      data.UseCredential("model-main", [&](std::string_view value) { check(value == replacement, "removal preserves shared model credentials"); });
      check(Read(profile / L"cef/web/shared-state") == "browser-managed-state", "removal preserves the shared browser directory");
      check(!std::filesystem::exists(profile / L"covers" / (first + ".jpg")), "removal cleans up the entry cover");
      check(Count(data.database(), "SELECT count(*) FROM pragma_foreign_key_check") == 0, "no foreign key violations remain");
      data.RemoveCredential("model-main");
      data.RemoveCredential("model-main");
      check(!data.HasCredential("model-main"), "credential removal is idempotent");
    }
    check(Read(profile / L"library.sqlite3").find(secret) == std::string::npos && Read(profile / L"library.sqlite3").find(replacement) == std::string::npos, "database never contains plaintext credentials");
    check(Read(root / L"host.log").find(secret) == std::string::npos && Read(root / L"host.log").find(replacement) == std::string::npos, "failure logs never contain credential plaintext");
    {
      Database future(profile / L"library.sqlite3");
      gamemate::Execute(future.value, "PRAGMA user_version=99");
    }
    rejects([&] { gamemate::GameLibrary future(profile); }, "newer schema is rejected without downgrade");
    {
      Database future(profile / L"library.sqlite3");
      check(Count(future.value, "PRAGMA user_version") == 99, "newer schema version is preserved");
      check(Count(future.value, "SELECT count(*) FROM games") == 1, "newer schema data is preserved");
    }
    const auto broken = root / L"corrupt";
    Write(broken / L"library.sqlite3", "not a database");
    rejects([&] { gamemate::GameLibrary corrupt(broken); }, "corrupt database is diagnosed without replacement");
    check(Read(broken / L"library.sqlite3") == "not a database", "corrupt file is preserved for recovery");
    const auto previous = root / L"version1";
    const auto version2 = root / L"version2";
    {
      gamemate::LocalData data(version2);
      gamemate::Execute(data.database(), "INSERT INTO games(id,name,source,launch,identity) VALUES('11111111-1111-4111-8111-111111111111','Player alias','steam','steam://run/42','steam:installation')");
      data.WriteEntry(first, "legacy.memo", records);
      for (const auto* column : {"source_name", "custom_name", "pin_order", "metadata_at"}) gamemate::Execute(data.database(), (std::string("ALTER TABLE games DROP COLUMN ") + column).c_str());
      gamemate::Execute(data.database(), "PRAGMA user_version=2");
    }
    {
      gamemate::GameLibrary upgraded(version2);
      check(Count(upgraded.data().database(), "PRAGMA user_version") == 3 && upgraded.Find(first).name == "Player alias", "version two upgrades without changing existing display names or IDs");
      upgraded.ApplySteamMetadata(first, "自动中文名", "");
      check(upgraded.Find(first).name == "Player alias" && upgraded.data().ReadEntry(first, "legacy.memo") == records, "unknown legacy aliases and records are preserved during metadata enrichment");
    }
    {
      gamemate::LocalData data(previous);
      gamemate::Execute(data.database(), "INSERT INTO games(id,name,source,launch,identity,cover) VALUES('11111111-1111-4111-8111-111111111111','Old','manual','old','old','')");
      data.WriteEntry(first, "legacy.memo", records);
      data.SaveCredential("existing", secret);
      gamemate::Execute(data.database(), "DROP TABLE game_records");
      for (const auto* column : {"source_name", "custom_name", "pin_order", "metadata_at"}) gamemate::Execute(data.database(), (std::string("ALTER TABLE games DROP COLUMN ") + column).c_str());
      gamemate::Execute(data.database(), "PRAGMA user_version=1");
    }
    {
      gamemate::LocalData data(previous);
      check(Count(data.database(), "PRAGMA user_version") == 3 && data.ReadRecords(first).empty(), "version one upgrades to typed records and library metadata");
      check(data.ReadEntry(first, "legacy.memo") == records && data.HasCredential("existing"), "version one upgrade preserves generic data and encrypted credentials");
      gamemate::Execute(data.database(), "PRAGMA user_version=1");
    }
    rejects([&] { gamemate::LocalData conflict(previous); }, "record schema conflict reports failed upgrade");
    {
      Database conflict(previous / L"library.sqlite3");
      check(Count(conflict.value, "PRAGMA user_version") == 1 && Count(conflict.value, "SELECT count(*) FROM entry_data") == 1, "failed record migration preserves version and existing data");
    }
    const auto failed = root / L"failed-migration";
    std::filesystem::create_directories(failed);
    {
      Database conflict(failed / L"library.sqlite3");
      gamemate::Execute(conflict.value, "CREATE TABLE entry_data(conflict TEXT)");
    }
    rejects([&] { gamemate::GameLibrary conflict(failed); }, "migration error is reported");
    {
      Database conflict(failed / L"library.sqlite3");
      check(Count(conflict.value, "PRAGMA user_version") == 0, "failed migration does not advance version");
      check(Count(conflict.value, "SELECT count(*) FROM sqlite_master WHERE name='games'") == 0, "failed migration rolls back all schema additions");
    }
    std::cout << checks << " local data checks passed\n";
  } catch (const std::exception& reason) { std::cerr << "FAIL: " << reason.what() << '\n'; result = 1; }
  std::error_code error;
  std::filesystem::remove_all(root, error);
  if (error) { std::cerr << "Temporary fixture cleanup failed\n"; result = 1; }
  return result;
}
