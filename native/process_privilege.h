#pragma once

#include <windows.h>
#include <sddl.h>
#include <optional>
#include <string>
#include <vector>

namespace gamemate {
enum class AccessStatus {
  Ok,
  PrivilegeMismatch,
  ProtectedProcess,
};

inline const char* AccessStatusName(AccessStatus status) {
  switch (status) {
    case AccessStatus::PrivilegeMismatch: return "privilege_mismatch";
    case AccessStatus::ProtectedProcess: return "protected_process";
    default: return "ok";
  }
}

inline AccessStatus ClassifyAccessDenied(bool host_elevated, std::optional<bool> target_elevated) {
  if (!host_elevated && target_elevated.value_or(false)) return AccessStatus::PrivilegeMismatch;
  return AccessStatus::ProtectedProcess;
}

inline std::optional<bool> IsProcessHandleElevated(HANDLE process) {
  if (!process) return std::nullopt;
  HANDLE token = nullptr;
  if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return std::nullopt;
  TOKEN_ELEVATION elevation{};
  DWORD size = 0;
  const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
  CloseHandle(token);
  if (!ok) return std::nullopt;
  return elevation.TokenIsElevated != 0;
}

inline bool IsCurrentProcessElevated() {
  static const bool elevated = IsProcessHandleElevated(GetCurrentProcess()).value_or(false);
  return elevated;
}

inline std::optional<bool> IsPidElevated(DWORD pid) {
  if (pid <= 4) return std::nullopt;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!process) return std::nullopt;
  const auto elevated = IsProcessHandleElevated(process);
  CloseHandle(process);
  return elevated;
}

// Builds a security descriptor for named shared-memory sections created by the host:
// - Protected DACL granting full access only to the current user SID, Administrators, and SYSTEM.
// - Medium Mandatory Label (NO_WRITE_UP) so an elevated host can still serve standard-privilege
//   (Medium Integrity) games while keeping Low Integrity / AppContainer / other users blocked.
class CrossIntegrityMappingSecurity {
 public:
  CrossIntegrityMappingSecurity() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return;
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    std::wstring user_sid;
    if (needed > 0) {
      std::vector<unsigned char> buffer(needed);
      if (GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed)) {
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
        LPWSTR sid_text = nullptr;
        if (user->User.Sid && ConvertSidToStringSidW(user->User.Sid, &sid_text)) {
          user_sid = sid_text;
          LocalFree(sid_text);
        }
      }
    }
    CloseHandle(token);
    if (user_sid.empty()) return;
    const std::wstring sddl = L"D:P(A;;GA;;;" + user_sid + L")(A;;GA;;;BA)(A;;GA;;;SY)S:(ML;;NW;;;ME)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr) && sd) {
      sd_ = sd;
      attributes_.nLength = sizeof(attributes_);
      attributes_.lpSecurityDescriptor = sd_;
      attributes_.bInheritHandle = FALSE;
    }
  }
  CrossIntegrityMappingSecurity(const CrossIntegrityMappingSecurity&) = delete;
  CrossIntegrityMappingSecurity& operator=(const CrossIntegrityMappingSecurity&) = delete;
  ~CrossIntegrityMappingSecurity() {
    if (sd_) LocalFree(sd_);
  }
  SECURITY_ATTRIBUTES* get() { return sd_ ? &attributes_ : nullptr; }

 private:
  PSECURITY_DESCRIPTOR sd_ = nullptr;
  SECURITY_ATTRIBUTES attributes_{};
};
}  // namespace gamemate
