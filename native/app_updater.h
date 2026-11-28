#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace gamemate {

struct SemVer {
  int major = 0;
  int minor = 0;
  int patch = 0;
  std::string prerelease;
  bool valid = false;
};

SemVer ParseSemVer(std::string_view text);
int CompareSemVer(const SemVer& a, const SemVer& b);
bool IsNewerStableRelease(std::string_view current_version, std::string_view candidate_tag,
                          bool draft, bool prerelease);

std::optional<std::string> ParseSha256Sums(std::string_view sums_content,
                                           std::string_view target_filename);
std::string ComputeFileSha256Hex(const std::filesystem::path& file_path);
bool IsTrustedUpdateUrl(std::string_view url, bool allow_loopback_http);

struct ReleaseAssetInfo {
  std::string version;
  std::string release_name;
  std::string release_notes;
  std::string published_at;
  std::string html_url;
  std::string installer_name;
  std::string installer_url;
  std::string sums_url;
  uint64_t installer_size = 0;
};

// Parses a GitHub Releases API JSON payload (single release object).
// Returns std::nullopt if the release is draft/prerelease, not newer than current_version,
// or does not contain both XinGameMate-Setup-<ver>-x64.exe and SHA256SUMS.txt.
std::optional<ReleaseAssetInfo> ParseGithubReleasePayload(
    std::string_view json_text,
    std::string_view current_version,
    bool allow_loopback_http,
    std::string* out_status_reason = nullptr);

struct UpdateSnapshot {
  std::string status = "idle";  // idle | checking | up_to_date | downloading | ready | installing | error
  std::string current_version;
  std::string latest_version;
  std::string release_name;
  std::string release_notes;
  std::string published_at;
  std::string release_url;
  std::string installer_name;
  std::string sha256;
  uint64_t downloaded_bytes = 0;
  uint64_t total_bytes = 0;
  int progress_percent = 0;
  bool installed_build = false;
  bool manual = false;
  std::string checked_at;
  std::string error;
};

class AppUpdater {
 public:
  using ChangeCallback = std::function<void()>;

  AppUpdater(std::filesystem::path data_dir,
             std::filesystem::path app_dir,
             std::string current_version,
             bool allow_loopback_http,
             std::string override_api_url,
             ChangeCallback on_change);
  ~AppUpdater();

  AppUpdater(const AppUpdater&) = delete;
  AppUpdater& operator=(const AppUpdater&) = delete;

  UpdateSnapshot Snapshot() const;
  void CheckAsync(bool manual);
  void CleanupStaleCache();
  // Re-verifies the downloaded installer's SHA-256 and launches it interactively.
  // Returns the launched installer path on success or throws std::runtime_error.
  std::filesystem::path LaunchReadyInstaller(bool dry_run = false);
  void Shutdown();

 private:
  void WorkerMain(bool manual);
  void SetError(const std::string& message, bool manual);
  void Notify();

  std::filesystem::path data_dir_;
  std::filesystem::path app_dir_;
  std::filesystem::path updates_dir_;
  std::string current_version_;
  bool allow_loopback_http_ = false;
  std::string api_url_;
  bool installed_build_ = false;
  ChangeCallback on_change_;

  mutable std::mutex mutex_;
  UpdateSnapshot state_;
  std::filesystem::path ready_installer_path_;
  std::string expected_sha256_;

  std::mutex handle_mutex_;
  void* active_session_ = nullptr;
  void* shutdown_event_ = nullptr;

  std::atomic<bool> shutdown_{false};
  std::atomic<bool> busy_{false};
  std::thread worker_;
  std::thread install_waiter_;
};

}  // namespace gamemate
