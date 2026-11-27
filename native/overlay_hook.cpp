#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <atomic>
#include <mutex>
#include <tuple>
#include <vector>
#include <cstddef>
#include <MinHook.h>
#include "overlay_renderer.h"
#include "overlay_ime_candidates.h"
#include "overlay_vulkan.h"

using namespace gamemate::overlay;
using Microsoft::WRL::ComPtr;
namespace {
using Present = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using PresentOne = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using Resize = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeOne = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
using Execute = void (STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using CreateChain = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateHwndChain = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
std::atomic<Shared*> shared_state{nullptr};
std::atomic<unsigned> callbacks{0};
std::atomic<bool> running{false};
Present original_present11 = nullptr, original_present12 = nullptr;
PresentOne original_present_one11 = nullptr, original_present_one12 = nullptr;
Resize original_resize11 = nullptr, original_resize12 = nullptr;
ResizeOne original_resize_one11 = nullptr, original_resize_one12 = nullptr;
Execute original_execute = nullptr;
CreateChain original_create_chain = nullptr;
CreateHwndChain original_create_hwnd_chain = nullptr;
SHORT (WINAPI* original_async_key)(int) = nullptr;
SHORT (WINAPI* original_key_state)(int) = nullptr;
BOOL (WINAPI* original_keyboard_state)(PBYTE) = nullptr;
BOOL (WINAPI* original_peek_w)(LPMSG, HWND, UINT, UINT, UINT) = nullptr;
BOOL (WINAPI* original_peek_a)(LPMSG, HWND, UINT, UINT, UINT) = nullptr;
BOOL (WINAPI* original_get_w)(LPMSG, HWND, UINT, UINT) = nullptr;
BOOL (WINAPI* original_get_a)(LPMSG, HWND, UINT, UINT) = nullptr;
BOOL (WINAPI* original_translate)(const MSG*) = nullptr;
HIMC (WINAPI* original_associate_context)(HWND, HIMC) = nullptr;
BOOL (WINAPI* original_associate_context_ex)(HWND, HIMC, DWORD) = nullptr;
BOOL (WINAPI* original_cursor_pos)(int, int) = nullptr;
BOOL (WINAPI* original_clip_cursor)(const RECT*) = nullptr;
HCURSOR (WINAPI* original_set_cursor)(HCURSOR) = nullptr;
UINT (WINAPI* original_raw_input)(HRAWINPUT, UINT, LPVOID, PUINT, UINT) = nullptr;
UINT (WINAPI* original_raw_buffer)(PRAWINPUT, PUINT, UINT) = nullptr;
WNDPROC original_window_proc = nullptr;
HWND target_window = nullptr;
HIMC game_ime = nullptr, overlay_ime = nullptr;
bool ime_borrowed = false, ime_changing = false, ime_caret_owned = false, ime_caret_saved = false;
POINT game_caret{};
ImeCandidates ime_candidates;
bool candidate_pressed = false;
thread_local bool system_keyboard_state = false;
struct SystemKeyboardScope {
  bool previous;
  explicit SystemKeyboardScope(bool enabled) : previous(system_keyboard_state) { system_keyboard_state = enabled; }
  ~SystemKeyboardScope() { system_keyboard_state = previous; }
};
UINT ime_message = 0;
SRWLOCK cursor_lock = SRWLOCK_INIT;
RECT game_clip{};
bool has_game_clip = false;
bool cursor_borrowed = false;
std::mutex graphics_mutex;
Renderer renderer;
thread_local unsigned vulkan_presentations = 0;
// Only a queue submitted synchronously by THIS swap chain's real Present can
// identify an existing DX12 chain. Unrelated/last-used queues are never candidates.
struct Presentation;
thread_local Presentation* presentation = nullptr;
struct Presentation {
  Presentation* previous = presentation;
  IDXGISwapChain* chain;
  ComPtr<ID3D12Device> device;
  ComPtr<ID3D12CommandQueue> candidate;
  bool ambiguous = false, target = false;
  explicit Presentation(IDXGISwapChain* value, UINT flags) : chain(value) {
    DXGI_SWAP_CHAIN_DESC desc{};
    target = !vulkan_presentations && !(flags & DXGI_PRESENT_TEST) && SUCCEEDED(chain->GetDesc(&desc)) && desc.OutputWindow == target_window;
    if (target) {
      if (auto* shared = shared_state.load()) InterlockedIncrement(&shared->present_calls);
      if (!PresentationQueue(chain)) chain->GetDevice(IID_PPV_ARGS(&device));
    }
    presentation = this;
  }
  ~Presentation() { presentation = previous; }
  void Observe(ID3D12CommandQueue* queue) {
    if (!device || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
    ComPtr<ID3D12Device> owner;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&owner))) || owner.Get() != device.Get()) return;
    if (candidate && candidate.Get() != queue) ambiguous = true;
    else candidate = queue;
  }
  void Complete(HRESULT result) {
    if (SUCCEEDED(result) && candidate && !ambiguous && SUCCEEDED(chain->SetPrivateDataInterface(kPresentationQueue, candidate.Get()))) {
      if (auto* shared = shared_state.load()) { InterlockedExchange(&shared->queue_source, 2); InterlockedExchange(&shared->queue_pending, 0); }
    }
  }
};
std::atomic<bool> held_keys[256]{};
std::atomic<bool> companion_keys[256]{};
std::atomic<bool> keyboard_owned{false};
std::atomic<unsigned> companion_buttons{0}, suppressed_buttons{0};
std::atomic<bool> floating_pressed{false}, floating_suppressed{false}, floating_raw_up{false};
POINT floating_start{}, floating_origin{};
bool floating_dragged = false;
HWND floating_previous_capture = nullptr;
HWND interaction_previous_capture = nullptr;
bool interaction_captured = false;
void EndInteractionCapture(bool restore) {
  const auto previous = interaction_previous_capture; interaction_previous_capture = nullptr; interaction_captured = false;
  if (GetCapture() == target_window && previous != target_window) {
    ReleaseCapture();
    if (restore && IsWindow(previous)) SetCapture(previous);
  }
}
void EndFloatingCapture(bool restore) {
  const auto previous = floating_previous_capture; floating_previous_capture = nullptr;
  if (GetCapture() == target_window && previous != target_window) {
    ReleaseCapture();
    if (restore && IsWindow(previous)) SetCapture(previous);
  }
}
HWND subclass_window = nullptr;
bool retained_subclass = false;
std::atomic<bool> subclass_installed{false};
std::atomic<bool> install_requested{false};
LONG initialization_error = 0;
std::vector<void*> hook_targets;
struct Callback { Callback() { ++callbacks; } ~Callback() { --callbacks; } };
void Fail(HRESULT error) { if (auto* shared = shared_state.load()) { InterlockedExchange(&shared->render_error, error); InterlockedExchange(&shared->visible, 0); } }
bool Expanded(Shared* shared) {
  return shared && Read(shared->alive) && Read(shared->visible) && !Read(shared->collapsed) && Read(shared->interactive) && Read(shared->presents) > 0 && !Read(shared->render_error) && GetForegroundWindow() == target_window;
}
bool Interacting(Shared* shared) { return Expanded(shared) && keyboard_owned.load(); }
void PositionIme(HWND window, Shared& shared) {
  // Overlay-rendered candidates use the CEF caret coordinates directly.
  // Touch the game's system caret only for a provider's native-UI fallback.
  if (!ime_candidates.NativeUiRequired()) return;
  if (!ime_caret_owned && !ime_caret_saved) {
    GUITHREADINFO info{sizeof(info)};
    ime_caret_saved = GetGUIThreadInfo(GetCurrentThreadId(), &info) && info.hwndCaret == window && GetCaretPos(&game_caret);
    if (!info.hwndCaret) ime_caret_owned = CreateCaret(window, nullptr, 1, 1) != FALSE;
  }
  RECT client{}; GetClientRect(window, &client);
  const POINT point{std::clamp(shared.left + Read(shared.ime_x), 0L, std::max(0L, client.right - 1)),
      std::clamp(shared.top + Read(shared.ime_y), 0L, std::max(0L, client.bottom - 1))};
  COMPOSITIONFORM composition{}; composition.dwStyle = CFS_POINT; composition.ptCurrentPos = point;
  ImmSetCompositionWindow(overlay_ime, &composition);
  CANDIDATEFORM candidate{}; candidate.dwStyle = CFS_CANDIDATEPOS; candidate.ptCurrentPos = point;
  ImmSetCandidateWindow(overlay_ime, &candidate);
  if (ime_caret_owned || ime_caret_saved) SetCaretPos(point.x, point.y);
}
void UpdateIme(HWND window, bool enabled) {
  if (ime_changing) return;
  ime_changing = true;
  SystemKeyboardScope system_keys(true);
  auto* shared = shared_state.load();
  auto context = ImmGetContext(window);
  if (context) ImmReleaseContext(window, context);
  if (enabled && (!ime_borrowed || context != overlay_ime)) {
    const bool created = !overlay_ime;
    if (created) overlay_ime = ImmCreateContext();
    if (overlay_ime) {
      const bool first = !ime_borrowed;
      const auto previous = ImmAssociateContext(window, overlay_ime);
      if (previous != overlay_ime) game_ime = previous;
      else if (shared) InterlockedIncrement(&shared->ime_previous_self);
      context = ImmGetContext(window);
      ime_borrowed = context == overlay_ime;
      if (context) ImmReleaseContext(window, context);
      if (shared && !first && ime_borrowed) InterlockedIncrement(&shared->ime_reassociations);
      if (created) {
        DWORD conversion = IME_CMODE_ALPHANUMERIC, sentence = 0;
        if (game_ime && ImmGetOpenStatus(game_ime)) ImmGetConversionStatus(game_ime, &conversion, &sentence);
        // The private text endpoint must be open for the input service to
        // receive its switching keys. A disabled game starts in English;
        // opening the service does not force Chinese conversion mode.
        ImmSetConversionStatus(overlay_ime, conversion, sentence);
        ImmSetOpenStatus(overlay_ime, TRUE);
      }
    }
    if (shared) InterlockedExchange(&shared->ime_error, ime_borrowed ? 0 : ERROR_NOT_SUPPORTED);
  } else if (!enabled && ime_borrowed) {
    ime_candidates.Detach(); candidate_pressed = false;
    ImmNotifyIME(overlay_ime, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
    ime_borrowed = false;
    // A game may replace its context while our lease is ending. Restore only
    // our own association, never overwrite a newer game-owned context.
    if (context == overlay_ime) ImmAssociateContext(window, game_ime);
    game_ime = nullptr;
    if (ime_caret_owned) { DestroyCaret(); ime_caret_owned = false; }
    else if (ime_caret_saved) SetCaretPos(game_caret.x, game_caret.y);
    ime_caret_saved = false;
  }
  if (shared) {
    const bool focused = GetFocus() == window;
    const bool associated = enabled && ime_borrowed && context == overlay_ime;
    DWORD conversion = 0, sentence = 0;
    const bool converted = associated && ImmGetConversionStatus(overlay_ime, &conversion, &sentence);
    const bool open = associated && ImmGetOpenStatus(overlay_ime);
    InterlockedExchange(&shared->ime_active, associated && focused ? 1 : 0);
    InterlockedExchange(&shared->ime_state, (enabled ? 1 : 0) | (focused ? 2 : 0) | (associated ? 4 : 0) | (open ? 8 : 0) | (converted ? 16 : 0));
    InterlockedExchange(&shared->ime_conversion, conversion);
    InterlockedExchange(&shared->ime_layout, static_cast<LONG>(reinterpret_cast<uintptr_t>(GetKeyboardLayout(0))));
    if (associated) {
      PositionIme(window, *shared); ime_candidates.Attach(*shared, overlay_ime);
      const auto after = ImmGetContext(window);
      if (after) ImmReleaseContext(window, after);
      if (after != overlay_ime) {
        InterlockedIncrement(&shared->ime_reset_in_update);
        InterlockedExchange(&shared->ime_active, 0);
        InterlockedAnd(&shared->ime_state, ~4L);
        InterlockedExchange(&shared->ime_error, ERROR_INVALID_STATE);
      }
    }
  }
  ime_changing = false;
}
bool InsideCompanion(Shared* shared, POINT point) {
  return shared && point.x >= shared->left && point.y >= shared->top && point.x < shared->left + shared->width && point.y < shared->top + shared->height;
}
int CandidateRow(Shared* shared, POINT point) {
  if (!shared || !Read(shared->ime_active)) return -1;
  Candidates candidates; RECT client{};
  if (!ReadCandidates(*shared, candidates) || !candidates.count || !GetClientRect(target_window, &client)) return -1;
  const UINT dpi = GetDpiForWindow(target_window);
  const auto bounds = CandidateBounds(*shared, candidates, dpi, client);
  const int row = (point.y - bounds.top - MulDiv(6, dpi, 96)) / std::max(1, MulDiv(30, dpi, 96));
  return PtInRect(&bounds, point) && point.y >= bounds.top + MulDiv(6, dpi, 96) && row >= 0 && row < static_cast<int>(candidates.count) ? row : -1;
}
unsigned MouseButton(int key) {
  return key == VK_LBUTTON ? 1 : key == VK_RBUTTON ? 2 : key == VK_MBUTTON ? 4 : key == VK_XBUTTON1 ? 8 : key == VK_XBUTTON2 ? 16 : 0;
}
bool GameMouseHeld() { return held_keys[VK_LBUTTON] || held_keys[VK_RBUTTON] || held_keys[VK_MBUTTON] || held_keys[VK_XBUTTON1] || held_keys[VK_XBUTTON2]; }
bool OwnMouse(Shared* shared) {
  if (!Expanded(shared)) return false;
  if (companion_buttons.load()) return true;
  if (GameMouseHeld()) return false;
  POINT point{}; GetCursorPos(&point); ScreenToClient(target_window, &point);
  return InsideCompanion(shared, point) || CandidateRow(shared, point) >= 0;
}
bool Floating(Shared* shared) {
  return shared && Read(shared->alive) && Read(shared->visible) && Read(shared->collapsed) && Read(shared->presents) > 0 && !Read(shared->render_error) && GetForegroundWindow() == target_window;
}
bool InsideEntry(Shared* shared, POINT point) {
  const LONG size = Read(shared->entry_size);
  return point.x >= shared->left && point.y >= shared->top && point.x < shared->left + size && point.y < shared->top + size;
}
bool SuppressFloatingLeft() {
  auto* shared = shared_state.load();
  if (!Floating(shared)) return false;
  POINT point{}; GetCursorPos(&point); ScreenToClient(target_window, &point);
  return floating_suppressed.load() || (!held_keys[VK_LBUTTON] && InsideEntry(shared, point));
}
bool SuppressKey(int key) {
  if (key < 0 || key >= 256) return false;
  auto* shared = shared_state.load();
  if (MouseButton(key)) return OwnMouse(shared) || (key == VK_LBUTTON && SuppressFloatingLeft());
  return Interacting(shared);
}
uint32_t Modifiers() {
  uint32_t flags = 0;
  const auto state = [](int key) { return original_key_state ? original_key_state(key) : GetKeyState(key); };
  for (const auto [key, flag] : {std::pair{VK_SHIFT, 1u << 1}, {VK_CONTROL, 1u << 2}, {VK_MENU, 1u << 3}, {VK_LBUTTON, 1u << 4}, {VK_MBUTTON, 1u << 5}, {VK_RBUTTON, 1u << 6}}) if (state(key) & 0x8000) flags |= flag;
  if (state(VK_CAPITAL) & 1) flags |= 1;
  if (state(VK_NUMLOCK) & 1) flags |= 1u << 8;
  return flags;
}
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  Callback active;
  // A system message-pump call can dispatch game code reentrantly. Game code
  // must still see the input lease, while Windows/IMM can read real modifiers.
  SystemKeyboardScope game_keys(false);
  if (message == ime_message) {
    if (wparam == 7) { auto* shared = shared_state.load(); UpdateIme(window, Interacting(shared) && Read(shared->ime_requested)); return 1; }
    if (wparam == 4) {
      if (reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC)) == WindowProc) SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_window_proc));
      else retained_subclass = true;
      subclass_installed = false;
      return 1;
    }
    if (wparam == 2) {
      for (int key = 8; key < 256; ++key) if (held_keys[key] || (original_async_key && (original_async_key(key) & 0x8000))) {
        held_keys[key] = false;
        CallWindowProcW(original_window_proc, window, key == VK_MENU ? WM_SYSKEYUP : WM_KEYUP, key, (MapVirtualKeyW(key, MAPVK_VK_TO_VSC) << 16) | 0xc0000001);
      }
      for (const auto [key, up] : {std::pair{VK_LBUTTON, WM_LBUTTONUP}, {VK_RBUTTON, WM_RBUTTONUP}, {VK_MBUTTON, WM_MBUTTONUP}}) if (held_keys[key] || (original_async_key && (original_async_key(key) & 0x8000))) { held_keys[key] = false; CallWindowProcW(original_window_proc, window, up, 0, 0); }
      return 1;
    }
    if (wparam == 3) {
      if (interaction_captured) EndInteractionCapture(true);
      AcquireSRWLockExclusive(&cursor_lock);
      if (cursor_borrowed && GetForegroundWindow() == target_window) original_clip_cursor(has_game_clip ? &game_clip : nullptr);
      cursor_borrowed = false; ReleaseSRWLockExclusive(&cursor_lock);
      return 1;
    }
    if (wparam == 5) {
      AcquireSRWLockExclusive(&cursor_lock);
      if (!cursor_borrowed) { has_game_clip = GetClipCursor(&game_clip) != FALSE; cursor_borrowed = true; }
      ReleaseSRWLockExclusive(&cursor_lock);
      original_clip_cursor(nullptr); return 1;
    }
    if (wparam == 1) {
      keyboard_owned = false; companion_buttons = 0; suppressed_buttons = 0;
      for (auto& key : companion_keys) key = false;
      floating_pressed = false; floating_suppressed = false; floating_raw_up = false;
      for (int key = 1; key < 256; ++key) held_keys[key] = original_async_key && (original_async_key(key) & 0x8000);
    }
    if (!wparam) {
      ime_candidates.Detach();
      if (interaction_captured) EndInteractionCapture(true);
      UpdateIme(window, false);
      if (overlay_ime) { ImmDestroyContext(overlay_ime); overlay_ime = nullptr; }
    }
    return 1;
  }
  auto* shared = shared_state.load();
  const bool destroying = message == WM_NCDESTROY;
  if (destroying) { keyboard_owned = false; if (shared) InterlockedExchange(&shared->alive, 0); }
  UpdateIme(window, !destroying && Interacting(shared) && Read(shared->ime_requested));
  if (destroying && overlay_ime) { ImmDestroyContext(overlay_ime); overlay_ime = nullptr; }
  if (interaction_captured && (message == WM_KILLFOCUS || message == WM_CANCELMODE || message == WM_CAPTURECHANGED)) {
    companion_buttons = 0;
    EndInteractionCapture(false);
    if (shared) { Input input; input.message = kCaptureLost; Push(*shared, input); }
  }
  if (message == WM_KILLFOCUS || message == WM_CANCELMODE || (message == WM_CAPTURECHANGED && floating_pressed)) {
    floating_pressed = false; floating_suppressed = false; floating_raw_up = false; EndFloatingCapture(false);
  }
  if (message == WM_KILLFOCUS || message == WM_CANCELMODE) { keyboard_owned = false; companion_buttons = 0; UpdateIme(window, false); }
  if (Floating(shared)) {
    const POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    if (message == WM_SETCURSOR && SuppressFloatingLeft()) { SetCursor(LoadCursorW(nullptr, IDC_ARROW)); return TRUE; }
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
      const bool inside = InsideEntry(shared, point);
      floating_pressed = inside; floating_suppressed = inside; floating_raw_up = false;
      if (inside) { floating_start = point; floating_origin = {shared->left, shared->top}; floating_dragged = false; floating_previous_capture = GetCapture(); SetCapture(window); }
      if (inside) return 0;
    }
    if (message == WM_MOUSEMOVE && floating_pressed) {
      const LONG dx = point.x - floating_start.x, dy = point.y - floating_start.y;
      if (std::abs(dx) + std::abs(dy) >= MulDiv(5, GetDpiForWindow(window), 96)) floating_dragged = true;
      if (floating_dragged) {
        RECT area{}; GetClientRect(window, &area);
        const LONG size = Read(shared->entry_size);
        shared->left = std::clamp(floating_origin.x + dx, 0L, std::max(0L, area.right - size));
        shared->top = std::clamp(floating_origin.y + dy, 0L, std::max(0L, area.bottom - size));
        Input input; input.message = kMoveEntry; input.x = shared->left; input.y = shared->top; Push(*shared, input);
      }
      return 0;
    }
    if (message == WM_LBUTTONUP && floating_pressed.exchange(false)) {
      floating_suppressed = false; floating_raw_up = true;
      EndFloatingCapture(true);
      if (floating_dragged) {
        RECT area{}; GetClientRect(window, &area); const LONG size = Read(shared->entry_size);
        shared->left = std::clamp(floating_origin.x + point.x - floating_start.x, 0L, std::max(0L, area.right - size));
        shared->top = std::clamp(floating_origin.y + point.y - floating_start.y, 0L, std::max(0L, area.bottom - size));
        Input input; input.message = kMoveEntry; input.x = shared->left; input.y = shared->top; input.wparam = 1; Push(*shared, input);
      }
      else if (InsideEntry(shared, point)) { Input input; input.message = kExpand; Push(*shared, input); }
      return 0;
    }
    if (floating_suppressed && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) wparam &= ~static_cast<WPARAM>(MK_LBUTTON);
  }
  if (Expanded(shared)) {
    if (message == WM_SETCURSOR && (Interacting(shared) || OwnMouse(shared))) { SetCursor(LoadCursorW(nullptr, IDC_ARROW)); return TRUE; }
    Input input; input.message = message; input.wparam = wparam; input.lparam = lparam; input.modifiers = Modifiers();
    if (Interacting(shared) && Read(shared->ime_requested) &&
        (message == WM_IME_SETCONTEXT || message == WM_IME_NOTIFY || message == WM_IME_REQUEST || message == WM_INPUTLANGCHANGEREQUEST || message == WM_INPUTLANGCHANGE)) {
      SystemKeyboardScope system_keys(true);
      if (message == WM_IME_NOTIFY) ime_candidates.Notify(wparam, lparam);
      if (message == WM_IME_SETCONTEXT) {
        lparam &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
        if (ImmIsIME(GetKeyboardLayout(0))) lparam &= ~static_cast<LPARAM>(0xf);
      }
      return DefWindowProcW(window, message, wparam, lparam);
    }
    if (message == WM_IME_STARTCOMPOSITION && Interacting(shared)) { if (ime_borrowed) PositionIme(window, *shared); return 0; }
    if (message == WM_IME_COMPOSITION && Interacting(shared)) {
      const HIMC context = ime_borrowed ? ImmGetContext(window) : nullptr;
      if (context) {
        for (const auto [flag, type] : {std::pair{GCS_RESULTSTR, kImeCommit}, std::pair{GCS_COMPSTR, kImeUpdate}}) if (lparam & flag) {
          const auto bytes = ImmGetCompositionStringW(context, flag, nullptr, 0);
          if (bytes >= 0 && bytes <= sizeof(input.text)) {
            input.message = type; input.length = static_cast<unsigned>(bytes / sizeof(wchar_t));
            ImmGetCompositionStringW(context, flag, input.text, bytes); Push(*shared, input);
          }
        }
        PositionIme(window, *shared); ImmReleaseContext(window, context);
      }
      return 0;
    }
    if (message == WM_IME_ENDCOMPOSITION && Interacting(shared)) { input.message = kImeCancel; Push(*shared, input); return 0; }
    if (message >= WM_KEYFIRST && message <= WM_KEYLAST) {
      const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
      const bool system_switch = wparam == VK_TAB && (Modifiers() & (1u << 3));
      const bool owned = !system_switch && (up && wparam < 256 ? companion_keys[wparam].load() : Interacting(shared));
      if (!up && wparam < 256 && message != WM_CHAR && message != WM_SYSCHAR) companion_keys[wparam] = owned;
      if (owned) {
        Push(*shared, input); return 0;
      }
    }
    if (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) ScreenToClient(window, &point);
      if (message == WM_LBUTTONUP && candidate_pressed) { candidate_pressed = false; companion_buttons.fetch_and(~1u); return 0; }
      const int row = CandidateRow(shared, point);
      if (row >= 0 && (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)) {
        candidate_pressed = true;
        companion_buttons.fetch_or(1); suppressed_buttons.fetch_or(1);
        SystemKeyboardScope system_keys(true);
        if (!ime_candidates.Select(static_cast<unsigned>(row))) InterlockedExchange(&shared->ime_error, ERROR_NOT_SUPPORTED);
        return 0;
      }
      if (row >= 0) return 0;
      const int key = message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_LBUTTONUP ? VK_LBUTTON :
          message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK || message == WM_RBUTTONUP ? VK_RBUTTON :
          message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK || message == WM_MBUTTONUP ? VK_MBUTTON :
          message == WM_XBUTTONDOWN || message == WM_XBUTTONDBLCLK || message == WM_XBUTTONUP ? (GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2) : 0;
      const bool up = message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP || message == WM_XBUTTONUP;
      const unsigned button = MouseButton(key);
      bool owned = companion_buttons.load() || (!GameMouseHeld() && InsideCompanion(shared, point));
      if (button) {
        if (up) owned = (suppressed_buttons.load() & button) != 0;
        else {
          if (owned) { companion_buttons.fetch_or(button); suppressed_buttons.fetch_or(button); }
          else suppressed_buttons.fetch_and(~button);
          keyboard_owned = owned;
          UpdateIme(window, owned && Read(shared->ime_requested));
          if (!owned) { Input cancel; cancel.message = kCaptureLost; Push(*shared, cancel); }
        }
      }
      if (owned && button && !up && !interaction_captured) { interaction_previous_capture = GetCapture(); interaction_captured = true; SetCapture(window); }
      if (!owned) {
        if (key) held_keys[key] = !up;
        return CallWindowProcW(original_window_proc, window, message, wparam, lparam);
      }
      input.modifiers &= ~((1u << 1) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 6));
      if (wparam & MK_SHIFT) input.modifiers |= 1u << 1;
      if (wparam & MK_CONTROL) input.modifiers |= 1u << 2;
      if (wparam & MK_LBUTTON) input.modifiers |= 1u << 4;
      if (wparam & MK_MBUTTON) input.modifiers |= 1u << 5;
      if (wparam & MK_RBUTTON) input.modifiers |= 1u << 6;
      input.x = point.x - shared->left; input.y = point.y - shared->top;
      Push(*shared, input);
      if (up) { companion_buttons.fetch_and(~button); if (!companion_buttons.load() && interaction_captured) EndInteractionCapture(true); }
      return 0;
    }
  }
  if (shared && (message == WM_KILLFOCUS || message == WM_CANCELMODE)) { Input input; input.message = kCaptureLost; Push(*shared, input); }
  if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN || message == WM_KEYUP || message == WM_SYSKEYUP) && wparam < 256) held_keys[wparam] = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
  for (const auto [key, down, up] : {std::tuple{VK_LBUTTON, WM_LBUTTONDOWN, WM_LBUTTONUP}, {VK_RBUTTON, WM_RBUTTONDOWN, WM_RBUTTONUP}, {VK_MBUTTON, WM_MBUTTONDOWN, WM_MBUTTONUP}}) { if (message == down) held_keys[key] = true; if (message == up) held_keys[key] = false; }
  return CallWindowProcW(original_window_proc, window, message, wparam, lparam);
}
LRESULT CALLBACK InstallOnWindow(int code, WPARAM wparam, LPARAM lparam) {
  if (code >= 0 && install_requested.load() && !subclass_installed.load()) {
    const auto* message = reinterpret_cast<const CWPSTRUCT*>(lparam);
    if (message->hwnd == target_window && message->message == ime_message && message->wParam == 100) {
      // Both replacing the procedure and saving the previous procedure happen
      // on the owning UI thread, so it cannot dispatch into a half-installed hook.
      const auto current = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(target_window, GWLP_WNDPROC));
      if (current && current != WindowProc) {
        original_window_proc = current;
        const auto previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(target_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WindowProc)));
        if (previous && previous != WindowProc) { original_window_proc = previous; subclass_window = target_window; subclass_installed = true; }
      }
    }
  }
  return CallNextHookEx(nullptr, code, wparam, lparam);
}
SHORT WINAPI AsyncKey(int key) { Callback active; return !system_keyboard_state && SuppressKey(key) ? 0 : original_async_key(key); }
SHORT WINAPI KeyState(int key) { Callback active; return !system_keyboard_state && SuppressKey(key) ? 0 : original_key_state(key); }
BOOL WINAPI KeyboardState(PBYTE keys) {
  Callback active; const BOOL result = original_keyboard_state(keys);
  if (result && keys && !system_keyboard_state) {
    const bool keyboard = Interacting(shared_state.load()), mouse = OwnMouse(shared_state.load()), floating = SuppressFloatingLeft();
    for (int key = 1; key < 256; ++key) if (MouseButton(key) ? mouse || (key == VK_LBUTTON && floating) : keyboard) keys[key] = 0;
  }
  return result;
}
template<class Function, class... Arguments> BOOL SystemMessage(Function original, Arguments... arguments) {
  Callback active;
  const bool target_thread = GetCurrentThreadId() == GetWindowThreadProcessId(target_window, nullptr);
  SystemKeyboardScope system_keys(target_thread);
  // IME hotkeys are processed while removing messages, before WindowProc.
  // Repair a game's reset before Windows gets a chance to process that key.
  if (target_thread) { auto* shared = shared_state.load(); UpdateIme(target_window, Interacting(shared) && Read(shared->ime_requested)); }
  return original(arguments...);
}
BOOL WINAPI PeekW(LPMSG message, HWND window, UINT first, UINT last, UINT remove) { return SystemMessage(original_peek_w, message, window, first, last, remove); }
BOOL WINAPI PeekA(LPMSG message, HWND window, UINT first, UINT last, UINT remove) { return SystemMessage(original_peek_a, message, window, first, last, remove); }
BOOL WINAPI GetW(LPMSG message, HWND window, UINT first, UINT last) { return SystemMessage(original_get_w, message, window, first, last); }
BOOL WINAPI GetA(LPMSG message, HWND window, UINT first, UINT last) { return SystemMessage(original_get_a, message, window, first, last); }
BOOL WINAPI Translate(const MSG* message) { return SystemMessage(original_translate, message); }
HIMC WINAPI AssociateContext(HWND window, HIMC context) {
  Callback active;
  auto* shared = shared_state.load();
  if (shared && window == target_window && !ime_changing) {
    InterlockedIncrement(&shared->ime_game_associations);
    InterlockedExchange(&shared->ime_associate_flags, (system_keyboard_state ? 1 : 0) | (ime_borrowed ? 2 : 0) |
        (Interacting(shared) ? 4 : 0) | (Read(shared->ime_requested) ? 8 : 0));
  }
  if (window == target_window && !ime_changing && !system_keyboard_state && ime_borrowed &&
      GetCurrentThreadId() == GetWindowThreadProcessId(window, nullptr) && Interacting(shared) && Read(shared->ime_requested)) {
    // Keep the game's requested association for handoff, but do not let its
    // per-frame IME disable cancel an in-progress companion composition.
    const auto previous = game_ime; game_ime = context;
    InterlockedIncrement(&shared->ime_deferred_associations);
    return previous;
  }
  return original_associate_context(window, context);
}
BOOL WINAPI AssociateContextEx(HWND window, HIMC context, DWORD flags) {
  Callback active;
  auto* shared = shared_state.load();
  if (shared && window == target_window && !ime_changing && !system_keyboard_state) {
    InterlockedIncrement(&shared->ime_game_associations);
    InterlockedExchange(&shared->ime_associate_flags, static_cast<LONG>(flags << 8) | (ime_borrowed ? 2 : 0) |
        (Interacting(shared) ? 4 : 0) | (Read(shared->ime_requested) ? 8 : 0) | 16);
  }
  if (window == target_window && !ime_changing && !system_keyboard_state && ime_borrowed &&
      GetCurrentThreadId() == GetWindowThreadProcessId(window, nullptr) && Interacting(shared) && Read(shared->ime_requested) &&
      (flags == 0 || flags == IACE_IGNORENOCONTEXT)) {
    if (!(flags & IACE_IGNORENOCONTEXT) || game_ime) game_ime = context;
    InterlockedIncrement(&shared->ime_deferred_associations);
    return TRUE;
  }
  // CHILDREN does not include the parent; DEFAULT must retain Windows' own
  // default-context semantics. Do not reinterpret either as an explicit HIMC.
  SystemKeyboardScope system_keys(true);
  return original_associate_context_ex(window, context, flags);
}
BOOL WINAPI CursorPos(int x, int y) { Callback active; return Interacting(shared_state.load()) || OwnMouse(shared_state.load()) ? TRUE : original_cursor_pos(x, y); }
BOOL WINAPI Clip(const RECT* rect) {
  Callback active;
  if (!Interacting(shared_state.load()) && !OwnMouse(shared_state.load())) {
    const BOOL result = original_clip_cursor(rect);
    if (result) { AcquireSRWLockExclusive(&cursor_lock); if (cursor_borrowed) { has_game_clip = rect != nullptr; if (rect) game_clip = *rect; } ReleaseSRWLockExclusive(&cursor_lock); }
    return result;
  }
  AcquireSRWLockExclusive(&cursor_lock); has_game_clip = rect != nullptr; if (rect) game_clip = *rect; cursor_borrowed = true; ReleaseSRWLockExclusive(&cursor_lock);
  return original_clip_cursor(nullptr);
}
HCURSOR WINAPI SetCursorHook(HCURSOR cursor) { Callback active; return original_set_cursor(Interacting(shared_state.load()) || OwnMouse(shared_state.load()) ? LoadCursorW(nullptr, IDC_ARROW) : cursor); }
void ClearRawInput(RAWINPUT* input, UINT size) {
  if (input->header.dwType == RIM_TYPEKEYBOARD && size >= offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD)) {
    const bool keyboard = Interacting(shared_state.load());
    const auto key = input->data.keyboard.VKey;
    const bool released = (input->data.keyboard.Flags & RI_KEY_BREAK) != 0;
    if (!released && key < 256) companion_keys[key] = keyboard;
    if (keyboard || (released && key < 256 && companion_keys[key])) { input->data.keyboard = {}; input->data.keyboard.VKey = 255; }
    return;
  }
  if (input->header.dwType == RIM_TYPEMOUSE && size >= offsetof(RAWINPUT, data) + sizeof(RAWMOUSE) && Expanded(shared_state.load())) {
    auto& flags = input->data.mouse.usButtonFlags;
    for (const auto [button, up] : {std::pair{1u, RI_MOUSE_LEFT_BUTTON_UP}, {2u, RI_MOUSE_RIGHT_BUTTON_UP}, {4u, RI_MOUSE_MIDDLE_BUTTON_UP}, {8u, RI_MOUSE_BUTTON_4_UP}, {16u, RI_MOUSE_BUTTON_5_UP}}) {
      if ((flags & up) && (suppressed_buttons.load() & button)) flags &= ~up;
    }
  }
  if (!OwnMouse(shared_state.load())) {
    if (Floating(shared_state.load()) && input->header.dwType == RIM_TYPEMOUSE && size >= offsetof(RAWINPUT, data) + sizeof(RAWMOUSE)) {
      auto& flags = input->data.mouse.usButtonFlags;
      if (flags & RI_MOUSE_LEFT_BUTTON_DOWN) floating_raw_up = false;
      if (SuppressFloatingLeft()) flags &= ~(RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_LEFT_BUTTON_UP);
      else if ((flags & RI_MOUSE_LEFT_BUTTON_UP) && floating_raw_up.exchange(false)) flags &= ~RI_MOUSE_LEFT_BUTTON_UP;
    }
    return;
  }
  if (input->header.dwType == RIM_TYPEMOUSE && size >= offsetof(RAWINPUT, data) + sizeof(RAWMOUSE)) input->data.mouse = {};
}
UINT WINAPI RawInput(HRAWINPUT handle, UINT command, LPVOID data, PUINT size, UINT header_size) {
  Callback active;
  const auto result = original_raw_input(handle, command, data, size, header_size);
  if (command == RID_INPUT && data && result != UINT_MAX && result >= sizeof(RAWINPUTHEADER)) {
    ClearRawInput(static_cast<RAWINPUT*>(data), result);
  }
  return result;
}
UINT WINAPI RawBuffer(PRAWINPUT data, PUINT size, UINT header_size) {
  // The Windows SDK's 64-bit NEXTRAWINPUTBLOCK macro uses this type name.
  using QWORD = uint64_t;
  Callback active; const UINT capacity = size ? *size : 0;
  const auto result = original_raw_buffer(data, size, header_size);
  auto* shared = shared_state.load();
  if (data && result != UINT_MAX && (Expanded(shared) || Floating(shared))) {
    auto* input = data; const auto* end = reinterpret_cast<unsigned char*>(data) + capacity;
    for (UINT index = 0; index < result && reinterpret_cast<unsigned char*>(input) + sizeof(RAWINPUTHEADER) <= end; ++index) {
      const UINT bytes = input->header.dwSize;
      if (bytes < sizeof(RAWINPUTHEADER) || reinterpret_cast<unsigned char*>(input) + bytes > end) break;
      ClearRawInput(input, bytes); input = NEXTRAWINPUTBLOCK(input);
    }
  }
  return result;
}
void Draw(IDXGISwapChain* chain) {
  if (vulkan_presentations) return;
  auto* shared = shared_state.load();
  if (!shared || !Read(shared->alive) || !Read(shared->visible) || GetForegroundWindow() != target_window) return;
  DXGI_SWAP_CHAIN_DESC desc{};
  if (FAILED(chain->GetDesc(&desc)) || desc.OutputWindow != target_window) return;
  std::unique_lock lock(graphics_mutex, std::try_to_lock); if (!lock.owns_lock()) return;
  const HRESULT result = renderer.Draw(chain, *shared);
  InterlockedExchange(&shared->queue_pending, result == E_PENDING ? 1 : 0);
  if (result == E_PENDING) InterlockedExchange(&shared->api, 12);
  if (FAILED(result) && result != E_PENDING) { InterlockedExchange(&shared->render_error, result); InterlockedExchange(&shared->visible, 0); }
}
template<class F> HRESULT PresentChain(IDXGISwapChain* chain, UINT flags, F original) {
  Callback active;
  if (!presentation && !(flags & DXGI_PRESENT_TEST)) { try { Draw(chain); } catch (...) { Fail(E_FAIL); } }
  Presentation scope(chain, flags);
  const HRESULT result = original(); scope.Complete(result); return result;
}
HRESULT STDMETHODCALLTYPE Present11(IDXGISwapChain* chain, UINT interval, UINT flags) { return PresentChain(chain, flags, [&] { return original_present11(chain, interval, flags); }); }
HRESULT STDMETHODCALLTYPE Present12(IDXGISwapChain* chain, UINT interval, UINT flags) { return PresentChain(chain, flags, [&] { return original_present12(chain, interval, flags); }); }
HRESULT STDMETHODCALLTYPE PresentOne11(IDXGISwapChain1* chain, UINT interval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) { return PresentChain(chain, flags, [&] { return original_present_one11(chain, interval, flags, parameters); }); }
HRESULT STDMETHODCALLTYPE PresentOne12(IDXGISwapChain1* chain, UINT interval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) { return PresentChain(chain, flags, [&] { return original_present_one12(chain, interval, flags, parameters); }); }
void STDMETHODCALLTYPE ExecuteLists(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
  Callback active;
  if (presentation) presentation->Observe(queue);
  original_execute(queue, count, lists);
}
HRESULT ResizeChain(Resize original, IDXGISwapChain* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
  { std::lock_guard lock(graphics_mutex); renderer.Reset(); }
  const HRESULT result = original(chain, count, width, height, format, flags);
  if (SUCCEEDED(result)) ClearPresentationQueues(chain);
  return result;
}
HRESULT STDMETHODCALLTYPE Resize11(IDXGISwapChain* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) { Callback active; return ResizeChain(original_resize11, chain, count, width, height, format, flags); }
HRESULT STDMETHODCALLTYPE Resize12(IDXGISwapChain* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) { Callback active; return ResizeChain(original_resize12, chain, count, width, height, format, flags); }
void RememberQueue(IUnknown* device, IDXGISwapChain* chain) {
  if (!chain || !device) return;
  ComPtr<ID3D12CommandQueue> queue;
  if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&queue))) && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
    chain->SetPrivateDataInterface(kPresentationQueue, queue.Get());
    DXGI_SWAP_CHAIN_DESC desc{};
    if (SUCCEEDED(chain->GetDesc(&desc)) && desc.OutputWindow == target_window)
      if (auto* shared = shared_state.load()) InterlockedExchange(&shared->queue_source, 1);
  }
}
HRESULT ResizeChainOne(ResizeOne original, IDXGISwapChain3* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT* masks, IUnknown* const* queues) {
  { std::lock_guard lock(graphics_mutex); renderer.Reset(); }
  const HRESULT result = original(chain, count, width, height, format, flags, masks, queues);
  if (SUCCEEDED(result) && queues) {
    DXGI_SWAP_CHAIN_DESC desc{};
    if (SUCCEEDED(chain->GetDesc(&desc))) {
      ClearPresentationQueues(chain);
      chain->SetPrivateData(kPresentationQueueCount, sizeof(desc.BufferCount), &desc.BufferCount);
      for (UINT i = 0; i < desc.BufferCount; ++i) {
        ComPtr<ID3D12CommandQueue> queue;
        if (queues[i] && SUCCEEDED(queues[i]->QueryInterface(IID_PPV_ARGS(&queue))) && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT)
          chain->SetPrivateDataInterface(PresentationQueueKey(i), queue.Get());
      }
      if (auto* shared = shared_state.load()) InterlockedExchange(&shared->queue_source, 1);
    }
  }
  return result;
}
HRESULT STDMETHODCALLTYPE ResizeOne11(IDXGISwapChain3* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT* masks, IUnknown* const* queues) { Callback active; return ResizeChainOne(original_resize_one11, chain, count, width, height, format, flags, masks, queues); }
HRESULT STDMETHODCALLTYPE ResizeOne12(IDXGISwapChain3* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT* masks, IUnknown* const* queues) { Callback active; return ResizeChainOne(original_resize_one12, chain, count, width, height, format, flags, masks, queues); }
HRESULT STDMETHODCALLTYPE CreateSwapChain(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain) {
  if (desc && desc->OutputWindow == target_window) { std::lock_guard lock(graphics_mutex); renderer.Reset(); }
  Callback active; const HRESULT result = original_create_chain(factory, device, desc, chain);
  if (SUCCEEDED(result) && chain) RememberQueue(device, *chain);
  return result;
}
HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IDXGIFactory2* factory, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output, IDXGISwapChain1** chain) {
  if (window == target_window) { std::lock_guard lock(graphics_mutex); renderer.Reset(); }
  Callback active; const HRESULT result = original_create_hwnd_chain(factory, device, window, desc, fullscreen, output, chain);
  if (SUCCEEDED(result) && chain) RememberQueue(device, *chain);
  return result;
}
template<class T> bool Hook(void* target, T callback, T& original) {
  const auto result = MH_CreateHook(target, reinterpret_cast<void*>(callback), reinterpret_cast<void**>(&original));
  if (result != MH_OK) initialization_error = 0x20000000 + result;
  else hook_targets.push_back(target);
  return result == MH_OK;
}
bool InstallGraphics() {
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW wc{}; wc.hInstance = instance; wc.lpszClassName = L"XinGameMate.GraphicsProbe"; wc.lpfnWndProc = DefWindowProcW;
  RegisterClassW(&wc);
  HWND window = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, instance, nullptr);
  if (!window) return false;
  DXGI_SWAP_CHAIN_DESC desc{}; desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 2; desc.OutputWindow = window; desc.Windowed = TRUE; desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
  ComPtr<IDXGISwapChain> chain; ComPtr<ID3D11Device> device;
  HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &chain, &device, nullptr, nullptr);
  if (FAILED(hr)) initialization_error = hr;
  bool ok = false; void* present11 = nullptr; void* resize11 = nullptr; void* present_one11 = nullptr; void* resize_one11 = nullptr;
  if (SUCCEEDED(hr)) {
    auto** table = *reinterpret_cast<void***>(chain.Get()); present11 = table[8]; resize11 = table[13];
    ok = Hook(table[8], Present11, original_present11) && Hook(table[13], Resize11, original_resize11);
    ComPtr<IDXGISwapChain3> extended;
    if (SUCCEEDED(chain.As(&extended))) {
      auto** methods = *reinterpret_cast<void***>(extended.Get()); present_one11 = methods[22]; resize_one11 = methods[39];
      ok = ok && Hook(methods[22], PresentOne11, original_present_one11) && Hook(methods[39], ResizeOne11, original_resize_one11);
    }
  }
  chain.Reset(); device.Reset();
  ComPtr<ID3D12Device> device12; ComPtr<ID3D12CommandQueue> queue; ComPtr<IDXGIFactory> factory;
  D3D12_COMMAND_QUEUE_DESC queue_desc{}; queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  if (SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12))) &&
      SUCCEEDED(device12->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))) && SUCCEEDED(CreateDXGIFactory(IID_PPV_ARGS(&factory)))) {
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = factory->CreateSwapChain(queue.Get(), &desc, &chain);
    if (SUCCEEDED(hr)) {
      auto** table = *reinterpret_cast<void***>(chain.Get());
      if (table[8] != present11) ok = ok && Hook(table[8], Present12, original_present12);
      if (table[13] != resize11) ok = ok && Hook(table[13], Resize12, original_resize12);
      ComPtr<IDXGISwapChain3> extended;
      if (SUCCEEDED(chain.As(&extended))) {
        auto** methods = *reinterpret_cast<void***>(extended.Get());
        if (methods[22] != present_one11) ok = ok && Hook(methods[22], PresentOne12, original_present_one12);
        if (methods[39] != resize_one11) ok = ok && Hook(methods[39], ResizeOne12, original_resize_one12);
      }
      auto** methods = *reinterpret_cast<void***>(queue.Get());
      ok = ok && Hook(methods[10], ExecuteLists, original_execute);
    } else { initialization_error = hr; ok = false; }
  }
  if (factory) {
    auto** table = *reinterpret_cast<void***>(factory.Get());
    ok = ok && Hook(table[10], CreateSwapChain, original_create_chain);
    ComPtr<IDXGIFactory2> factory2;
    if (SUCCEEDED(factory.As(&factory2))) { auto** methods = *reinterpret_cast<void***>(factory2.Get()); ok = ok && Hook(methods[15], CreateSwapChainForHwnd, original_create_hwnd_chain); }
  }
  chain.Reset(); queue.Reset(); device12.Reset(); factory.Reset();
  DestroyWindow(window); UnregisterClassW(wc.lpszClassName, instance);
  return ok;
}
}

namespace gamemate::overlay {
Shared* BeginVulkanFrame() { ++callbacks; return presentation && presentation->target ? nullptr : shared_state.load(); }
void EndVulkanFrame() { --callbacks; }
void BeginVulkanPresentation() { ++vulkan_presentations; }
void EndVulkanPresentation() { --vulkan_presentations; }
}

// Initialization is an explicit exported worker, never DllMain: CEF, Direct3D,
// hooks, waits and window operations must not run under the loader lock.
extern "C" __declspec(dllexport) DWORD WINAPI StartOverlay(void* parameter) {
  if (running.exchange(true)) return ERROR_ALREADY_EXISTS;
  initialization_error = 0;
  const auto* name = static_cast<const wchar_t*>(parameter);
  HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
  auto* shared = mapping ? static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr;
  if (!shared || !Valid(*shared)) { if (shared) UnmapViewOfFile(shared); if (mapping) CloseHandle(mapping); running = false; return ERROR_INVALID_DATA; }
  if (retained_subclass && IsWindow(subclass_window)) {
    InterlockedExchange(&shared->error, ERROR_BUSY); InterlockedExchange(&shared->ready, -1);
    UnmapViewOfFile(shared); CloseHandle(mapping); running = false; return ERROR_BUSY;
  }
  target_window = reinterpret_cast<HWND>(shared->target_window);
  InterlockedExchange(&shared->vulkan_runtime, GetModuleHandleW(L"vulkan-1.dll") ? 1 : 0);
  InterlockedExchange(&shared->vulkan_layer, VulkanLayerLoaded() ? 1 : 0);
  retained_subclass = false;
  DWORD pid = 0; GetWindowThreadProcessId(target_window, &pid);
  HANDLE host = OpenProcess(SYNCHRONIZE, FALSE, shared->host_pid);
  bool ok = host && IsWindow(target_window) && pid == GetCurrentProcessId();
  bool subclassed = false;
  ime_message = RegisterWindowMessageW(L"XinGameMate.Overlay.IME.v1");
  const auto initialized = MH_Initialize();
  if (initialized == MH_ERROR_ALREADY_INITIALIZED) { for (void* target : hook_targets) MH_RemoveHook(target); hook_targets.clear(); }
  ok = ok && (initialized == MH_OK || initialized == MH_ERROR_ALREADY_INITIALIZED) && InstallGraphics();
  ok = ok && Hook(reinterpret_cast<void*>(GetAsyncKeyState), AsyncKey, original_async_key) &&
      Hook(reinterpret_cast<void*>(GetKeyState), KeyState, original_key_state) && Hook(reinterpret_cast<void*>(GetKeyboardState), KeyboardState, original_keyboard_state) &&
      Hook(reinterpret_cast<void*>(PeekMessageW), PeekW, original_peek_w) && Hook(reinterpret_cast<void*>(PeekMessageA), PeekA, original_peek_a) &&
      Hook(reinterpret_cast<void*>(GetMessageW), GetW, original_get_w) && Hook(reinterpret_cast<void*>(GetMessageA), GetA, original_get_a) &&
      Hook(reinterpret_cast<void*>(TranslateMessage), Translate, original_translate) &&
      // imm.h does not declare this API dllimport. Taking its C++ address
      // hooks only this DLL's import thunk, not calls from the game engine.
      Hook(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"imm32.dll"), "ImmAssociateContext")), AssociateContext, original_associate_context) &&
      Hook(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"imm32.dll"), "ImmAssociateContextEx")), AssociateContextEx, original_associate_context_ex) &&
      Hook(reinterpret_cast<void*>(SetCursorPos), CursorPos, original_cursor_pos) && Hook(reinterpret_cast<void*>(ClipCursor), Clip, original_clip_cursor) &&
      Hook(reinterpret_cast<void*>(SetCursor), SetCursorHook, original_set_cursor) &&
      Hook(reinterpret_cast<void*>(GetRawInputData), RawInput, original_raw_input) && Hook(reinterpret_cast<void*>(GetRawInputBuffer), RawBuffer, original_raw_buffer);
  if (ok) {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(InstallOnWindow), &module);
    subclass_installed = false; install_requested = true;
    const DWORD target_thread = GetWindowThreadProcessId(target_window, nullptr);
    const HHOOK hook = target_thread ? SetWindowsHookExW(WH_CALLWNDPROC, InstallOnWindow, module, target_thread) : nullptr;
    DWORD last_error = hook ? 0 : GetLastError();
    if (hook) {
      // Newly launched games (e.g. Unity) often block their UI thread for a few seconds during startup loading.
      for (unsigned attempt = 0; attempt < 16 && !subclass_installed.load() && Read(shared->alive) && IsWindow(target_window); ++attempt) {
        DWORD_PTR response = 0;
        SetLastError(ERROR_SUCCESS);
        if (SendMessageTimeoutW(target_window, ime_message, 100, 0, SMTO_NORMAL, 500, &response)) {
          if (subclass_installed.load()) break;
        } else {
          last_error = GetLastError();
        }
      }
      UnhookWindowsHookEx(hook);
    }
    install_requested = false;
    ok = subclass_installed.load();
    if (!ok && !initialization_error) initialization_error = last_error ? static_cast<LONG>(last_error) : ERROR_TIMEOUT;
    subclassed = ok;
  }
  if (ok) {
    shared_state = shared;
    DWORD_PTR response = 0; SendMessageTimeoutW(target_window, ime_message, 1, 0, SMTO_NORMAL, 1000, &response);
    ok = MH_EnableHook(MH_ALL_HOOKS) == MH_OK;
  }
  InterlockedExchange(&shared->error, ok ? 0 : initialization_error ? initialization_error : ERROR_NOT_SUPPORTED);
  InterlockedExchange(&shared->ready, ok ? 1 : -1);
  bool previous_interaction = false, previous_cursor = false, previous_expanded = false, previous_ime = false;
  LONG previous_ime_x = -1, previous_ime_y = -1;
  while (ok && Read(shared->alive) && IsWindow(target_window) && WaitForSingleObject(host, 0) == WAIT_TIMEOUT) {
    const bool expanded = Expanded(shared);
    if (expanded && !previous_expanded) keyboard_owned = true;
    if (!expanded) { keyboard_owned = false; companion_buttons = 0; }
    previous_expanded = expanded;
    const bool interactive = Interacting(shared);
    const bool ime = interactive && Read(shared->ime_requested);
    const LONG ime_x = Read(shared->ime_x), ime_y = Read(shared->ime_y);
    if (ime != previous_ime || (ime && (ime_x != previous_ime_x || ime_y != previous_ime_y))) {
      DWORD_PTR response = 0; SendMessageTimeoutW(target_window, ime_message, 7, 0, SMTO_ABORTIFHUNG, 1000, &response);
      previous_ime = ime; previous_ime_x = ime_x; previous_ime_y = ime_y;
    }
    if (interactive != previous_interaction) {
      if (interactive) {
        DWORD_PTR released = 0; SendMessageTimeoutW(target_window, ime_message, 2, 0, SMTO_ABORTIFHUNG, 1000, &released);
      } else {
        Input input; input.message = kCaptureLost; Push(*shared, input);
      }
      previous_interaction = interactive;
    }
    const bool cursor = interactive || OwnMouse(shared);
    if (cursor != previous_cursor) {
      DWORD_PTR response = 0; SendMessageTimeoutW(target_window, ime_message, cursor ? 5 : 3, 0, SMTO_ABORTIFHUNG, 1000, &response);
      previous_cursor = cursor;
    }
    Sleep(10);
  }
  shared_state = nullptr;
  DWORD_PTR response = 0;
  if (subclassed && IsWindow(target_window)) { SendMessageTimeoutW(target_window, ime_message, 3, 0, SMTO_ABORTIFHUNG, 1000, &response); SendMessageTimeoutW(target_window, ime_message, 0, 0, SMTO_ABORTIFHUNG, 1000, &response); }
  InterlockedExchange(&shared->ime_active, 0);
  MH_DisableHook(MH_ALL_HOOKS);
  if (subclassed && IsWindow(target_window)) { SendMessageTimeoutW(target_window, ime_message, 4, 0, SMTO_ABORTIFHUNG, 1000, &response); if (subclass_installed.load()) retained_subclass = true; }
  while (callbacks.load()) Sleep(1);
  VulkanHostDisconnected();
  { std::lock_guard lock(graphics_mutex); renderer.Reset(); }
  InterlockedExchange(&shared->ready, 0);
  if (host) CloseHandle(host);
  UnmapViewOfFile(shared); CloseHandle(mapping); running = false;
  // Stay mapped but inert until the game exits. Unloading while a third-party
  // window subclass still chains to our procedure would invalidate its code.
  return ok ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
}
