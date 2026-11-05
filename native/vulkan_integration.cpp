#include "vulkan_integration.h"
#include "game_library.h"
#include "game_sessions.h"
#include "runtime.h"
#include "include/cef_parser.h"
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

namespace gamemate {
namespace {
constexpr char kLayer[] = "VK_LAYER_XinGameMate_overlay";
constexpr wchar_t kRegistry[] = L"SOFTWARE\\Khronos\\Vulkan\\LoaderSettings";
struct ConfigurationError : std::runtime_error {
  int code;
  ConfigurationError(const char* message, int value) : std::runtime_error(std::string(message) + "（Windows " + std::to_string(value) + "）"), code(value) {}
};
std::string ReadFile(const std::filesystem::path& path) {
  if (!std::filesystem::exists(path)) return {};
  std::ifstream input(path, std::ios::binary); if (!input) throw std::runtime_error("无法读取现有 Vulkan 加载配置；其他覆盖层配置未更改。");
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void WriteFile(const std::filesystem::path& path, const std::string& value, const std::string& expected) {
  if (value == expected) return;
  std::filesystem::create_directories(path.parent_path());
  // Atomic replacement, with a direct content conflict check. Never replace
  // another configurator's newer document with an old snapshot or backup.
  const auto temporary = path.wstring() + L".xingamemate-new";
  try {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc); if (!output || !(output << value)) throw std::runtime_error("无法写入 Vulkan 加载配置。请检查该配置文件的写入权限。");
    output.close();
    if (ReadFile(path) != expected) throw std::runtime_error("Vulkan 加载配置已被其他软件更新，请稍后重试；未覆盖它的更改。");
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) throw ConfigurationError("无法替换 Vulkan 加载配置。其他覆盖层配置保持原状。", GetLastError());
  } catch (...) { DeleteFileW(temporary.c_str()); throw; }
}
std::string Json(CefRefPtr<CefDictionaryValue> dictionary) { auto value = CefValue::Create(); value->SetDictionary(dictionary); return CefWriteJSON(value, JSON_WRITER_PRETTY_PRINT).ToString(); }
CefRefPtr<CefDictionaryValue> Parse(const std::string& text) {
  if (text.empty()) return CefDictionaryValue::Create();
  const auto value = CefParseJSON(text, JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY) throw std::runtime_error("现有 Vulkan 配置不是有效 JSON，未修改；请先修复原配置。");
  return value->GetDictionary();
}
std::vector<std::filesystem::path> RegistryFiles(HKEY parent) {
  HKEY key = nullptr; const auto opened = RegOpenKeyExW(parent, kRegistry, 0, KEY_READ, &key);
  if (opened == ERROR_FILE_NOT_FOUND) return {};
  if (opened != ERROR_SUCCESS) throw ConfigurationError("无法读取 Vulkan 加载配置注册项；未更改已有配置。", opened);
  std::vector<std::filesystem::path> result;
  for (DWORD i = 0;; ++i) {
    wchar_t name[32768]{}; DWORD length = static_cast<DWORD>(std::size(name));
    const auto code = RegEnumValueW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr);
    if (code == ERROR_NO_MORE_ITEMS) break;
    if (code != ERROR_SUCCESS) { RegCloseKey(key); throw ConfigurationError("无法枚举 Vulkan 加载配置，未覆盖原注册项。", code); }
    const std::filesystem::path path(std::wstring(name, length));
    if (path.filename() == L"vk_loader_settings.json" && std::filesystem::is_regular_file(path)) result.push_back(path);
  }
  RegCloseKey(key); return result;
}
std::wstring ProgramPath(const std::filesystem::path& input) {
  wchar_t path[32768]{};
  if (GetLongPathNameW(input.c_str(), path, static_cast<DWORD>(std::size(path)))) return path;
  return input.wstring();
}
bool Allowed(const GameEntry& entry, const std::filesystem::path& path, const std::vector<ProcessBinding>& bindings) {
  if (!path.is_absolute() || _wcsicmp(path.extension().c_str(), L".exe") || !std::filesystem::is_regular_file(path) || IsPlatformProgram(path)) return false;
  const auto canonical = CanonicalProgramPath(path);
  if (entry.source == "steam" && entry.identity.starts_with("steam:")) {
    auto directory = entry.identity.substr(6); if (!directory.ends_with('\\')) directory += '\\';
    return canonical.starts_with(directory);
  }
  if (canonical == CanonicalProgramPath(ResolveLaunchProgram(entry))) return true;
  for (const auto& binding : bindings) if (binding.game_id == entry.id && binding.executable == canonical) return true;
  return false;
}
CefRefPtr<CefListValue> Settings(CefRefPtr<CefDictionaryValue> document) {
  if (document->HasKey("settings_array")) {
    if (document->GetType("settings_array") != VTYPE_LIST) throw std::runtime_error("Vulkan settings_array 格式无效，未改动原配置。");
    return document->GetList("settings_array")->Copy();
  }
  auto result = CefListValue::Create();
  if (document->HasKey("settings")) {
    if (document->GetType("settings") != VTYPE_DICTIONARY) throw std::runtime_error("Vulkan settings 格式无效，未改动原配置。");
    result->SetDictionary(0, document->GetDictionary("settings")->Copy(false));
  }
  return result;
}
bool Matches(CefRefPtr<CefDictionaryValue> settings, const std::string& path) {
  const auto keys = settings->GetList("app_keys"); if (!keys) return false;
  for (size_t i = 0; i < keys->GetSize(); ++i) if (keys->GetType(i) == VTYPE_STRING && keys->GetString(i) == path) return true;
  return false;
}
}
VulkanIntegration::VulkanIntegration(std::shared_ptr<GameLibrary> library, std::shared_ptr<GameSessions> sessions, std::filesystem::path data, bool test_mode)
    : library_(std::move(library)), sessions_(std::move(sessions)), root_(std::move(data) / L"vulkan"), test_mode_(test_mode) {}
std::string VulkanIntegration::error() { std::lock_guard lock(status_); return error_; }
void VulkanIntegration::Refresh() {
  std::lock_guard refresh(refresh_);
  const auto fail = [this](const std::string& message, int code) { std::lock_guard lock(status_); if (error_ != message) Log("vulkan.configuration_failed", code); error_ = message; };
  try {
    wchar_t executable[32768]{}; GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    const auto manifest = std::filesystem::path(executable).parent_path() / L"XinGameMate.Vulkan.json";
    if (!std::filesystem::is_regular_file(manifest)) throw std::runtime_error("Vulkan Layer 描述文件缺失，请恢复程序文件或重新构建。");
    const auto metadata = root_ / L"programs.json"; const auto prior_programs = ReadFile(metadata); auto saved = Parse(prior_programs);
    auto programs = CefDictionaryValue::Create(); const auto entries = library_->List(); const auto bindings = library_->ProcessBindings();
    for (const auto& entry : entries) {
      std::set<std::string> paths;
      const auto previous = saved->GetList(entry.id);
      if (previous) for (size_t i = 0; i < previous->GetSize(); ++i) {
        const auto text = previous->GetString(i); if (Allowed(entry, text.ToWString(), bindings)) paths.insert(text.ToString());
      }
      // Steam installations are not an executable whitelist. Learn the actual
      // uniquely recognized game, not every helper/launcher EXE in its directory.
      if (const auto target = sessions_->TargetFor(entry.id); target && target->graphical && !target->launcher && Allowed(entry, target->executable, bindings)) {
        paths.insert(CefString(target->executable.wstring()).ToString()); paths.insert(CefString(ProgramPath(target->executable)).ToString());
      }
      for (const auto& binding : bindings) if (binding.game_id == entry.id) {
        const auto path = CefString(binding.executable).ToWString(); if (Allowed(entry, path, bindings)) paths.insert(CefString(ProgramPath(path)).ToString());
      }
      auto list = CefListValue::Create(); for (const auto& path : paths) list->SetString(list->GetSize(), path); programs->SetList(entry.id, list);
    }
    const auto current_programs = Json(programs);
    std::filesystem::path file = root_ / L"vk_loader_settings.json";
    bool register_owned = false;
    if (!test_mode_) {
      auto user = RegistryFiles(HKEY_CURRENT_USER);
      if (user.size() > 1) throw std::runtime_error("存在多份 Vulkan 用户加载配置，请先在原配置工具中保留一份；DX11／DX12 功能不受影响。");
      if (!user.empty()) file = user.front();
      else {
        const auto machine = RegistryFiles(HKEY_LOCAL_MACHINE);
        if (!machine.empty()) throw std::runtime_error("检测到系统级 Vulkan 加载配置，需要先将其转为可维护的用户配置；未覆盖系统配置，DX11／DX12 功能不受影响。");
        register_owned = true;
      }
    }
    std::error_code clock_error; const auto written = std::filesystem::last_write_time(file, clock_error);
    if (last_programs_ == current_programs && last_file_ == file && !clock_error && written == last_write_) { std::lock_guard lock(status_); error_.clear(); return; }
    const auto original = ReadFile(file); auto document = Parse(original); auto existing = Settings(document);
    if (document->HasKey("file_format_version") && document->GetString("file_format_version") != "1.0.0")
      throw std::runtime_error("现有 Vulkan LoaderSettings 版本尚未支持安全合并，未降级或覆盖原配置。");
    auto clean = CefListValue::Create();
    for (size_t i = 0; i < existing->GetSize(); ++i) {
      if (existing->GetType(i) != VTYPE_DICTIONARY) throw std::runtime_error("Vulkan 配置条目格式无效，未改动原配置。");
      const auto item = existing->GetDictionary(i);
      if (!item->GetBool("xin_gamemate_owned")) clean->SetDictionary(clean->GetSize(), item->Copy(false));
    }
    auto merged = CefListValue::Create();
    for (const auto& entry : entries) {
      const auto paths = programs->GetList(entry.id);
      for (size_t p = 0; p < paths->GetSize(); ++p) {
        const auto path = paths->GetString(p).ToString(); auto base = CefDictionaryValue::Create();
        for (size_t i = 0; i < clean->GetSize(); ++i) { const auto item = clean->GetDictionary(i); if (!item->HasKey("app_keys")) { base = item->Copy(false); break; } }
        for (size_t i = 0; i < clean->GetSize(); ++i) { const auto item = clean->GetDictionary(i); if (Matches(item, path)) { base = item->Copy(false); break; } }
        auto keys = CefListValue::Create(); keys->SetString(0, path); base->SetList("app_keys", keys); base->SetBool("xin_gamemate_owned", true); base->SetString("xin_gamemate_entry", entry.id);
        auto layers = CefListValue::Create(); auto ours = CefDictionaryValue::Create(); ours->SetString("name", kLayer); ours->SetString("path", manifest.wstring()); ours->SetString("control", "on"); ours->SetBool("treat_as_implicit_manifest", false); layers->SetDictionary(0, ours);
        if (base->HasKey("layers") && base->GetType("layers") != VTYPE_LIST) throw std::runtime_error("现有 Vulkan Layer 列表格式无效，未改动原配置。");
        const auto original_layers = base->GetList("layers");
        if (original_layers) for (size_t i = 0; i < original_layers->GetSize(); ++i) layers->SetValue(layers->GetSize(), original_layers->GetValue(i)->Copy());
        else { auto normal = CefDictionaryValue::Create(); normal->SetString("control", "unordered_layer_location"); layers->SetDictionary(1, normal); }
        base->SetList("layers", layers); merged->SetDictionary(merged->GetSize(), base);
      }
    }
    for (size_t i = 0; i < clean->GetSize(); ++i) merged->SetDictionary(merged->GetSize(), clean->GetDictionary(i)->Copy(false));
    document->Remove("settings"); document->SetString("file_format_version", "1.0.0"); document->SetList("settings_array", merged);
    if (!original.empty()) {
      const auto backup = root_ / L"loader-settings-before-integration.json";
      if (!std::filesystem::exists(backup)) WriteFile(backup, original, {});
    }
    WriteFile(file, Json(document), original); WriteFile(metadata, current_programs, prior_programs);
    if (register_owned) {
      HKEY key = nullptr;
      const auto opened = RegCreateKeyExW(HKEY_CURRENT_USER, kRegistry, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
      if (opened != ERROR_SUCCESS) throw ConfigurationError("无法登记当前用户的 Vulkan 加载配置；请检查用户权限。", opened);
      const DWORD zero = 0; const auto code = RegSetValueExW(key, file.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&zero), sizeof(zero)); RegCloseKey(key);
      if (code != ERROR_SUCCESS) throw ConfigurationError("Vulkan 配置文件已保存，但用户注册项未写入，请检查权限后重试。", code);
    }
    last_programs_ = current_programs; last_file_ = file; last_write_ = std::filesystem::last_write_time(file);
    { std::lock_guard lock(status_); error_.clear(); }
    Log("vulkan.configuration_updated");
  } catch (const ConfigurationError& reason) { fail(reason.what(), reason.code); }
    catch (const std::filesystem::filesystem_error& reason) { fail(reason.what(), reason.code().value()); }
    catch (const std::exception& reason) { fail(reason.what(), ERROR_INVALID_DATA); }
}
}
