#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "app_updater.h"

namespace {
int checked = 0;
int failed = 0;

void Check(bool ok, const char* name) {
  ++checked;
  if (!ok) {
    ++failed;
    std::cerr << "FAIL: " << name << '\n';
  }
}

struct LoopbackServer {
  SOCKET listen_sock = INVALID_SOCKET;
  uint16_t port = 0;
  std::atomic<bool> stop{false};
  std::thread thread;
  std::function<std::pair<int, std::pair<std::string, std::string>>(const std::string& path)> handler;

  explicit LoopbackServer(decltype(handler) h) : handler(std::move(h)) {
    listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    bind(listen_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    int len = sizeof(addr);
    getsockname(listen_sock, reinterpret_cast<sockaddr*>(&addr), &len);
    port = ntohs(addr.sin_port);
    listen(listen_sock, 8);
    thread = std::thread([this]() {
      while (!stop.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(listen_sock, &rfds);
        timeval tv{0, 50000};
        if (select(0, &rfds, nullptr, nullptr, &tv) <= 0) continue;
        SOCKET client = accept(listen_sock, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        char buf[4096]{};
        const int n = recv(client, buf, sizeof(buf) - 1, 0);
        if (n > 0) {
          std::string req(buf, static_cast<size_t>(n));
          std::string path = "/";
          if (const auto sp1 = req.find(' '); sp1 != std::string::npos) {
            if (const auto sp2 = req.find(' ', sp1 + 1); sp2 != std::string::npos) {
              path = req.substr(sp1 + 1, sp2 - sp1 - 1);
            }
          }
          const auto [code, ct_body] = handler(path);
          const auto& [ct, body] = ct_body;
          std::string resp = "HTTP/1.1 " + std::to_string(code) + (code == 200 ? " OK" : " Error") +
                             "\r\nContent-Type: " + ct +
                             "\r\nContent-Length: " + std::to_string(body.size()) +
                             "\r\nConnection: close\r\n\r\n";
          send(client, resp.data(), static_cast<int>(resp.size()), 0);
          size_t sent = 0;
          while (sent < body.size()) {
            const int w = send(client, body.data() + sent, static_cast<int>(std::min<size_t>(65536, body.size() - sent)), 0);
            if (w <= 0) break;
            sent += static_cast<size_t>(w);
          }
        }
        closesocket(client);
      }
    });
  }

  ~LoopbackServer() {
    stop.store(true);
    if (listen_sock != INVALID_SOCKET) closesocket(listen_sock);
    if (thread.joinable()) thread.join();
  }
};

std::filesystem::path MakeTempDir(const wchar_t* tag) {
  wchar_t tmp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, tmp);
  auto dir = std::filesystem::path(tmp) / (std::wstring(L"XinGameMate.UpdaterTest.") + tag + L"." +
      std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64()));
  std::filesystem::create_directories(dir);
  return dir;
}

gamemate::UpdateSnapshot WaitDone(gamemate::AppUpdater& updater, int max_ms = 8000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(max_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    auto snap = updater.Snapshot();
    if (snap.status == "ready" || snap.status == "up_to_date" || snap.status == "error") return snap;
    Sleep(20);
  }
  return updater.Snapshot();
}

}  // namespace

int main() {
  WSADATA wsa{};
  WSAStartup(MAKEWORD(2, 2), &wsa);

  using namespace gamemate;

  // 1. SemVer parsing & comparison
  const auto v_rc1 = ParseSemVer("1.0.0-rc.1");
  const auto v_rc2 = ParseSemVer("v1.0.0-rc.2");
  const auto v_100 = ParseSemVer("v1.0.0");
  const auto v_101 = ParseSemVer("1.0.1");
  const auto v_200 = ParseSemVer("2.0.0");
  Check(v_rc1.valid && v_rc1.major == 1 && v_rc1.minor == 0 && v_rc1.patch == 0 && v_rc1.prerelease == "rc.1", "ParseSemVer 1.0.0-rc.1");
  Check(v_100.valid && v_100.prerelease.empty(), "ParseSemVer v1.0.0");
  Check(!ParseSemVer("1.0").valid && !ParseSemVer("abc").valid && !ParseSemVer("01.0.0").valid, "ParseSemVer rejects malformed");
  Check(CompareSemVer(v_100, v_rc1) > 0, "1.0.0 > 1.0.0-rc.1");
  Check(CompareSemVer(v_rc2, v_rc1) > 0, "1.0.0-rc.2 > 1.0.0-rc.1");
  Check(CompareSemVer(v_101, v_100) > 0 && CompareSemVer(v_200, v_101) > 0, "SemVer major/patch ordering");

  // 2. Stable-only release gating
  Check(IsNewerStableRelease("1.0.0-rc.1", "v1.0.0", false, false), "1.0.0-rc.1 upgrades to stable v1.0.0");
  Check(!IsNewerStableRelease("1.0.0-rc.1", "v1.0.0-rc.2", false, false), "prerelease tag rejected even if flag false");
  Check(!IsNewerStableRelease("1.0.0-rc.1", "v1.0.0", true, false), "draft release rejected");
  Check(!IsNewerStableRelease("1.0.0-rc.1", "v1.0.0", false, true), "prerelease flag rejected");
  Check(!IsNewerStableRelease("1.0.0", "v1.0.0", false, false), "same version is not newer");
  Check(!IsNewerStableRelease("1.1.0", "v1.0.9", false, false), "older version is not newer");

  // 3. SHA256SUMS.txt parsing
  const std::string fake_hash = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  const std::string sums =
      "ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef0123456789 *XinGameMate-1.0.0-portable-x64.zip\r\n" +
      fake_hash + " *XinGameMate-Setup-1.0.0-x64.exe\r\n";
  Check(ParseSha256Sums(sums, "XinGameMate-Setup-1.0.0-x64.exe") == fake_hash, "ParseSha256Sums matches installer with * prefix");
  Check(ParseSha256Sums(sums, "XINGAMEMATE-SETUP-1.0.0-X64.EXE") == fake_hash, "ParseSha256Sums case-insensitive filename");
  Check(!ParseSha256Sums(sums, "XinGameMate-Setup-2.0.0-x64.exe").has_value(), "ParseSha256Sums rejects unmatched filename");
  Check(!ParseSha256Sums("notahash *XinGameMate-Setup-1.0.0-x64.exe\n", "XinGameMate-Setup-1.0.0-x64.exe").has_value(), "ParseSha256Sums rejects invalid hash");

  // 4. Trusted URL policy
  Check(IsTrustedUpdateUrl("https://api.github.com/repos/XinLinYu/xin-gamemate/releases/latest", false), "GitHub API HTTPS allowed");
  Check(IsTrustedUpdateUrl("https://github.com/XinLinYu/xin-gamemate/releases/download/v1.0.0/XinGameMate-Setup-1.0.0-x64.exe", false), "github.com download HTTPS allowed");
  Check(IsTrustedUpdateUrl("https://objects.githubusercontent.com/github-production-release-asset/foo", false), "objects.githubusercontent.com allowed");
  Check(!IsTrustedUpdateUrl("http://github.com/XinLinYu/xin-gamemate/releases/download/v1.0.0/a.exe", false), "HTTP github rejected");
  Check(!IsTrustedUpdateUrl("https://evil.example.com/XinGameMate-Setup-1.0.0-x64.exe", false), "untrusted HTTPS host rejected");
  Check(!IsTrustedUpdateUrl("http://127.0.0.1:19999/latest", false), "loopback HTTP rejected in prod mode");
  Check(IsTrustedUpdateUrl("http://127.0.0.1:19999/latest", true), "loopback HTTP allowed in test mode");

  // 5. Payload parsing checks
  {
    std::string reason;
    const std::string missing_sums =
        R"({"tag_name":"v1.0.0","draft":false,"prerelease":false,"assets":[{"name":"XinGameMate-Setup-1.0.0-x64.exe","browser_download_url":"https://github.com/XinLinYu/xin-gamemate/releases/download/v1.0.0/XinGameMate-Setup-1.0.0-x64.exe","size":123}]})";
    Check(!ParseGithubReleasePayload(missing_sums, "1.0.0-rc.1", false, &reason).has_value() && reason.find("SHA256SUMS") != std::string::npos,
          "Missing SHA256SUMS.txt asset rejected");
  }

  // 6. Real local loopback HTTP end-to-end download + CNG SHA-256 verification + cache reuse + TOCTOU tamper rejection
  const auto temp_root = MakeTempDir(L"e2e");
  const auto data_dir = temp_root / L"data";
  const auto app_dir = temp_root / L"app";
  std::filesystem::create_directories(app_dir);
  {
    std::ofstream u(app_dir / L"unins000.exe", std::ios::binary);
    u << "stub-uninstaller";
  }

  // Prepare deterministic installer payload (~200 KB) & real SHA-256
  std::string payload(200 * 1024, 'X');
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>((i * 31 + 7) & 0xFF);
  const auto payload_file = temp_root / L"fixture.exe";
  {
    std::ofstream out(payload_file, std::ios::binary);
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
  }
  const std::string real_sha = ComputeFileSha256Hex(payload_file);
  Check(real_sha.size() == 64, "ComputeFileSha256Hex produces 64-char hex digest");

  std::atomic<int> dl_hits{0};
  std::atomic<bool> tamper_sums{false};
  std::atomic<bool> return_404{false};
  std::atomic<uint16_t> bound_port{0};

  LoopbackServer server([&](const std::string& path) -> std::pair<int, std::pair<std::string, std::string>> {
    if (path == "/latest") {
      if (return_404.load()) return {404, {"application/json", R"({"message":"Not Found"})"}};
      const std::string base = "http://127.0.0.1:" + std::to_string(bound_port.load());
      const std::string json =
          std::string(R"({"tag_name":"v1.0.0","name":"Xin GameMate 1.0.0","body":"### 新特性\n- 自动检查升级","draft":false,"prerelease":false,"published_at":"2026-11-28T00:00:00Z","html_url":"https://github.com/XinLinYu/xin-gamemate/releases/tag/v1.0.0","assets":[)") +
          R"({"name":"XinGameMate-Setup-1.0.0-x64.exe","size":)" + std::to_string(payload.size()) +
          R"(,"browser_download_url":")" + base + R"(/installer.exe"},)" +
          R"({"name":"SHA256SUMS.txt","size":128,"browser_download_url":")" + base + R"(/SHA256SUMS.txt"}]})";
      return {200, {"application/json", json}};
    }
    if (path == "/SHA256SUMS.txt") {
      const std::string h = tamper_sums.load() ? fake_hash : real_sha;
      return {200, {"text/plain", h + " *XinGameMate-Setup-1.0.0-x64.exe\r\n"}};
    }
    if (path == "/installer.exe") {
      ++dl_hits;
      return {200, {"application/octet-stream", payload}};
    }
    return {404, {"text/plain", "not found"}};
  });
  bound_port.store(server.port);

  const std::string api_url = "http://127.0.0.1:" + std::to_string(server.port) + "/latest";

  // 6a. Tampered SHA-256 fails cleanly and leaves no file in updates/
  {
    tamper_sums.store(true);
    AppUpdater updater(data_dir, app_dir, "1.0.0-rc.1", true, api_url, nullptr);
    updater.CheckAsync(false);
    const auto snap = WaitDone(updater);
    Check(snap.status == "error" && snap.error.find("SHA-256") != std::string::npos, "Tampered download fails SHA-256 check");
    Check(!std::filesystem::exists(data_dir / L"updates" / L"XinGameMate-Setup-1.0.0-x64.exe"), "Tampered installer not promoted");
    Check(!std::filesystem::exists(data_dir / L"updates" / L"XinGameMate-Setup-1.0.0-x64.exe.part"), "Tampered .part cleaned up");
  }

  // 6b. Valid download succeeds, reaches ready, caches, and dry-run launch re-verifies
  {
    tamper_sums.store(false);
    dl_hits.store(0);
    // Seed a stale older version + stale .part file to verify CleanupStaleCache
    std::filesystem::create_directories(data_dir / L"updates");
    { std::ofstream(data_dir / L"updates" / L"XinGameMate-Setup-0.9.0-x64.exe") << "old"; }
    { std::ofstream(data_dir / L"updates" / L"XinGameMate-Setup-0.9.5-x64.exe.part") << "part"; }

    int notify_count = 0;
    AppUpdater updater(data_dir, app_dir, "1.0.0-rc.1", true, api_url, [&]() { ++notify_count; });
    updater.CheckAsync(false);
    const auto snap = WaitDone(updater);
    Check(snap.status == "ready" && snap.latest_version == "1.0.0" && snap.sha256 == real_sha &&
          snap.progress_percent == 100 && snap.installed_build && notify_count >= 2 && dl_hits.load() == 1,
          "Valid update downloads, verifies SHA-256, and transitions to ready");
    Check(!std::filesystem::exists(data_dir / L"updates" / L"XinGameMate-Setup-0.9.0-x64.exe"), "Stale older cached installer cleaned");
    Check(!std::filesystem::exists(data_dir / L"updates" / L"XinGameMate-Setup-0.9.5-x64.exe.part"), "Stale .part cleaned");

    // Second check reuses verified cache with 0 additional installer downloads!
    updater.CheckAsync(true);
    const auto snap2 = WaitDone(updater);
    Check(snap2.status == "ready" && dl_hits.load() == 1, "Verified cached installer reused without re-downloading");

    // Dry-run launch succeeds
    const auto launched = updater.LaunchReadyInstaller(true);
    Check(launched.filename() == L"XinGameMate-Setup-1.0.0-x64.exe" && updater.Snapshot().status == "installing",
          "LaunchReadyInstaller dry-run verifies and transitions to installing");
  }

  // 6c. Pre-launch TOCTOU tamper detection
  {
    AppUpdater updater(data_dir, app_dir, "1.0.0-rc.1", true, api_url, nullptr);
    updater.CheckAsync(false);
    const auto snap = WaitDone(updater);
    Check(snap.status == "ready", "Cached installer ready before tamper test");
    // Tamper cached file on disk right before LaunchReadyInstaller!
    {
      std::ofstream f(data_dir / L"updates" / L"XinGameMate-Setup-1.0.0-x64.exe", std::ios::binary | std::ios::trunc);
      f << "tampered-payload";
    }
    bool threw = false;
    try { updater.LaunchReadyInstaller(true); } catch (const std::runtime_error&) { threw = true; }
    Check(threw && updater.Snapshot().status == "error" && !std::filesystem::exists(data_dir / L"updates" / L"XinGameMate-Setup-1.0.0-x64.exe"),
          "LaunchReadyInstaller catches TOCTOU tamper and deletes corrupted file");
  }

  // 6d. 404 (no published release yet) cleanly reports up_to_date
  {
    return_404.store(true);
    AppUpdater updater(data_dir, app_dir, "1.0.0-rc.1", true, api_url, nullptr);
    updater.CheckAsync(false);
    const auto snap = WaitDone(updater);
    Check(snap.status == "up_to_date", "404 latest release treated as up_to_date cleanly");
  }

  std::error_code ec;
  std::filesystem::remove_all(temp_root, ec);
  WSACleanup();
  std::cout << checked << " updater checks, " << failed << " failures\n";
  return failed ? 1 : 0;
}
