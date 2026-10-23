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
struct GameEntry;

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
  unsigned processes = 0;
  unsigned generation = 0;
  bool first_reveal = true;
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
  std::vector<std::string> Match(const GameProcess& target, bool require_graphics = true);
  void Bind(const GameProcess& target, const std::string& id);
  GameEntry AddCurrent(const GameProcess& target, const std::string& name);
  std::optional<GameProcess> TargetFor(const std::string& id);
  static std::optional<GameProcess> Capture(HWND window);
  static bool IsCurrent(const GameProcess& target);
  static bool IsPlatformClient(const GameProcess& target);

 private:
  struct Tracked { GameProcess target; HANDLE handle; std::string id; };
  std::shared_ptr<GameLibrary> library_;
  std::atomic<bool> stopped_{false};
  std::mutex refresh_mutex_, state_mutex_;
  std::map<std::pair<DWORD, uint64_t>, Tracked> tracked_;
  std::map<std::string, PlaySession> states_;
  std::string error_;
};
}  // namespace gamemate
