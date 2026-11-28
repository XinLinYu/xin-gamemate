#include "app_updater.h"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>

#include "json_mini.h"
#include "runtime.h"

namespace gamemate {
namespace {

constexpr char kDefaultGithubLatestUrl[] =
    "https://api.github.com/repos/XinLinYu/xin-gamemate/releases/latest";
constexpr uint64_t kMaxMetadataBytes = 512 * 1024;
constexpr uint64_t kMaxSumsBytes = 64 * 1024;
constexpr uint64_t kMaxInstallerBytes = 512ULL * 1024 * 1024;
constexpr size_t kMaxReleaseNotesBytes = 8192;

std::string ToLowerAscii(std::string_view input) {
  std::string out(input);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
}

bool IsHex64(std::string_view s) {
  if (s.size() != 64) return false;
  for (const unsigned char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

std::wstring Utf8ToWide(std::string_view utf8) {
  if (utf8.empty()) return {};
  const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (needed <= 0) return {};
  std::wstring wide(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
  return wide;
}

std::string FormatUtcIsoNow() {
  SYSTEMTIME st{};
  GetSystemTime(&st);
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
  return buf;
}

struct ParsedUrl {
  bool https = false;
  std::wstring host;
  INTERNET_PORT port = 0;
  std::wstring path_and_query;
  std::string host_ascii;
};

std::optional<ParsedUrl> ParseHttpUrl(std::string_view url) {
  if (url.empty() || url.size() > 2048) return std::nullopt;
  for (const unsigned char c : url) {
    if (c <= 0x20 || c >= 0x7F) return std::nullopt;
  }
  const std::wstring wide = Utf8ToWide(url);
  if (wide.empty()) return std::nullopt;
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof(uc);
  wchar_t host_buf[256]{};
  wchar_t path_buf[2048]{};
  wchar_t extra_buf[2048]{};
  uc.lpszHostName = host_buf;
  uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
  uc.lpszUrlPath = path_buf;
  uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));
  uc.lpszExtraInfo = extra_buf;
  uc.dwExtraInfoLength = static_cast<DWORD>(std::size(extra_buf));
  if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &uc)) return std::nullopt;
  if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) return std::nullopt;
  if (uc.dwHostNameLength == 0) return std::nullopt;
  ParsedUrl out;
  out.https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
  out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
  out.port = uc.nPort;
  out.path_and_query.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
  if (uc.dwExtraInfoLength > 0) out.path_and_query.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
  if (out.path_and_query.empty()) out.path_and_query = L"/";
  for (const wchar_t wc : out.host) {
    if (wc > 0x7F) return std::nullopt;
    out.host_ascii.push_back(static_cast<char>(wc));
  }
  out.host_ascii = ToLowerAscii(out.host_ascii);
  return out;
}

bool IsTrustedGithubHost(std::string_view host) {
  return host == "api.github.com" ||
         host == "github.com" ||
         host == "objects.githubusercontent.com" ||
         host == "release-assets.githubusercontent.com" ||
         host == "uploads.github.com" ||
         host == "codeload.github.com";
}

bool IsValidSafeAssetFilename(std::string_view name) {
  if (name.empty() || name.size() > 128) return false;
  if (name.find("..") != std::string_view::npos || name.find('/') != std::string_view::npos ||
      name.find('\\') != std::string_view::npos) return false;
  for (const unsigned char c : name) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
      return false;
    }
  }
  return true;
}

class Sha256Hasher {
 public:
  Sha256Hasher() {
    if (BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
      throw std::runtime_error("无法初始化 SHA-256 校验引擎。");
    }
    DWORD obj_len = 0, cb = 0;
    if (BCryptGetProperty(alg_, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&obj_len), sizeof(obj_len), &cb, 0) != 0 ||
        obj_len == 0) {
      Cleanup();
      throw std::runtime_error("无法读取 SHA-256 校验对象参数。");
    }
    obj_.resize(obj_len);
    if (BCryptCreateHash(alg_, &hash_, obj_.data(), obj_len, nullptr, 0, 0) != 0) {
      Cleanup();
      throw std::runtime_error("无法创建 SHA-256 校验上下文。");
    }
  }
  ~Sha256Hasher() { Cleanup(); }
  Sha256Hasher(const Sha256Hasher&) = delete;
  Sha256Hasher& operator=(const Sha256Hasher&) = delete;

  void Update(const void* data, size_t len) {
    if (!len) return;
    if (BCryptHashData(hash_, const_cast<PUCHAR>(static_cast<const UCHAR*>(data)),
                       static_cast<ULONG>(len), 0) != 0) {
      throw std::runtime_error("SHA-256 增量校验失败。");
    }
  }

  std::string FinalHex() {
    std::array<unsigned char, 32> digest{};
    if (BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0) {
      throw std::runtime_error("SHA-256 结束校验失败。");
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (unsigned char b : digest) {
      out.push_back(kHex[(b >> 4) & 0xF]);
      out.push_back(kHex[b & 0xF]);
    }
    return out;
  }

 private:
  void Cleanup() {
    if (hash_) { BCryptDestroyHash(hash_); hash_ = nullptr; }
    if (alg_) { BCryptCloseAlgorithmProvider(alg_, 0); alg_ = nullptr; }
  }
  BCRYPT_ALG_HANDLE alg_ = nullptr;
  BCRYPT_HASH_HANDLE hash_ = nullptr;
  std::vector<unsigned char> obj_;
};

struct HttpResult {
  DWORD status_code = 0;
  std::string body;
  std::string sha256_hex;
  uint64_t bytes = 0;
};

struct WinHttpCloser {
  HINTERNET h = nullptr;
  ~WinHttpCloser() { if (h) WinHttpCloseHandle(h); }
};

HttpResult HttpGet(
    const std::string& url,
    const std::string& user_agent,
    const wchar_t* accept_header,
    bool allow_loopback_http,
    uint64_t max_bytes,
    const std::filesystem::path* dest_file,
    std::atomic<bool>& cancelled,
    std::mutex& handle_mutex,
    void*& active_session_slot,
    const std::function<void(uint64_t, uint64_t)>& progress_cb) {
  if (!IsTrustedUpdateUrl(url, allow_loopback_http)) {
    throw std::runtime_error("更新地址不在受信任 HTTPS 域名范围内。");
  }
  const auto parsed = ParseHttpUrl(url);
  if (!parsed) throw std::runtime_error("更新地址格式无效。");

  const std::wstring ua = Utf8ToWide(user_agent);
  HINTERNET session = WinHttpOpen(
      ua.c_str(),
      WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
      WINHTTP_NO_PROXY_NAME,
      WINHTTP_NO_PROXY_BYPASS,
      0);
  if (!session) throw std::runtime_error("无法初始化网络会话，请检查系统网络设置。");
  {
    std::lock_guard lock(handle_mutex);
    if (cancelled.load()) {
      WinHttpCloseHandle(session);
      throw std::runtime_error("已取消更新操作。");
    }
    active_session_slot = session;
  }
  struct SessionGuard {
    std::mutex& mtx;
    void*& slot;
    HINTERNET h;
    ~SessionGuard() {
      std::lock_guard lock(mtx);
      if (slot == h) {
        slot = nullptr;
        WinHttpCloseHandle(h);
      }
    }
  } session_guard{handle_mutex, active_session_slot, session};

  WinHttpSetTimeouts(session, 10000, 15000, 15000, 30000);
  DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
  WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

  WinHttpCloser connect{WinHttpConnect(session, parsed->host.c_str(), parsed->port, 0)};
  if (!connect.h) throw std::runtime_error("无法连接更新服务器。");

  const DWORD flags = parsed->https ? WINHTTP_FLAG_SECURE : 0;
  WinHttpCloser request{WinHttpOpenRequest(
      connect.h, L"GET", parsed->path_and_query.c_str(),
      nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags)};
  if (!request.h) throw std::runtime_error("无法创建更新请求。");

  if (accept_header && accept_header[0]) {
    WinHttpAddRequestHeaders(request.h, accept_header, static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
  }

  if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.h, nullptr)) {
    if (cancelled.load()) throw std::runtime_error("已取消更新操作。");
    throw std::runtime_error("连接更新服务器失败，请检查网络或代理设置。");
  }

  // Validate final redirected URL stays on trusted HTTPS host (unless loopback test).
  DWORD final_url_len = 0;
  WinHttpQueryOption(request.h, WINHTTP_OPTION_URL, nullptr, &final_url_len);
  if (final_url_len > sizeof(wchar_t)) {
    std::wstring final_wide(final_url_len / sizeof(wchar_t), L'\0');
    if (WinHttpQueryOption(request.h, WINHTTP_OPTION_URL, final_wide.data(), &final_url_len)) {
      const auto nul = final_wide.find(L'\0');
      if (nul != std::wstring::npos) final_wide.resize(nul);
      int utf8_len = WideCharToMultiByte(CP_UTF8, 0, final_wide.data(), static_cast<int>(final_wide.size()), nullptr, 0, nullptr, nullptr);
      if (utf8_len > 0) {
        std::string final_utf8(static_cast<size_t>(utf8_len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, final_wide.data(), static_cast<int>(final_wide.size()), final_utf8.data(), utf8_len, nullptr, nullptr);
        if (!IsTrustedUpdateUrl(final_utf8, allow_loopback_http)) {
          throw std::runtime_error("更新跳转目标不在受信任域名范围内，已中止下载。");
        }
      }
    }
  }

  HttpResult res;
  DWORD status_size = sizeof(res.status_code);
  if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &res.status_code, &status_size, WINHTTP_NO_HEADER_INDEX)) {
    throw std::runtime_error("无法读取更新服务器响应状态。");
  }
  if (res.status_code != 200) {
    return res;
  }

  uint64_t content_length = 0;
  wchar_t cl_buf[64]{};
  DWORD cl_bytes = sizeof(cl_buf);
  if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH,
                          WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_bytes, WINHTTP_NO_HEADER_INDEX)) {
    try {
      content_length = std::stoull(std::wstring(cl_buf));
    } catch (...) {
      content_length = 0;
    }
  }
  if (content_length > max_bytes) {
    throw std::runtime_error("更新文件体积超出安全上限，已中止下载。");
  }

  std::ofstream out_file;
  std::unique_ptr<Sha256Hasher> hasher;
  if (dest_file) {
    std::error_code ec;
    std::filesystem::create_directories(dest_file->parent_path(), ec);
    out_file.open(*dest_file, std::ios::binary | std::ios::trunc);
    if (!out_file) throw std::runtime_error("无法在本地缓存目录创建更新文件。");
    hasher = std::make_unique<Sha256Hasher>();
  }

  std::vector<char> chunk(64 * 1024);
  ULONGLONG last_notify = 0;
  while (true) {
    if (cancelled.load()) throw std::runtime_error("已取消更新操作。");
    DWORD avail = 0;
    if (!WinHttpQueryDataAvailable(request.h, &avail)) {
      if (cancelled.load()) throw std::runtime_error("已取消更新操作。");
      throw std::runtime_error("读取更新数据中断。");
    }
    if (avail == 0) break;
    DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(chunk.size()));
    DWORD read = 0;
    if (!WinHttpReadData(request.h, chunk.data(), to_read, &read)) {
      if (cancelled.load()) throw std::runtime_error("已取消更新操作。");
      throw std::runtime_error("下载更新数据失败。");
    }
    if (read == 0) break;
    res.bytes += read;
    if (res.bytes > max_bytes) {
      throw std::runtime_error("更新数据超出体积上限，已中止。");
    }
    if (dest_file) {
      out_file.write(chunk.data(), static_cast<std::streamsize>(read));
      if (!out_file) throw std::runtime_error("写入更新安装包失败，请检查磁盘空间。");
      hasher->Update(chunk.data(), read);
      if (progress_cb) {
        const ULONGLONG now = GetTickCount64();
        if (now - last_notify >= 120 || (content_length > 0 && res.bytes >= content_length)) {
          last_notify = now;
          progress_cb(res.bytes, content_length);
        }
      }
    } else {
      res.body.append(chunk.data(), read);
    }
  }
  if (dest_file) {
    out_file.flush();
    if (!out_file) throw std::runtime_error("刷新更新安装包失败，请检查磁盘空间。");
    out_file.close();
    res.sha256_hex = hasher->FinalHex();
    if (progress_cb) progress_cb(res.bytes, content_length > 0 ? content_length : res.bytes);
  }
  return res;
}

bool ParseUintComponent(std::string_view text, int& out) {
  if (text.empty() || text.size() > 8) return false;
  if (text.size() > 1 && text[0] == '0') return false;
  int value = 0;
  for (const unsigned char c : text) {
    if (c < '0' || c > '9') return false;
    value = value * 10 + static_cast<int>(c - '0');
  }
  out = value;
  return true;
}

std::vector<std::string_view> SplitDots(std::string_view s) {
  std::vector<std::string_view> parts;
  size_t start = 0;
  while (start <= s.size()) {
    const auto dot = s.find('.', start);
    if (dot == std::string_view::npos) {
      parts.push_back(s.substr(start));
      break;
    }
    parts.push_back(s.substr(start, dot - start));
    start = dot + 1;
  }
  return parts;
}

bool IsAllDigits(std::string_view s) {
  if (s.empty()) return false;
  for (const unsigned char c : s) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

}  // namespace

SemVer ParseSemVer(std::string_view text) {
  SemVer out;
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1);
  if (const auto plus = text.find('+'); plus != std::string_view::npos) text = text.substr(0, plus);
  std::string_view core = text;
  if (const auto dash = text.find('-'); dash != std::string_view::npos) {
    core = text.substr(0, dash);
    out.prerelease = std::string(text.substr(dash + 1));
    if (out.prerelease.empty()) return {};
  }
  const auto parts = SplitDots(core);
  if (parts.size() != 3) return {};
  if (!ParseUintComponent(parts[0], out.major) ||
      !ParseUintComponent(parts[1], out.minor) ||
      !ParseUintComponent(parts[2], out.patch)) {
    return {};
  }
  out.valid = true;
  return out;
}

int CompareSemVer(const SemVer& a, const SemVer& b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
  if (a.prerelease.empty() && b.prerelease.empty()) return 0;
  if (a.prerelease.empty()) return 1;   // Stable > prerelease (e.g. 1.0.0 > 1.0.0-rc.1)
  if (b.prerelease.empty()) return -1;
  const auto pa = SplitDots(a.prerelease);
  const auto pb = SplitDots(b.prerelease);
  const size_t n = std::min(pa.size(), pb.size());
  for (size_t i = 0; i < n; ++i) {
    if (pa[i] == pb[i]) continue;
    const bool da = IsAllDigits(pa[i]);
    const bool db = IsAllDigits(pb[i]);
    if (da && db) {
      if (pa[i].size() != pb[i].size()) return pa[i].size() < pb[i].size() ? -1 : 1;
      return pa[i] < pb[i] ? -1 : 1;
    }
    if (da != db) return da ? -1 : 1;
    return pa[i] < pb[i] ? -1 : 1;
  }
  if (pa.size() != pb.size()) return pa.size() < pb.size() ? -1 : 1;
  return 0;
}

bool IsNewerStableRelease(std::string_view current_version, std::string_view candidate_tag,
                          bool draft, bool prerelease) {
  if (draft || prerelease) return false;
  const auto cur = ParseSemVer(current_version);
  const auto cand = ParseSemVer(candidate_tag);
  if (!cur.valid || !cand.valid || !cand.prerelease.empty()) return false;
  return CompareSemVer(cand, cur) > 0;
}

std::optional<std::string> ParseSha256Sums(std::string_view sums_content,
                                           std::string_view target_filename) {
  if (sums_content.empty() || target_filename.empty()) return std::nullopt;
  size_t pos = 0;
  while (pos < sums_content.size()) {
    auto end = sums_content.find('\n', pos);
    if (end == std::string_view::npos) end = sums_content.size();
    std::string_view line = sums_content.substr(pos, end - pos);
    pos = end + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    if (line.size() < 66) continue;
    std::string_view hash = line.substr(0, 64);
    if (!IsHex64(hash)) continue;
    std::string_view rest = line.substr(64);
    if (rest.empty() || (rest.front() != ' ' && rest.front() != '\t')) continue;
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
    if (!rest.empty() && rest.front() == '*') rest.remove_prefix(1);
    while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t')) rest.remove_suffix(1);
    if (EqualsIgnoreCaseAscii(rest, target_filename)) {
      return ToLowerAscii(hash);
    }
  }
  return std::nullopt;
}

std::string ComputeFileSha256Hex(const std::filesystem::path& file_path) {
  std::ifstream in(file_path, std::ios::binary);
  if (!in) throw std::runtime_error("无法读取待校验文件。");
  Sha256Hasher hasher;
  std::vector<char> buf(64 * 1024);
  while (in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const auto got = static_cast<size_t>(in.gcount());
    if (got > 0) hasher.Update(buf.data(), got);
  }
  return hasher.FinalHex();
}

bool IsTrustedUpdateUrl(std::string_view url, bool allow_loopback_http) {
  const auto parsed = ParseHttpUrl(url);
  if (!parsed) return false;
  if (parsed->https) {
    return IsTrustedGithubHost(parsed->host_ascii);
  }
  return allow_loopback_http && parsed->host_ascii == "127.0.0.1";
}

std::optional<ReleaseAssetInfo> ParseGithubReleasePayload(
    std::string_view json_text,
    std::string_view current_version,
    bool allow_loopback_http,
    std::string* out_status_reason) {
  const auto parsed = json::Parse(json_text);
  if (!parsed || !parsed->IsObject()) {
    if (out_status_reason) *out_status_reason = "更新元数据格式无效。";
    return std::nullopt;
  }
  const auto* draft_v = parsed->Get("draft");
  const auto* pre_v = parsed->Get("prerelease");
  const bool draft = draft_v && draft_v->AsBool(false);
  const bool prerelease = pre_v && pre_v->AsBool(false);
  const std::string tag = parsed->GetString("tag_name");
  if (!IsNewerStableRelease(current_version, tag, draft, prerelease)) {
    if (out_status_reason) *out_status_reason = "up_to_date";
    return std::nullopt;
  }
  const SemVer ver = ParseSemVer(tag);
  const std::string normalized_version =
      std::to_string(ver.major) + "." + std::to_string(ver.minor) + "." + std::to_string(ver.patch);
  const std::string expected_installer = "XinGameMate-Setup-" + normalized_version + "-x64.exe";

  const auto* assets_v = parsed->Get("assets");
  const auto* assets = assets_v ? assets_v->AsArray() : nullptr;
  if (!assets || assets->empty()) {
    if (out_status_reason) *out_status_reason = "最新正式版暂未附带安装包资产。";
    return std::nullopt;
  }

  ReleaseAssetInfo info;
  info.version = normalized_version;
  info.release_name = parsed->GetString("name");
  if (info.release_name.empty()) info.release_name = "Xin GameMate v" + normalized_version;
  info.release_notes = parsed->GetString("body");
  if (info.release_notes.size() > kMaxReleaseNotesBytes) {
    info.release_notes.resize(kMaxReleaseNotesBytes);
  }
  info.published_at = parsed->GetString("published_at");
  info.html_url = parsed->GetString("html_url");

  for (const auto& item : *assets) {
    if (!item.IsObject()) continue;
    const std::string name = item.GetString("name");
    const std::string dl_url = item.GetString("browser_download_url");
    if (!IsValidSafeAssetFilename(name) || !IsTrustedUpdateUrl(dl_url, allow_loopback_http)) continue;
    if (EqualsIgnoreCaseAscii(name, expected_installer)) {
      info.installer_name = name;
      info.installer_url = dl_url;
      if (const auto* sz = item.Get("size"); sz && sz->IsNumber() && sz->AsNumber() > 0) {
        info.installer_size = static_cast<uint64_t>(sz->AsNumber());
      }
    } else if (EqualsIgnoreCaseAscii(name, "SHA256SUMS.txt")) {
      info.sums_url = dl_url;
    }
  }

  if (info.installer_url.empty() || info.sums_url.empty()) {
    if (out_status_reason) {
      *out_status_reason = info.installer_url.empty()
          ? "最新正式版缺少对应的 x64 安装程序资产。"
          : "最新正式版缺少 SHA256SUMS.txt 校验文件，已拒绝下载。";
    }
    return std::nullopt;
  }
  return info;
}

AppUpdater::AppUpdater(std::filesystem::path data_dir,
                       std::filesystem::path app_dir,
                       std::string current_version,
                       bool allow_loopback_http,
                       std::string override_api_url,
                       ChangeCallback on_change)
    : data_dir_(std::move(data_dir)),
      app_dir_(std::move(app_dir)),
      updates_dir_(data_dir_ / L"updates"),
      current_version_(std::move(current_version)),
      allow_loopback_http_(allow_loopback_http),
      api_url_(override_api_url.empty() ? std::string(kDefaultGithubLatestUrl) : std::move(override_api_url)),
      on_change_(std::move(on_change)) {
  std::error_code ec;
  installed_build_ = std::filesystem::is_regular_file(app_dir_ / L"unins000.exe", ec);
  state_.current_version = current_version_;
  state_.installed_build = installed_build_;
  shutdown_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

AppUpdater::~AppUpdater() {
  Shutdown();
}

UpdateSnapshot AppUpdater::Snapshot() const {
  std::lock_guard lock(mutex_);
  return state_;
}

void AppUpdater::Notify() {
  if (!shutdown_.load() && on_change_) on_change_();
}

void AppUpdater::SetError(const std::string& message, bool manual) {
  {
    std::lock_guard lock(mutex_);
    state_.status = "error";
    state_.error = message;
    state_.manual = manual;
    state_.checked_at = FormatUtcIsoNow();
  }
  Log("update.error");
  Notify();
}

void AppUpdater::CleanupStaleCache() {
  std::error_code ec;
  if (!std::filesystem::is_directory(updates_dir_, ec)) return;
  const SemVer cur = ParseSemVer(current_version_);
  for (const auto& entry : std::filesystem::directory_iterator(updates_dir_, ec)) {
    if (!entry.is_regular_file(ec)) continue;
    const auto name = entry.path().filename().string();
    const bool is_part = name.size() > 5 && name.ends_with(".part");
    if (is_part) {
      std::filesystem::remove(entry.path(), ec);
      continue;
    }
    constexpr std::string_view kPrefix = "XinGameMate-Setup-";
    constexpr std::string_view kSuffix = "-x64.exe";
    if (name.size() > kPrefix.size() + kSuffix.size() &&
        EqualsIgnoreCaseAscii(std::string_view(name).substr(0, kPrefix.size()), kPrefix) &&
        EqualsIgnoreCaseAscii(std::string_view(name).substr(name.size() - kSuffix.size()), kSuffix)) {
      const auto ver_str = std::string_view(name).substr(
          kPrefix.size(), name.size() - kPrefix.size() - kSuffix.size());
      const SemVer file_ver = ParseSemVer(ver_str);
      if (!file_ver.valid || !cur.valid || CompareSemVer(file_ver, cur) <= 0) {
        std::filesystem::remove(entry.path(), ec);
      }
    }
  }
}

void AppUpdater::CheckAsync(bool manual) {
  if (shutdown_.load()) return;
  {
    std::lock_guard lock(mutex_);
    if (state_.status == "installing") return;
    if (busy_.load()) {
      if (manual) state_.manual = true;
      return;
    }
    state_.status = "checking";
    state_.manual = manual;
    state_.error.clear();
  }
  if (worker_.joinable()) worker_.join();
  busy_.store(true);
  Notify();
  worker_ = std::thread([this, manual]() { WorkerMain(manual); });
}

void AppUpdater::WorkerMain(bool manual) {
  struct BusyGuard {
    std::atomic<bool>& flag;
    ~BusyGuard() { flag.store(false); }
  } guard{busy_};

  try {
    CleanupStaleCache();
    if (shutdown_.load()) return;

    const std::string ua = "XinGameMate/" + current_version_;
    Log("update.check_started");
    const HttpResult meta = HttpGet(
        api_url_, ua, L"Accept: application/vnd.github+json\r\n",
        allow_loopback_http_, kMaxMetadataBytes, nullptr,
        shutdown_, handle_mutex_, active_session_, nullptr);

    if (shutdown_.load()) return;
    if (meta.status_code == 404) {
      // Repository has no published stable release yet — treat as up-to-date cleanly.
      {
        std::lock_guard lock(mutex_);
        state_.status = "up_to_date";
        state_.latest_version.clear();
        state_.error.clear();
        state_.checked_at = FormatUtcIsoNow();
      }
      Log("update.no_release_yet");
      Notify();
      return;
    }
    if (meta.status_code != 200) {
      SetError("检查更新失败（服务器返回 HTTP " + std::to_string(meta.status_code) + "），请稍后重试。", manual);
      return;
    }

    std::string reason;
    const auto release = ParseGithubReleasePayload(meta.body, current_version_, allow_loopback_http_, &reason);
    if (!release) {
      if (reason == "up_to_date") {
        {
          std::lock_guard lock(mutex_);
          state_.status = "up_to_date";
          state_.latest_version.clear();
          state_.error.clear();
          state_.checked_at = FormatUtcIsoNow();
        }
        Log("update.up_to_date");
        Notify();
      } else {
        SetError(reason.empty() ? "无法解析版本发布信息。" : reason, manual);
      }
      return;
    }

    // Fetch mandatory SHA256SUMS.txt before downloading installer.
    const HttpResult sums = HttpGet(
        release->sums_url, ua, L"Accept: text/plain\r\n",
        allow_loopback_http_, kMaxSumsBytes, nullptr,
        shutdown_, handle_mutex_, active_session_, nullptr);
    if (shutdown_.load()) return;
    if (sums.status_code != 200) {
      SetError("无法获取安装包校验清单（SHA256SUMS.txt），已取消下载。", manual);
      return;
    }
    const auto expected_hash = ParseSha256Sums(sums.body, release->installer_name);
    if (!expected_hash) {
      SetError("发布校验清单中未包含该安装包的 SHA-256 摘要，已拒绝下载。", manual);
      return;
    }

    std::error_code ec;
    std::filesystem::create_directories(updates_dir_, ec);
    const auto final_path = updates_dir_ / Utf8ToWide(release->installer_name);
    const auto part_path = updates_dir_ / Utf8ToWide(release->installer_name + ".part");

    // Reuse cached installer if already downloaded and SHA-256 matches!
    if (std::filesystem::is_regular_file(final_path, ec)) {
      try {
        const std::string existing_hash = ComputeFileSha256Hex(final_path);
        if (existing_hash == *expected_hash) {
          const uint64_t sz = std::filesystem::file_size(final_path, ec);
          {
            std::lock_guard lock(mutex_);
            state_.status = "ready";
            state_.latest_version = release->version;
            state_.release_name = release->release_name;
            state_.release_notes = release->release_notes;
            state_.published_at = release->published_at;
            state_.release_url = release->html_url;
            state_.installer_name = release->installer_name;
            state_.sha256 = *expected_hash;
            state_.downloaded_bytes = sz;
            state_.total_bytes = sz;
            state_.progress_percent = 100;
            state_.error.clear();
            state_.checked_at = FormatUtcIsoNow();
            ready_installer_path_ = final_path;
            expected_sha256_ = *expected_hash;
          }
          Log("update.cached_ready");
          Notify();
          return;
        }
      } catch (...) {}
      std::filesystem::remove(final_path, ec);
    }

    {
      std::lock_guard lock(mutex_);
      state_.status = "downloading";
      state_.latest_version = release->version;
      state_.release_name = release->release_name;
      state_.release_notes = release->release_notes;
      state_.published_at = release->published_at;
      state_.release_url = release->html_url;
      state_.installer_name = release->installer_name;
      state_.sha256.clear();
      state_.downloaded_bytes = 0;
      state_.total_bytes = release->installer_size;
      state_.progress_percent = 0;
      state_.error.clear();
      state_.checked_at = FormatUtcIsoNow();
    }
    Log("update.download_started");
    Notify();

    HttpResult dl;
    try {
      dl = HttpGet(
          release->installer_url, ua, L"Accept: application/octet-stream\r\n",
          allow_loopback_http_, kMaxInstallerBytes, &part_path,
          shutdown_, handle_mutex_, active_session_,
          [this, fallback_total = release->installer_size](uint64_t done, uint64_t total) {
            const uint64_t effective_total = total > 0 ? total : fallback_total;
            int pct = 0;
            if (effective_total > 0) {
              pct = static_cast<int>(std::min<uint64_t>(99, (done * 100) / effective_total));
            }
            bool changed = false;
            {
              std::lock_guard lock(mutex_);
              if (state_.status == "downloading" &&
                  (pct != state_.progress_percent || done >= state_.downloaded_bytes + 512 * 1024)) {
                state_.downloaded_bytes = done;
                state_.total_bytes = effective_total;
                state_.progress_percent = pct;
                changed = true;
              }
            }
            if (changed) Notify();
          });
    } catch (...) {
      std::filesystem::remove(part_path, ec);
      throw;
    }

    if (shutdown_.load()) {
      std::filesystem::remove(part_path, ec);
      return;
    }
    if (dl.status_code != 200) {
      std::filesystem::remove(part_path, ec);
      SetError("下载安装包失败（HTTP " + std::to_string(dl.status_code) + "），请稍后重试。", manual);
      return;
    }
    if (dl.sha256_hex != *expected_hash) {
      std::filesystem::remove(part_path, ec);
      SetError("下载的安装包 SHA-256 完整性校验未通过，已自动删除，请重试。", manual);
      return;
    }
    if (!MoveFileExW(part_path.c_str(), final_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      std::filesystem::remove(part_path, ec);
      SetError("保存校验完成的安装包失败，请检查磁盘空间与目录权限。", manual);
      return;
    }

    // Remove older cached installers from updates/
    for (const auto& entry : std::filesystem::directory_iterator(updates_dir_, ec)) {
      if (entry.is_regular_file(ec) && entry.path() != final_path) {
        std::filesystem::remove(entry.path(), ec);
      }
    }

    {
      std::lock_guard lock(mutex_);
      state_.status = "ready";
      state_.sha256 = *expected_hash;
      state_.downloaded_bytes = dl.bytes;
      state_.total_bytes = dl.bytes;
      state_.progress_percent = 100;
      state_.error.clear();
      state_.checked_at = FormatUtcIsoNow();
      ready_installer_path_ = final_path;
      expected_sha256_ = *expected_hash;
    }
    Log("update.ready");
    Notify();
  } catch (const std::exception& ex) {
    if (!shutdown_.load()) SetError(ex.what(), manual);
  } catch (...) {
    if (!shutdown_.load()) SetError("检查或下载更新时发生未知错误。", manual);
  }
}

std::filesystem::path AppUpdater::LaunchReadyInstaller(bool dry_run) {
  std::filesystem::path path;
  std::string expected;
  {
    std::lock_guard lock(mutex_);
    if ((state_.status != "ready" && state_.status != "installing") ||
        ready_installer_path_.empty() || expected_sha256_.empty()) {
      throw std::runtime_error("当前没有已就绪且通过校验的更新安装包。");
    }
    if (state_.status == "installing") {
      throw std::runtime_error("安装程序已在运行中，请在弹出的安装向导中继续或取消。");
    }
    path = ready_installer_path_;
    expected = expected_sha256_;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) {
    throw std::runtime_error("缓存的更新安装包已被移除，请重新检查更新。");
  }
  // Re-verify SHA-256 right before execution (prevents TOCTOU tampering).
  const std::string actual = ComputeFileSha256Hex(path);
  if (actual != expected) {
    std::filesystem::remove(path, ec);
    SetError("启动前复核安装包 SHA-256 失败，文件可能已损坏，请重新检查更新。", true);
    throw std::runtime_error("启动前复核安装包 SHA-256 失败，文件可能已损坏。");
  }
  if (install_waiter_.joinable()) install_waiter_.join();
  HANDLE proc_handle = nullptr;
  if (!dry_run) {
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"open";
    sei.lpFile = path.c_str();
    sei.lpDirectory = updates_dir_.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
      const DWORD err = GetLastError();
      Log("update.launch_failed", static_cast<int>(err));
      throw std::runtime_error("无法启动安装程序，请检查安全软件拦截或稍后重试。");
    }
    proc_handle = sei.hProcess;
  }
  {
    std::lock_guard lock(mutex_);
    state_.status = "installing";
  }
  Log("update.installer_launched");
  Notify();
  if (proc_handle) {
    install_waiter_ = std::thread([this, proc_handle]() {
      HANDLE handles[2]{proc_handle, static_cast<HANDLE>(shutdown_event_)};
      const DWORD count = shutdown_event_ ? 2u : 1u;
      const DWORD waited = WaitForMultipleObjects(count, handles, FALSE, INFINITE);
      CloseHandle(proc_handle);
      if (waited == WAIT_OBJECT_0 && !shutdown_.load()) {
        // Installer exited while host is still alive (e.g. user cancelled wizard or uninstall confirmation).
        bool reverted = false;
        {
          std::lock_guard lock(mutex_);
          if (state_.status == "installing") {
            state_.status = "ready";
            reverted = true;
          }
        }
        if (reverted) {
          Log("update.installer_cancelled_or_closed");
          Notify();
        }
      }
    });
  }
  return path;
}

void AppUpdater::Shutdown() {
  if (shutdown_.exchange(true)) return;
  if (shutdown_event_) SetEvent(static_cast<HANDLE>(shutdown_event_));
  {
    std::lock_guard lock(handle_mutex_);
    if (active_session_) {
      WinHttpCloseHandle(static_cast<HINTERNET>(active_session_));
      active_session_ = nullptr;
    }
  }
  if (worker_.joinable()) worker_.join();
  if (install_waiter_.joinable()) install_waiter_.join();
  if (shutdown_event_) {
    CloseHandle(static_cast<HANDLE>(shutdown_event_));
    shutdown_event_ = nullptr;
  }
}

}  // namespace gamemate
