#include <windows.h>
#include <winsqlite/winsqlite3.h>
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
      check(Count(data.database(), "PRAGMA user_version") == 1, "migration records schema version");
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
      data.UseCredential("model-main", [&](std::string_view value) { check(value == replacement, "DPAPI credential restores after reopen"); });
      gamemate::Execute(data.database(), "CREATE TRIGGER fail_delete BEFORE DELETE ON entry_data BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
      rejects([&] { library.Remove(first); }, "failed child deletion aborts parent removal");
      check(library.Find(first).id == first && data.ReadEntry(first, "records") == records, "failed deletion rolls back all related changes");
      check(std::filesystem::exists(profile / L"covers" / (first + ".jpg")), "failed deletion preserves the cover");
      gamemate::Execute(data.database(), "DROP TRIGGER fail_delete");
      Database writer(profile / L"library.sqlite3");
      gamemate::Execute(writer.value, "BEGIN IMMEDIATE");
      rejects([&] { data.WriteEntry(first, "records", "locked"); }, "busy database reports a write failure");
      gamemate::Execute(writer.value, "ROLLBACK");
      check(data.ReadEntry(first, "records") == records, "failed save preserves saved contents");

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
