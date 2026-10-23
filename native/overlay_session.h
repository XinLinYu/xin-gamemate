#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "offscreen_view.h"
#include "game_sessions.h"

namespace gamemate {
struct GameEntry;
class OverlaySession {
 public:
  OverlaySession(HINSTANCE instance, bool test_mode, std::function<void(bool)> visibility_changed, std::function<void(bool)> collapse_requested);
  ~OverlaySession();
  void Select(HWND desktop, CefRefPtr<OffscreenView> surface, const GameEntry& entry);
  void Stop();
  void SetMode(bool interactive);
  void SetCollapsed(bool collapsed);
  bool attached() const;
  void Hide();
  std::string Status();
  void SetRevealHandler(std::function<bool(HWND)> handler) { reveal_requested_ = std::move(handler); }
  void SetConfirmedTargets(std::vector<std::filesystem::path> paths) { confirmed_targets_ = std::move(paths); }
  void SetRevealTarget(const GameProcess& target) { reveal_target_ = target; }
 private:
  static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
  void Toggle(HWND target = nullptr, bool test_target = false);
  bool MatchesTarget(HWND target, bool test_target);
  bool MatchesProcess(const GameProcess& target, bool test_target);
  void Attach(HWND target, const std::wstring& mapping_name, uint64_t created);
  void Poll();
  void RequestCollapse(bool collapsed);
  HWND window_ = nullptr, desktop_ = nullptr;
  CefRefPtr<OffscreenView> surface_;
  HANDLE mapping_ = nullptr, process_ = nullptr, remote_thread_ = nullptr;
  void* remote_parameter_ = nullptr;
  overlay::Shared* shared_ = nullptr;
  std::thread worker_;
  std::mutex mutex_;
  std::string phase_ = "idle", error_;
  bool hotkeys_ = false;
  ULONGLONG attach_started_ = 0;
  std::filesystem::path allowed_target_;
  bool allow_directory_ = false;
  std::vector<std::filesystem::path> confirmed_targets_;
  bool test_mode_ = false;
  bool collapsed_ = false;
  std::function<void(bool)> visibility_changed_;
  std::function<void(bool)> collapse_requested_;
  std::function<bool(HWND)> reveal_requested_;
  std::optional<GameProcess> reveal_target_;
};
}
