#pragma once

#include <filesystem>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "ai_attachments.h"
#include "companion_settings.h"
#include "compatibility.h"
#include "offscreen_view.h"
#include "game_sessions.h"

namespace gamemate {
struct CapturedGameFrame {
  EncodedImage image;
  std::string source;  // "overlay" | "window"
};
struct GameEntry;
class GameLibrary;
class HostWindow;
class OverlaySession {
 public:
  OverlaySession(HINSTANCE instance, bool test_mode, std::shared_ptr<GameLibrary> library, std::function<void(bool)> visibility_changed, std::function<void(bool)> collapse_requested);
  ~OverlaySession();
  void Select(HostWindow& desktop, const GameEntry& entry);
  void Stop();
  void SetMode(bool interactive);
  void SetCollapsed(bool collapsed);
  bool attached() const;
  bool Follows(const GameProcess& target) const { return attempted_target_ && attempted_target_->pid == target.pid && attempted_target_->created == target.created && shared_ && reinterpret_cast<HWND>(shared_->target_window) == target.window && overlay::Read(shared_->alive); }
  bool UsesDesktopFixture(const GameProcess& target) const { return DesktopFixture(target); }
  void Hide();
  void FollowTarget(const GameProcess& target);
  void SetForeground(bool foreground);
  std::string Status();
  void WriteSettings(CefRefPtr<CefDictionaryValue> result);
  void SetShortcut(const std::string& key, const std::string& value);
  void SetLightTheme(bool light);
  void SetRevealHandler(std::function<bool(HWND)> handler) { reveal_requested_ = std::move(handler); }
  void SetForegroundHandler(std::function<void(HWND)> handler) { foreground_changed_ = std::move(handler); }
  void SetRawTargetCheck(std::function<bool(HWND)> handler) { raw_target_check_ = std::move(handler); }
  void SetVulkanRestartHandler(std::function<void(const std::string&, DWORD)> handler) { vulkan_restart_needed_ = std::move(handler); }
  void SetCompatibilityHandler(std::function<void(const std::string&, const CompatibilityObservation&)> handler) { compatibility_observed_ = std::move(handler); }
  void SetConfirmedTargets(std::vector<std::filesystem::path> paths) { confirmed_targets_ = std::move(paths); }
  void SetRevealTarget(const GameProcess& target) { reveal_target_ = target; }
  // Thread-safe clean game-frame capture: uses pre-overlay backbuffer when attached, falling back to window capture.
  CapturedGameFrame CaptureGameFrame(HWND fallback_window);
 private:
  static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
  void Toggle(HWND target = nullptr, bool test_target = false);
  bool MatchesTarget(HWND target, bool test_target);
  bool MatchesProcess(const GameProcess& target, bool test_target);
  bool DesktopFixture(const GameProcess& target) const;
  void Attach(HWND target, const std::wstring& mapping_name, uint64_t created);
  void AttachX86(DWORD pid, const std::wstring& mapping_name, uint64_t created);
  void Connect(const GameProcess& target);
  void Poll();
  void LogState(const char* event, int error = 0);
  void PublishFrame(const void* pixels, int width, int height);
  void RequestCollapse(bool collapsed);
  void SyncShortcutsToShared();
  void HandleRawInput(HRAWINPUT handle);
  void HandleToggleHotkey(const char* source);
  void HandleModeHotkey(const char* source);
  HWND window_ = nullptr, desktop_ = nullptr;
  HostWindow* host_ = nullptr;
  std::shared_ptr<GameLibrary> library_;
  std::array<std::string, 2> shortcut_values_{"Ctrl+Alt+0", "Ctrl+Alt+M"};
  std::array<std::optional<Shortcut>, 2> parsed_shortcuts_{};
  std::array<int, 2> shortcut_ids_{1, 2};
  std::array<bool, 2> shortcut_available_{false, false};
  std::array<std::string, 2> shortcut_errors_;
  RawHotkeyTracker raw_tracker_{};
  bool raw_input_registered_ = false;
  ULONGLONG last_toggle_hotkey_tick_ = 0;
  ULONGLONG last_mode_hotkey_tick_ = 0;
  CefRefPtr<OffscreenView> surface_;
  HANDLE mapping_ = nullptr, process_ = nullptr, remote_thread_ = nullptr;
  void* remote_parameter_ = nullptr;
  overlay::Shared* shared_ = nullptr;
  std::thread worker_;
  std::mutex mutex_;
  std::mutex capture_mutex_;
  std::atomic<bool> capture_abort_{false};
  std::string phase_ = "idle", error_;
  std::string selected_id_, failure_stage_, target_arch_;
  int failure_code_ = 0;
  struct Diagnostics { LONG api = 0, calls = 0, presents = 0, queue_source = 0, queue_pending = 0, render_error = 0, initialization_error = 0; } diagnostics_, last_waiting_;
  std::optional<GameProcess> attempted_target_;
  bool retry_on_foreground_ = false;
  bool vulkan_restart_emitted_ = false;
  unsigned transient_retries_ = 0;
  ULONGLONG retry_after_ = 0;
  bool hotkeys_ = false;
  ULONGLONG attach_started_ = 0;
  ULONGLONG presentation_wait_ = 0, poll_tick_ = 0;
  std::filesystem::path allowed_target_;
  bool allow_directory_ = false;
  std::vector<std::filesystem::path> confirmed_targets_;
  bool test_mode_ = false;
  bool collapsed_ = false;
  bool interactive_ = true, visible_ = true;
  bool light_theme_ = false;
  bool foreground_ = false;
  HWND last_foreground_ = nullptr;
  LONG last_ime_state_ = -1, last_ime_error_ = -1;
  bool frame_pending_ = false;
  int frame_retries_ = 0;
  std::function<void(bool)> visibility_changed_;
  std::function<void(bool)> collapse_requested_;
  std::function<bool(HWND)> reveal_requested_;
  std::function<void(HWND)> foreground_changed_;
  std::function<bool(HWND)> raw_target_check_;
  std::function<void(const std::string&, DWORD)> vulkan_restart_needed_;
  std::function<void(const std::string&, const CompatibilityObservation&)> compatibility_observed_;
  std::optional<GameProcess> reveal_target_;
};
}
