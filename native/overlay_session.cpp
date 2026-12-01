#include "overlay_session.h"

#include <tlhelp32.h>
#include <objbase.h>
#include <cstddef>
#include <cstdio>
#include <stdexcept>
#include "include/cef_parser.h"
#include "game_library.h"
#include "game_sessions.h"
#include "host_window.h"
#include "process_privilege.h"
#include "runtime.h"

namespace gamemate {
namespace {
constexpr wchar_t kClass[] = L"XinGameMate.OverlayControl";
struct AttachFailure : std::runtime_error {
  const char* stage;
  DWORD code;
  AttachFailure(const char* stage, DWORD code, const char* message) : std::runtime_error(message), stage(stage), code(code) {}
};
std::filesystem::path HookPath() {
  wchar_t path[32768]{}; GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  return std::filesystem::path(path).parent_path() / L"XinGameMate.Overlay.dll";
}
std::filesystem::path HookPathX86() {
  return HookPath().parent_path() / L"XinGameMate.Overlay.x86.dll";
}
std::filesystem::path HelperPathX86() {
  return HookPath().parent_path() / L"XinGameMate.OverlayHelper.x86.exe";
}
uintptr_t RemoteModule(DWORD pid, const std::wstring& name, const std::filesystem::path& expected = {}) {
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
  if (snapshot == INVALID_HANDLE_VALUE) return 0;
  MODULEENTRY32W entry{sizeof(entry)}; uintptr_t result = 0;
  if (Module32FirstW(snapshot, &entry)) do { if (_wcsicmp(entry.szModule, name.c_str()) == 0) {
    if (!expected.empty() && _wcsicmp(std::filesystem::path(entry.szExePath).lexically_normal().c_str(), expected.lexically_normal().c_str()) != 0) {
      CloseHandle(snapshot);
      throw AttachFailure("module_identity", ERROR_REVISION_MISMATCH, "游戏仍加载着另一构建目录的覆盖组件，请退出游戏后重新启动再使用新版伴侣。");
    }
    result = reinterpret_cast<uintptr_t>(entry.modBaseAddr); break;
  } } while (Module32NextW(snapshot, &entry));
  CloseHandle(snapshot); return result;
}
}
OverlaySession::OverlaySession(HINSTANCE instance, bool test_mode, std::shared_ptr<GameLibrary> library, std::function<void(bool)> visibility_changed, std::function<void(bool)> collapse_requested)
    : library_(std::move(library)), test_mode_(test_mode), visibility_changed_(std::move(visibility_changed)), collapse_requested_(std::move(collapse_requested)) {
  WNDCLASSW wc{}; wc.lpfnWndProc = WindowProc; wc.hInstance = instance; wc.lpszClassName = kClass;
  RegisterClassW(&wc);
  window_ = CreateWindowW(kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this);
  if (!window_) { error_ = "无法创建覆盖控制窗口。"; return; }
  for (size_t index = 0; index < shortcut_values_.size(); ++index) {
    shortcut_values_[index] = library_->Preference(index == 0 ? "toggleShortcut" : "modeShortcut", shortcut_values_[index]);
    const auto shortcut = ParseShortcut(shortcut_values_[index]);
    parsed_shortcuts_[index] = shortcut;
    shortcut_available_[index] = shortcut && RegisterHotKey(window_, shortcut_ids_[index], shortcut->modifiers | MOD_NOREPEAT, shortcut->key);
    if (!shortcut_available_[index]) { shortcut_errors_[index] = "快捷键未能注册，请在设置中更换组合或释放占用后重试。"; Log("companion.hotkey_failed", GetLastError()); }
  }
  hotkeys_ = shortcut_available_[0] && shortcut_available_[1];
  light_theme_ = library_->Preference("companionThemeResolved", "dark") == "light";
  Log("companion.hotkeys_registered", (shortcut_available_[0] ? 1 : 0) | (shortcut_available_[1] ? 2 : 0));
  if (!test_mode_) {
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x06;
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = window_;
    raw_input_registered_ = RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE;
    Log(raw_input_registered_ ? "companion.raw_input_ready" : "companion.raw_input_failed",
        raw_input_registered_ ? 0 : static_cast<int>(GetLastError()));
  }
  SetTimer(window_, 1, 16, nullptr);
}
OverlaySession::~OverlaySession() {
  Stop();
  if (surface_) { surface_->SetFrameSink({}); surface_->SetImeSink({}); }
  if (raw_input_registered_) {
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x06;
    rid.dwFlags = RIDEV_REMOVE;
    rid.hwndTarget = nullptr;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
    raw_input_registered_ = false;
  }
  if (window_) { KillTimer(window_, 1); for (const auto id : shortcut_ids_) UnregisterHotKey(window_, id); DestroyWindow(window_); }
  UnregisterClassW(kClass, GetModuleHandleW(nullptr));
}
void OverlaySession::WriteSettings(CefRefPtr<CefDictionaryValue> result) {
  for (size_t index = 0; index < shortcut_values_.size(); ++index) {
    result->SetString(index == 0 ? "toggleShortcut" : "modeShortcut", shortcut_values_[index]);
    result->SetBool(index == 0 ? "toggleAvailable" : "modeAvailable", shortcut_available_[index]);
    result->SetString(index == 0 ? "toggleError" : "modeError", shortcut_errors_[index]);
  }
}
void OverlaySession::SetShortcut(const std::string& key, const std::string& value) {
  const size_t index = key == "toggleShortcut" ? 0 : 1;
  const auto shortcut = ParseShortcut(value), other = ParseShortcut(shortcut_values_[1 - index]);
  if (!shortcut) throw std::runtime_error("请使用修饰键和字母、数字或功能键组合；F12 由系统保留。");
  if (other && SameShortcut(*shortcut, *other)) throw std::runtime_error("唤出与模式切换必须使用不同的快捷键。");
  if (shortcut_available_[index] && value == shortcut_values_[index]) return;
  const int next_id = shortcut_ids_[index] <= 2 ? shortcut_ids_[index] + 2 : shortcut_ids_[index] - 2;
  if (!window_ || !RegisterHotKey(window_, next_id, shortcut->modifiers | MOD_NOREPEAT, shortcut->key)) {
    Log("companion.hotkey_change_failed", GetLastError());
    throw std::runtime_error("该快捷键已被占用或由系统保留，原设置保持不变。请换一个组合。");
  }
  try { library_->SetPreference(key, value); }
  catch (...) { UnregisterHotKey(window_, next_id); throw; }
  if (shortcut_available_[index]) UnregisterHotKey(window_, shortcut_ids_[index]);
  shortcut_ids_[index] = next_id; shortcut_values_[index] = value; parsed_shortcuts_[index] = shortcut;
  shortcut_available_[index] = true; shortcut_errors_[index].clear();
  raw_tracker_.toggle_down = false; raw_tracker_.mode_down = false;
  hotkeys_ = shortcut_available_[0] && shortcut_available_[1];
  SyncShortcutsToShared();
  Log("companion.hotkey_changed");
}
void OverlaySession::SetLightTheme(bool light) {
  light_theme_ = light;
  if (shared_) InterlockedExchange(&shared_->ime_light_theme, light ? 1 : 0);
}
void OverlaySession::SyncShortcutsToShared() {
  if (!shared_) return;
  const auto& toggle = parsed_shortcuts_[0];
  const auto& mode = parsed_shortcuts_[1];
  InterlockedExchange(&shared_->toggle_modifiers, toggle ? static_cast<LONG>(toggle->modifiers) : 0);
  InterlockedExchange(&shared_->toggle_vk, toggle ? static_cast<LONG>(toggle->key) : 0);
  InterlockedExchange(&shared_->mode_modifiers, mode ? static_cast<LONG>(mode->modifiers) : 0);
  InterlockedExchange(&shared_->mode_vk, mode ? static_cast<LONG>(mode->key) : 0);
}
void OverlaySession::HandleRawInput(HRAWINPUT handle) {
  if (!handle) return;
  UINT size = 0;
  if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size < sizeof(RAWINPUTHEADER) || size > 256) return;
  alignas(RAWINPUT) unsigned char buffer[256]{};
  if (GetRawInputData(handle, RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) != size) return;
  const auto* raw = reinterpret_cast<const RAWINPUT*>(buffer);
  if (raw->header.dwType != RIM_TYPEKEYBOARD || size < offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD)) return;
  const auto& kb = raw->data.keyboard;
  const int matched = raw_tracker_.Process(kb.VKey, kb.MakeCode, kb.Flags, parsed_shortcuts_[0], parsed_shortcuts_[1]);
  if (matched == 0) return;
  const HWND foreground = GetAncestor(GetForegroundWindow(), GA_ROOT);
  const bool attached_foreground =
      shared_ && overlay::Read(shared_->alive) && foreground == reinterpret_cast<HWND>(shared_->target_window);
  const bool companion_foreground = desktop_ && foreground == desktop_;
  const bool relevant = attached_foreground || companion_foreground || (foreground && raw_target_check_ && raw_target_check_(foreground));
  if (!relevant) return;
  if (matched == 1) HandleToggleHotkey("raw_input");
  else if (matched == 2) HandleModeHotkey("raw_input");
}
void OverlaySession::HandleToggleHotkey(const char* source) {
  const ULONGLONG now = GetTickCount64();
  if (last_toggle_hotkey_tick_ && now - last_toggle_hotkey_tick_ < 260) return;
  last_toggle_hotkey_tick_ = now;
  const auto foreground = GetAncestor(GetForegroundWindow(), GA_ROOT);
  Log(std::string("companion.hotkey_toggle source=") + source);
  reveal_target_.reset();
  try { if (!reveal_requested_ || reveal_requested_(foreground)) Toggle(foreground); }
  catch (const std::exception& reason) { std::lock_guard lock(mutex_); error_ = reason.what(); Log("session.reveal_failed"); }
}
void OverlaySession::HandleModeHotkey(const char* source) {
  const ULONGLONG now = GetTickCount64();
  if (last_mode_hotkey_tick_ && now - last_mode_hotkey_tick_ < 260) return;
  last_mode_hotkey_tick_ = now;
  if (visible_ && foreground_ && !collapsed_) {
    Log(std::string("companion.hotkey_mode source=") + source);
    SetMode(!interactive_);
  }
}
void OverlaySession::Select(HostWindow& desktop, const GameEntry& entry) {
  if (selected_id_ != entry.id) { selected_id_ = entry.id; diagnostics_ = {}; if (!shared_ || !overlay::Read(shared_->alive)) { attempted_target_.reset(); transient_retries_ = 0; retry_after_ = 0; } }
  host_ = &desktop; desktop_ = desktop.handle();
  const auto surface = desktop.surface();
  allowed_target_.clear(); allow_directory_ = false;
  if (entry.source == "steam" && entry.identity.starts_with("steam:")) {
    allowed_target_ = CefString(entry.identity.substr(6)).ToWString(); allow_directory_ = true;
  } else if (entry.source == "manual") {
    allowed_target_ = ResolveLaunchProgram(entry);
  }
  if (surface_ != surface) {
    if (surface_) { surface_->SetFrameSink({}); surface_->SetImeSink({}); }
    surface_ = surface;
    if (surface_) surface_->SetFrameSink([this](const void* pixels, int width, int height) { PublishFrame(pixels, width, height); });
    if (surface_) surface_->SetImeSink([this](int x, int y) { if (shared_) { InterlockedExchange(&shared_->ime_x, x); InterlockedExchange(&shared_->ime_y, y); } });
  }
}
void OverlaySession::Stop() {
  capture_abort_.store(true);
  std::lock_guard capture_lock(capture_mutex_);
  frame_pending_ = false; frame_retries_ = 0;
  if (shared_) {
    diagnostics_ = {overlay::Read(shared_->api), overlay::Read(shared_->present_calls), overlay::Read(shared_->presents),
      overlay::Read(shared_->queue_source), overlay::Read(shared_->queue_pending), overlay::Read(shared_->render_error), overlay::Read(shared_->error)};
    LogState("overlay.stopped", diagnostics_.render_error ? diagnostics_.render_error : diagnostics_.initialization_error);
    InterlockedExchange(&shared_->alive, 0);
  }
  if (worker_.joinable()) worker_.join();
  if (remote_thread_) {
    const auto result = WaitForSingleObject(remote_thread_, 3000);
    if (result == WAIT_OBJECT_0 && process_ && remote_parameter_) VirtualFreeEx(process_, remote_parameter_, 0, MEM_RELEASE);
    else if (result != WAIT_OBJECT_0) Log("overlay.detach_pending", result);
    CloseHandle(remote_thread_); remote_thread_ = nullptr;
  } else if (process_ && remote_parameter_) VirtualFreeEx(process_, remote_parameter_, 0, MEM_RELEASE);
  remote_parameter_ = nullptr;
  if (process_) { CloseHandle(process_); process_ = nullptr; }
  if (shared_) { UnmapViewOfFile(shared_); shared_ = nullptr; }
  if (mapping_) { CloseHandle(mapping_); mapping_ = nullptr; }
  capture_abort_.store(false);
  if (host_) host_->SetGameTarget(nullptr);
  if (surface_) surface_->SetInteraction(true);
  interactive_ = true;
  std::lock_guard lock(mutex_); phase_ = "idle"; if (hotkeys_) error_.clear();
}
void OverlaySession::SetMode(bool interactive) {
  interactive = interactive && !collapsed_ && visible_;
  if (host_) host_->SetInteractive(interactive);
  interactive_ = interactive;
  if (shared_) InterlockedExchange(&shared_->interactive, interactive ? 1 : 0);
  if (surface_) surface_->SetInteraction(interactive && foreground_);
}
bool OverlaySession::attached() const {
  return shared_ && overlay::Read(shared_->alive) && overlay::Read(shared_->ready) == 1 && overlay::Read(shared_->presents) > 0 && !overlay::Read(shared_->render_error);
}
void OverlaySession::SetCollapsed(bool collapsed) {
  collapsed_ = collapsed;
  visible_ = true;
  if (shared_) {
    if (host_) { const auto bounds = host_->PresentationBounds(); shared_->left = bounds.left; shared_->top = bounds.top; }
    InterlockedExchange(&shared_->entry_size, MulDiv(44, static_cast<int>(host_ ? host_->CompanionDpi() : GetDpiForWindow(desktop_)), 96));
    InterlockedExchange(&shared_->collapsed, collapsed ? 1 : 0);
    InterlockedExchange(&shared_->visible, foreground_ ? 1 : 0);
  }
  SetMode(!collapsed);
  visibility_changed_(foreground_ && !collapsed);
}
void OverlaySession::SetForeground(bool foreground) {
  if (foreground_ == foreground) return;
  foreground_ = foreground;
  if (foreground && attempted_target_ && !Follows(*attempted_target_)) retry_on_foreground_ = true;
  if (shared_) InterlockedExchange(&shared_->visible, foreground && visible_ ? 1 : 0);
  if (surface_) surface_->SetInteraction(foreground && visible_ && !collapsed_ && interactive_);
  if (surface_ && foreground && visible_ && !collapsed_) surface_->Resize();
  visibility_changed_(foreground && visible_ && !collapsed_);
}
bool OverlaySession::DesktopFixture(const GameProcess& target) const {
  // Session fixtures exercise the ordinary window renderer, not DLL injection.
  const auto root = HookPath().parent_path().parent_path().parent_path() / L"Release";
  return test_mode_ && (CanonicalProgramPath(target.executable) == CanonicalProgramPath(root / L"GameMateSessionGame.exe") ||
      CanonicalProgramPath(target.executable) == CanonicalProgramPath(root / L"GameMateSessionGameOther.exe"));
}
void OverlaySession::FollowTarget(const GameProcess& target) {
  reveal_target_ = target;
  if (host_) host_->SetDesktopFixture(DesktopFixture(target));
  if (DesktopFixture(target)) return;
  if (Follows(target)) return;
  const bool same_attempt = attempted_target_ && attempted_target_->pid == target.pid && attempted_target_->created == target.created && attempted_target_->window == target.window;
  if (same_attempt && !retry_on_foreground_) return;
  if (GameSessions::IsCurrent(target) && MatchesProcess(target, false)) Connect(target);
}
void OverlaySession::RequestCollapse(bool collapsed) {
  try { collapse_requested_(collapsed); }
  catch (const std::exception& reason) { std::lock_guard lock(mutex_); error_ = reason.what(); Log("overlay.collapse_failed"); }
}
void OverlaySession::Hide() {
  visible_ = false;
  if (shared_) InterlockedExchange(&shared_->visible, 0);
  if (surface_) surface_->SetInteraction(false);
  visibility_changed_(false);
}
bool OverlaySession::MatchesTarget(HWND target, bool test_target) {
  const auto captured = GameSessions::Capture(target);
  return captured && MatchesProcess(*captured, test_target);
}
bool OverlaySession::MatchesProcess(const GameProcess& target, bool test_target) {
  std::error_code error;
  const auto path = std::filesystem::weakly_canonical(target.executable, error);
  if (error) return false;
  if (test_target) {
    if (!test_mode_) return false;
    const auto release_root = HookPath().parent_path().parent_path().parent_path() / L"Release";
    const auto expected64 = std::filesystem::weakly_canonical(release_root / L"overlay_tests.exe", error);
    if (!error && _wcsicmp(path.c_str(), expected64.c_str()) == 0) return true;
    error.clear();
    const auto expected32 = std::filesystem::weakly_canonical(
        HookPath().parent_path().parent_path().parent_path().parent_path() / L"windows-x86" / L"Release" / L"overlay_tests_x86.exe", error);
    return !error && _wcsicmp(path.c_str(), expected32.c_str()) == 0;
  }
  for (const auto& confirmed : confirmed_targets_) {
    const auto allowed = std::filesystem::weakly_canonical(confirmed, error);
    if (!error && _wcsicmp(path.c_str(), allowed.c_str()) == 0) return true;
  }
  if (allowed_target_.empty()) return false;
  const auto allowed = std::filesystem::weakly_canonical(allowed_target_, error);
  if (error) return false;
  if (!allow_directory_) return _wcsicmp(path.c_str(), allowed.c_str()) == 0;
  auto target_text = path.wstring(), allowed_text = allowed.wstring();
  std::transform(target_text.begin(), target_text.end(), target_text.begin(), towlower);
  std::transform(allowed_text.begin(), allowed_text.end(), allowed_text.begin(), towlower);
  if (allowed_text.back() != L'\\') allowed_text += L'\\';
  return target_text.starts_with(allowed_text);
}
void OverlaySession::Toggle(HWND target, bool test_target) {
  if (!surface_ || !desktop_) return;
  HWND foreground = target ? target : GetAncestor(GetForegroundWindow(), GA_ROOT);
  DWORD pid = 0; GetWindowThreadProcessId(foreground, &pid);
  if (!test_target && reveal_target_ && (foreground != reveal_target_->window || !GameSessions::IsCurrent(*reveal_target_))) {
    std::lock_guard lock(mutex_); error_ = "唤出前的游戏进程已变化，请重新唤出。"; return;
  }
  if (shared_ && overlay::Read(shared_->ready) == 1 && overlay::Read(shared_->presents) > 0 && !overlay::Read(shared_->render_error) && overlay::Read(shared_->alive) && IsWindow(reinterpret_cast<HWND>(shared_->target_window)) && (foreground == reinterpret_cast<HWND>(shared_->target_window) || pid == GetCurrentProcessId())) {
    RequestCollapse(overlay::Read(shared_->visible) && !collapsed_);
    return;
  }
  if (!foreground || pid == GetCurrentProcessId()) {
    RequestCollapse(IsWindowVisible(desktop_) && !collapsed_);
    return;
  }
  const auto captured = !test_target && reveal_target_ ? reveal_target_ : GameSessions::Capture(foreground);
  if (!captured || !MatchesProcess(*captured, test_target)) {
    std::lock_guard lock(mutex_); error_ = "当前前台程序与所选游戏不匹配。请切回该游戏；手动添加时请选择实际游戏程序。";
    Log("overlay.target_mismatch"); return;
  }
  if (!test_target && DesktopFixture(*captured)) { RequestCollapse(visible_ && !collapsed_); return; }
  if (collapsed_) RequestCollapse(false);
  Connect(*captured);
}
void OverlaySession::Connect(const GameProcess& captured) {
  const auto foreground = captured.window;
  const bool interactive = interactive_;
  const bool same_target = attempted_target_ && attempted_target_->pid == captured.pid && attempted_target_->created == captured.created && attempted_target_->window == captured.window;
  Stop();
  if (!same_target) transient_retries_ = 0;
  retry_after_ = 0;
  attempted_target_ = captured; retry_on_foreground_ = false; vulkan_restart_emitted_ = false; diagnostics_ = {}; last_waiting_ = {};
  interactive_ = interactive;
  if (!GameSessions::IsCurrent(captured)) { std::lock_guard lock(mutex_); error_ = "原游戏进程已变化，请重新唤出。"; return; }
  // Preparing a different companion can activate its desktop window. Return focus
  // to the original, validated process before waiting for game presentation.
  if (IsIconic(foreground)) ShowWindow(foreground, SW_RESTORE);
  if (GetAncestor(GetForegroundWindow(), GA_ROOT) != foreground && !SetForegroundWindow(foreground)) {
    std::lock_guard lock(mutex_); error_ = "Windows 未允许将焦点交回游戏，请切回游戏后重新唤出。"; return;
  }
  GUID guid{}; CoCreateGuid(&guid); wchar_t token[40]{}; StringFromGUID2(guid, token, 40);
  const std::wstring name = L"Local\\XinGameMate.Overlay." + std::wstring(token);
  CrossIntegrityMappingSecurity mapping_security;
  mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, mapping_security.get(), PAGE_READWRITE, 0, sizeof(overlay::Shared), name.c_str());
  shared_ = mapping_ ? static_cast<overlay::Shared*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(overlay::Shared))) : nullptr;
  if (!shared_) { const DWORD code = GetLastError(); std::lock_guard lock(mutex_); phase_ = "failed"; error_ = "无法创建覆盖画面通道。"; failure_stage_ = "frame_channel"; failure_code_ = code; LogState("overlay.attach_failed", code); return; }
  new (shared_) overlay::Shared;
  shared_->collapsed = collapsed_ ? 1 : 0;
  shared_->visible = visible_ && foreground_ ? 1 : 0;
  shared_->interactive = !collapsed_ && interactive_ ? 1 : 0;
  if (host_) {
    host_->SetGameTarget(foreground);
    const auto bounds = host_->PresentationBounds(); shared_->left = bounds.left; shared_->top = bounds.top;
    shared_->opacity = host_->settings().opacity;
  }
  shared_->entry_size = MulDiv(44, static_cast<int>(host_ ? host_->CompanionDpi() : GetDpiForWindow(desktop_)), 96);
  shared_->host_pid = GetCurrentProcessId(); shared_->target_window = reinterpret_cast<uint64_t>(foreground);
  shared_->ime_light_theme = light_theme_ ? 1 : 0;
  SyncShortcutsToShared();
  surface_->SetFrameSink([this](const void* pixels, int width, int height) { PublishFrame(pixels, width, height); });
  attach_started_ = GetTickCount64();
  poll_tick_ = attach_started_; presentation_wait_ = 0;
  {
    std::lock_guard lock(mutex_); phase_ = "attaching"; error_.clear(); failure_stage_.clear(); failure_code_ = 0;
  }
  LogState("overlay.attach_started");
  worker_ = std::thread([this, foreground, name, captured]() {
    try {
      if (!GameSessions::IsCurrent(captured)) throw std::runtime_error("原游戏进程已变化，请重新唤出。");
      Attach(foreground, name, captured.created);
    }
    catch (const AttachFailure& reason) { InterlockedExchange(&shared_->alive, 0); std::lock_guard lock(mutex_); phase_ = "failed"; error_ = reason.what(); failure_stage_ = reason.stage; failure_code_ = reason.code; LogState("overlay.attach_failed", reason.code); }
    catch (const std::exception& reason) { InterlockedExchange(&shared_->alive, 0); std::lock_guard lock(mutex_); phase_ = "failed"; error_ = reason.what(); failure_stage_ = "prepare"; failure_code_ = ERROR_GEN_FAILURE; LogState("overlay.attach_failed", failure_code_); }
  });
}
void OverlaySession::AttachX86(DWORD pid, const std::wstring& mapping_name, uint64_t created) {
  const auto helper = HelperPathX86();
  const auto dll = HookPathX86();
  if (!std::filesystem::is_regular_file(helper) || !std::filesystem::is_regular_file(dll)) {
    throw AttachFailure("component_file", ERROR_FILE_NOT_FOUND, "32 位原生覆盖组件缺失，请重新构建或恢复程序文件。");
  }
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE read_end = nullptr, write_end = nullptr;
  if (!CreatePipe(&read_end, &write_end, &sa, 0)) {
    throw AttachFailure("load_component", GetLastError(), "无法创建 32 位覆盖辅助通信通道。");
  }
  SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);

  std::wstring cmd = L"\"" + helper.wstring() + L"\" --pid " + std::to_wstring(pid) +
                     L" --created " + std::to_wstring(created) + L" --mapping \"" + mapping_name + L"\"";
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = write_end;
  si.hStdError = write_end;
  si.hStdInput = INVALID_HANDLE_VALUE;
  PROCESS_INFORMATION pi{};
  const BOOL launched = CreateProcessW(helper.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(write_end);
  if (!launched) {
    const DWORD code = GetLastError();
    CloseHandle(read_end);
    throw AttachFailure("load_component", code, "无法启动 32 位覆盖辅助程序，接入未完成。");
  }

  std::string output;
  const ULONGLONG deadline = GetTickCount64() + 8000;
  char chunk[256]{};
  while (true) {
    DWORD avail = 0;
    if (PeekNamedPipe(read_end, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
      DWORD read_bytes = 0;
      if (ReadFile(read_end, chunk, std::min<DWORD>(avail, sizeof(chunk) - 1), &read_bytes, nullptr) && read_bytes > 0) {
        if (output.size() < 512) output.append(chunk, read_bytes);
      }
    }
    if (WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0) {
      DWORD read_bytes = 0;
      while (PeekNamedPipe(read_end, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
             ReadFile(read_end, chunk, std::min<DWORD>(avail, sizeof(chunk) - 1), &read_bytes, nullptr) && read_bytes > 0) {
        if (output.size() < 512) output.append(chunk, read_bytes);
      }
      break;
    }
    if (GetTickCount64() >= deadline) {
      TerminateProcess(pi.hProcess, WAIT_TIMEOUT);
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
      CloseHandle(read_end);
      throw AttachFailure("load_component", WAIT_TIMEOUT, "32 位覆盖辅助程序超时，接入未完成。");
    }
  }
  DWORD helper_exit = 0;
  GetExitCodeProcess(pi.hProcess, &helper_exit);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  CloseHandle(read_end);

  unsigned long tid = 0;
  unsigned long long param_addr = 0;
  if (helper_exit == 0 && std::sscanf(output.c_str(), "OK %lu %llx", &tid, &param_addr) == 2 && tid != 0) {
    remote_parameter_ = reinterpret_cast<void*>(static_cast<uintptr_t>(param_addr));
    remote_thread_ = OpenThread(SYNCHRONIZE | THREAD_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(tid));
    return;
  }

  char stage_buf[64]{};
  unsigned long err_code = ERROR_GEN_FAILURE;
  if (std::sscanf(output.c_str(), "ERR %63s %lu", stage_buf, &err_code) == 2) {
    const std::string stage(stage_buf);
    const DWORD code = static_cast<DWORD>(err_code);
    if (stage == "module_identity") {
      throw AttachFailure("module_identity", code, "游戏仍加载着另一构建目录的 32 位覆盖组件，请退出游戏后重新启动再使用新版伴侣。");
    }
    if (stage == "open_process") {
      throw AttachFailure("open_process", code, "无法取得 32 位游戏接入权限（可能受系统或反作弊保护限制）。请保持游戏原有保护设置；可在主界面查看接入诊断。");
    }
    if (stage == "process_identity") {
      throw AttachFailure("process_identity", code, "原游戏进程已变化，请重新唤出。");
    }
    if (stage == "architecture") {
      throw AttachFailure("architecture", code, "目标游戏程序架构与 32 位覆盖组件不匹配。");
    }
    if (stage == "component_file") {
      throw AttachFailure("component_file", code, "32 位原生覆盖组件缺失，请重新构建或恢复程序文件。");
    }
    if (stage == "component_export") {
      throw AttachFailure("component_export", code, "32 位覆盖组件入口不完整，请重新构建。");
    }
    if (stage == "worker_parameter") {
      throw AttachFailure("worker_parameter", code, "无法为 32 位游戏建立覆盖通道。");
    }
    if (stage == "start_worker") {
      throw AttachFailure("start_worker", code, "无法启动 32 位覆盖组件，接入未完成。");
    }
    throw AttachFailure("load_component", code, "当前 32 位程序不允许加载覆盖组件，接入未完成。");
  }
  throw AttachFailure("load_component", helper_exit ? helper_exit : ERROR_GEN_FAILURE, "32 位覆盖辅助程序执行失败，接入未完成。");
}

void OverlaySession::Attach(HWND target, const std::wstring& mapping_name, uint64_t created) {
  DWORD pid = 0; GetWindowThreadProcessId(target, &pid);
  process_ = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE, FALSE, pid);
  if (!process_) {
    const DWORD code = GetLastError();
    if (code == ERROR_ACCESS_DENIED && !IsCurrentProcessElevated() && IsPidElevated(pid).value_or(false)) {
      throw AttachFailure("privilege_mismatch", code,
                          "当前游戏正以管理员权限运行，普通权限的 Xin GameMate 无法接入。请以普通权限重启 Steam／游戏，或在主界面点击「以管理员身份重启」。");
    }
    throw AttachFailure("open_process", code, "无法取得游戏接入权限（可能受系统或反作弊保护限制）。请保持游戏原有保护设置；可在主界面查看接入诊断。");
  }
  FILETIME started{}, ended{}, kernel_time{}, user_time{};
  if (!GetProcessTimes(process_, &started, &ended, &kernel_time, &user_time)) throw AttachFailure("process_identity", GetLastError(), "无法确认游戏进程身份，请重新唤出。");
  if (((static_cast<uint64_t>(started.dwHighDateTime) << 32) | started.dwLowDateTime) != created) throw AttachFailure("process_identity", ERROR_INVALID_HANDLE, "原游戏进程已变化，请重新唤出。");
  USHORT machine = 0, native = 0;
  if (!IsWow64Process2(process_, &machine, &native)) throw AttachFailure("architecture", GetLastError(), "无法读取游戏程序架构，接入未完成。");
  const bool is_x64 = machine == IMAGE_FILE_MACHINE_UNKNOWN && native == IMAGE_FILE_MACHINE_AMD64;
  const bool is_x86 = machine == IMAGE_FILE_MACHINE_I386 && native == IMAGE_FILE_MACHINE_AMD64;
  if (!is_x64 && !is_x86) {
    { std::lock_guard lock(mutex_); target_arch_ = "unsupported"; }
    throw AttachFailure("architecture", ERROR_EXE_MACHINE_TYPE_MISMATCH, "当前覆盖组件仅支持 Windows x64 与 x86（32 位）程序。");
  }
  { std::lock_guard lock(mutex_); target_arch_ = is_x86 ? "x86" : "x64"; }
  if (is_x86) {
    AttachX86(pid, mapping_name, created);
  } else {
    const auto dll = HookPath();
    if (!std::filesystem::is_regular_file(dll)) throw AttachFailure("component_file", ERROR_FILE_NOT_FOUND, "原生覆盖组件缺失，请重新构建或恢复程序文件。");
    RemoteModule(pid, dll.filename().wstring(), dll);
    const std::wstring path = dll.wstring();
    const size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote_path = VirtualAllocEx(process_, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote_path || !WriteProcessMemory(process_, remote_path, path.c_str(), bytes, nullptr)) { const DWORD code = GetLastError(); if (remote_path) VirtualFreeEx(process_, remote_path, 0, MEM_RELEASE); throw AttachFailure("load_parameter", code, "无法准备原生覆盖组件。"); }
    const auto kernel = GetModuleHandleW(L"kernel32.dll");
    const auto loader = GetProcAddress(kernel, "LoadLibraryW");
    HMODULE loader_module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(loader), &loader_module);
    wchar_t loader_name[MAX_PATH]{}; GetModuleFileNameW(loader_module, loader_name, MAX_PATH);
    const uintptr_t remote_base = RemoteModule(pid, std::filesystem::path(loader_name).filename().wstring());
    const auto remote_loader = reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_base + reinterpret_cast<uintptr_t>(loader) - reinterpret_cast<uintptr_t>(loader_module));
    HANDLE load = remote_base ? CreateRemoteThread(process_, nullptr, 0, remote_loader, remote_path, 0, nullptr) : nullptr;
    if (!load) { const DWORD code = remote_base ? GetLastError() : ERROR_MOD_NOT_FOUND; VirtualFreeEx(process_, remote_path, 0, MEM_RELEASE); throw AttachFailure("load_component", code, "当前程序不允许加载覆盖组件，接入未完成。"); }
    const auto wait = WaitForSingleObject(load, 3000); CloseHandle(load);
    if (wait == WAIT_OBJECT_0) VirtualFreeEx(process_, remote_path, 0, MEM_RELEASE);
    else throw AttachFailure("load_component", wait == WAIT_TIMEOUT ? WAIT_TIMEOUT : GetLastError(), "覆盖组件加载超时，接入未完成。");
    const uintptr_t module = RemoteModule(pid, dll.filename().wstring(), dll);
    if (!module) throw AttachFailure("load_component", ERROR_DLL_INIT_FAILED, "覆盖组件未能加载，当前环境尚未通过兼容验证。");
    HMODULE local = LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    const auto entry = local ? GetProcAddress(local, "StartOverlay") : nullptr;
    const uintptr_t offset = entry ? reinterpret_cast<uintptr_t>(entry) - reinterpret_cast<uintptr_t>(local) : 0;
    if (local) FreeLibrary(local);
    if (!offset) throw AttachFailure("component_export", ERROR_PROC_NOT_FOUND, "覆盖组件入口不完整，请重新构建。");
    // Derive the random mapping name from its creation, never from a predictable
    // PID. The worker receives an owned remote copy until it has exited.
    const size_t name_bytes = (mapping_name.size() + 1) * sizeof(wchar_t);
    remote_parameter_ = VirtualAllocEx(process_, nullptr, name_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote_parameter_ || !WriteProcessMemory(process_, remote_parameter_, mapping_name.c_str(), name_bytes, nullptr)) throw AttachFailure("worker_parameter", GetLastError(), "无法建立覆盖通道。");
    remote_thread_ = CreateRemoteThread(process_, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(module + offset), remote_parameter_, 0, nullptr);
    if (!remote_thread_) throw AttachFailure("start_worker", GetLastError(), "无法启动覆盖组件，接入未完成。");
  }
  for (unsigned attempt = 0; attempt < 1200 && overlay::Read(shared_->alive); ++attempt) {
    const auto ready = overlay::Read(shared_->ready);
    if (ready == 1) { PostMessageW(window_, WM_APP + 1, 0, 0); return; }
    if (ready == -1 || (remote_thread_ && WaitForSingleObject(remote_thread_, 0) == WAIT_OBJECT_0)) break;
    Sleep(10);
  }
  const auto code = overlay::Read(shared_->error);
  DWORD exit_code = STILL_ACTIVE;
  if (remote_thread_) GetExitCodeThread(remote_thread_, &exit_code);
  throw AttachFailure("install_hooks", code ? static_cast<DWORD>(code) : exit_code != STILL_ACTIVE && exit_code ? exit_code : WAIT_TIMEOUT, "当前图形呈现路径未能接入，请在主界面查看具体接入诊断。");
}
CapturedGameFrame OverlaySession::CaptureGameFrame(HWND fallback_window) {
  std::lock_guard capture_lock(capture_mutex_);
  HWND target_window = fallback_window;
  // 1. Prefer clean pre-overlay backbuffer capture when the in-game overlay is attached.
  if (shared_ && overlay::Read(shared_->alive) && overlay::Read(shared_->ready) == 1 &&
      overlay::Read(shared_->presents) > 0 && !overlay::Read(shared_->render_error) && !capture_abort_.load()) {
    if (!target_window) target_window = reinterpret_cast<HWND>(shared_->target_window);
    GUID guid{};
    wchar_t token[40]{};
    if (SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, token, 40) >= 38) {
      const std::wstring map_name = L"Local\\XinGameMate.Capture." + std::wstring(token);
      CrossIntegrityMappingSecurity cap_security;
      HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, cap_security.get(), PAGE_READWRITE, 0,
                                          static_cast<DWORD>(sizeof(overlay::CaptureFrame)), map_name.c_str());
      auto* cap_view = cap_map
          ? static_cast<overlay::CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(overlay::CaptureFrame)))
          : nullptr;
      if (cap_view) {
        cap_view->magic = overlay::kMagic;
        cap_view->width = 0;
        cap_view->height = 0;
        wcsncpy_s(shared_->capture_mapping, map_name.c_str(), _TRUNCATE);
        InterlockedExchange(&shared_->capture_error, 0);
        InterlockedExchange(&shared_->capture_width, 0);
        InterlockedExchange(&shared_->capture_height, 0);
        const LONG req = InterlockedIncrement(&shared_->capture_request);
        const ULONGLONG deadline = GetTickCount64() + 1200;
        while (GetTickCount64() < deadline && !capture_abort_.load() && overlay::Read(shared_->alive)) {
          if (overlay::Read(shared_->capture_done) == req) break;
          Sleep(10);
        }
        const bool ok = overlay::Read(shared_->capture_done) == req && overlay::Read(shared_->capture_error) == 0 &&
                        cap_view->magic == overlay::kMagic && cap_view->width > 0 && cap_view->height > 0 &&
                        cap_view->width <= static_cast<uint32_t>(overlay::kCaptureMaxEdge) &&
                        cap_view->height <= static_cast<uint32_t>(overlay::kCaptureMaxEdge);
        if (ok) {
          const int w = static_cast<int>(cap_view->width);
          const int h = static_cast<int>(cap_view->height);
          EncodedImage encoded = EncodeBgraToJpeg(cap_view->pixels, w, h, w * 4);
          UnmapViewOfFile(cap_view);
          CloseHandle(cap_map);
          Log("overlay.capture_completed");
          return {std::move(encoded), "overlay"};
        }
        Log("overlay.capture_fallback", static_cast<int>(overlay::Read(shared_->capture_error)));
        UnmapViewOfFile(cap_view);
      }
      if (cap_map) CloseHandle(cap_map);
    }
  }

  // 2. Fallback: capture the target game window's client area via PrintWindow / BitBlt.
  if (!target_window || !IsWindow(target_window)) {
    throw std::runtime_error("当前未检测到可截取的游戏画面，请确认游戏正在运行后重试。");
  }
  if (IsIconic(target_window)) {
    throw std::runtime_error("游戏窗口当前已最小化，请恢复游戏画面后再截图。");
  }
  RECT client{};
  if (!GetClientRect(target_window, &client) || client.right <= 0 || client.bottom <= 0) {
    throw std::runtime_error("无法读取游戏窗口画面区域，请切回游戏后重试。");
  }
  const int w = std::min<int>(client.right, 8192);
  const int h = std::min<int>(client.bottom, 8192);
  HDC screen_dc = GetDC(nullptr);
  if (!screen_dc) throw std::runtime_error("无法访问图形设备上下文。");
  HDC mem_dc = CreateCompatibleDC(screen_dc);
  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = w;
  bmi.bmiHeader.biHeight = -h;  // top-down BGRA
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bmp = mem_dc ? CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
  if (!mem_dc || !bmp || !bits) {
    if (bmp) DeleteObject(bmp);
    if (mem_dc) DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
    throw std::runtime_error("无法分配截图缓冲区，请重试。");
  }
  HGDIOBJ old_obj = SelectObject(mem_dc, bmp);
  BOOL copied = PrintWindow(target_window, mem_dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
  if (!copied) {
    HDC win_dc = GetDC(target_window);
    if (win_dc) {
      copied = BitBlt(mem_dc, 0, 0, w, h, win_dc, 0, 0, SRCCOPY);
      ReleaseDC(target_window, win_dc);
    }
  }
  EncodedImage encoded;
  std::string capture_err;
  if (copied) {
    auto* pixels = static_cast<uint8_t*>(bits);
    const size_t pixel_count = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < pixel_count; ++i) pixels[i * 4 + 3] = 255;
    try {
      encoded = EncodeBgraToJpeg(pixels, w, h, w * 4);
    } catch (const std::exception& reason) {
      capture_err = reason.what();
    }
  } else {
    capture_err = "无法截取当前游戏画面，请确认游戏未被独占锁定，或使用 Ctrl+V 粘贴截图。";
  }
  SelectObject(mem_dc, old_obj);
  DeleteObject(bmp);
  DeleteDC(mem_dc);
  ReleaseDC(nullptr, screen_dc);
  if (!capture_err.empty()) throw std::runtime_error(capture_err);
  Log("window.capture_completed");
  return {std::move(encoded), "window"};
}
void OverlaySession::LogState(const char* event, int error) {
  const LONG api = shared_ ? overlay::Read(shared_->api) : diagnostics_.api;
  const LONG calls = shared_ ? overlay::Read(shared_->present_calls) : diagnostics_.calls;
  const LONG presents = shared_ ? overlay::Read(shared_->presents) : diagnostics_.presents;
  const LONG queue_source = shared_ ? overlay::Read(shared_->queue_source) : diagnostics_.queue_source;
  const LONG queue_pending = shared_ ? overlay::Read(shared_->queue_pending) : diagnostics_.queue_pending;
  const LONG render_error = shared_ ? overlay::Read(shared_->render_error) : diagnostics_.render_error;
  Log(std::string(event) + " entry=" + selected_id_ + " pid=" + std::to_string(attempted_target_ ? attempted_target_->pid : 0) +
    " created=" + std::to_string(attempted_target_ ? attempted_target_->created : 0) + " stage=" + failure_stage_ +
    " api=" + std::to_string(api) + " present_calls=" + std::to_string(calls) + " presents=" + std::to_string(presents) +
    " queue_source=" + std::to_string(queue_source) + " queue_pending=" + std::to_string(queue_pending) +
    " render_error=" + std::to_string(render_error), error);
}
void OverlaySession::PublishFrame(const void* pixels, int width, int height) {
  frame_pending_ = shared_ && !overlay::Publish(*shared_, pixels, width, height);
  if (frame_pending_) ++frame_retries_;
}
void OverlaySession::Poll() {
  const auto foreground = GetAncestor(GetForegroundWindow(), GA_ROOT);
  if (foreground != last_foreground_) {
    last_foreground_ = foreground;
    raw_tracker_.ReconcileReleased(
        (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0,
        (GetAsyncKeyState(VK_MENU) & 0x8000) != 0,
        (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0,
        ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0);
    if (foreground_changed_) foreground_changed_(foreground);
  }
  if (!shared_) {
    if (retry_after_ && foreground_ && attempted_target_ && GetTickCount64() >= retry_after_) {
      const auto target = *attempted_target_;
      retry_after_ = 0;
      if (GameSessions::IsCurrent(target) && GetAncestor(GetForegroundWindow(), GA_ROOT) == target.window && MatchesProcess(target, false)) {
        Connect(target);
      }
    }
    return;
  }
  if (!surface_) return;
  const auto now = GetTickCount64();
  if (foreground_ && visible_ && overlay::Read(shared_->ready) == 1 && overlay::ValidSize(shared_->width, shared_->height)) presentation_wait_ += now - poll_tick_;
  poll_tick_ = now;
  // A contended shared buffer must not discard the final, static paint (for
  // example the last resize frame). Republish the view's latest owned pixels.
  if (frame_pending_) surface_->RepublishFrame();
  bool presenting = false, failed = false; std::string failure_message, failure_stage, arch; int failure_code = 0;
  { std::lock_guard lock(mutex_); presenting = phase_ == "attached"; failed = phase_ == "failed"; failure_message = error_; failure_stage = failure_stage_; failure_code = failure_code_; arch = target_arch_; }
  if (failed) {
    const std::string failed_entry = selected_id_;
    const bool visible = visible_; Stop(); if (visible) RequestCollapse(true);
    {
      std::lock_guard lock(mutex_); phase_ = "failed"; error_ = failure_message; failure_stage_ = failure_stage; failure_code_ = failure_code; target_arch_ = arch;
    }
    if (failure_stage == "install_hooks" && (failure_code == ERROR_TIMEOUT || failure_code == WAIT_TIMEOUT) && transient_retries_ < 3) {
      ++transient_retries_;
      retry_after_ = GetTickCount64() + 2500;
    } else {
      retry_after_ = 0;
    }
    if (compatibility_observed_ && !failed_entry.empty()) {
      if (failure_stage == "architecture" && arch == "unsupported") {
        compatibility_observed_(failed_entry, {CompatibilityObservationKind::DeterministicUnsupported, 0, "unsupported", IsCurrentProcessElevated(), "unsupported_arch", ""});
      } else if (failure_stage == "unsupported_vulkan_x86") {
        compatibility_observed_(failed_entry, {CompatibilityObservationKind::DeterministicUnsupported, 0, "x86", IsCurrentProcessElevated(), "unsupported_vulkan_x86", ""});
      } else if (failure_stage == "open_process" && failure_code == ERROR_ACCESS_DENIED) {
        compatibility_observed_(failed_entry, {CompatibilityObservationKind::DeterministicUnsupported, 0, arch, IsCurrentProcessElevated(), "protected_process", ""});
      }
    }
    return;
  }
  if (presenting && (!overlay::Read(shared_->alive) || !IsWindow(reinterpret_cast<HWND>(shared_->target_window)))) {
    const bool visible = visible_; Stop(); if (visible) RequestCollapse(true); return;
  }
  const auto failure = overlay::Read(shared_->render_error);
  if (failure) {
    std::lock_guard lock(mutex_);
    if (phase_ != "failed") { phase_ = "failed"; error_ = "游戏内覆盖绘制失败。"; failure_stage_ = "render"; failure_code_ = failure; LogState("overlay.render_failed", failure); }
  }
  std::optional<CompatibilityObservation> presented_obs;
  std::string presented_entry;
  std::pair<std::string, DWORD> vulkan_restart_notify{"", 0};
  {
    std::lock_guard lock(mutex_);
    const LONG api = overlay::Read(shared_->api);
    const LONG calls = overlay::Read(shared_->present_calls);
    const LONG presents = overlay::Read(shared_->presents);
    const LONG queue_source = overlay::Read(shared_->queue_source);
    const LONG queue_pending = overlay::Read(shared_->queue_pending);
    const bool has_vk_runtime = overlay::Read(shared_->vulkan_runtime) != 0;
    const bool has_vk_layer = overlay::Read(shared_->vulkan_layer) != 0;

    if ((phase_ == "attaching" || phase_ == "waiting") && presents > 0 && !failure) {
      phase_ = "attached"; error_.clear(); failure_stage_.clear(); failure_code_ = 0; transient_retries_ = 0; retry_after_ = 0;
      ShowWindow(desktop_, SW_HIDE); visibility_changed_(foreground_ && visible_ && !collapsed_); LogState("overlay.presenting");
      if (!selected_id_.empty() && api > 0) {
        presented_entry = selected_id_;
        presented_obs = CompatibilityObservation{CompatibilityObservationKind::Presented, static_cast<int>(api), target_arch_, IsCurrentProcessElevated(), "", ""};
      }
    } else if ((phase_ == "attaching" || phase_ == "waiting") && !failure && !calls && has_vk_runtime && !has_vk_layer && target_arch_ == "x86" && presentation_wait_ >= 2500) {
      phase_ = "failed";
      failure_stage_ = "unsupported_vulkan_x86";
      failure_code_ = ERROR_NOT_SUPPORTED;
      error_ = "检测到 32 位 Vulkan 游戏，当前版本暂不支持 32 位 Vulkan 覆盖。";
      LogState("overlay.unsupported_vulkan_x86", ERROR_NOT_SUPPORTED);
    } else if ((phase_ == "attaching" || phase_ == "waiting") && !failure && !calls && has_vk_runtime && !has_vk_layer && target_arch_ != "x86" && presentation_wait_ >= 2000) {
      const bool entering = failure_stage_ != "vulkan_restart";
      phase_ = "waiting";
      failure_stage_ = "vulkan_restart";
      failure_code_ = 0;
      error_ = "检测到 Vulkan 游戏首次运行，已为您准备好伴侣配置。正常退出并重开一次游戏即可显示悬浮入口。";
      if (entering) {
        last_waiting_ = {api, calls, presents, queue_source, queue_pending, failure, overlay::Read(shared_->error)};
        LogState("overlay.vulkan_restart_required", 0);
      }
      if (!vulkan_restart_emitted_ && attempted_target_ && !selected_id_.empty()) {
        vulkan_restart_emitted_ = true;
        vulkan_restart_notify = {selected_id_, attempted_target_->pid};
      }
    } else if (phase_ == "attaching" && presentation_wait_ > 8000) {
      phase_ = "waiting"; failure_code_ = WAIT_TIMEOUT;
      failure_stage_ = queue_pending ? "presentation_queue" : calls ? "first_frame" : "presentation_entry";
      error_ = queue_pending ? "已收到游戏画面，正在等待可确认的呈现队列。" : "覆盖组件已加载，正在等待游戏呈现画面。";
      last_waiting_ = {api, calls, presents, queue_source, queue_pending, failure, overlay::Read(shared_->error)};
      LogState("overlay.presentation_waiting", WAIT_TIMEOUT);
    } else if (phase_ == "waiting" && !failure) {
      failure_stage_ = queue_pending ? "presentation_queue" : calls ? "first_frame" : "presentation_entry";
      error_ = queue_pending ? "已收到游戏画面，正在等待可确认的呈现队列。" : "覆盖组件已加载，正在等待游戏呈现画面。";
      const bool changed = api != last_waiting_.api || (calls > 0) != (last_waiting_.calls > 0) ||
          presents != last_waiting_.presents || queue_source != last_waiting_.queue_source ||
          queue_pending != last_waiting_.queue_pending || failure != last_waiting_.render_error;
      if (changed) {
        last_waiting_ = {api, calls, presents, queue_source, queue_pending, failure, overlay::Read(shared_->error)};
        LogState("overlay.waiting_updated", WAIT_TIMEOUT);
      }
    }
  }
  if (presented_obs && compatibility_observed_) compatibility_observed_(presented_entry, *presented_obs);
  if (vulkan_restart_notify.second && vulkan_restart_needed_) {
    vulkan_restart_needed_(vulkan_restart_notify.first, vulkan_restart_notify.second);
  }
  overlay::Input input;
  InterlockedExchange(&shared_->ime_requested, surface_->text_input_active() ? 1 : 0);
  const LONG ime_state = overlay::Read(shared_->ime_state) | ((overlay::Read(shared_->ime_conversion) & IME_CMODE_NATIVE) ? 32 : 0);
  const LONG ime_error = overlay::Read(shared_->ime_error);
  if (ime_state != last_ime_state_) { last_ime_state_ = ime_state; Log("overlay.ime_state", ime_state); }
  if (ime_error != last_ime_error_) { last_ime_error_ = ime_error; if (ime_error) Log("overlay.ime_failed", ime_error); }
  for (unsigned count = 0; count < overlay::kInputCapacity && overlay::Pop(*shared_, input); ++count) {
    if (input.message == overlay::kExpand) { if (collapsed_ && overlay::Read(shared_->visible)) RequestCollapse(false); }
    else if (input.message == overlay::kHotkeyToggle) HandleToggleHotkey("overlay");
    else if (input.message == overlay::kHotkeyMode) HandleModeHotkey("overlay");
    else if (host_ && host_->HandleOverlayInput(input)) {}
    else surface_->SendInput(input);
  }
  if (host_) {
    host_->RepairBounds();
    const auto bounds = host_->PresentationBounds(); shared_->left = bounds.left; shared_->top = bounds.top;
    InterlockedExchange(&shared_->entry_size, MulDiv(44, static_cast<int>(host_->CompanionDpi()), 96));
    InterlockedExchange(&shared_->opacity, host_->settings().opacity);
  }
  if (overlay::Read(shared_->dropped_inputs)) { overlay::Input cancel; cancel.message = overlay::kCaptureLost; surface_->SendInput(cancel); InterlockedExchange(&shared_->dropped_inputs, 0); Log("overlay.input_queue_full"); }
}
std::string OverlaySession::Status() {
  auto result = CefDictionaryValue::Create();
  {
    std::lock_guard lock(mutex_); result->SetString("phase", phase_); result->SetString("error", error_);
    result->SetString("failureStage", failure_stage_); result->SetInt("failureCode", failure_code_);
    result->SetString("targetArch", target_arch_);
    result->SetBool("vulkanRestartRequired", failure_stage_ == "vulkan_restart");
  }
  result->SetString("entryId", selected_id_);
  result->SetInt("targetPid", attempted_target_ ? attempted_target_->pid : 0);
  result->SetInt("presentCalls", shared_ ? overlay::Read(shared_->present_calls) : diagnostics_.calls);
  result->SetInt("queueSource", shared_ ? overlay::Read(shared_->queue_source) : diagnostics_.queue_source);
  result->SetBool("queuePending", shared_ ? overlay::Read(shared_->queue_pending) : diagnostics_.queue_pending);
  result->SetBool("vulkanLayerActive", shared_ && overlay::Read(shared_->vulkan_layer));
  if (surface_ && surface_->resize_failed() && result->GetString("error").empty()) result->SetString("error", "伴侣画面更新失败，请收起后重新展开。");
  result->SetBool("hotkeys", hotkeys_);
  result->SetBool("collapsed", collapsed_);
  result->SetBool("visible", visible_ && foreground_);
  result->SetBool("interactive", interactive_);
  result->SetInt("opacity", host_ ? host_->settings().opacity : 100);
  result->SetString("settingsError", host_ ? host_->settings_error() : "");
  WriteSettings(result);
  result->SetInt("api", shared_ ? overlay::Read(shared_->api) : diagnostics_.api);
  result->SetInt("presents", shared_ ? overlay::Read(shared_->presents) : diagnostics_.presents);
  result->SetBool("dxgiFullscreen", shared_ && overlay::Read(shared_->fullscreen));
  result->SetInt("renderError", shared_ ? overlay::Read(shared_->render_error) : diagnostics_.render_error);
  result->SetInt("initializationError", shared_ ? overlay::Read(shared_->error) : diagnostics_.initialization_error);
  result->SetBool("imeRequested", shared_ && overlay::Read(shared_->ime_requested));
  result->SetBool("imeActive", shared_ && overlay::Read(shared_->ime_active));
  result->SetInt("imeError", shared_ ? overlay::Read(shared_->ime_error) : 0);
  result->SetInt("imeState", shared_ ? overlay::Read(shared_->ime_state) : 0);
  result->SetInt("imeConversion", shared_ ? overlay::Read(shared_->ime_conversion) : 0);
  result->SetInt("imeLayout", shared_ ? overlay::Read(shared_->ime_layout) : 0);
  result->SetInt("imeReassociations", shared_ ? overlay::Read(shared_->ime_reassociations) : 0);
  result->SetInt("imePreviousSelf", shared_ ? overlay::Read(shared_->ime_previous_self) : 0);
  result->SetInt("imeResetInUpdate", shared_ ? overlay::Read(shared_->ime_reset_in_update) : 0);
  result->SetInt("imeGameAssociations", shared_ ? overlay::Read(shared_->ime_game_associations) : 0);
  result->SetInt("imeDeferredAssociations", shared_ ? overlay::Read(shared_->ime_deferred_associations) : 0);
  result->SetInt("imeAssociateFlags", shared_ ? overlay::Read(shared_->ime_associate_flags) : 0);
  result->SetInt("imeTsfState", shared_ ? overlay::Read(shared_->ime_tsf_state) : 0);
  result->SetBool("imeTsfBorrowed", shared_ && overlay::Read(shared_->ime_tsf_borrowed) != 0);
  result->SetInt("imeTsfReassociations", shared_ ? overlay::Read(shared_->ime_tsf_reassociations) : 0);
  result->SetInt("imeCandidateEvents", shared_ ? overlay::Read(shared_->ime_candidate_events) : 0);
  result->SetInt("imeCandidateBytes", shared_ ? overlay::Read(shared_->ime_candidate_bytes) : 0);
  overlay::Candidates candidates;
  const bool candidate_available = shared_ && overlay::Read(shared_->ime_active) && overlay::ReadCandidates(*shared_, candidates);
  result->SetInt("candidateCount", candidate_available ? candidates.count : 0);
  if (candidate_available && candidates.count) {
    RECT area{}; GetClientRect(reinterpret_cast<HWND>(shared_->target_window), &area);
    const auto bounds = overlay::CandidateBounds(*shared_, candidates, GetDpiForWindow(reinterpret_cast<HWND>(shared_->target_window)), area);
    result->SetInt("candidateLeft", bounds.left); result->SetInt("candidateTop", bounds.top);
    result->SetInt("candidateWidth", bounds.right - bounds.left); result->SetInt("candidateHeight", bounds.bottom - bounds.top);
    if (test_mode_) {
      auto words = CefListValue::Create();
      for (unsigned row = 0; row < candidates.count; ++row) words->SetString(row, std::wstring(candidates.text[row], wcsnlen_s(candidates.text[row], std::size(candidates.text[row]))));
      result->SetList("candidateWords", words);
    }
  }
  result->SetInt("inputRead", shared_ ? overlay::Read(shared_->input_read) : 0);
  result->SetInt("inputWrite", shared_ ? overlay::Read(shared_->input_write) : 0);
  result->SetInt("frameWidth", shared_ ? shared_->width : 0);
  result->SetInt("frameHeight", shared_ ? shared_->height : 0);
  result->SetInt("left", shared_ ? shared_->left : 0); result->SetInt("top", shared_ ? shared_->top : 0);
  RECT client{}; if (desktop_) GetClientRect(desktop_, &client);
  result->SetInt("clientWidth", client.right); result->SetInt("clientHeight", client.bottom);
  const RECT geometry = host_ ? host_->GameBounds() : RECT{};
  result->SetInt("geometryWidth", geometry.right - geometry.left); result->SetInt("geometryHeight", geometry.bottom - geometry.top);
  result->SetBool("targetForeground", shared_ && GetForegroundWindow() == reinterpret_cast<HWND>(shared_->target_window));
  result->SetInt("frames", shared_ ? overlay::Read(shared_->frame_number) : 0);
  result->SetInt("frameRetries", frame_retries_);
  result->SetInt("uiFrames", surface_ ? surface_->ui_frames() : 0);
  result->SetInt("webFrames", surface_ ? surface_->web_frames() : 0);
  wchar_t target_class[128]{};
  if (shared_) GetClassNameW(reinterpret_cast<HWND>(shared_->target_window), target_class, 128);
  result->SetString("targetClass", target_class);
  auto value = CefValue::Create(); value->SetDictionary(result); return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}
LRESULT CALLBACK OverlaySession::WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* self = reinterpret_cast<OverlaySession*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_NCCREATE) { self = static_cast<OverlaySession*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams); SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self)); }
  if (!self) return DefWindowProcW(window, message, wparam, lparam);
  try {
  if (message == WM_HOTKEY) {
    if (wparam == self->shortcut_ids_[0]) self->HandleToggleHotkey("wm_hotkey");
    else if (wparam == self->shortcut_ids_[1]) self->HandleModeHotkey("wm_hotkey");
    return 0;
  }
  if (message == WM_INPUT) {
    self->HandleRawInput(reinterpret_cast<HRAWINPUT>(lparam));
    return 0;
  }
  if (message == WM_APP + 66 && self->MatchesTarget(reinterpret_cast<HWND>(lparam), true)) { self->Toggle(reinterpret_cast<HWND>(lparam), true); return 0; }
  if ((message == WM_APP + 67 || message == WM_APP + 68) && self->test_mode_ && self->reveal_requested_) {
    // Session tests route a real, explicitly built window without loading an overlay.
    const auto target = GameSessions::Capture(message == WM_APP + 68 ? GetForegroundWindow() : reinterpret_cast<HWND>(lparam));
    const auto root = HookPath().parent_path().parent_path().parent_path() / L"Release";
    if (target && (CanonicalProgramPath(target->executable) == CanonicalProgramPath(root / L"GameMateSessionGame.exe") ||
        CanonicalProgramPath(target->executable) == CanonicalProgramPath(root / L"GameMateSessionGameOther.exe"))) {
      self->reveal_target_.reset();
      try { if (self->reveal_requested_(target->window)) self->RequestCollapse(false); }
      catch (const std::exception&) { Log("session.test_reveal_failed"); }
    }
    return 0;
  }
  if (message == WM_TIMER) { self->Poll(); return 0; }
  if (message == WM_APP + 1) {
    self->LogState("overlay.component_ready"); return 0;
  }
  return DefWindowProcW(window, message, wparam, lparam);
  } catch (const std::exception& reason) {
    std::lock_guard lock(self->mutex_);
    if (self->error_ != reason.what()) Log("companion.control_failed", GetLastError());
    self->error_ = reason.what();
    if (message == WM_TIMER) {
      self->phase_ = "failed";
      if (self->shared_) InterlockedExchange(&self->shared_->alive, 0);
    }
    return 0;
  }
}
}
