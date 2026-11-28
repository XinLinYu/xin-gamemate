#include "game_sessions.h"

#include <objbase.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>
#include <set>
#include <stdexcept>
#include <string_view>
#include "game_library.h"
#include "process_privilege.h"
#include "runtime.h"

namespace gamemate {
namespace {
uint64_t Created(HANDLE process) {
  FILETIME created{}, exited{}, kernel{}, user{};
  if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
  return (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}
enum class GraphicsProbe { Found, NotFound, AccessDenied };
GraphicsProbe ProbeGraphics(DWORD pid, DWORD& out_error) {
  out_error = 0;
  HANDLE snapshot = INVALID_HANDLE_VALUE;
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot != INVALID_HANDLE_VALUE) break;
    out_error = GetLastError();
    if (out_error != ERROR_BAD_LENGTH) break;
  }
  if (snapshot == INVALID_HANDLE_VALUE) {
    return out_error == ERROR_ACCESS_DENIED ? GraphicsProbe::AccessDenied : GraphicsProbe::NotFound;
  }
  MODULEENTRY32W module{sizeof(module)};
  bool result = false;
  if (Module32FirstW(snapshot, &module)) do {
    for (const auto name : {L"d3d9.dll", L"d3d10.dll", L"d3d11.dll", L"d3d12.dll", L"vulkan-1.dll", L"opengl32.dll"}) {
      if (_wcsicmp(module.szModule, name) == 0) { result = true; break; }
    }
    if (result) break;
  } while (Module32NextW(snapshot, &module));
  CloseHandle(snapshot);
  return result ? GraphicsProbe::Found : GraphicsProbe::NotFound;
}
bool DetectElevatedSteam() {
  if (IsCurrentProcessElevated()) return false;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return false;
  PROCESSENTRY32W entry{sizeof(entry)};
  bool elevated = false;
  if (Process32FirstW(snapshot, &entry)) {
    do {
      if (_wcsicmp(entry.szExeFile, L"steam.exe") == 0) {
        if (IsPidElevated(entry.th32ProcessID).value_or(false)) {
          elevated = true;
          break;
        }
      }
    } while (Process32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return elevated;
}
bool PlatformClient(const std::filesystem::path& path) {
  return IsPlatformProgram(path);
}
bool Launcher(const std::filesystem::path& path, HWND window) {
  auto name = path.stem().wstring();
  std::transform(name.begin(), name.end(), name.begin(), towlower);
  for (const auto fragment : {L"launcher", L"patcher", L"updater", L"crashreport", L"crashhandler", L"unins"}) if (name.find(fragment) != name.npos) return true;
  if (PlatformClient(path)) return true;
  wchar_t type[128]{}; GetClassNameW(window, type, 128);
  // Browser-rendered launchers need explicit confirmation instead of a graphics-DLL guess.
  return std::wstring_view(type).starts_with(L"Chrome_WidgetWin_");
}
struct Rule { std::string id, path; bool directory; };
std::vector<Rule> Rules(GameLibrary& library) {
  std::vector<Rule> result;
  for (const auto& entry : library.List()) {
    if (entry.source == "steam" && entry.identity.starts_with("steam:")) {
      auto path = entry.identity.substr(6);
      if (!path.empty() && path.back() != '\\') path += '\\';
      result.push_back({entry.id, path, true});
    } else {
      const auto program = ResolveLaunchProgram(entry);
      if (!program.empty()) result.push_back({entry.id, CanonicalProgramPath(program), false});
    }
  }
  return result;
}
std::vector<std::string> MatchRules(const GameProcess& target, const std::vector<Rule>& rules,
                                    const std::vector<ProcessBinding>& bindings, bool require_graphics) {
  const auto path = CanonicalProgramPath(target.executable);
  std::set<std::string> matches;
  if (PlatformClient(target.executable)) return {};
  for (const auto& rule : rules) if (!rule.directory && rule.path == path) matches.insert(rule.id);
  if (matches.size() > 1) return require_graphics ? std::vector<std::string>{} : std::vector<std::string>{matches.begin(), matches.end()};
  matches.clear();
  for (const auto& binding : bindings) if (binding.executable == path) matches.insert(binding.game_id);
  if (!matches.empty()) return {matches.begin(), matches.end()};
  if (require_graphics && (!target.graphical || target.launcher)) return {};
  for (const auto& rule : rules) if (rule.directory ? path.starts_with(rule.path) : path == rule.path) matches.insert(rule.id);
  return {matches.begin(), matches.end()};
}
}  // namespace

GameSessions::GameSessions(std::shared_ptr<GameLibrary> library) : library_(std::move(library)) {}
GameSessions::~GameSessions() { Stop(); }
void GameSessions::Stop() {
  stopped_ = true;
  std::lock_guard refresh(refresh_mutex_);
  std::lock_guard state(state_mutex_);
  for (auto& [stamp, process] : tracked_) CloseHandle(process.handle);
  tracked_.clear();
}

std::optional<GameProcess> GameSessions::Capture(HWND window) {
  if (!window || !IsWindow(window)) return std::nullopt;
  window = GetAncestor(window, GA_ROOT);
  DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
  if (!pid || pid == GetCurrentProcessId() || window == GetShellWindow() || window == GetDesktopWindow()) return std::nullopt;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
  if (!process) return std::nullopt;
  wchar_t executable[32768]{}; DWORD length = 32768;
  const auto created = Created(process);
  const bool read = created && WaitForSingleObject(process, 0) == WAIT_TIMEOUT && QueryFullProcessImageNameW(process, 0, executable, &length);
  CloseHandle(process);
  if (!read) return std::nullopt;
  return GameProcess{pid, created, window, executable, false, Launcher(executable, window)};
}
bool GameSessions::IsCurrent(const GameProcess& target) {
  const auto current = Capture(target.window);
  return current && current->pid == target.pid && current->created == target.created &&
      CanonicalProgramPath(current->executable) == CanonicalProgramPath(target.executable);
}

bool GameSessions::IsPlatformClient(const GameProcess& target) { return PlatformClient(target.executable); }

void GameSessions::Refresh() {
  std::lock_guard refresh(refresh_mutex_);
  if (stopped_) return;
  const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  try {
    const auto entries = library_->List();
    const auto rules = Rules(*library_);
    const auto bindings = library_->ProcessBindings();
    const bool host_elevated = IsCurrentProcessElevated();
    bool has_steam_entries = false;
    std::set<std::string> valid, uncertain;
    for (const auto& entry : entries) {
      valid.insert(entry.id);
      if (entry.source == "steam") has_steam_entries = true;
    }
    const bool elevated_steam = detect_ambient_steam_.load() && !host_elevated && has_steam_entries && DetectElevatedSteam();
    std::map<std::pair<DWORD, uint64_t>, GameProcess> windows;
    if (!EnumWindows([](HWND window, LPARAM context) -> BOOL {
      if (!IsWindowVisible(window) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
      if (auto target = GameSessions::Capture(window)) {
        auto& found = *reinterpret_cast<decltype(windows)*>(context);
        found.try_emplace(std::make_pair(target->pid, target->created), std::move(*target));
      }
      return TRUE;
    }, reinterpret_cast<LPARAM>(&windows))) throw std::runtime_error("暂时无法检查游戏窗口，请稍后重试。");
    struct RestrictedInfo {
      AccessStatus status = AccessStatus::Ok;
      DWORD error = 0;
      DWORD pid = 0;
    };
    std::map<std::string, RestrictedInfo> restricted;
    std::lock_guard state(state_mutex_);
    if (steam_elevated_ != elevated_steam) {
      steam_elevated_ = elevated_steam;
      Log(elevated_steam ? "session.steam_elevated" : "session.steam_normal");
    }
    std::map<std::string, unsigned> surviving;
    for (auto it = tracked_.begin(); it != tracked_.end();) {
      const auto wait = WaitForSingleObject(it->second.handle, 0);
      if (wait == WAIT_OBJECT_0 || !valid.contains(it->second.id)) { CloseHandle(it->second.handle); it = tracked_.erase(it); }
      else { if (wait != WAIT_TIMEOUT) uncertain.insert(it->second.id); ++surviving[it->second.id]; ++it; }
    }
    for (auto& [stamp, target] : windows) {
      const auto previous = tracked_.find(stamp);
      if (previous != tracked_.end()) target.graphical = previous->second.target.graphical;
      const auto path_matches = MatchRules(target, rules, bindings, false);
      if (!target.graphical && !path_matches.empty()) {
        DWORD probe_error = 0;
        const auto probe = ProbeGraphics(target.pid, probe_error);
        if (probe == GraphicsProbe::Found) {
          target.graphical = true;
        } else if (probe == GraphicsProbe::AccessDenied) {
          if (!target.launcher && path_matches.size() == 1) {
            const auto status = ClassifyAccessDenied(host_elevated, IsPidElevated(target.pid));
            auto& slot = restricted[path_matches[0]];
            if (slot.status != AccessStatus::PrivilegeMismatch) {
              slot = {status, probe_error, target.pid};
            }
          }
          if (previous != tracked_.end()) uncertain.insert(previous->second.id);
          continue;
        } else if (!host_elevated && !target.launcher && path_matches.size() == 1 && IsPidElevated(target.pid).value_or(false)) {
          auto& slot = restricted[path_matches[0]];
          slot = {AccessStatus::PrivilegeMismatch, ERROR_ACCESS_DENIED, target.pid};
          if (previous != tracked_.end()) uncertain.insert(previous->second.id);
          continue;
        }
      }
      const auto matches = MatchRules(target, rules, bindings, true);
      if (matches.size() != 1) {
        if (previous != tracked_.end()) uncertain.insert(previous->second.id);
        continue;
      }
      if (previous != tracked_.end()) { previous->second.target = target; previous->second.id = matches[0]; continue; }
      HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, target.pid);
      if (handle && Created(handle) == target.created && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT) tracked_.emplace(stamp, Tracked{target, handle, matches[0]});
      else { if (handle) CloseHandle(handle); uncertain.insert(matches[0]); }
    }
    std::erase_if(states_, [&](const auto& item) { return !valid.contains(item.first); });
    for (const auto& entry : entries) {
      auto& session = states_[entry.id]; session.id = entry.id;
      unsigned count = 0;
      for (const auto& [stamp, process] : tracked_) if (process.id == entry.id) ++count;
      const auto restricted_it = restricted.find(entry.id);
      if (uncertain.contains(entry.id)) {
        session.status = "unconfirmed";
      } else if (count) {
        if (!surviving[entry.id]) { session.first_reveal = true; session.page = "records"; ++session.generation; Log("session.started"); }
        session.status = "running";
      } else if (session.processes) {
        session.status = "exited"; session.first_reveal = true; session.page = "records"; ++session.generation; Log("session.ended");
      }
      if (!count && restricted_it != restricted.end()) {
        if (session.status == "exited") session.status = "unconfirmed";
        const std::string next_access = AccessStatusName(restricted_it->second.status);
        if (session.access_status != next_access || session.access_pid != restricted_it->second.pid) {
          Log(std::string(restricted_it->second.status == AccessStatus::PrivilegeMismatch
                              ? "session.privilege_mismatch"
                              : "session.access_denied") +
                  " entry=" + entry.id + " pid=" + std::to_string(restricted_it->second.pid),
              static_cast<int>(restricted_it->second.error));
        }
        session.access_status = next_access;
        session.access_error = restricted_it->second.error;
        session.access_pid = restricted_it->second.pid;
      } else {
        session.access_status = "ok";
        session.access_error = 0;
        session.access_pid = 0;
      }
      session.processes = count;
    }
    if (!error_.empty()) Log("session.scan_recovered");
    error_.clear();
  } catch (const std::exception& reason) {
    std::lock_guard state(state_mutex_);
    if (error_.empty()) Log("session.scan_failed");
    error_ = reason.what();
  }
  if (SUCCEEDED(com)) CoUninitialize();
}
std::vector<PlaySession> GameSessions::States() {
  std::lock_guard lock(state_mutex_);
  std::vector<PlaySession> result;
  for (const auto& [id, state] : states_) result.push_back(state);
  return result;
}
std::string GameSessions::error() { std::lock_guard lock(state_mutex_); return error_; }
bool GameSessions::steam_elevated() { std::lock_guard lock(state_mutex_); return steam_elevated_; }
bool GameSessions::HostElevated() { return IsCurrentProcessElevated(); }
TargetAccessCheck GameSessions::CheckAccess(const GameProcess& target) {
  if (PlatformClient(target.executable)) return {};
  const auto path_matches = MatchRules(target, Rules(*library_), library_->ProcessBindings(), false);
  if (path_matches.empty()) return {};
  const std::string entry_id = path_matches.size() == 1 ? path_matches[0] : std::string{};
  const bool host_elevated = IsCurrentProcessElevated();
  const auto target_elevated = IsPidElevated(target.pid);
  if (!host_elevated && target_elevated.value_or(false)) {
    return {entry_id, AccessStatusName(AccessStatus::PrivilegeMismatch), ERROR_ACCESS_DENIED};
  }
  DWORD probe_error = 0;
  if (ProbeGraphics(target.pid, probe_error) == GraphicsProbe::AccessDenied) {
    const auto status = ClassifyAccessDenied(host_elevated, target_elevated);
    return {entry_id, AccessStatusName(status), probe_error};
  }
  return {};
}
PlaySession GameSessions::Reveal(const std::string& id) {
  library_->Find(id);
  std::lock_guard lock(state_mutex_);
  auto& session = states_[id]; session.id = id;
  if (session.first_reveal) session.page = "records";
  session.first_reveal = false;
  return session;
}
void GameSessions::SetPage(const std::string& id, const std::string& page) {
  if (page != "records" && page != "search" && page != "ai") throw std::runtime_error("无法识别伴侣页面。");
  library_->Find(id);
  std::lock_guard lock(state_mutex_); states_[id].id = id; states_[id].page = page;
}
void GameSessions::Forget(const std::string& id) {
  std::lock_guard refresh(refresh_mutex_);
  std::lock_guard lock(state_mutex_);
  states_.erase(id);
  for (auto it = tracked_.begin(); it != tracked_.end();) {
    if (it->second.id == id) { CloseHandle(it->second.handle); it = tracked_.erase(it); } else ++it;
  }
}
std::vector<std::string> GameSessions::Match(const GameProcess& target, bool require_graphics) {
  auto observed = target;
  if (require_graphics) {
    if (!IsCurrentProcessElevated() && IsPidElevated(target.pid).value_or(false)) return {};
    DWORD probe_error = 0;
    const auto probe = ProbeGraphics(target.pid, probe_error);
    if (probe == GraphicsProbe::AccessDenied) return {};
    observed.graphical = probe == GraphicsProbe::Found;
  }
  return MatchRules(observed, Rules(*library_), library_->ProcessBindings(), require_graphics);
}
void GameSessions::Bind(const GameProcess& target, const std::string& id) {
  if (stopped_) throw std::runtime_error("程序正在退出，请重开后再关联。");
  if (!IsCurrent(target)) throw std::runtime_error("原游戏窗口或进程已变化，请切回游戏重新唤出。");
  if (PlatformClient(target.executable)) throw std::runtime_error("当前窗口属于平台客户端，请切回实际游戏窗口再关联。");
  if (Match(target, false).empty()) throw std::runtime_error("请先在主界面导入当前游戏，再返回游戏使用伴侣。");
  // One shared launcher path cannot distinguish installations that differ by arguments.
  unsigned shared = 0;
  const auto path = CanonicalProgramPath(target.executable);
  for (const auto& rule : Rules(*library_)) if (!rule.directory && rule.path == path) ++shared;
  if (shared > 1) throw std::runtime_error("多个条目共用此程序，无法确定具体安装。请切回实际游戏窗口再关联。");
  library_->BindProcess(id, target.executable);
}
std::optional<GameProcess> GameSessions::TargetFor(const std::string& id) {
  std::lock_guard lock(state_mutex_);
  std::optional<GameProcess> result;
  for (const auto& [stamp, process] : tracked_) if (process.id == id && IsCurrent(process.target)) {
    if (result) return std::nullopt;
    result = process.target;
  }
  return result;
}
}  // namespace gamemate
