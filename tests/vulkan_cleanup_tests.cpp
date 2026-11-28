#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include "vulkan_cleanup.h"

namespace {
int checked = 0;
int failed = 0;
void Check(bool ok, const char* name) {
  ++checked;
  if (!ok) { ++failed; std::cerr << "FAIL: " << name << '\n'; }
}

std::string ReadAll(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void WriteAll(const std::filesystem::path& path, const std::string& content) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << content;
}

struct ScopedHkcuRedirect {
  HKEY original = nullptr;
  HKEY redirected = nullptr;
  std::wstring subkey;
  ScopedHkcuRedirect() {
    subkey = L"Software\\XinGameMate\\IsolatedTests\\VulkanCleanup." +
             std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"", 0, KEY_READ | KEY_WRITE, &original) == ERROR_SUCCESS &&
        RegCreateKeyExW(original, subkey.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &redirected, nullptr) == ERROR_SUCCESS) {
      RegOverridePredefKey(HKEY_CURRENT_USER, redirected);
    }
  }
  ~ScopedHkcuRedirect() {
    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    if (redirected) RegCloseKey(redirected);
    if (original) {
      RegDeleteTreeW(original, subkey.c_str());
      RegCloseKey(original);
    }
  }
};

void RegisterLoaderSetting(const std::filesystem::path& file) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"SOFTWARE\\Khronos\\Vulkan\\LoaderSettings",
                      0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    DWORD zero = 0;
    RegSetValueExW(key, file.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&zero), sizeof(zero));
    RegCloseKey(key);
  }
}

bool HasLoaderSetting(const std::filesystem::path& file) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"SOFTWARE\\Khronos\\Vulkan\\LoaderSettings",
                    0, KEY_READ, &key) != ERROR_SUCCESS) return false;
  DWORD type = 0;
  const bool found = RegQueryValueExW(key, file.c_str(), nullptr, &type, nullptr, nullptr) == ERROR_SUCCESS;
  RegCloseKey(key);
  return found;
}
}  // namespace

int main() {
  wchar_t temp[32768]{};
  GetTempPathW(static_cast<DWORD>(std::size(temp)), temp);
  const auto base = std::filesystem::path(temp) /
                    (L"XinGameMate.VulkanCleanupTest." + std::to_wstring(GetCurrentProcessId()));
  std::error_code ec;
  std::filesystem::remove_all(base, ec);

  {
    // Case 1: Owned vk_loader_settings.json + preserve data uninstall
    ScopedHkcuRedirect hkcu;
    const auto data = base / L"case1";
    const auto owned = data / L"vulkan" / L"vk_loader_settings.json";
    const auto programs = data / L"vulkan" / L"programs.json";
    WriteAll(owned, R"({"file_format_version":"1.0.0","settings_array":[{"app_keys":["C:\\Games\\BG3\\bg3.exe"],"xin_gamemate_owned":true,"layers":[{"name":"VK_LAYER_XinGameMate_overlay","control":"on"}]}]})");
    WriteAll(programs, R"({"entry-1":["C:\\Games\\BG3\\bg3.exe"]})");
    RegisterLoaderSetting(owned);

    const auto res = gamemate::CleanupVulkanForUninstall(data, /*purge_data=*/false, /*touch_registry=*/true);
    Check(res.registry_removed, "case1 removes dangling HKCU registry entry for owned file");
    Check(res.owned_file_removed, "case1 deletes empty owned vk_loader_settings.json");
    Check(res.entries_removed == 1, "case1 counts 1 removed owned entry");
    Check(!HasLoaderSetting(owned), "case1 HKCU registry value is gone");
    Check(!std::filesystem::exists(owned), "case1 owned json file is deleted");
    Check(std::filesystem::exists(programs), "case1 preserves programs.json for reinstall recovery");
  }

  {
    // Case 2: External third-party vk_loader_settings.json with merged xin_gamemate_owned block
    ScopedHkcuRedirect hkcu;
    const auto data = base / L"case2-data";
    const auto ext = base / L"case2-external" / L"vk_loader_settings.json";
    WriteAll(ext, R"({"file_format_version":"1.0.0","settings_array":[{"app_keys":["C:\\Games\\A\\a.exe"],"xin_gamemate_owned":true,"layers":[{"name":"VK_LAYER_XinGameMate_overlay","control":"on"}]},{"app_keys":["C:\\Games\\Other\\b.exe"],"layers":[{"name":"VK_LAYER_other_tool","control":"on"}]},{"stderr_log":["warn"],"layers":[{"name":"VK_LAYER_global","control":"off"}]}]})");
    RegisterLoaderSetting(ext);

    const auto res = gamemate::CleanupVulkanForUninstall(data, /*purge_data=*/true, /*touch_registry=*/true);
    Check(!res.registry_removed, "case2 never deletes external HKCU registration");
    Check(res.files_cleaned == 1 && res.entries_removed == 1, "case2 strips only xin_gamemate_owned block");
    Check(HasLoaderSetting(ext), "case2 keeps external HKCU registration intact");
    Check(std::filesystem::exists(ext), "case2 keeps external file intact");
    const auto after = gamemate::json::Parse(ReadAll(ext));
    Check(after.has_value() && after->Get("settings_array") && after->Get("settings_array")->AsArray()->size() == 2,
          "case2 retains both third-party settings blocks verbatim");
    Check(ReadAll(ext).find("VK_LAYER_XinGameMate_overlay") == std::string::npos,
          "case2 removes XinGameMate layer reference completely");
    Check(ReadAll(ext).find("VK_LAYER_other_tool") != std::string::npos,
          "case2 preserves third-party tool layer");
  }

  {
    // Case 3: Purge data uninstall removes owned file, registry value, and programs.json/backup
    ScopedHkcuRedirect hkcu;
    const auto data = base / L"case3";
    const auto owned = data / L"vulkan" / L"vk_loader_settings.json";
    const auto programs = data / L"vulkan" / L"programs.json";
    const auto backup = data / L"vulkan" / L"loader-settings-before-integration.json";
    WriteAll(owned, R"({"file_format_version":"1.0.0","settings_array":[{"app_keys":["C:\\Games\\BG3\\bg3.exe"],"xin_gamemate_owned":true,"layers":[]}]})");
    WriteAll(programs, R"({"entry-1":["C:\\Games\\BG3\\bg3.exe"]})");
    WriteAll(backup, R"({"file_format_version":"1.0.0","settings_array":[]})");
    RegisterLoaderSetting(owned);

    const auto res = gamemate::CleanupVulkanForUninstall(data, /*purge_data=*/true, /*touch_registry=*/true);
    Check(res.registry_removed && res.owned_file_removed, "case3 cleans registry and owned json on purge");
    Check(!std::filesystem::exists(programs) && !std::filesystem::exists(backup), "case3 removes programs.json and backup on purge");
  }

  {
    // Case 4: Malformed external JSON is never overwritten or corrupted
    ScopedHkcuRedirect hkcu;
    const auto data = base / L"case4-data";
    const auto broken = base / L"case4-external" / L"vk_loader_settings.json";
    WriteAll(broken, "{broken json");
    RegisterLoaderSetting(broken);

    const auto res = gamemate::CleanupVulkanForUninstall(data, /*purge_data=*/false, /*touch_registry=*/true);
    Check(res.files_cleaned == 0 && res.entries_removed == 0, "case4 safely skips malformed external JSON");
    Check(ReadAll(broken) == "{broken json", "case4 leaves malformed external JSON untouched");
    Check(HasLoaderSetting(broken), "case4 leaves external registry entry untouched");
  }

  {
    // Case 5: touch_registry=false cleans isolated data_dir without touching HKCU
    ScopedHkcuRedirect hkcu;
    const auto data = base / L"case5";
    const auto owned = data / L"vulkan" / L"vk_loader_settings.json";
    WriteAll(owned, R"({"file_format_version":"1.0.0","settings_array":[{"app_keys":["C:\\Games\\BG3\\bg3.exe"],"xin_gamemate_owned":true,"layers":[]},{"app_keys":["C:\\Other\\x.exe"],"layers":[{"name":"VK_LAYER_keep"}]}]})");
    RegisterLoaderSetting(owned);

    const auto res = gamemate::CleanupVulkanForUninstall(data, /*purge_data=*/false, /*touch_registry=*/false);
    Check(!res.registry_removed && HasLoaderSetting(owned), "case5 touch_registry=false never touches HKCU");
    Check(res.files_cleaned == 1 && res.entries_removed == 1, "case5 still strips owned entry from isolated file");
    Check(ReadAll(owned).find("VK_LAYER_keep") != std::string::npos, "case5 preserves non-owned entry in isolated file");
  }

  std::filesystem::remove_all(base, ec);
  std::cout << checked << " vulkan cleanup checks, " << failed << " failures\n";
  return failed ? 1 : 0;
}
