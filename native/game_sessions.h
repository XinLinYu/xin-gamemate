#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace gamemate {
class GameLibrary;

struct GameProcess {
  DWORD pid = 0;
  uint64_t created = 0;
  HWND window = nullptr;
  std::filesystem::path executable;
  bool graphical = false;
  bool launcher = false;
};

struct PlaySession {
  std::string id;
  std::string status = "unconfirmed";
  std::string page = "records";
  std::string access_status = "ok";  // "ok" | "privilege_mismatch" | "protected_process"
  DWORD access_error = 0;
  DWORD access_pid = 0;
  unsigned processes = 0;
  unsigned generation = 0;
  bool first_reveal = true;
};

struct TargetAccessCheck {
  std::string entry_id;
  std::string access_status = "ok";  // "ok" | "privilege_mismatch" | "protected_process"
  DWORD error = 0;
};

// Only this service reads process identities. Renderers operate on entry IDs/tokens.
class GameSessions {
 public:
  explicit GameSessions(std::shared_ptr<GameLibrary> library);
  ~GameSessions();
  void Refresh();
  void Stop();
  std::vector<PlaySession> States();
  PlaySession Reveal(const std::string& id);
  void SetPage(const std::string& id, const std::string& page);
  void Forget(const std::string& id);
  std::string error();
  bool steam_elevated();
  void SetDetectAmbientSteam(bool enabled) { detect_ambient_steam_.store(enabled); }
  TargetAccessCheck CheckAccess(const GameProcess& target);
  std::vector<std::string> Match(const GameProcess& target, bool require_graphics = true);
  void Bind(const GameProcess& target, const std::string& id);
  std::optional<GameProcess> TargetFor(const std::string& id);
  static std::optional<GameProcess> Capture(HWND window);
  static bool IsCurrent(const GameProcess& target);
  static bool IsPlatformClient(const GameProcess& target);
  static bool HostElevated();

 private:
  struct Tracked { GameProcess target; HANDLE handle; std::string id; };
  std::shared_ptr<GameLibrary> library_;
  std::atomic<bool> stopped_{false};
  std::atomic<bool> detect_ambient_steam_{true};
  std::mutex refresh_mutex_, state_mutex_;
  std::map<std::pair<DWORD, uint64_t>, Tracked> tracked_;
  std::map<std::string, PlaySession> states_;
  std::string error_;
  bool steam_elevated_ = false;
};
}  // namespace gamemate
