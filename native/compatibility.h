#pragma once

#include <windows.h>
#include <cstdio>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace gamemate {
inline constexpr char kCompatibilityDataKey[] = "compatibility.status";

struct CompatibilityRecord {
  std::string status = "unverified";  // "unverified" | "verified" | "unsupported"
  int api = 0;                        // 9=D3D9, 11=DX11, 12=DX12, 20=OpenGL, 100=Vulkan
  std::string arch;                   // "x64" | "x86" | "unsupported" | ""
  bool elevated = false;
  std::string reason_code;            // "" | "unsupported_arch" | "unsupported_vulkan_x86" | "protected_process"
  std::string app_version;
  std::string observed_at;            // "YYYY-MM-DD"
};

struct ResolvedCompatibility {
  std::string status = "unverified";
  std::string reason;
  std::string conditions;
};

enum class CompatibilityObservationKind {
  Presented,
  DeterministicUnsupported,
};

struct CompatibilityObservation {
  CompatibilityObservationKind kind = CompatibilityObservationKind::Presented;
  int api = 0;
  std::string arch;
  bool elevated = false;
  std::string reason_code;
  std::string observed_at;  // optional override for tests; defaults to local YYYY-MM-DD
};

inline std::string TodayLocalDate() {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  char buf[16]{};
  std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u",
                static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth), static_cast<unsigned>(st.wDay));
  return buf;
}

inline bool ParseSemverCore(std::string_view text, int& major, int& minor, int& patch) {
  major = minor = patch = 0;
  if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1);
  if (const auto dash = text.find_first_of("-+"); dash != text.npos) text = text.substr(0, dash);
  if (text.empty()) return false;
  int parts[3]{0, 0, 0};
  int count = 0;
  size_t pos = 0;
  while (pos <= text.size() && count < 3) {
    const auto dot = text.find('.', pos);
    const auto slice = dot == text.npos ? text.substr(pos) : text.substr(pos, dot - pos);
    if (slice.empty() || slice.find_first_not_of("0123456789") != slice.npos) return false;
    int val = 0;
    for (char c : slice) val = val * 10 + (c - '0');
    parts[count++] = val;
    if (dot == text.npos) break;
    pos = dot + 1;
  }
  major = parts[0];
  minor = parts[1];
  patch = parts[2];
  return count > 0;
}

inline int CompareSemverCore(std::string_view a, std::string_view b) {
  int am = 0, an = 0, ap = 0, bm = 0, bn = 0, bp = 0;
  if (!ParseSemverCore(a, am, an, ap) || !ParseSemverCore(b, bm, bn, bp)) return 0;
  if (am != bm) return am < bm ? -1 : 1;
  if (an != bn) return an < bn ? -1 : 1;
  if (ap != bp) return ap < bp ? -1 : 1;
  return 0;
}

inline std::string GraphicsApiDisplayName(int api) {
  switch (api) {
    case 9: return "DirectX 9";
    case 11: return "DirectX 11";
    case 12: return "DirectX 12";
    case 20: return "OpenGL";
    case 100: return "Vulkan";
    default: return "";
  }
}

inline bool IsDeterministicUnsupportedCode(std::string_view code) {
  return code == "unsupported_arch" || code == "unsupported_vulkan_x86" || code == "protected_process";
}

inline std::string SerializeCompatibilityRecord(const CompatibilityRecord& rec) {
  std::ostringstream out;
  out << "version=1\n"
      << "status=" << rec.status << "\n"
      << "api=" << rec.api << "\n"
      << "arch=" << rec.arch << "\n"
      << "elevated=" << (rec.elevated ? 1 : 0) << "\n"
      << "reason=" << rec.reason_code << "\n"
      << "app_version=" << rec.app_version << "\n"
      << "observed_at=" << rec.observed_at << "\n";
  return out.str();
}

inline std::optional<CompatibilityRecord> ParseCompatibilityRecord(std::string_view raw) {
  if (raw.empty()) return std::nullopt;
  CompatibilityRecord rec;
  bool has_status = false;
  size_t pos = 0;
  while (pos < raw.size()) {
    auto nl = raw.find('\n', pos);
    if (nl == raw.npos) nl = raw.size();
    auto line = raw.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    pos = nl + 1;
    const auto eq = line.find('=');
    if (eq == line.npos) continue;
    const auto k = line.substr(0, eq);
    const auto v = line.substr(eq + 1);
    if (k == "status") {
      if (v != "unverified" && v != "verified" && v != "unsupported") return std::nullopt;
      rec.status = std::string(v);
      has_status = true;
    } else if (k == "api") {
      try { rec.api = std::stoi(std::string(v)); } catch (...) { rec.api = 0; }
    } else if (k == "arch") {
      rec.arch = std::string(v);
    } else if (k == "elevated") {
      rec.elevated = v == "1" || v == "true";
    } else if (k == "reason") {
      rec.reason_code = std::string(v);
    } else if (k == "app_version") {
      rec.app_version = std::string(v);
    } else if (k == "observed_at") {
      rec.observed_at = std::string(v);
    }
  }
  if (!has_status) return std::nullopt;
  return rec;
}

inline ResolvedCompatibility ResolveCompatibility(const std::optional<std::string>& raw, std::string_view current_app_version) {
  const auto parsed = raw ? ParseCompatibilityRecord(*raw) : std::nullopt;
  if (!parsed || parsed->status == "unverified") {
    return {
        "unverified",
        "进入游戏后自动验证兼容情况。",
        "",
    };
  }
  if (parsed->status == "verified") {
    std::string cond = "已观测：";
    const auto api_name = GraphicsApiDisplayName(parsed->api);
    bool first = true;
    auto append = [&](const std::string& part) {
      if (part.empty()) return;
      if (!first) cond += " / ";
      cond += part;
      first = false;
    };
    append(api_name);
    append(parsed->arch);
    append(parsed->elevated ? "管理员模式" : "普通权限");
    if (!parsed->app_version.empty()) append("Xin GameMate v" + parsed->app_version);
    if (!parsed->observed_at.empty()) cond += "（" + parsed->observed_at + "）";
    return {
        "verified",
        "已在本机实际游玩中成功呈现游戏内伴侣。",
        cond,
    };
  }

  // status == "unsupported": auto-reset back to unverified when Xin GameMate upgrades to a newer version.
  if (!parsed->app_version.empty() && CompareSemverCore(current_app_version, parsed->app_version) > 0) {
    return {
        "unverified",
        "伴侣已升级至新版本，旧版本的「不支持」结论已重置，进入游戏后将重新验证。",
        "旧结论记录于 Xin GameMate v" + parsed->app_version + "，当前版本 v" + std::string(current_app_version) + " 待重新观测。",
    };
  }

  std::string reason = "本机已观测到当前游戏无法建立游戏内悬浮覆盖。";
  if (parsed->reason_code == "unsupported_arch") {
    reason = "当前游戏程序架构不在本软件支持的 Windows x64 / x86 范围内，无法建立游戏内悬浮覆盖。";
  } else if (parsed->reason_code == "unsupported_vulkan_x86") {
    reason = "检测到 32 位 Vulkan 游戏，当前版本暂不支持 32 位 Vulkan 覆盖。";
  } else if (parsed->reason_code == "protected_process") {
    reason = "当前游戏进程受系统或反作弊保护拒绝外部模块接入，本软件不绕过保护机制，暂无法提供游戏内悬浮。";
  }

  std::string cond = "观测于 Xin GameMate v" + (parsed->app_version.empty() ? std::string(current_app_version) : parsed->app_version);
  if (!parsed->arch.empty() && parsed->arch != "unsupported") cond += " / " + parsed->arch;
  if (!parsed->observed_at.empty()) cond += "（" + parsed->observed_at + "）";
  cond += "，伴侣升级后将自动重新验证。";
  return {"unsupported", reason, cond};
}

inline std::optional<std::string> MergeCompatibilityObservation(
    const std::optional<std::string>& existing_raw,
    const CompatibilityObservation& obs,
    std::string_view current_app_version) {
  const auto existing = existing_raw ? ParseCompatibilityRecord(*existing_raw) : std::nullopt;
  const std::string date = obs.observed_at.empty() ? TodayLocalDate() : obs.observed_at;
  CompatibilityRecord next;
  next.app_version = std::string(current_app_version);
  next.observed_at = date;

  if (obs.kind == CompatibilityObservationKind::Presented) {
    if (obs.api <= 0) return std::nullopt;
    next.status = "verified";
    next.api = obs.api;
    next.arch = obs.arch;
    next.elevated = obs.elevated;
    next.reason_code.clear();
    if (existing && existing->status == next.status && existing->api == next.api &&
        existing->arch == next.arch && existing->elevated == next.elevated &&
        existing->app_version == next.app_version && existing->observed_at == next.observed_at) {
      return std::nullopt;
    }
    return SerializeCompatibilityRecord(next);
  }

  if (!IsDeterministicUnsupportedCode(obs.reason_code)) return std::nullopt;
  next.status = "unsupported";
  next.api = 0;
  next.arch = obs.arch;
  next.elevated = obs.elevated;
  next.reason_code = obs.reason_code;
  if (existing && existing->status == next.status && existing->reason_code == next.reason_code &&
      existing->arch == next.arch && existing->app_version == next.app_version &&
      existing->observed_at == next.observed_at) {
    return std::nullopt;
  }
  return SerializeCompatibilityRecord(next);
}
}  // namespace gamemate
