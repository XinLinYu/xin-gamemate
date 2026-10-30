#pragma once

#include <windows.h>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace gamemate {
class LocalData;
struct GameEntry {
  std::string id;
  std::string name;
  std::string source;
  std::string launch;
  std::string identity;
  std::string cover;
  bool imported = false;
  std::string source_name;
  bool custom_name = false;
  int pin_order = 0;
  std::string metadata_at = "0";
};

std::filesystem::path ResolveLaunchProgram(const GameEntry& entry);
std::string CanonicalProgramPath(const std::filesystem::path& path);
bool IsPlatformProgram(const std::filesystem::path& path);
struct ProcessBinding { std::string game_id; std::string executable; };

// The host owns paths and launch targets; the UI operates on entry IDs only.
class GameLibrary {
 public:
  explicit GameLibrary(const std::filesystem::path& data);
  ~GameLibrary();
  std::vector<GameEntry> List();
  std::vector<GameEntry> ScanSteam();
  std::vector<GameEntry> ScanSteamAt(const std::filesystem::path& root);
  bool PickSteamLibrary(HWND owner);
  std::vector<std::string> SteamScanIssues();
  std::vector<GameEntry> SteamCandidates();
  std::vector<GameEntry> MetadataTargets();
  void RefreshSteamLocal();
  bool ApplySteamMetadata(const std::string& id, const std::string& name, const std::string& jpeg);
  void Rename(const std::string& id, const std::string& name);
  void Pin(const std::string& id, bool pinned);
  std::filesystem::path GameDirectory(const std::string& id);
  void OpenDirectory(HWND owner, const std::string& id);
  std::optional<GameEntry> PickManual(HWND owner);
  GameEntry PrepareManual(const std::filesystem::path& path);
  std::vector<GameEntry> Import(const std::vector<std::string>& ids, const std::string& name = {}, const std::filesystem::path& confirmed_process = {});
  GameEntry Find(const std::string& id);
  void Remove(const std::string& id);
  std::vector<ProcessBinding> ProcessBindings();
  void BindProcess(const std::string& id, const std::filesystem::path& executable);
  // A returned PID may belong to a launcher and is not game-running detection.
  DWORD Launch(HWND owner, const std::string& id);
  std::string Preference(const std::string& key, const std::string& fallback);
  void SetPreference(const std::string& key, const std::string& value);
  LocalData& data() { return *storage_; }

 private:
  GameEntry Remember(GameEntry entry);
  std::vector<GameEntry> ScanSteamRoots(const std::vector<std::filesystem::path>& roots);
  std::unique_ptr<LocalData> storage_;
  sqlite3* database_ = nullptr;
  std::filesystem::path data_;
  std::map<std::string, GameEntry> candidates_;
  std::vector<std::string> scan_issues_;
  std::recursive_mutex& mutex_;
};
}  // namespace gamemate
