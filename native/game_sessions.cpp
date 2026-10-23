#include "game_sessions.h"

#include <objbase.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>
#include <set>
#include <stdexcept>
#include <string_view>
#include "game_library.h"
#include "runtime.h"

namespace gamemate {
namespace {
uint64_t Created(HANDLE process) {
  FILETIME created{}, exited{}, kernel{}, user{};
  if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
  return (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}
bool Graphics(DWORD pid) {
  HANDLE snapshot = INVALID_HANDLE_VALUE;
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) break;
  }
  if (snapshot == INVALID_HANDLE_VALUE) return false;
  MODULEENTRY32W module{sizeof(module)};
  bool result = false;
  if (Module32FirstW(snapshot, &module)) do {
    for (const auto name : {L"d3d9.dll", L"d3d10.dll", L"d3d11.dll", L"d3d12.dll", L"vulkan-1.dll", L"opengl32.dll"}) {
      if (_wcsicmp(module.szModule, name) == 0) { result = true; break; }
    }
    if (result) break;
  } while (Module32NextW(snapshot, &module));
  CloseHandle(snapshot); return result;
}
bool PlatformClient(const std::filesystem::path& path) {
  auto name = path.stem().wstring();
  std::transform(name.begin(), name.end(), name.begin(), towlower);
  return name == L"steam" || name == L"steamwebhelper" || name == L"epicgameslauncher" || name == L"galaxyclient";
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
    std::set<std::string> valid, uncertain;
    for (const auto& entry : entries) valid.insert(entry.id);
    std::map<std::pair<DWORD, uint64_t>, GameProcess> windows;
    if (!EnumWindows([](HWND window, LPARAM context) -> BOOL {
      if (!IsWindowVisible(window) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
      if (auto target = GameSessions::Capture(window)) {
        auto& found = *reinterpret_cast<decltype(windows)*>(context);
        found.try_emplace(std::make_pair(target->pid, target->created), std::move(*target));
      }
      return TRUE;
    }, reinterpret_cast<LPARAM>(&windows))) throw std::runtime_error("暂时无法检查游戏窗口，请稍后重试。");
    std::lock_guard state(state_mutex_);
    std::map<std::string, unsigned> surviving;
    for (auto it = tracked_.begin(); it != tracked_.end();) {
      const auto wait = WaitForSingleObject(it->second.handle, 0);
      if (wait == WAIT_OBJECT_0 || !valid.contains(it->second.id)) { CloseHandle(it->second.handle); it = tracked_.erase(it); }
      else { if (wait != WAIT_TIMEOUT) uncertain.insert(it->second.id); ++surviving[it->second.id]; ++it; }
    }
    for (auto& [stamp, target] : windows) {
      const auto previous = tracked_.find(stamp);
      if (previous != tracked_.end()) target.graphical = previous->second.target.graphical;
      if (!target.graphical && !MatchRules(target, rules, bindings, false).empty()) target.graphical = Graphics(target.pid);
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
      if (uncertain.contains(entry.id)) session.status = "unconfirmed";
      else if (count) {
        if (!surviving[entry.id]) { session.first_reveal = true; session.page = "records"; ++session.generation; Log("session.started"); }
        session.status = "running";
      }
      else if (session.processes) { session.status = "exited"; session.first_reveal = true; session.page = "records"; ++session.generation; Log("session.ended"); }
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
  if (require_graphics) observed.graphical = Graphics(target.pid);
  return MatchRules(observed, Rules(*library_), library_->ProcessBindings(), require_graphics);
}
void GameSessions::Bind(const GameProcess& target, const std::string& id) {
  if (stopped_) throw std::runtime_error("程序正在退出，请重开后再关联。");
  if (!IsCurrent(target)) throw std::runtime_error("原游戏窗口或进程已变化，请切回游戏重新唤出。");
  if (PlatformClient(target.executable)) throw std::runtime_error("当前窗口属于平台客户端，请切回实际游戏窗口再关联。");
  // One shared launcher path cannot distinguish installations that differ by arguments.
  unsigned shared = 0;
  const auto path = CanonicalProgramPath(target.executable);
  for (const auto& rule : Rules(*library_)) if (!rule.directory && rule.path == path) ++shared;
  if (shared > 1) throw std::runtime_error("多个条目共用此程序，无法确定具体安装。请切回实际游戏窗口再关联。");
  library_->BindProcess(id, target.executable);
}
GameEntry GameSessions::AddCurrent(const GameProcess& target, const std::string& name) {
  if (stopped_ || !IsCurrent(target)) throw std::runtime_error("原游戏窗口或进程已变化，请切回游戏重新唤出。");
  if (PlatformClient(target.executable)) throw std::runtime_error("当前窗口属于平台客户端，请切回实际游戏窗口再添加。");
  const auto matches = Match(target, false);
  if (matches.size() > 1) throw std::runtime_error("此程序对应多个安装，请切回实际游戏窗口再关联。");
  if (matches.size() == 1) { Bind(target, matches[0]); return library_->Find(matches[0]); }
  const auto candidate = library_->PrepareManual(target.executable);
  library_->Import({candidate.id}, name, target.executable);
  return library_->Find(candidate.id);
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
