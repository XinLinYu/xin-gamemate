#include "game_library.h"
#include "frameless_dialog.h"

#include "winsqlite_compat.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cwctype>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include "runtime.h"
#include "local_data.h"
#include "companion_settings.h"

namespace gamemate {
namespace {
std::string Utf8(const std::wstring& text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string result(size, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
  return result;
}

std::wstring Wide(const std::string& text) {
  if (text.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (!size) throw std::runtime_error("无法识别游戏名称或路径。");
  std::wstring result(size, L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), size);
  return result;
}

std::string NewId() {
  GUID guid{};
  if (FAILED(CoCreateGuid(&guid))) throw std::runtime_error("无法创建游戏条目，请重试。");
  wchar_t text[40]{};
  StringFromGUID2(guid, text, 40);
  return Utf8(std::wstring(text + 1, 36));
}

std::string Identity(const std::filesystem::path& path) {
  std::error_code ec;
  const auto resolved = std::filesystem::weakly_canonical(path, ec);
  auto canonical = (ec ? path.lexically_normal() : resolved).wstring();
  std::transform(canonical.begin(), canonical.end(), canonical.begin(), towlower);
  return Utf8(canonical);
}

// Resolve only plain program shortcuts for deduplication; keep the saved launch entry.
// Arguments or a different working directory may represent a different installation.
std::string ManualIdentity(const std::filesystem::path& path) {
  const auto original = Identity(path);
  auto extension = path.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(), towlower);
  if (extension != L".lnk") return original;
  Microsoft::WRL::ComPtr<IShellLinkW> link;
  Microsoft::WRL::ComPtr<IPersistFile> file;
  wchar_t target[32768]{}, directory[32768]{}, arguments[2]{};
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
      FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)) ||
      link->GetPath(target, 32768, nullptr, 0) != S_OK ||
      FAILED(link->GetArguments(arguments, 2)) || arguments[0] ||
      FAILED(link->GetWorkingDirectory(directory, 32768))) return original;
  const std::filesystem::path program(target);
  extension = program.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(), towlower);
  if (!program.is_absolute() || extension != L".exe" ||
      (directory[0] && Identity(directory) != Identity(program.parent_path()))) return original;
  return Identity(program);
}

struct KeyValue {
  std::string value;
  std::map<std::string, KeyValue> children;
  const KeyValue& At(const std::string& name) const {
    static const KeyValue empty;
    const auto found = children.find(name);
    return found == children.end() ? empty : found->second;
  }
};

// Steam's local VDF/ACF files are read-only inputs, not a public API contract.
KeyValue ReadVdf(const std::filesystem::path& file) {
  std::error_code error;
  if (!std::filesystem::is_regular_file(file, error) || std::filesystem::file_size(file, error) > 4 * 1024 * 1024) return {};
  std::ifstream stream(file, std::ios::binary);
  const std::string text{std::istreambuf_iterator<char>(stream), {}};
  size_t cursor = text.starts_with("\xEF\xBB\xBF") ? 3 : 0;
  auto token = [&]() -> std::string {
    while (cursor < text.size()) {
      if (std::isspace(static_cast<unsigned char>(text[cursor]))) { ++cursor; continue; }
      if (text.compare(cursor, 2, "//") == 0) { cursor = text.find('\n', cursor); if (cursor == text.npos) cursor = text.size(); continue; }
      break;
    }
    if (cursor >= text.size()) return {};
    if (text[cursor] == '{' || text[cursor] == '}') return std::string(1, text[cursor++]);
    if (text[cursor++] != '"') throw std::runtime_error("Steam 游戏清单格式无法识别，请使用手动添加。");
    std::string result;
    while (cursor < text.size()) {
      const char character = text[cursor++];
      if (character == '"') return result;
      if (character == '\\' && cursor < text.size() && (text[cursor] == '\\' || text[cursor] == '"')) result += text[cursor++];
      else result += character;
    }
    throw std::runtime_error("Steam 游戏清单不完整，请稍后重新扫描。");
  };
  auto parse = [&](auto&& self, int depth) -> KeyValue {
    if (depth > 16) throw std::runtime_error("Steam 游戏清单格式无法识别，请使用手动添加。");
    KeyValue node;
    while (cursor < text.size()) {
      const auto key = token();
      if (key == "}") { if (!depth) throw std::runtime_error("Steam 清单括号不匹配。"); return node; }
      if (key.empty()) break;
      const auto value = token();
      if (value == "{") node.children[key] = self(self, depth + 1);
      else node.children[key].value = value;
    }
    if (depth) throw std::runtime_error("Steam 游戏清单不完整，请稍后重新扫描。");
    return node;
  };
  return parse(parse, 0);
}

std::vector<std::filesystem::path> SteamRoots() {
  std::vector<std::filesystem::path> roots;
  wchar_t path[32768]{};
  DWORD bytes = sizeof(path);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, path, &bytes) == ERROR_SUCCESS) roots.emplace_back(path);
  bytes = sizeof(path);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, path, &bytes) == ERROR_SUCCESS) roots.emplace_back(path);
  return roots;
}

GameEntry ReadEntry(Statement& query) {
  return {query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4), query.Text(5), true,
          query.Text(6), query.Number(7) != 0, query.Number(8), query.Text(9)};
}
std::filesystem::path CachedSteamCover(const std::map<std::string, std::filesystem::path>& caches, const std::string& app_id) {
  for (const auto* language : {L"_schinese", L"_tchinese", L"", L"_english"}) {
    for (const auto* extension : {L".jpg", L".png"}) {
      const auto name = std::wstring(L"library_600x900") + language + extension;
      for (const auto& cache : caches) for (const auto& image : {cache.second / app_id / name, cache.second / (Wide(app_id) + L"_" + name)}) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(image, error)) continue;
        const auto size = std::filesystem::file_size(image, error);
        if (!error && size > 0 && size <= 12 * 1024 * 1024) return image;
      }
    }
  }
  return {};
}
std::string Timestamp() { return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }
void ValidateName(const std::string& name) {
  const auto display = Wide(name);
  if (name.size() > 480 || display.empty() || display.size() > 120 || std::all_of(display.begin(), display.end(), iswspace) ||
      std::any_of(display.begin(), display.end(), [](wchar_t c) { return c < 32; })) throw std::runtime_error("请填写 1 至 120 字的游戏名称。");
}
void SaveProcessBinding(sqlite3* database, const std::string& id, const std::string& path) {
  Statement remove(database, "DELETE FROM entry_data WHERE key GLOB 'recognition.*' AND value=?");
  remove.Bind(1, path); remove.Row();
  Statement insert(database, "INSERT INTO entry_data(game_id,key,value) VALUES(?,?,?)");
  insert.Bind(1, id); insert.Bind(2, "recognition." + NewId()); insert.Bind(3, path); insert.Row();
}
}  // namespace

std::string CanonicalProgramPath(const std::filesystem::path& path) { return Identity(path); }
bool IsPlatformProgram(const std::filesystem::path& path) {
  auto name = path.stem().wstring();
  std::transform(name.begin(), name.end(), name.begin(), towlower);
  return name == L"steam" || name == L"steamwebhelper" || name == L"epicgameslauncher" || name == L"galaxyclient";
}

std::filesystem::path ResolveLaunchProgram(const GameEntry& entry) {
  if (entry.source != "manual") return {};
  const std::filesystem::path path(Wide(entry.launch));
  if (_wcsicmp(path.extension().c_str(), L".lnk") != 0) return path;
  Microsoft::WRL::ComPtr<IShellLinkW> link;
  Microsoft::WRL::ComPtr<IPersistFile> file;
  wchar_t target[32768]{};
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
      FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)) ||
      link->GetPath(target, 32768, nullptr, 0) != S_OK || !std::filesystem::path(target).is_absolute()) return {};
  return target;
}

GameLibrary::GameLibrary(const std::filesystem::path& data)
    : storage_(std::make_unique<LocalData>(data)), database_(storage_->database()), data_(data), mutex_(storage_->mutex()) {}

GameLibrary::~GameLibrary() = default;

std::vector<GameEntry> GameLibrary::List() {
  std::lock_guard lock(mutex_);
  Statement query(database_, "SELECT id,name,source,launch,identity,cover,source_name,custom_name,pin_order,metadata_at FROM games ORDER BY pin_order DESC,rowid");
  std::vector<GameEntry> result;
  while (query.Row()) result.push_back(ReadEntry(query));
  return result;
}

GameEntry GameLibrary::Remember(GameEntry entry) {
  const auto manual_identity = entry.source == "manual" ? ManualIdentity(Wide(entry.launch)) : std::string{};
  for (const auto& existing : List()) {
    if (existing.identity == entry.identity || (entry.source == "manual" && existing.source == "manual" &&
        ManualIdentity(Wide(existing.launch)) == manual_identity)) {
      if (entry.source == "steam") {
        // Legacy rows did not distinguish source titles from player aliases.
        Statement update(database_, "UPDATE games SET source_name=?,custom_name=CASE WHEN source_name='' AND name<>? THEN 1 ELSE custom_name END WHERE id=?");
        update.Bind(1, entry.name); update.Bind(2, entry.name); update.Bind(3, existing.id); update.Row();
      }
      entry = Find(existing.id); break;
    }
  }
  if (entry.id.empty()) entry.id = NewId();
  candidates_[entry.id] = entry;
  return entry;
}

std::vector<GameEntry> GameLibrary::ScanSteam() {
  std::lock_guard lock(mutex_);
  auto roots = SteamRoots();
  std::istringstream saved(Preference("steamLibraries", ""));
  for (std::string path; std::getline(saved, path);) if (!path.empty()) roots.emplace_back(Wide(path));
  return ScanSteamRoots(roots);
}

std::vector<GameEntry> GameLibrary::ScanSteamAt(const std::filesystem::path& root) {
  return ScanSteamRoots(root.empty() ? std::vector<std::filesystem::path>{} : std::vector<std::filesystem::path>{root});
}

std::vector<GameEntry> GameLibrary::ScanSteamRoots(const std::vector<std::filesystem::path>& roots) {
  std::lock_guard lock(mutex_);
  std::erase_if(candidates_, [](const auto& candidate) { return candidate.second.source == "steam"; });
  scan_issues_.clear();
  std::vector<GameEntry> result;
  std::map<std::string, std::filesystem::path> libraries, caches;
  for (auto root : roots) {
    try {
      if (_wcsicmp(root.filename().c_str(), L"steamapps") == 0) root = root.parent_path();
      libraries.emplace(Identity(root), root);
      caches.emplace(Identity(root), root / L"appcache/librarycache");
      const auto index = root / L"steamapps/libraryfolders.vdf";
      const auto folders = ReadVdf(index).At("libraryfolders");
      std::error_code index_error;
      if (std::filesystem::is_regular_file(index, index_error) && folders.children.empty()) throw std::runtime_error("Unreadable library index");
      for (const auto& [key, folder] : folders.children) {
        if (key.empty() || key.find_first_not_of("0123456789") != key.npos) continue;
        const auto& path = folder.At("path").value.empty() ? folder.value : folder.At("path").value;
        if (!path.empty()) { const std::filesystem::path location(Wide(path)); libraries.emplace(Identity(location), location); }
      }
    } catch (const std::exception&) { scan_issues_.push_back(Utf8(root.wstring()) + "：安装库清单无法读取，请重试或选择库目录补扫。"); Log("library.steam_index_failed"); }
  }
  if (libraries.empty()) scan_issues_.push_back("未找到 Steam 安装位置，请选择 Steam 或安装库目录补扫。");
  std::set<std::string> found;
  for (const auto& [key, library] : libraries) {
    std::error_code error;
    const auto apps = library / L"steamapps";
    auto files = std::filesystem::directory_iterator(apps, error);
    if (error) { scan_issues_.push_back(Utf8(library.wstring()) + "：安装库不可访问，请检查磁盘与权限。"); Log("library.steam_folder_unavailable", error.value()); continue; }
    for (; files != std::filesystem::directory_iterator{}; files.increment(error)) {
      if (error) break;
      const auto& file = *files;
      const auto filename = Utf8(file.path().filename().wstring());
      if (!filename.starts_with("appmanifest_") || file.path().extension() != L".acf") continue;
      try {
        const auto app = ReadVdf(file.path()).At("AppState");
        if (app.children.empty()) throw std::runtime_error("Unreadable manifest");
        const auto app_id = app.At("appid").value;
        const auto name = app.At("name").value;
        const auto folder = std::filesystem::path(Wide(app.At("installdir").value));
        if (app_id.empty() || app_id.size() > 10 || app_id.find_first_not_of("0123456789") != app_id.npos || name.empty() || folder.empty() || folder.is_absolute()) continue;
        unsigned app_number = 0, state_number = 0;
        const auto& state = app.At("StateFlags").value;
        const auto parsed_app = std::from_chars(app_id.data(), app_id.data() + app_id.size(), app_number);
        const auto parsed_state = std::from_chars(state.data(), state.data() + state.size(), state_number);
        if (parsed_app.ec != std::errc{} || !app_number || parsed_state.ec != std::errc{} || parsed_state.ptr != state.data() + state.size() || !(state_number & 4)) continue;
        const auto common = std::filesystem::weakly_canonical(apps / L"common", error);
        const auto install = std::filesystem::weakly_canonical(common / folder, error);
        const auto relative = install.lexically_relative(common);
        if (error || relative.empty() || *relative.begin() == L".." || !std::filesystem::is_directory(install, error)) continue;
        const auto identity = "steam:" + Identity(install);
        if (!found.insert(identity).second) continue;
        GameEntry entry{{}, name, "steam", "steam://run/" + app_id, identity};
        entry.source_name = name;
        entry = Remember(entry);
        if (entry.cover.empty() || !std::filesystem::is_regular_file(data_ / L"covers" / entry.cover, error)) {
          const auto image = CachedSteamCover(caches, app_id);
          if (!image.empty()) {
            const auto target = entry.id + image.extension().string();
            std::filesystem::copy_file(image, data_ / L"covers" / target, std::filesystem::copy_options::overwrite_existing, error);
            if (!error) {
              entry.cover = target;
              if (entry.imported) { Statement update(database_, "UPDATE games SET cover=? WHERE id=?"); update.Bind(1, target); update.Bind(2, entry.id); update.Row(); }
            } else Log("library.cover_copy_failed", error.value());
          }
        }
        candidates_[entry.id] = entry;
        result.push_back(entry);
        } catch (const std::exception&) { scan_issues_.push_back(Utf8(file.path().wstring()) + "：清单无法读取，已继续扫描其他游戏。"); Log("library.steam_manifest_failed"); }
    }
    if (error) { scan_issues_.push_back(Utf8(library.wstring()) + "：扫描未完成，请重新扫描。"); Log("library.steam_enumeration_failed", error.value()); }
  }
  std::sort(result.begin(), result.end(), [](const auto& first, const auto& second) { return first.name < second.name; });
  return result;
}

bool GameLibrary::PickSteamLibrary(HWND owner) {
  Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) throw std::runtime_error("无法打开目录选择器。");
  dialog->SetTitle(L"选择 Steam 或安装库目录");
  dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
  HRESULT result;
  { const FramelessDialog chrome; result = dialog->Show(owner); }
  if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return false;
  if (FAILED(result)) throw std::runtime_error("目录选择失败，请重试。");
  Microsoft::WRL::ComPtr<IShellItem> item;
  PWSTR selected = nullptr;
  if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &selected))) throw std::runtime_error("无法读取所选目录。");
  std::filesystem::path root(selected); CoTaskMemFree(selected);
  if (_wcsicmp(root.filename().c_str(), L"steamapps") == 0) root = root.parent_path();
  std::error_code error;
  if (!std::filesystem::is_directory(root / L"steamapps", error)) throw std::runtime_error("所选目录不包含 steamapps，请选择 Steam 或安装库目录。");
  std::lock_guard lock(mutex_);
  auto saved = Preference("steamLibraries", "");
  const auto path = Identity(root);
  std::istringstream lines(saved); bool present = false;
  for (std::string line; std::getline(lines, line);) if (line == path) present = true;
  if (!present) {
    if (!saved.empty()) saved += '\n'; saved += path;
    Statement save(database_, "INSERT INTO preferences(key,value) VALUES('steamLibraries',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"); save.Bind(1, saved); save.Row();
  }
  return true;
}

std::vector<std::string> GameLibrary::SteamScanIssues() { std::lock_guard lock(mutex_); return scan_issues_; }
void GameLibrary::RefreshSteamLocal() {
  std::lock_guard lock(mutex_);
  auto candidates = std::move(candidates_);
  try { ScanSteam(); }
  catch (...) { candidates_ = std::move(candidates); throw; }
  candidates_ = std::move(candidates);
  for (auto& [id, entry] : candidates_) if (entry.imported) entry = Find(id);
}
std::vector<GameEntry> GameLibrary::SteamCandidates() {
  std::lock_guard lock(mutex_); std::vector<GameEntry> result;
  for (const auto& [id, entry] : candidates_) if (entry.source == "steam") result.push_back(entry);
  std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
  return result;
}

std::vector<GameEntry> GameLibrary::MetadataTargets() {
  std::lock_guard lock(mutex_);
  std::map<std::string, GameEntry> entries = candidates_;
  for (const auto& entry : List()) entries[entry.id] = entry;
  std::vector<GameEntry> result; std::error_code error;
  for (const auto& [id, entry] : entries) if (entry.source == "steam" && entry.identity.starts_with("steam:") &&
      (entry.metadata_at == "0" || entry.cover.empty() || !std::filesystem::is_regular_file(data_ / L"covers" / entry.cover, error))) {
    auto target = entry;
    if (!target.cover.empty() && !std::filesystem::is_regular_file(data_ / L"covers" / target.cover, error)) target.cover.clear();
    result.push_back(target);
  }
  return result;
}

bool GameLibrary::ApplySteamMetadata(const std::string& id, const std::string& name, const std::string& jpeg) {
  const auto display = Wide(name);
  if (display.empty() || std::all_of(display.begin(), display.end(), iswspace)) throw std::runtime_error("Steam 返回的游戏名称为空。");
  std::lock_guard lock(mutex_);
  Statement exists(database_, "SELECT 1 FROM games WHERE id=?"); exists.Bind(1, id);
  const bool imported = exists.Row();
  if (!imported && !candidates_.contains(id)) return false;
  auto entry = imported ? Find(id) : candidates_.at(id);
  if (entry.source != "steam") return false;
  // If the legacy source title cannot be recovered, preserve its possible alias.
  if (entry.source_name.empty() && imported) entry.custom_name = true;
  if (!entry.custom_name) entry.name = name;
  if (!jpeg.empty()) {
    const auto target = data_ / L"covers" / (id + ".jpg");
    auto temporary = target; temporary += L".pending";
    { std::ofstream file(temporary, std::ios::binary); file.write(jpeg.data(), static_cast<std::streamsize>(jpeg.size())); if (!file) throw std::runtime_error("无法保存游戏封面，请检查磁盘与权限。"); }
    if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { Log("library.cover_save_failed", GetLastError()); std::error_code error; std::filesystem::remove(temporary, error); throw std::runtime_error("无法保存游戏封面，请重试。"); }
    entry.cover = id + ".jpg";
  }
  entry.metadata_at = Timestamp();
  if (imported) {
    Statement save(database_, "UPDATE games SET name=?,custom_name=?,cover=?,metadata_at=? WHERE id=?");
    save.Bind(1, entry.name); save.Bind(2, entry.custom_name ? "1" : "0"); save.Bind(3, entry.cover); save.Bind(4, entry.metadata_at); save.Bind(5, id); save.Row();
  }
  if (candidates_.contains(id)) candidates_[id] = entry;
  return true;
}

void GameLibrary::Rename(const std::string& id, const std::string& name) {
  ValidateName(name); std::lock_guard lock(mutex_); Find(id);
  Statement save(database_, "UPDATE games SET name=?,custom_name=1 WHERE id=?"); save.Bind(1, name); save.Bind(2, id); save.Row();
  if (candidates_.contains(id)) candidates_[id] = Find(id);
}
void GameLibrary::Pin(const std::string& id, bool pinned) {
  std::lock_guard lock(mutex_); Find(id);
  Statement save(database_, pinned ? "UPDATE games SET pin_order=(SELECT COALESCE(MAX(pin_order),0)+1 FROM games) WHERE id=?" : "UPDATE games SET pin_order=0 WHERE id=?"); save.Bind(1, id); save.Row();
}
std::filesystem::path GameLibrary::GameDirectory(const std::string& id) {
  const auto entry = Find(id);
  std::filesystem::path directory;
  if (entry.source == "steam" && entry.identity.starts_with("steam:")) directory = Wide(entry.identity.substr(6));
  else if (entry.source == "manual") {
    const auto program = ResolveLaunchProgram(entry);
    std::error_code error;
    if (program.empty() || !std::filesystem::is_regular_file(program, error)) throw std::runtime_error("游戏程序不存在或不可访问，暂时无法确定游戏目录。");
    if (IsPlatformProgram(program)) throw std::runtime_error("该入口通过平台客户端启动游戏，暂时无法确定实际游戏目录。");
    if (!program.empty()) directory = program.parent_path();
  }
  std::error_code error;
  if (!directory.is_absolute() || !std::filesystem::is_directory(directory, error)) throw std::runtime_error("游戏目录不存在或不可访问，请检查磁盘、权限或安装位置。");
  return directory;
}
void GameLibrary::OpenDirectory(HWND owner, const std::string& id) {
  const auto directory = GameDirectory(id);
  SHELLEXECUTEINFOW request{sizeof(request)};
  request.fMask = SEE_MASK_FLAG_NO_UI; request.hwnd = owner; request.lpVerb = L"open"; request.lpFile = directory.c_str(); request.nShow = SW_SHOWNORMAL;
  if (!ShellExecuteExW(&request)) { Log("library.directory_open_failed", GetLastError()); throw std::runtime_error("无法打开游戏目录，请检查目录权限后重试。"); }
}

std::optional<GameEntry> GameLibrary::PickManual(HWND owner) {
  std::lock_guard lock(mutex_);
  Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) throw std::runtime_error("无法打开文件选择器，请重试。");
  const COMDLG_FILTERSPEC types[]{{L"游戏程序或快捷方式", L"*.exe;*.lnk"}};
  dialog->SetTitle(L"添加游戏");
  dialog->SetFileTypes(1, types);
  dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NODEREFERENCELINKS | FOS_NOCHANGEDIR);
  HRESULT result;
  { const FramelessDialog chrome; result = dialog->Show(owner); }
  if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return std::nullopt;
  if (FAILED(result)) throw std::runtime_error("文件选择失败，请重试。");
  Microsoft::WRL::ComPtr<IShellItem> item;
  if (FAILED(dialog->GetResult(&item))) throw std::runtime_error("无法读取所选文件，请重试。");
  PWSTR selected = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &selected))) throw std::runtime_error("无法读取所选路径，请重试。");
  const std::filesystem::path path(selected);
  CoTaskMemFree(selected);
  return PrepareManual(path);
}

GameEntry GameLibrary::PrepareManual(const std::filesystem::path& path) {
  std::lock_guard lock(mutex_);
  if (!path.is_absolute() || !std::filesystem::is_regular_file(path)) throw std::runtime_error("所选游戏入口不存在，请重新选择。");
  auto extension = path.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(), towlower);
  if (extension != L".exe" && extension != L".lnk") throw std::runtime_error("请选择游戏程序或快捷方式。");
  return Remember({{}, Utf8(path.stem().wstring()), "manual", Utf8(path.wstring()), "manual:" + Identity(path)});
}

std::vector<GameEntry> GameLibrary::Import(const std::vector<std::string>& ids, const std::string& name, const std::filesystem::path& confirmed_process) {
  std::lock_guard lock(mutex_);
  if (ids.empty() || ids.size() > 512 || name.size() > 480) throw std::runtime_error("请选择需要添加的游戏。");
  if (!name.empty()) {
    const auto display = Wide(name);
    if (display.size() > 120 || std::all_of(display.begin(), display.end(), iswspace)) throw std::runtime_error("请填写 1 至 120 字的游戏名称。");
  }
  for (const auto& id : ids) if (!candidates_.contains(id)) throw std::runtime_error("选择已失效，请重新选择游戏。");
  std::string matched_path;
  if (!confirmed_process.empty()) {
    if (ids.size() != 1 || !confirmed_process.is_absolute() || _wcsicmp(confirmed_process.extension().c_str(), L".exe") != 0 || !std::filesystem::is_regular_file(confirmed_process)) throw std::runtime_error("原游戏程序已变化，请重新唤出。");
    matched_path = CanonicalProgramPath(confirmed_process);
  }
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    for (const auto& id : ids) {
      const auto& entry = candidates_.at(id);
      Statement insert(database_, "INSERT OR IGNORE INTO games(id,name,source,launch,identity,cover,source_name,custom_name,metadata_at) VALUES(?,?,?,?,?,?,?,?,?)");
      insert.Bind(1, entry.id); insert.Bind(2, ids.size() == 1 && !name.empty() ? name : entry.name);
      insert.Bind(3, entry.source); insert.Bind(4, entry.launch); insert.Bind(5, entry.identity); insert.Bind(6, entry.cover);
      insert.Bind(7, entry.source_name); insert.Bind(8, !name.empty() || entry.custom_name ? "1" : "0"); insert.Bind(9, entry.metadata_at);
      insert.Row();
      if (!matched_path.empty()) SaveProcessBinding(database_, entry.id, matched_path);
    }
    Execute(database_, "COMMIT");
  } catch (...) { Execute(database_, "ROLLBACK"); throw; }
  return List();
}

GameEntry GameLibrary::Find(const std::string& id) {
  std::lock_guard lock(mutex_);
  Statement query(database_, "SELECT id,name,source,launch,identity,cover,source_name,custom_name,pin_order,metadata_at FROM games WHERE id=?");
  query.Bind(1, id);
  if (!query.Row()) throw std::runtime_error("该游戏已不在游戏库中，请刷新后重试。");
  return ReadEntry(query);
}

void GameLibrary::Remove(const std::string& id) {
  std::lock_guard lock(mutex_);
  const auto entry = Find(id);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    Statement query(database_, "DELETE FROM games WHERE id=?");
    query.Bind(1, id); query.Row();
    Execute(database_, "COMMIT");
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
  candidates_.erase(id);
  if (!entry.cover.empty()) {
    std::error_code error;
    for (const auto* extension : {".jpg", ".png"}) { std::filesystem::remove(data_ / L"covers" / (entry.id + extension), error); if (error) Log("library.cover_cleanup_failed", error.value()); }
  }
  storage_->RemoveGameAttachments(id);
}

std::vector<ProcessBinding> GameLibrary::ProcessBindings() {
  std::lock_guard lock(mutex_);
  Statement query(database_, "SELECT game_id,value FROM entry_data WHERE key GLOB 'recognition.*'");
  std::vector<ProcessBinding> bindings;
  while (query.Row()) bindings.push_back({query.Text(0), query.Text(1)});
  return bindings;
}

void GameLibrary::BindProcess(const std::string& id, const std::filesystem::path& executable) {
  if (!executable.is_absolute() || _wcsicmp(executable.extension().c_str(), L".exe") != 0 || !std::filesystem::is_regular_file(executable)) throw std::runtime_error("游戏程序已不存在，请切回游戏后重新关联。");
  const auto path = CanonicalProgramPath(executable);
  std::lock_guard lock(mutex_);
  Find(id);
  Execute(database_, "BEGIN IMMEDIATE");
  try {
    SaveProcessBinding(database_, id, path);
    Execute(database_, "COMMIT");
  } catch (...) { sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); throw; }
  Log("session.match_saved");
}

DWORD GameLibrary::Launch(HWND owner, const std::string& id) {
  // Never hold the database lock across Shell/COM callbacks into the UI.
  const auto entry = Find(id);
  const auto target = Wide(entry.launch);
  const auto directory = entry.source == "manual" ? std::filesystem::path(target).parent_path().wstring() : L"";
  if (entry.source == "manual" && !std::filesystem::is_regular_file(target)) throw std::runtime_error("游戏入口已不存在，请移除后重新添加。");
  SHELLEXECUTEINFOW execute{sizeof(execute)};
  execute.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS;
  execute.hwnd = owner;
  execute.lpVerb = L"open";
  execute.lpFile = target.c_str();
  execute.lpDirectory = directory.empty() ? nullptr : directory.c_str();
  execute.nShow = SW_SHOWNORMAL;
  Log("game.launch_dispatching");
  if (!ShellExecuteExW(&execute)) {
    const auto error = GetLastError();
    Log("game.launch_failed", static_cast<int>(error));
    if (error == ERROR_ACCESS_DENIED) throw std::runtime_error("Windows 拒绝打开游戏，请检查文件权限或安全软件的拦截记录。");
    if (error == ERROR_CANCELLED) throw std::runtime_error("已取消打开游戏。");
    throw std::runtime_error("无法打开游戏，请检查游戏入口和所属平台后重试。");
  }
  DWORD process_id = 0;
  if (execute.hProcess) { process_id = GetProcessId(execute.hProcess); CloseHandle(execute.hProcess); }
  if (process_id) Log("game.launch_process_created", static_cast<int>(process_id));
  Log("game.launch_requested");
  return process_id;
}

std::string GameLibrary::Preference(const std::string& key, const std::string& fallback) {
  std::lock_guard lock(mutex_);
  Statement query(database_, "SELECT value FROM preferences WHERE key=?");
  query.Bind(1, key);
  return query.Row() ? query.Text(0) : fallback;
}

void GameLibrary::SetPreference(const std::string& key, const std::string& value) {
  std::lock_guard lock(mutex_);
  if (!((key == "view" && (value == "grid" || value == "list")) ||
        (key == "closeAction" && (value == "ask" || value == "hide" || value == "quit")) ||
        ((key == "mainThemeResolved" || key == "companionThemeResolved") && (value == "dark" || value == "light")) ||
        ((key == "toggleShortcut" || key == "modeShortcut") && ParseShortcut(value)))) throw std::runtime_error("无法识别这项设置。");
  Statement query(database_, "INSERT OR REPLACE INTO preferences(key,value) VALUES(?,?)");
  query.Bind(1, key); query.Bind(2, value); query.Row();
}
}  // namespace gamemate
