#pragma once

#include <windows.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include "json_mini.h"

namespace gamemate {

struct VulkanCleanupResult {
  bool registry_removed = false;
  bool owned_file_removed = false;
  int files_cleaned = 0;
  int entries_removed = 0;
};

namespace detail {
inline std::wstring NormalizePathForCompare(const std::filesystem::path& path) {
  std::error_code ec;
  std::filesystem::path norm = std::filesystem::weakly_canonical(path, ec);
  std::wstring s = (ec ? path.lexically_normal() : norm).wstring();
  for (auto& ch : s) ch = static_cast<wchar_t>(towlower(ch));
  return s;
}

inline std::string ReadUtf8File(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) return {};
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

inline bool WriteUtf8FileAtomic(const std::filesystem::path& path, const std::string& content) {
  const auto temp = path.wstring() + L".xingamemate-cleanup";
  {
    std::ofstream output(temp, std::ios::binary | std::ios::trunc);
    if (!output || !(output << content)) {
      DeleteFileW(temp.c_str());
      return false;
    }
  }
  if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  return true;
}

// Strips only `xin_gamemate_owned: true` entries from a Vulkan LoaderSettings JSON file.
// Returns {modified, removed_count, remaining_count}. Never corrupts invalid JSON or other tools' entries.
struct StripStats {
  bool valid = false;
  bool modified = false;
  int removed = 0;
  int remaining = 0;
};

inline StripStats StripOwnedVulkanSettingsFile(const std::filesystem::path& file, bool delete_if_empty) {
  StripStats stats;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(file, ec)) return stats;
  const std::string text = ReadUtf8File(file);
  if (text.empty()) return stats;
  auto parsed = json::Parse(text);
  if (!parsed || !parsed->IsObject()) return stats;
  auto* obj = std::get_if<json::Object>(&parsed->data);
  if (!obj) return stats;
  stats.valid = true;

  auto it = obj->find("settings_array");
  if (it != obj->end() && it->second.IsArray()) {
    const auto& arr = *it->second.AsArray();
    json::Array kept;
    kept.reserve(arr.size());
    for (const auto& item : arr) {
      const auto* owned = item.Get("xin_gamemate_owned");
      if (owned && owned->AsBool(false)) {
        ++stats.removed;
      } else {
        kept.push_back(item);
      }
    }
    stats.remaining = static_cast<int>(kept.size());
    if (stats.removed > 0) {
      if (delete_if_empty && kept.empty()) {
        std::filesystem::remove(file, ec);
        stats.modified = true;
      } else {
        it->second = json::Value(std::move(kept));
        stats.modified = WriteUtf8FileAtomic(file, json::Dump(*parsed));
      }
    }
    return stats;
  }

  auto single = obj->find("settings");
  if (single != obj->end() && single->second.IsObject()) {
    const auto* owned = single->second.Get("xin_gamemate_owned");
    if (owned && owned->AsBool(false)) {
      stats.removed = 1;
      stats.remaining = 0;
      if (delete_if_empty) {
        std::filesystem::remove(file, ec);
        stats.modified = true;
      } else {
        obj->erase(single);
        (*obj)["settings_array"] = json::Value(json::Array{});
        stats.modified = WriteUtf8FileAtomic(file, json::Dump(*parsed));
      }
    } else {
      stats.remaining = 1;
    }
  }
  return stats;
}
}  // namespace detail

// Cleans up Xin GameMate's Vulkan LoaderSettings entries during uninstall.
// - Never modifies or deletes other applications' Vulkan layer settings.
// - Always removes dangling HKCU LoaderSettings values pointing to Xin GameMate's own vulkan/ file.
// - When purge_data is false, keeps programs.json and loader-settings-before-integration.json for reinstall recovery.
// - When touch_registry is false (isolated tests), only operates inside data_dir/vulkan/.
inline VulkanCleanupResult CleanupVulkanForUninstall(
    const std::filesystem::path& data_dir,
    bool purge_data,
    bool touch_registry = true) {
  VulkanCleanupResult result;
  const auto root = data_dir / L"vulkan";
  const auto owned_file = root / L"vk_loader_settings.json";
  const auto owned_norm = detail::NormalizePathForCompare(owned_file);
  const auto root_norm = detail::NormalizePathForCompare(root);

  bool handled_owned_file = false;
  if (touch_registry) {
    constexpr wchar_t kRegistry[] = L"SOFTWARE\\Khronos\\Vulkan\\LoaderSettings";
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegistry, 0, KEY_READ | KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
      std::vector<std::wstring> value_names;
      for (DWORD i = 0;; ++i) {
        wchar_t name[32768]{};
        DWORD length = static_cast<DWORD>(std::size(name));
        const auto code = RegEnumValueW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (code == ERROR_NO_MORE_ITEMS) break;
        if (code != ERROR_SUCCESS) break;
        value_names.emplace_back(name, length);
      }
      for (const auto& name : value_names) {
        const std::filesystem::path candidate(name);
        if (_wcsicmp(candidate.filename().c_str(), L"vk_loader_settings.json") != 0) continue;
        const auto candidate_norm = detail::NormalizePathForCompare(candidate);
        const bool is_owned = (candidate_norm == owned_norm) ||
                              (!root_norm.empty() && candidate_norm.starts_with(root_norm + L"\\"));
        if (is_owned) {
          handled_owned_file = true;
          const auto stats = detail::StripOwnedVulkanSettingsFile(candidate, true);
          if (stats.modified) ++result.files_cleaned;
          result.entries_removed += stats.removed;
          std::error_code ec;
          const bool gone = !std::filesystem::exists(candidate, ec);
          if (gone) result.owned_file_removed = true;
          if (gone || purge_data || stats.remaining == 0) {
            if (RegDeleteValueW(key, name.c_str()) == ERROR_SUCCESS) result.registry_removed = true;
            if (purge_data && !gone) {
              std::filesystem::remove(candidate, ec);
              result.owned_file_removed = !std::filesystem::exists(candidate, ec);
            }
          }
        } else {
          // External user/third-party vk_loader_settings.json: strip ONLY xin_gamemate_owned blocks,
          // NEVER delete the external file or its HKCU registry registration.
          const auto stats = detail::StripOwnedVulkanSettingsFile(candidate, false);
          if (stats.modified) ++result.files_cleaned;
          result.entries_removed += stats.removed;
        }
      }
      RegCloseKey(key);
    }
  }

  if (!handled_owned_file) {
    const auto stats = detail::StripOwnedVulkanSettingsFile(owned_file, true);
    if (stats.modified) ++result.files_cleaned;
    result.entries_removed += stats.removed;
    std::error_code ec;
    if (!std::filesystem::exists(owned_file, ec)) result.owned_file_removed = stats.modified;
    if (purge_data && std::filesystem::exists(owned_file, ec)) {
      std::filesystem::remove(owned_file, ec);
      result.owned_file_removed = !std::filesystem::exists(owned_file, ec);
    }
  }

  if (purge_data) {
    std::error_code ec;
    std::filesystem::remove(root / L"programs.json", ec);
    std::filesystem::remove(root / L"loader-settings-before-integration.json", ec);
    std::filesystem::remove(root, ec);
  }
  return result;
}

}  // namespace gamemate
