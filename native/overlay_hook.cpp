#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <tuple>
#include <utility>
#include <vector>
#include <cstddef>
#include <MinHook.h>
#include "overlay_hook_utils.h"
#include "overlay_renderer.h"
#include "overlay_d3d9.h"
#include "overlay_opengl.h"
#include "overlay_ime_candidates.h"
#if defined(GAMEMATE_ENABLE_VULKAN)
#include "overlay_vulkan.h"
#else
namespace gamemate::overlay {
inline bool VulkanLayerLoaded() { return false; }
inline void VulkanHostDisconnected() {}
}
#endif

using namespace gamemate::overlay;
using Microsoft::WRL::ComPtr;
namespace {
using Present = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using PresentOne = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using Resize = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeOne = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
using Execute = void (STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using CmdReset = HRESULT (STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12CommandAllocator*, ID3D12PipelineState*);
using CmdResourceBarrier = void (STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
using CmdEnhancedBarrier = void (STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList7*, UINT32, const D3D12_BARRIER_GROUP*);
using CreateChain = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateHwndChain = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using CreateCompChain = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
std::atomic<Shared*> shared_state{nullptr};
std::atomic<unsigned> callbacks{0};
std::atomic<bool> running{false};
thread_local bool probing_graphics = false;
struct ProbeScope {
  bool previous = probing_graphics;
  ProbeScope() { probing_graphics = true; }
  ~ProbeScope() { probing_graphics = previous; }
};
constexpr size_t kMaxGraphicsSlots = 8;
std::mutex hook_install_mutex;
SRWLOCK probed_vtables_lock = SRWLOCK_INIT;
std::vector<void*> probed_d3d12_vtables;
SRWLOCK barrier_lock = SRWLOCK_INIT;
struct CommandListBarriers {
  const void* list = nullptr;
  std::vector<const void*> resources;
  uint64_t stamp = 0;
};
struct BackBufferQueueRecord {
  const void* resource = nullptr;
  const void* device = nullptr;
  ComPtr<ID3D12CommandQueue> queue;
  bool ambiguous = false;
  uint64_t stamp = 0;
};
std::vector<CommandListBarriers> list_barriers;
std::vector<BackBufferQueueRecord> backbuffer_queues;
uint64_t barrier_stamp = 0;
void ClearBarrierTracking() {
  std::vector<CommandListBarriers> old_lists;
  std::vector<BackBufferQueueRecord> old_queues;
  AcquireSRWLockExclusive(&barrier_lock);
  old_lists.swap(list_barriers);
  old_queues.swap(backbuffer_queues);
  ReleaseSRWLockExclusive(&barrier_lock);
}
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
ComPtr<ITfDocumentMgr> overlay_tsf_doc;
ComPtr<ITfDocumentMgr> game_tsf_assoc;
ComPtr<ITfDocumentMgr> game_tsf_focus;
bool ime_borrowed = false, tsf_borrowed = false, ime_changing = false, ime_caret_owned = false, ime_caret_saved = false;
POINT game_caret{};
ImeCandidates ime_candidates;
bool candidate_pressed = false;
std::atomic<bool> hotkey_toggle_down{false}, hotkey_mode_down{false};
std::atomic<bool> hotkey_toggle_swallowed{false}, hotkey_mode_swallowed{false};
std::atomic<uint64_t> hotkey_toggle_tick{0}, hotkey_mode_tick{0};
bool poll_toggle_vk_was_down = false, poll_mode_vk_was_down = false;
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
using D3D9PresentFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using D3D9ResetFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using D3D9SwapChainPresentFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using D3D9PresentExFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using D3D9ResetExFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);
using WglSwapBuffersFn = BOOL (WINAPI*)(HDC);

std::mutex graphics_mutex;
Renderer renderer;
D3D9Renderer d3d9_renderer;
OpenGLRenderer opengl_renderer;
thread_local unsigned vulkan_presentations = 0;
thread_local unsigned d3d9_presentations = 0;
thread_local unsigned opengl_presentations = 0;
D3D9PresentFn original_d3d9_present = nullptr;
D3D9ResetFn original_d3d9_reset = nullptr;
D3D9SwapChainPresentFn original_d3d9_swapchain_present = nullptr;
D3D9PresentExFn original_d3d9_present_ex = nullptr;
D3D9ResetExFn original_d3d9_reset_ex = nullptr;
WglSwapBuffersFn original_wgl_swap_buffers = nullptr;
std::atomic<bool> d3d9_hooks_installed{false};
std::atomic<bool> opengl_hook_installed{false};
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
    SwapChainTarget info{};
    target = !probing_graphics && !vulkan_presentations && !d3d9_presentations && !opengl_presentations &&
             !(flags & DXGI_PRESENT_TEST) && ResolveSwapChainTarget(chain, target_window, info);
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
std::atomic<int> active_resize_hit{0};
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
void PositionImeWindowsOnly(HWND window, Shared& shared) {
  if (!overlay_ime) return;
  RECT client{}; GetClientRect(window, &client);
  const POINT point{std::clamp(shared.left + Read(shared.ime_x), 0L, std::max(0L, client.right - 1)),
      std::clamp(shared.top + Read(shared.ime_y), 0L, std::max(0L, client.bottom - 1))};
  COMPOSITIONFORM composition{}; composition.dwStyle = CFS_POINT; composition.ptCurrentPos = point;
  ImmSetCompositionWindow(overlay_ime, &composition);
  CANDIDATEFORM candidate{}; candidate.dwStyle = CFS_CANDIDATEPOS; candidate.ptCurrentPos = point;
  ImmSetCandidateWindow(overlay_ime, &candidate);
}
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
  PositionImeWindowsOnly(window, shared);
  if (ime_caret_owned || ime_caret_saved) SetCaretPos(point.x, point.y);
}
ComPtr<ITfThreadMgr> GetThreadTsfManager() {
  HMODULE msctf = GetModuleHandleW(L"msctf.dll");
  if (!msctf) return nullptr;
  using GetManager = HRESULT (WINAPI*)(ITfThreadMgr**);
  const auto fn = reinterpret_cast<GetManager>(GetProcAddress(msctf, "TF_GetThreadMgr"));
  ComPtr<ITfThreadMgr> tm;
  if (!fn || FAILED(fn(&tm))) return nullptr;
  return tm;
}
bool ReadTsfCompartmentFlag(ITfContext* ctx, REFGUID guid) {
  if (!ctx) return false;
  ComPtr<ITfCompartmentMgr> mgr;
  if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&mgr))) || !mgr) return false;
  ComPtr<ITfCompartment> comp;
  if (FAILED(mgr->GetCompartment(guid, &comp)) || !comp) return false;
  VARIANT val{}; VariantInit(&val);
  const HRESULT hr = comp->GetValue(&val);
  const bool set = SUCCEEDED(hr) && val.vt == VT_I4 && val.lVal != 0;
  VariantClear(&val);
  return set;
}
bool IsTsfDocDisabled(ITfDocumentMgr* doc) {
  if (!doc) return true;
  ComPtr<ITfContext> top;
  if (FAILED(doc->GetTop(&top)) || !top) return true;
  return ReadTsfCompartmentFlag(top.Get(), GUID_COMPARTMENT_EMPTYCONTEXT) ||
      ReadTsfCompartmentFlag(top.Get(), GUID_COMPARTMENT_KEYBOARD_DISABLED);
}
std::vector<ComPtr<ITfDocumentMgr>> ListTsfDocs(ITfThreadMgr* tm) {
  std::vector<ComPtr<ITfDocumentMgr>> docs;
  if (!tm) return docs;
  ComPtr<IEnumTfDocumentMgrs> enumerator;
  if (FAILED(tm->EnumDocumentMgrs(&enumerator)) || !enumerator) return docs;
  ComPtr<ITfDocumentMgr> doc;
  ULONG fetched = 0;
  while (enumerator->Next(1, &doc, &fetched) == S_OK && fetched == 1) {
    docs.push_back(doc);
    doc.Reset();
  }
  return docs;
}
void RestoreTsfFocus(HWND window) {
  if (tsf_borrowed) {
    tsf_borrowed = false;
    if (auto tm = GetThreadTsfManager()) {
      ComPtr<ITfDocumentMgr> unused;
      tm->AssociateFocus(window, game_tsf_assoc.Get(), &unused);
      if (game_tsf_focus) tm->SetFocus(game_tsf_focus.Get());
    }
    game_tsf_assoc.Reset();
    game_tsf_focus.Reset();
  }
  if (auto* shared = shared_state.load()) InterlockedExchange(&shared->ime_tsf_borrowed, 0);
}
void UpdateIme(HWND window, bool enabled) {
  if (ime_changing) return;
  ime_changing = true;
  SystemKeyboardScope system_keys(true);
  auto* shared = shared_state.load();
  auto context = ImmGetContext(window);
  if (context) ImmReleaseContext(window, context);
  if (enabled) {
    const bool need_imm_assoc = !ime_borrowed || context != overlay_ime;
    bool created = false;
    bool just_leased_tsf = false;
    std::vector<ITfDocumentMgr*> docs_before;
    if (need_imm_assoc) {
      if (auto tm_before = GetThreadTsfManager()) {
        for (const auto& doc : ListTsfDocs(tm_before.Get())) docs_before.push_back(doc.Get());
      }
      created = !overlay_ime;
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
        if (ime_borrowed && created) {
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
    }
    // TSF-aware engines (e.g. Unreal Engine 4/5) park thread TSF focus on an empty
    // disabled ITfDocumentMgr. Even after ImmAssociateContext, Cicero creates a live
    // IMM32-bridged ITfDocumentMgr without stealing focus from the game's disabled doc.
    // Lease TSF focus onto that Cicero doc while the companion owns text input so both
    // Microsoft Pinyin and third-party TSF Chinese IMEs compose normally.
    if (ime_borrowed) {
      if (auto tm = GetThreadTsfManager()) {
        const auto docs_after = ListTsfDocs(tm.Get());
        if (need_imm_assoc) {
          for (const auto& doc : docs_after) {
            if (std::find(docs_before.begin(), docs_before.end(), doc.Get()) == docs_before.end() &&
                !IsTsfDocDisabled(doc.Get())) {
              overlay_tsf_doc = doc;
              break;
            }
          }
        }
        ComPtr<ITfDocumentMgr> cur_focus;
        tm->GetFocus(&cur_focus);
        if (!overlay_tsf_doc || IsTsfDocDisabled(overlay_tsf_doc.Get())) {
          if (cur_focus && !IsTsfDocDisabled(cur_focus.Get())) {
            overlay_tsf_doc = cur_focus;
          } else {
            for (const auto& doc : docs_after) {
              if (doc.Get() != cur_focus.Get() && !IsTsfDocDisabled(doc.Get())) {
                overlay_tsf_doc = doc;
                break;
              }
            }
          }
        }
        if (overlay_tsf_doc && cur_focus.Get() != overlay_tsf_doc.Get() &&
            (tsf_borrowed || IsTsfDocDisabled(cur_focus.Get()))) {
          if (!tsf_borrowed) {
            game_tsf_focus = cur_focus;
            ComPtr<ITfDocumentMgr> prev_assoc;
            tm->AssociateFocus(window, overlay_tsf_doc.Get(), &prev_assoc);
            game_tsf_assoc = prev_assoc;
            tm->SetFocus(overlay_tsf_doc.Get());
            tsf_borrowed = true;
            just_leased_tsf = true;
          } else {
            ComPtr<ITfDocumentMgr> unused;
            tm->AssociateFocus(window, overlay_tsf_doc.Get(), &unused);
            tm->SetFocus(overlay_tsf_doc.Get());
            if (shared) InterlockedIncrement(&shared->ime_tsf_reassociations);
          }
        }
        if (shared) InterlockedExchange(&shared->ime_tsf_borrowed, tsf_borrowed ? 1 : 0);
      }
    }
    if (ime_borrowed && overlay_ime && just_leased_tsf && !ImmGetOpenStatus(overlay_ime)) {
      ImmSetOpenStatus(overlay_ime, TRUE);
    }
  } else if (ime_borrowed || tsf_borrowed) {
    ime_candidates.Detach(); candidate_pressed = false;
    if (overlay_ime) ImmNotifyIME(overlay_ime, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
    RestoreTsfFocus(window);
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
LONG CompanionCursorKind(Shared* shared) {
  if (!Expanded(shared) || !target_window) return kCursorArrow;
  const int active_hit = active_resize_hit.load();
  if (active_hit) return HitTestToCursorKind(active_hit);
  if (GameMouseHeld()) return kCursorArrow;
  POINT point{}; GetCursorPos(&point); ScreenToClient(target_window, &point);
  if (!InsideCompanion(shared, point)) return kCursorArrow;
  return HitTestToCursorKind(EdgeHitTest(
      point.x - shared->left, point.y - shared->top,
      shared->width, shared->height, GetDpiForWindow(target_window)));
}
void ApplyOverlayCursor(Shared* shared, LONG kind) {
  if (shared) InterlockedExchange(&shared->cursor_kind, kind);
  HCURSOR cursor = LoadCursorW(nullptr, CursorResource(kind));
  if (original_set_cursor) original_set_cursor(cursor);
  else SetCursor(cursor);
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
UINT CurrentAsyncModifiers() {
  const auto down = [](int key) {
    return ((original_async_key ? original_async_key(key) : GetAsyncKeyState(key)) & 0x8000) != 0;
  };
  UINT mods = 0;
  if (down(VK_CONTROL)) mods |= MOD_CONTROL;
  if (down(VK_MENU)) mods |= MOD_ALT;
  if (down(VK_SHIFT)) mods |= MOD_SHIFT;
  if (down(VK_LWIN) || down(VK_RWIN)) mods |= MOD_WIN;
  return mods;
}
bool MatchOverlayHotkey(Shared* shared, int vk, UINT mods, UINT& out_message) {
  if (!shared || !vk || !mods || !Read(shared->alive) || Read(shared->presents) <= 0 || Read(shared->render_error) ||
      GetForegroundWindow() != target_window) return false;
  const LONG toggle_vk = Read(shared->toggle_vk);
  const LONG toggle_mods = Read(shared->toggle_modifiers);
  if (toggle_vk > 0 && toggle_mods > 0 && vk == toggle_vk && static_cast<LONG>(mods) == toggle_mods) {
    out_message = kHotkeyToggle;
    return true;
  }
  const LONG mode_vk = Read(shared->mode_vk);
  const LONG mode_mods = Read(shared->mode_modifiers);
  if (mode_vk > 0 && mode_mods > 0 && vk == mode_vk && static_cast<LONG>(mods) == mode_mods) {
    out_message = kHotkeyMode;
    return true;
  }
  return false;
}
void FireOverlayHotkey(Shared* shared, UINT message) {
  if (!shared) return;
  auto& down_latch = message == kHotkeyToggle ? hotkey_toggle_down : hotkey_mode_down;
  auto& last_tick = message == kHotkeyToggle ? hotkey_toggle_tick : hotkey_mode_tick;
  if (down_latch.exchange(true)) return;
  const uint64_t now = GetTickCount64();
  const uint64_t previous = last_tick.load();
  if (previous && now - previous < 200) return;
  last_tick.store(now);
  Input input;
  input.message = message;
  Push(*shared, input);
}
void ResetHotkeyLatches() {
  hotkey_toggle_down = false; hotkey_mode_down = false;
  hotkey_toggle_swallowed = false; hotkey_mode_swallowed = false;
  poll_toggle_vk_was_down = false; poll_mode_vk_was_down = false;
}
void PollOverlayHotkeys(Shared* shared) {
  if (!shared || !Read(shared->alive) || Read(shared->presents) <= 0 || Read(shared->render_error) ||
      GetForegroundWindow() != target_window) {
    ResetHotkeyLatches();
    return;
  }
  const auto key_down = [](int vk) {
    return vk > 0 && vk < 256 && (((original_async_key ? original_async_key(vk) : GetAsyncKeyState(vk)) & 0x8000) != 0);
  };
  const UINT mods = CurrentAsyncModifiers();
  const auto check = [&](LONG vk, LONG expected_mods, UINT msg, std::atomic<bool>& latch, bool& was_down) {
    if (vk <= 0 || expected_mods <= 0) { latch.store(false); was_down = false; return; }
    const bool down = key_down(static_cast<int>(vk));
    if (!down) {
      latch.store(false);
    } else if (!was_down && static_cast<LONG>(mods) == expected_mods) {
      FireOverlayHotkey(shared, msg);
    }
    was_down = down;
  };
  check(Read(shared->toggle_vk), Read(shared->toggle_modifiers), kHotkeyToggle, hotkey_toggle_down, poll_toggle_vk_was_down);
  check(Read(shared->mode_vk), Read(shared->mode_modifiers), kHotkeyMode, hotkey_mode_down, poll_mode_vk_was_down);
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
      keyboard_owned = false; companion_buttons = 0; suppressed_buttons = 0; active_resize_hit = 0;
      for (auto& key : companion_keys) key = false;
      floating_pressed = false; floating_suppressed = false; floating_raw_up = false;
      for (int key = 1; key < 256; ++key) held_keys[key] = original_async_key && (original_async_key(key) & 0x8000);
    }
    if (!wparam) {
      ime_candidates.Detach();
      if (interaction_captured) EndInteractionCapture(true);
      UpdateIme(window, false);
      overlay_tsf_doc.Reset();
      game_tsf_assoc.Reset();
      game_tsf_focus.Reset();
      if (overlay_ime) { ImmDestroyContext(overlay_ime); overlay_ime = nullptr; }
    }
    return 1;
  }
  auto* shared = shared_state.load();
  const bool destroying = message == WM_NCDESTROY;
  if (destroying) { keyboard_owned = false; ClearBarrierTracking(); if (shared) InterlockedExchange(&shared->alive, 0); }
  UpdateIme(window, !destroying && Interacting(shared) && Read(shared->ime_requested));
  if (destroying) {
    overlay_tsf_doc.Reset();
    game_tsf_assoc.Reset();
    game_tsf_focus.Reset();
    if (overlay_ime) { ImmDestroyContext(overlay_ime); overlay_ime = nullptr; }
  }
  if (!destroying && shared && (message == WM_KEYDOWN || message == WM_SYSKEYDOWN)) {
    UINT hotkey_msg = 0;
    if (MatchOverlayHotkey(shared, static_cast<int>(wparam), CurrentAsyncModifiers(), hotkey_msg)) {
      if ((lparam & 0x40000000) == 0) FireOverlayHotkey(shared, hotkey_msg);
      (hotkey_msg == kHotkeyToggle ? hotkey_toggle_swallowed : hotkey_mode_swallowed).store(true);
      return 0;
    }
  }
  if (!destroying && shared && (message == WM_KEYUP || message == WM_SYSKEYUP)) {
    if (Read(shared->toggle_vk) == static_cast<LONG>(wparam)) {
      hotkey_toggle_down.store(false);
      if (hotkey_toggle_swallowed.exchange(false)) return 0;
    }
    if (Read(shared->mode_vk) == static_cast<LONG>(wparam)) {
      hotkey_mode_down.store(false);
      if (hotkey_mode_swallowed.exchange(false)) return 0;
    }
  }
  if (interaction_captured && (message == WM_KILLFOCUS || message == WM_CANCELMODE || message == WM_CAPTURECHANGED)) {
    companion_buttons = 0; active_resize_hit = 0;
    EndInteractionCapture(false);
    if (shared) { InterlockedExchange(&shared->cursor_kind, kCursorArrow); Input input; input.message = kCaptureLost; Push(*shared, input); }
  }
  if (message == WM_KILLFOCUS || message == WM_CANCELMODE || (message == WM_CAPTURECHANGED && floating_pressed)) {
    floating_pressed = false; floating_suppressed = false; floating_raw_up = false; EndFloatingCapture(false);
  }
  if (message == WM_KILLFOCUS || message == WM_CANCELMODE) { keyboard_owned = false; companion_buttons = 0; active_resize_hit = 0; UpdateIme(window, false); }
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
    if (message == WM_SETCURSOR && (Interacting(shared) || OwnMouse(shared))) {
      ApplyOverlayCursor(shared, CompanionCursorKind(shared));
      return TRUE;
    }
    Input input; input.message = message; input.wparam = wparam; input.lparam = lparam; input.modifiers = Modifiers();
    if (Interacting(shared) && Read(shared->ime_requested) &&
        (message == WM_IME_SETCONTEXT || message == WM_IME_NOTIFY || message == WM_IME_REQUEST || message == WM_IME_SELECT || message == WM_INPUTLANGCHANGEREQUEST || message == WM_INPUTLANGCHANGE)) {
      SystemKeyboardScope system_keys(true);
      if (message == WM_IME_REQUEST && wparam == IMR_QUERYCHARPOSITION && lparam) {
        auto* pos = reinterpret_cast<IMECHARPOSITION*>(lparam);
        if (pos->dwSize >= sizeof(IMECHARPOSITION)) {
          RECT client{}; GetClientRect(window, &client);
          POINT pt{std::clamp(shared->left + Read(shared->ime_x), 0L, std::max(0L, client.right - 1)),
              std::clamp(shared->top + Read(shared->ime_y), 0L, std::max(0L, client.bottom - 1))};
          ClientToScreen(window, &pt);
          const UINT dpi = GetDpiForWindow(window);
          POINT doc_tl{shared->left, shared->top};
          POINT doc_br{shared->left + shared->width, shared->top + shared->height};
          ClientToScreen(window, &doc_tl);
          ClientToScreen(window, &doc_br);
          pos->pt = pt;
          pos->cLineHeight = static_cast<UINT>(std::max(1, MulDiv(20, dpi, 96)));
          pos->rcDocument = {doc_tl.x, doc_tl.y, doc_br.x, doc_br.y};
          return TRUE;
        }
      }
      if (message == WM_IME_NOTIFY) ime_candidates.Notify(wparam, lparam);
      if (message == WM_INPUTLANGCHANGE) ime_candidates.ResetNativeUi();
      if (message == WM_IME_SETCONTEXT) {
        lparam &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
        if (ImmIsIME(GetKeyboardLayout(0)) && !ime_candidates.NativeUiRequired()) lparam &= ~static_cast<LPARAM>(0xf);
      }
      const LRESULT res = DefWindowProcW(window, message, wparam, lparam);
      if (message == WM_INPUTLANGCHANGE && ime_borrowed && overlay_ime && !ImmGetOpenStatus(overlay_ime)) {
        ImmSetOpenStatus(overlay_ime, TRUE);
      }
      return res;
    }
    if (message == WM_IME_STARTCOMPOSITION && Interacting(shared)) {
      if (ime_borrowed) { PositionImeWindowsOnly(window, *shared); PositionIme(window, *shared); }
      return 0;
    }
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
        PositionImeWindowsOnly(window, *shared); PositionIme(window, *shared); ImmReleaseContext(window, context);
      }
      return 0;
    }
    if (message == WM_IME_CHAR && Interacting(shared)) {
      if (wparam > 0 && wparam <= 0xFFFF) {
        input.message = kImeCommit; input.length = 1; input.text[0] = static_cast<wchar_t>(wparam);
        Push(*shared, input);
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
        if (up) {
          owned = (suppressed_buttons.load() & button) != 0;
          if (key == VK_LBUTTON) active_resize_hit = 0;
        } else {
          if (owned) {
            companion_buttons.fetch_or(button); suppressed_buttons.fetch_or(button);
            if (key == VK_LBUTTON) {
              active_resize_hit = EdgeHitTest(
                  point.x - shared->left, point.y - shared->top,
                  shared->width, shared->height, GetDpiForWindow(window));
            }
          } else {
            suppressed_buttons.fetch_and(~button);
            if (key == VK_LBUTTON) active_resize_hit = 0;
          }
          keyboard_owned = owned;
          UpdateIme(window, owned && Read(shared->ime_requested));
          if (!owned) { InterlockedExchange(&shared->cursor_kind, kCursorArrow); Input cancel; cancel.message = kCaptureLost; Push(*shared, cancel); }
        }
      }
      if (owned && button && !up && !interaction_captured) { interaction_previous_capture = GetCapture(); interaction_captured = true; SetCapture(window); }
      if (!owned) {
        if (key) held_keys[key] = !up;
        return CallWindowProcW(original_window_proc, window, message, wparam, lparam);
      }
      if (message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN || message == WM_LBUTTONUP) {
        ApplyOverlayCursor(shared, CompanionCursorKind(shared));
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
HCURSOR WINAPI SetCursorHook(HCURSOR cursor) {
  Callback active;
  auto* shared = shared_state.load();
  if (Interacting(shared) || OwnMouse(shared)) {
    const LONG kind = CompanionCursorKind(shared);
    if (shared) InterlockedExchange(&shared->cursor_kind, kind);
    return original_set_cursor(LoadCursorW(nullptr, CursorResource(kind)));
  }
  return original_set_cursor(cursor);
}
void ClearRawInput(RAWINPUT* input, UINT size) {
  if (input->header.dwType == RIM_TYPEKEYBOARD && size >= offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD)) {
    auto* shared = shared_state.load();
    const bool keyboard = Interacting(shared);
    const auto key = input->data.keyboard.VKey;
    const bool released = (input->data.keyboard.Flags & RI_KEY_BREAK) != 0;
    if (shared && key < 256) {
      if (released) {
        if (Read(shared->toggle_vk) == key) hotkey_toggle_down.store(false);
        if (Read(shared->mode_vk) == key) hotkey_mode_down.store(false);
      } else {
        UINT hotkey_msg = 0;
        if (MatchOverlayHotkey(shared, key, CurrentAsyncModifiers(), hotkey_msg)) {
          FireOverlayHotkey(shared, hotkey_msg);
          companion_keys[key] = true;
          input->data.keyboard = {}; input->data.keyboard.VKey = 255;
          return;
        }
      }
    }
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
void RecordListReset(const void* list) {
  if (!list) return;
  AcquireSRWLockExclusive(&barrier_lock);
  list_barriers.erase(std::remove_if(list_barriers.begin(), list_barriers.end(),
      [list](const CommandListBarriers& entry) { return entry.list == list; }), list_barriers.end());
  ReleaseSRWLockExclusive(&barrier_lock);
}
void RecordListPresentResources(const void* list, const std::vector<const void*>& resources) {
  if (!list || resources.empty()) return;
  AcquireSRWLockExclusive(&barrier_lock);
  auto it = std::find_if(list_barriers.begin(), list_barriers.end(),
      [list](const CommandListBarriers& entry) { return entry.list == list; });
  if (it == list_barriers.end()) {
    if (list_barriers.size() >= 256) {
      const auto oldest = std::min_element(list_barriers.begin(), list_barriers.end(),
          [](const CommandListBarriers& a, const CommandListBarriers& b) { return a.stamp < b.stamp; });
      list_barriers.erase(oldest);
    }
    list_barriers.push_back({list, {}, ++barrier_stamp});
    it = std::prev(list_barriers.end());
  } else {
    it->stamp = ++barrier_stamp;
  }
  for (const void* resource : resources) {
    if (it->resources.size() < 16 && std::find(it->resources.begin(), it->resources.end(), resource) == it->resources.end()) {
      it->resources.push_back(resource);
    }
  }
  ReleaseSRWLockExclusive(&barrier_lock);
}
void RecordExecuteBarriers(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
  if (!queue || !lists || !count) return;
  std::vector<const void*> resources;
  AcquireSRWLockShared(&barrier_lock);
  if (!list_barriers.empty()) {
    for (UINT i = 0; i < count; ++i) {
      const void* list = lists[i];
      if (!list) continue;
      for (const auto& entry : list_barriers) {
        if (entry.list != list) continue;
        for (const void* resource : entry.resources) {
          if (std::find(resources.begin(), resources.end(), resource) == resources.end()) resources.push_back(resource);
        }
      }
    }
  }
  ReleaseSRWLockShared(&barrier_lock);
  if (resources.empty()) return;
  if (queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
  ComPtr<ID3D12Device> owner;
  if (FAILED(queue->GetDevice(IID_PPV_ARGS(&owner))) || !owner) return;
  std::vector<ComPtr<ID3D12CommandQueue>> evicted;
  AcquireSRWLockExclusive(&barrier_lock);
  for (const void* resource : resources) {
    auto it = std::find_if(backbuffer_queues.begin(), backbuffer_queues.end(),
        [resource, device = owner.Get()](const BackBufferQueueRecord& record) {
          return record.resource == resource && record.device == device;
        });
    if (it != backbuffer_queues.end()) {
      if (it->queue.Get() != queue) it->ambiguous = true;
      it->stamp = ++barrier_stamp;
    } else {
      if (backbuffer_queues.size() >= 64) {
        const auto oldest = std::min_element(backbuffer_queues.begin(), backbuffer_queues.end(),
            [](const BackBufferQueueRecord& a, const BackBufferQueueRecord& b) { return a.stamp < b.stamp; });
        if (oldest->queue) evicted.push_back(std::move(oldest->queue));
        backbuffer_queues.erase(oldest);
      }
      backbuffer_queues.push_back({resource, owner.Get(), queue, false, ++barrier_stamp});
    }
  }
  ReleaseSRWLockExclusive(&barrier_lock);
}
void TryConfirmBackBufferQueue(IDXGISwapChain* chain) {
  if (!chain || PresentationQueue(chain)) return;
  ComPtr<IDXGISwapChain3> chain3;
  ComPtr<ID3D12Device> device12;
  if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&chain3))) || FAILED(chain->GetDevice(IID_PPV_ARGS(&device12)))) return;
  ComPtr<ID3D12Resource> backbuffer;
  if (FAILED(chain3->GetBuffer(chain3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&backbuffer))) || !backbuffer) return;
  ComPtr<ID3D12CommandQueue> candidate;
  bool ambiguous = false;
  AcquireSRWLockExclusive(&barrier_lock);
  const auto it = std::find_if(backbuffer_queues.begin(), backbuffer_queues.end(),
      [resource = backbuffer.Get(), device = device12.Get()](const BackBufferQueueRecord& record) {
        return record.resource == resource && record.device == device;
      });
  if (it != backbuffer_queues.end()) {
    candidate = std::move(it->queue);
    ambiguous = it->ambiguous;
    backbuffer_queues.erase(it);
  }
  ReleaseSRWLockExclusive(&barrier_lock);
  if (candidate && !ambiguous && candidate->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
    ComPtr<ID3D12Device> owner;
    if (SUCCEEDED(candidate->GetDevice(IID_PPV_ARGS(&owner))) && owner.Get() == device12.Get() &&
        SUCCEEDED(chain->SetPrivateDataInterface(kPresentationQueue, candidate.Get()))) {
      if (auto* shared = shared_state.load()) {
        InterlockedExchange(&shared->queue_source, 3);
        InterlockedExchange(&shared->queue_pending, 0);
      }
    }
  }
}
void EnsureD3D12DeviceHooks(ID3D12Device* device12, bool enable_immediately);
void Draw(IDXGISwapChain* chain) {
  if (probing_graphics || vulkan_presentations) return;
  auto* shared = shared_state.load();
  if (!shared || !Read(shared->alive) || !Read(shared->visible) || GetForegroundWindow() != target_window) return;
  SwapChainTarget target_info{};
  if (!ResolveSwapChainTarget(chain, target_window, target_info)) return;
  std::unique_lock lock(graphics_mutex, std::try_to_lock); if (!lock.owns_lock()) return;
  ProbeScope draw_scope;
  const HRESULT result = renderer.Draw(chain, *shared);
  InterlockedExchange(&shared->queue_pending, result == E_PENDING ? 1 : 0);
  if (result == E_PENDING) InterlockedExchange(&shared->api, 12);
  if (FAILED(result) && result != E_PENDING) { InterlockedExchange(&shared->render_error, result); InterlockedExchange(&shared->visible, 0); }
}
template<class F> HRESULT PresentChain(IDXGISwapChain* chain, UINT flags, F original) {
  if (probing_graphics) return original();
  Callback active;
  if (!presentation && !(flags & DXGI_PRESENT_TEST)) {
    SwapChainTarget target_info{};
    if (ResolveSwapChainTarget(chain, target_window, target_info)) {
      ComPtr<ID3D12Device> device12;
      if (SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device12))) && device12) {
        EnsureD3D12DeviceHooks(device12.Get(), true);
        TryConfirmBackBufferQueue(chain);
      }
    }
    try { Draw(chain); } catch (...) { Fail(E_FAIL); }
  }
  Presentation scope(chain, flags);
  const HRESULT result = original(); scope.Complete(result); return result;
}
HRESULT ResizeChain(Resize original, IDXGISwapChain* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
  if (probing_graphics) return original(chain, count, width, height, format, flags);
  { std::lock_guard lock(graphics_mutex); renderer.Reset(); }
  ClearBarrierTracking();
  const HRESULT result = original(chain, count, width, height, format, flags);
  if (SUCCEEDED(result)) ClearPresentationQueues(chain);
  return result;
}
void RememberQueue(IUnknown* device, IDXGISwapChain* chain) {
  if (probing_graphics || !chain || !device) return;
  ComPtr<ID3D12CommandQueue> queue;
  if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&queue))) && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
    chain->SetPrivateDataInterface(kPresentationQueue, queue.Get());
    ComPtr<ID3D12Device> device12;
    if (SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&device12))) && device12) EnsureD3D12DeviceHooks(device12.Get(), true);
    SwapChainTarget target_info{};
    if (ResolveSwapChainTarget(chain, target_window, target_info))
      if (auto* shared = shared_state.load()) { InterlockedExchange(&shared->queue_source, 1); InterlockedExchange(&shared->queue_pending, 0); }
  }
}
HRESULT ResizeChainOne(ResizeOne original, IDXGISwapChain3* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT* masks, IUnknown* const* queues) {
  if (probing_graphics) return original(chain, count, width, height, format, flags, masks, queues);
  { std::lock_guard lock(graphics_mutex); renderer.Reset(); }
  ClearBarrierTracking();
  const HRESULT result = original(chain, count, width, height, format, flags, masks, queues);
  if (SUCCEEDED(result) && queues) {
    UINT buffer_count = count;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (SUCCEEDED(chain->GetDesc(&desc))) buffer_count = desc.BufferCount;
    else { DXGI_SWAP_CHAIN_DESC1 desc1{}; if (SUCCEEDED(chain->GetDesc1(&desc1))) buffer_count = desc1.BufferCount; }
    if (buffer_count) {
      ClearPresentationQueues(chain);
      chain->SetPrivateData(kPresentationQueueCount, sizeof(buffer_count), &buffer_count);
      for (UINT i = 0; i < buffer_count; ++i) {
        ComPtr<ID3D12CommandQueue> queue;
        if (queues[i] && SUCCEEDED(queues[i]->QueryInterface(IID_PPV_ARGS(&queue))) && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT)
          chain->SetPrivateDataInterface(PresentationQueueKey(i), queue.Get());
      }
      if (auto* shared = shared_state.load()) { InterlockedExchange(&shared->queue_source, 1); InterlockedExchange(&shared->queue_pending, 0); }
    }
  }
  return result;
}
bool CreateHookSafe(void* target, void* callback, void** original, void** installed_target, bool record_error) {
  if (installed_target) *installed_target = nullptr;
  if (!target) return false;
  if (std::find(hook_targets.begin(), hook_targets.end(), target) != hook_targets.end()) return true;
  MH_STATUS result = MH_CreateHook(target, callback, original);
  if (result == MH_OK) {
    hook_targets.push_back(target);
    if (installed_target) *installed_target = target;
    return true;
  }
  if (result == MH_ERROR_ALREADY_CREATED) return true;
  if (result == MH_ERROR_UNSUPPORTED_FUNCTION) {
    void* current = target;
    for (unsigned hop = 0; hop < 4; ++hop) {
      void* next = StepJumpTarget(current);
      if (!next || next == current || !IsExecutableCode(next, 2)) break;
      current = next;
      if (std::find(hook_targets.begin(), hook_targets.end(), current) != hook_targets.end()) return true;
      result = MH_CreateHook(current, callback, original);
      if (result == MH_OK) {
        hook_targets.push_back(current);
        if (installed_target) *installed_target = current;
        return true;
      }
      if (result == MH_ERROR_ALREADY_CREATED) return true;
      if (result != MH_ERROR_UNSUPPORTED_FUNCTION) break;
    }
  }
  if (record_error && !initialization_error) initialization_error = 0x20000000 + result;
  return false;
}
template<class T> bool Hook(void* target, T callback, T& original) {
  return CreateHookSafe(target, reinterpret_cast<void*>(callback), reinterpret_cast<void**>(&original), nullptr, true);
}
template<class Tag, class Fn> struct SlotTable {
  std::array<Fn, kMaxGraphicsSlots> originals{};
  std::array<void*, kMaxGraphicsSlots> targets{};
  size_t count = 0;
  void Reset() { originals.fill(nullptr); targets.fill(nullptr); count = 0; }
  bool Contains(void* target) const {
    for (size_t i = 0; i < count; ++i) if (targets[i] == target) return true;
    return false;
  }
  bool Install(void* target, const std::array<void*, kMaxGraphicsSlots>& trampolines, void** installed_target = nullptr, bool record_error = false) {
    if (installed_target) *installed_target = nullptr;
    if (!target) return false;
    if (Contains(target)) return true;
    if (count >= kMaxGraphicsSlots) return false;
    void* actual = nullptr;
    if (!CreateHookSafe(target, trampolines[count], reinterpret_cast<void**>(&originals[count]), &actual, record_error)) return false;
    if (actual) {
      targets[count] = target;
      ++count;
      if (installed_target) *installed_target = actual;
    }
    return true;
  }
};
struct PresentTag {}; struct PresentOneTag {}; struct ResizeTag {}; struct ResizeOneTag {};
struct ExecuteTag {}; struct CmdResetTag {}; struct CmdBarrierTag {}; struct CmdEnhancedBarrierTag {};
struct CreateChainTag {}; struct CreateHwndTag {}; struct CreateCompTag {};
SlotTable<PresentTag, Present> present_hooks;
SlotTable<PresentOneTag, PresentOne> present_one_hooks;
SlotTable<ResizeTag, Resize> resize_hooks;
SlotTable<ResizeOneTag, ResizeOne> resize_one_hooks;
SlotTable<ExecuteTag, Execute> execute_hooks;
SlotTable<CmdResetTag, CmdReset> cmd_reset_hooks;
SlotTable<CmdBarrierTag, CmdResourceBarrier> cmd_barrier_hooks;
SlotTable<CmdEnhancedBarrierTag, CmdEnhancedBarrier> cmd_enhanced_barrier_hooks;
SlotTable<CreateChainTag, CreateChain> create_chain_hooks;
SlotTable<CreateHwndTag, CreateHwndChain> create_hwnd_hooks;
SlotTable<CreateCompTag, CreateCompChain> create_comp_hooks;

template<size_t I> HRESULT STDMETHODCALLTYPE PresentThunk(IDXGISwapChain* chain, UINT interval, UINT flags) {
  return PresentChain(chain, flags, [&] { return present_hooks.originals[I](chain, interval, flags); });
}
template<size_t I> HRESULT STDMETHODCALLTYPE PresentOneThunk(IDXGISwapChain1* chain, UINT interval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) {
  return PresentChain(chain, flags, [&] { return present_one_hooks.originals[I](chain, interval, flags, parameters); });
}
template<size_t I> HRESULT STDMETHODCALLTYPE ResizeThunk(IDXGISwapChain* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
  Callback active; return ResizeChain(resize_hooks.originals[I], chain, count, width, height, format, flags);
}
template<size_t I> HRESULT STDMETHODCALLTYPE ResizeOneThunk(IDXGISwapChain3* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT* masks, IUnknown* const* queues) {
  Callback active; return ResizeChainOne(resize_one_hooks.originals[I], chain, count, width, height, format, flags, masks, queues);
}
template<size_t I> void STDMETHODCALLTYPE ExecuteThunk(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
  if (probing_graphics) { execute_hooks.originals[I](queue, count, lists); return; }
  Callback active;
  if (presentation) presentation->Observe(queue);
  RecordExecuteBarriers(queue, count, lists);
  execute_hooks.originals[I](queue, count, lists);
}
template<size_t I> HRESULT STDMETHODCALLTYPE CmdResetThunk(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator, ID3D12PipelineState* state) {
  if (probing_graphics) return cmd_reset_hooks.originals[I](list, allocator, state);
  Callback active;
  RecordListReset(list);
  return cmd_reset_hooks.originals[I](list, allocator, state);
}
template<size_t I> void STDMETHODCALLTYPE CmdBarrierThunk(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
  if (!probing_graphics && list && barriers && count) {
    Callback active;
    std::vector<const void*> resources;
    for (UINT idx = 0; idx < count; ++idx) {
      if (barriers[idx].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
          barriers[idx].Transition.pResource &&
          barriers[idx].Transition.StateAfter == D3D12_RESOURCE_STATE_PRESENT &&
          barriers[idx].Transition.StateBefore != D3D12_RESOURCE_STATE_PRESENT) {
        resources.push_back(barriers[idx].Transition.pResource);
      }
    }
    if (!resources.empty()) RecordListPresentResources(list, resources);
    cmd_barrier_hooks.originals[I](list, count, barriers);
    return;
  }
  cmd_barrier_hooks.originals[I](list, count, barriers);
}
template<size_t I> void STDMETHODCALLTYPE CmdEnhancedBarrierThunk(ID3D12GraphicsCommandList7* list, UINT32 num_groups, const D3D12_BARRIER_GROUP* groups) {
  if (!probing_graphics && list && groups && num_groups) {
    Callback active;
    std::vector<const void*> resources;
    for (UINT32 g = 0; g < num_groups; ++g) {
      if (groups[g].Type != D3D12_BARRIER_TYPE_TEXTURE || !groups[g].pTextureBarriers) continue;
      for (UINT32 b = 0; b < groups[g].NumBarriers; ++b) {
        const auto& tb = groups[g].pTextureBarriers[b];
        if (tb.pResource && tb.LayoutAfter == D3D12_BARRIER_LAYOUT_PRESENT && tb.LayoutBefore != D3D12_BARRIER_LAYOUT_PRESENT) {
          resources.push_back(tb.pResource);
        }
      }
    }
    if (!resources.empty()) RecordListPresentResources(static_cast<const ID3D12GraphicsCommandList*>(list), resources);
    cmd_enhanced_barrier_hooks.originals[I](list, num_groups, groups);
    return;
  }
  cmd_enhanced_barrier_hooks.originals[I](list, num_groups, groups);
}
template<size_t I> HRESULT STDMETHODCALLTYPE CreateChainThunk(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain) {
  if (probing_graphics) return create_chain_hooks.originals[I](factory, device, desc, chain);
  const bool matches = desc && (desc->OutputWindow == target_window || (desc->OutputWindow && GetAncestor(desc->OutputWindow, GA_ROOT) == target_window));
  if (matches) { std::lock_guard lock(graphics_mutex); renderer.Reset(); ClearBarrierTracking(); }
  Callback active; const HRESULT result = create_chain_hooks.originals[I](factory, device, desc, chain);
  if (SUCCEEDED(result) && chain) RememberQueue(device, *chain);
  return result;
}
template<size_t I> HRESULT STDMETHODCALLTYPE CreateHwndThunk(IDXGIFactory2* factory, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output, IDXGISwapChain1** chain) {
  if (probing_graphics) return create_hwnd_hooks.originals[I](factory, device, window, desc, fullscreen, output, chain);
  const bool matches = window == target_window || (window && GetAncestor(window, GA_ROOT) == target_window);
  if (matches) { std::lock_guard lock(graphics_mutex); renderer.Reset(); ClearBarrierTracking(); }
  Callback active; const HRESULT result = create_hwnd_hooks.originals[I](factory, device, window, desc, fullscreen, output, chain);
  if (SUCCEEDED(result) && chain) RememberQueue(device, *chain);
  return result;
}
template<size_t I> HRESULT STDMETHODCALLTYPE CreateCompThunk(IDXGIFactory2* factory, IUnknown* device, const DXGI_SWAP_CHAIN_DESC1* desc, IDXGIOutput* output, IDXGISwapChain1** chain) {
  if (probing_graphics) return create_comp_hooks.originals[I](factory, device, desc, output, chain);
  if (desc && desc->Width >= 128 && desc->Height >= 128) { std::lock_guard lock(graphics_mutex); renderer.Reset(); ClearBarrierTracking(); }
  Callback active; const HRESULT result = create_comp_hooks.originals[I](factory, device, desc, output, chain);
  if (SUCCEEDED(result) && chain) RememberQueue(device, *chain);
  return result;
}
template<template<size_t> class Wrapper, size_t... Is>
constexpr std::array<void*, sizeof...(Is)> MakeTrampolines(std::index_sequence<Is...>) {
  return {reinterpret_cast<void*>(Wrapper<Is>::fn)...};
}
#define DEFINE_THUNK_ARRAY(Name, ThunkFn) \
  template<size_t I> struct Name##Wrap { static constexpr auto fn = &ThunkFn<I>; }; \
  const std::array<void*, kMaxGraphicsSlots> Name = MakeTrampolines<Name##Wrap>(std::make_index_sequence<kMaxGraphicsSlots>{})
DEFINE_THUNK_ARRAY(kPresentTrampolines, PresentThunk);
DEFINE_THUNK_ARRAY(kPresentOneTrampolines, PresentOneThunk);
DEFINE_THUNK_ARRAY(kResizeTrampolines, ResizeThunk);
DEFINE_THUNK_ARRAY(kResizeOneTrampolines, ResizeOneThunk);
DEFINE_THUNK_ARRAY(kExecuteTrampolines, ExecuteThunk);
DEFINE_THUNK_ARRAY(kCmdResetTrampolines, CmdResetThunk);
DEFINE_THUNK_ARRAY(kCmdBarrierTrampolines, CmdBarrierThunk);
DEFINE_THUNK_ARRAY(kCmdEnhancedBarrierTrampolines, CmdEnhancedBarrierThunk);
DEFINE_THUNK_ARRAY(kCreateChainTrampolines, CreateChainThunk);
DEFINE_THUNK_ARRAY(kCreateHwndTrampolines, CreateHwndThunk);
DEFINE_THUNK_ARRAY(kCreateCompTrampolines, CreateCompThunk);
#undef DEFINE_THUNK_ARRAY

void ResetGraphicsHookTables() {
  present_hooks.Reset(); present_one_hooks.Reset(); resize_hooks.Reset(); resize_one_hooks.Reset();
  execute_hooks.Reset(); cmd_reset_hooks.Reset(); cmd_barrier_hooks.Reset(); cmd_enhanced_barrier_hooks.Reset();
  create_chain_hooks.Reset(); create_hwnd_hooks.Reset(); create_comp_hooks.Reset();
  original_d3d9_present = nullptr; original_d3d9_reset = nullptr; original_d3d9_swapchain_present = nullptr;
  original_d3d9_present_ex = nullptr; original_d3d9_reset_ex = nullptr; original_wgl_swap_buffers = nullptr;
  d3d9_hooks_installed = false; opengl_hook_installed = false;
  AcquireSRWLockExclusive(&probed_vtables_lock);
  probed_d3d12_vtables.clear();
  ReleaseSRWLockExclusive(&probed_vtables_lock);
  ClearBarrierTracking();
}

struct CounterGuard {
  unsigned& counter;
  explicit CounterGuard(unsigned& c) : counter(c) { ++counter; }
  ~CounterGuard() { --counter; }
};

void DrawD3D9Frame(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain, HWND dest_window) {
  auto* shared = shared_state.load();
  if (!shared || !Read(shared->alive)) return;
  ++callbacks;
  struct CallbackGuard { ~CallbackGuard() { --callbacks; } } cb_guard;
  std::lock_guard lock(graphics_mutex);
  const HRESULT hr = d3d9_renderer.Draw(device, swapchain, dest_window, *shared);
  if (hr != S_FALSE) InterlockedIncrement(&shared->present_calls);
  if (FAILED(hr) && hr != D3DERR_DEVICELOST && hr != D3DERR_DEVICENOTRESET) {
    InterlockedExchange(&shared->render_error, hr);
  }
}

HRESULT STDMETHODCALLTYPE D3D9PresentHook(IDirect3DDevice9* device, const RECT* src, const RECT* dst, HWND dest_window, const RGNDATA* dirty) {
  if (!probing_graphics && !vulkan_presentations && !opengl_presentations && !d3d9_presentations) {
    CounterGuard guard(d3d9_presentations);
    DrawD3D9Frame(device, nullptr, dest_window);
    return original_d3d9_present(device, src, dst, dest_window, dirty);
  }
  return original_d3d9_present(device, src, dst, dest_window, dirty);
}

HRESULT STDMETHODCALLTYPE D3D9ResetHook(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) {
  if (!probing_graphics) {
    std::lock_guard lock(graphics_mutex);
    d3d9_renderer.Reset();
  }
  return original_d3d9_reset(device, params);
}

HRESULT STDMETHODCALLTYPE D3D9SwapChainPresentHook(IDirect3DSwapChain9* swapchain, const RECT* src, const RECT* dst, HWND dest_window, const RGNDATA* dirty, DWORD flags) {
  if (!probing_graphics && !vulkan_presentations && !opengl_presentations && !d3d9_presentations) {
    CounterGuard guard(d3d9_presentations);
    ComPtr<IDirect3DDevice9> device;
    if (swapchain && SUCCEEDED(swapchain->GetDevice(&device)) && device) {
      DrawD3D9Frame(device.Get(), swapchain, dest_window);
    }
    return original_d3d9_swapchain_present(swapchain, src, dst, dest_window, dirty, flags);
  }
  return original_d3d9_swapchain_present(swapchain, src, dst, dest_window, dirty, flags);
}

HRESULT STDMETHODCALLTYPE D3D9PresentExHook(IDirect3DDevice9Ex* device, const RECT* src, const RECT* dst, HWND dest_window, const RGNDATA* dirty, DWORD flags) {
  if (!probing_graphics && !vulkan_presentations && !opengl_presentations && !d3d9_presentations) {
    CounterGuard guard(d3d9_presentations);
    DrawD3D9Frame(device, nullptr, dest_window);
    return original_d3d9_present_ex(device, src, dst, dest_window, dirty, flags);
  }
  return original_d3d9_present_ex(device, src, dst, dest_window, dirty, flags);
}

HRESULT STDMETHODCALLTYPE D3D9ResetExHook(IDirect3DDevice9Ex* device, D3DPRESENT_PARAMETERS* params, D3DDISPLAYMODEEX* fullscreen_mode) {
  if (!probing_graphics) {
    std::lock_guard lock(graphics_mutex);
    d3d9_renderer.Reset();
  }
  return original_d3d9_reset_ex(device, params, fullscreen_mode);
}

BOOL WINAPI WglSwapBuffersHook(HDC dc) {
  if (!probing_graphics && !vulkan_presentations && !d3d9_presentations && !opengl_presentations) {
    CounterGuard guard(opengl_presentations);
    if (auto* shared = shared_state.load(); shared && Read(shared->alive)) {
      const HWND win = WindowFromDC(dc);
      if (win && (win == target_window || GetAncestor(win, GA_ROOT) == target_window) && wglGetCurrentContext()) {
        ++callbacks;
        struct CallbackGuard { ~CallbackGuard() { --callbacks; } } cb_guard;
        InterlockedIncrement(&shared->present_calls);
        std::lock_guard lock(graphics_mutex);
        opengl_renderer.Draw(dc, *shared);
      }
    }
    return original_wgl_swap_buffers(dc);
  }
  return original_wgl_swap_buffers(dc);
}

void EnsureOpenGLHook(bool enable_immediately) {
  if (opengl_hook_installed.load()) return;
  HMODULE opengl = GetModuleHandleW(L"opengl32.dll");
  if (!opengl) return;
  void* swap_fn = reinterpret_cast<void*>(GetProcAddress(opengl, "wglSwapBuffers"));
  if (!swap_fn) return;
  std::lock_guard install_lock(hook_install_mutex);
  if (opengl_hook_installed.load()) return;
  void* installed = nullptr;
  if (CreateHookSafe(swap_fn, reinterpret_cast<void*>(WglSwapBuffersHook),
                     reinterpret_cast<void**>(&original_wgl_swap_buffers), &installed, false)) {
    if (enable_immediately && installed) {
      auto* shared = shared_state.load();
      if (!shared || !Read(shared->alive)) return;
      MH_EnableHook(installed);
    }
    opengl_hook_installed = true;
  }
}

void EnsureD3D9Hooks(bool enable_immediately) {
  if (d3d9_hooks_installed.load()) return;
  HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
  if (!d3d9) return;
  std::lock_guard install_lock(hook_install_mutex);
  if (d3d9_hooks_installed.load()) return;

  void* reset_fn = nullptr;
  void* present_fn = nullptr;
  void* swapchain_present_fn = nullptr;
  void* present_ex_fn = nullptr;
  void* reset_ex_fn = nullptr;
  {
    ProbeScope probe;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{}; wc.hInstance = instance; wc.lpszClassName = L"XinGameMate.D3D9Probe"; wc.lpfnWndProc = DefWindowProcW;
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, instance, nullptr);
    if (window) {
      D3DPRESENT_PARAMETERS pp{};
      pp.Windowed = TRUE;
      pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
      pp.hDeviceWindow = window;
      pp.BackBufferFormat = D3DFMT_UNKNOWN;
      pp.BackBufferWidth = 64;
      pp.BackBufferHeight = 64;

      using Create9ExFn = HRESULT (WINAPI*)(UINT, IDirect3D9Ex**);
      using Create9Fn = IDirect3D9* (WINAPI*)(UINT);
      if (const auto create_ex = reinterpret_cast<Create9ExFn>(GetProcAddress(d3d9, "Direct3DCreate9Ex"))) {
        ComPtr<IDirect3D9Ex> d3d_ex;
        ComPtr<IDirect3DDevice9Ex> dev_ex;
        if (SUCCEEDED(create_ex(D3D_SDK_VERSION, &d3d_ex)) && d3d_ex) {
          HRESULT hr = d3d_ex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                              D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, nullptr, &dev_ex);
          if (FAILED(hr)) {
            hr = d3d_ex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                        D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, nullptr, &dev_ex);
          }
          if (SUCCEEDED(hr) && dev_ex) {
            auto** table = *reinterpret_cast<void***>(dev_ex.Get());
            reset_fn = table[16];
            present_fn = table[17];
            present_ex_fn = table[121];
            reset_ex_fn = table[132];
            ComPtr<IDirect3DSwapChain9> sc;
            if (SUCCEEDED(dev_ex->GetSwapChain(0, &sc)) && sc) {
              swapchain_present_fn = (*reinterpret_cast<void***>(sc.Get()))[3];
            }
          }
        }
      }
      if (!present_fn) {
        if (const auto create9 = reinterpret_cast<Create9Fn>(GetProcAddress(d3d9, "Direct3DCreate9"))) {
          ComPtr<IDirect3D9> d3d;
          d3d.Attach(create9(D3D_SDK_VERSION));
          ComPtr<IDirect3DDevice9> dev;
          if (d3d) {
            HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                           D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &dev);
            if (FAILED(hr)) {
              hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                     D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &dev);
            }
            if (SUCCEEDED(hr) && dev) {
              auto** table = *reinterpret_cast<void***>(dev.Get());
              reset_fn = table[16];
              present_fn = table[17];
              ComPtr<IDirect3DSwapChain9> sc;
              if (SUCCEEDED(dev->GetSwapChain(0, &sc)) && sc) {
                swapchain_present_fn = (*reinterpret_cast<void***>(sc.Get()))[3];
              }
            }
          }
        }
      }
      DestroyWindow(window);
      UnregisterClassW(wc.lpszClassName, instance);
    }
  }

  std::vector<void*> newly_installed;
  auto install_one = [&](void* target, void* detour, void** orig) {
    void* actual = nullptr;
    if (target && CreateHookSafe(target, detour, orig, &actual, false) && actual) {
      newly_installed.push_back(actual);
    }
  };
  install_one(reset_fn, reinterpret_cast<void*>(D3D9ResetHook), reinterpret_cast<void**>(&original_d3d9_reset));
  install_one(present_fn, reinterpret_cast<void*>(D3D9PresentHook), reinterpret_cast<void**>(&original_d3d9_present));
  install_one(swapchain_present_fn, reinterpret_cast<void*>(D3D9SwapChainPresentHook), reinterpret_cast<void**>(&original_d3d9_swapchain_present));
  install_one(present_ex_fn, reinterpret_cast<void*>(D3D9PresentExHook), reinterpret_cast<void**>(&original_d3d9_present_ex));
  install_one(reset_ex_fn, reinterpret_cast<void*>(D3D9ResetExHook), reinterpret_cast<void**>(&original_d3d9_reset_ex));
  if (enable_immediately) {
    auto* shared = shared_state.load();
    if (!shared || !Read(shared->alive)) return;
    for (void* target : newly_installed) MH_EnableHook(target);
  }
  if (present_fn || present_ex_fn || swapchain_present_fn) d3d9_hooks_installed = true;
}
void HookSwapChainVtable(IDXGISwapChain* chain, bool record_error) {
  if (!chain) return;
  auto** table = *reinterpret_cast<void***>(chain);
  present_hooks.Install(table[8], kPresentTrampolines, nullptr, record_error);
  resize_hooks.Install(table[13], kResizeTrampolines, nullptr, record_error);
  ComPtr<IDXGISwapChain3> extended;
  if (SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&extended)))) {
    auto** methods = *reinterpret_cast<void***>(extended.Get());
    present_one_hooks.Install(methods[22], kPresentOneTrampolines, nullptr, record_error);
    resize_one_hooks.Install(methods[39], kResizeOneTrampolines, nullptr, record_error);
  }
}
void HookFactoryVtable(IDXGIFactory* factory) {
  if (!factory) return;
  auto** table = *reinterpret_cast<void***>(factory);
  create_chain_hooks.Install(table[10], kCreateChainTrampolines);
  ComPtr<IDXGIFactory2> factory2;
  if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&factory2)))) {
    auto** methods = *reinterpret_cast<void***>(factory2.Get());
    create_hwnd_hooks.Install(methods[15], kCreateHwndTrampolines);
    create_comp_hooks.Install(methods[24], kCreateCompTrampolines);
  }
}
void EnsureD3D12DeviceHooks(ID3D12Device* device12, bool enable_immediately) {
  if (!device12) return;
  void* device_vtable = *reinterpret_cast<void**>(device12);
  AcquireSRWLockShared(&probed_vtables_lock);
  const bool already = std::find(probed_d3d12_vtables.begin(), probed_d3d12_vtables.end(), device_vtable) != probed_d3d12_vtables.end();
  ReleaseSRWLockShared(&probed_vtables_lock);
  if (already) return;
  std::lock_guard install_lock(hook_install_mutex);
  {
    AcquireSRWLockShared(&probed_vtables_lock);
    const bool recheck = std::find(probed_d3d12_vtables.begin(), probed_d3d12_vtables.end(), device_vtable) != probed_d3d12_vtables.end();
    ReleaseSRWLockShared(&probed_vtables_lock);
    if (recheck) return;
  }
  void* execute_fn = nullptr;
  void* reset_fn = nullptr;
  void* barrier_fn = nullptr;
  void* enhanced_barrier_fn = nullptr;
  {
    ProbeScope probe;
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC qdesc{}; qdesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (SUCCEEDED(device12->CreateCommandQueue(&qdesc, IID_PPV_ARGS(&queue))) && queue) {
      execute_fn = (*reinterpret_cast<void***>(queue.Get()))[10];
    }
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    if (SUCCEEDED(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
        SUCCEEDED(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) && list) {
      auto** ltable = *reinterpret_cast<void***>(list.Get());
      reset_fn = ltable[10];
      barrier_fn = ltable[26];
      ComPtr<ID3D12GraphicsCommandList7> list7;
      if (SUCCEEDED(list.As(&list7)) && list7) {
        enhanced_barrier_fn = (*reinterpret_cast<void***>(list7.Get()))[80];
      }
      list->Close();
    }
  }
  std::vector<void*> newly_installed;
  auto collect = [&](void* target) { if (target) newly_installed.push_back(target); };
  void* installed = nullptr;
  if (execute_fn) { execute_hooks.Install(execute_fn, kExecuteTrampolines, &installed); collect(installed); }
  if (reset_fn) { cmd_reset_hooks.Install(reset_fn, kCmdResetTrampolines, &installed); collect(installed); }
  if (barrier_fn) { cmd_barrier_hooks.Install(barrier_fn, kCmdBarrierTrampolines, &installed); collect(installed); }
  if (enhanced_barrier_fn) { cmd_enhanced_barrier_hooks.Install(enhanced_barrier_fn, kCmdEnhancedBarrierTrampolines, &installed); collect(installed); }
  if (enable_immediately) {
    auto* shared = shared_state.load();
    if (!shared || !Read(shared->alive)) return;
    for (void* target : newly_installed) MH_EnableHook(target);
  }
  AcquireSRWLockExclusive(&probed_vtables_lock);
  probed_d3d12_vtables.push_back(device_vtable);
  ReleaseSRWLockExclusive(&probed_vtables_lock);
}
bool InstallGraphics() {
  ProbeScope probe;
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW wc{}; wc.hInstance = instance; wc.lpszClassName = L"XinGameMate.GraphicsProbe"; wc.lpfnWndProc = DefWindowProcW;
  RegisterClassW(&wc);
  HWND window = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, instance, nullptr);
  if (!window) return false;
  DXGI_SWAP_CHAIN_DESC desc{}; desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 2; desc.OutputWindow = window; desc.Windowed = TRUE; desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
  DXGI_SWAP_CHAIN_DESC1 flip_desc{}; flip_desc.Width = 64; flip_desc.Height = 64; flip_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  flip_desc.SampleDesc.Count = 1; flip_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; flip_desc.BufferCount = 2;
  flip_desc.Scaling = DXGI_SCALING_STRETCH; flip_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; flip_desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
  DXGI_SWAP_CHAIN_DESC1 comp_desc = flip_desc; comp_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  comp_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; comp_desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

  ComPtr<IDXGIFactory> factory1;
  if (SUCCEEDED(CreateDXGIFactory(IID_PPV_ARGS(&factory1)))) HookFactoryVtable(factory1.Get());
  ComPtr<IDXGIFactory2> factory2;
  if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory2)))) HookFactoryVtable(factory2.Get());

  ComPtr<IDXGISwapChain> chain; ComPtr<ID3D11Device> device11;
  HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &chain, &device11, nullptr, nullptr);
  if (FAILED(hr)) initialization_error = hr;
  if (SUCCEEDED(hr) && chain) HookSwapChainVtable(chain.Get(), true);
  chain.Reset();
  if (device11 && factory2) {
    ComPtr<IDXGISwapChain1> chain1;
    if (SUCCEEDED(factory2->CreateSwapChainForHwnd(device11.Get(), window, &flip_desc, nullptr, nullptr, &chain1)) && chain1) {
      HookSwapChainVtable(chain1.Get(), false);
    }
    chain1.Reset();
    if (SUCCEEDED(factory2->CreateSwapChainForComposition(device11.Get(), &comp_desc, nullptr, &chain1)) && chain1) {
      HookSwapChainVtable(chain1.Get(), false);
    }
  }
  device11.Reset();

  ComPtr<ID3D12Device> device12; ComPtr<ID3D12CommandQueue> queue;
  D3D12_COMMAND_QUEUE_DESC queue_desc{}; queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  if (SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12))) &&
      SUCCEEDED(device12->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)))) {
    EnsureD3D12DeviceHooks(device12.Get(), false);
    if (factory1) {
      desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
      if (SUCCEEDED(factory1->CreateSwapChain(queue.Get(), &desc, &chain)) && chain) HookSwapChainVtable(chain.Get(), false);
      chain.Reset();
    }
    if (factory2) {
      ComPtr<IDXGISwapChain1> chain1;
      if (SUCCEEDED(factory2->CreateSwapChainForHwnd(queue.Get(), window, &flip_desc, nullptr, nullptr, &chain1)) && chain1) {
        HookSwapChainVtable(chain1.Get(), false);
      }
      chain1.Reset();
      if (SUCCEEDED(factory2->CreateSwapChainForComposition(queue.Get(), &comp_desc, nullptr, &chain1)) && chain1) {
        HookSwapChainVtable(chain1.Get(), false);
      }
    }
  }
  queue.Reset(); device12.Reset(); factory2.Reset(); factory1.Reset();
  DestroyWindow(window); UnregisterClassW(wc.lpszClassName, instance);
  EnsureD3D9Hooks(false);
  EnsureOpenGLHook(false);
  return present_hooks.count > 0 || present_one_hooks.count > 0 || d3d9_hooks_installed.load() || opengl_hook_installed.load();
}
}

namespace gamemate::overlay {
Shared* BeginVulkanFrame() { ++callbacks; return (presentation && presentation->target) || d3d9_presentations || opengl_presentations ? nullptr : shared_state.load(); }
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
  target_window = UnpackHwnd(shared->target_window);
  InterlockedExchange(&shared->vulkan_runtime, GetModuleHandleW(L"vulkan-1.dll") ? 1 : 0);
  InterlockedExchange(&shared->vulkan_layer, VulkanLayerLoaded() ? 1 : 0);
  retained_subclass = false;
  DWORD pid = 0; GetWindowThreadProcessId(target_window, &pid);
  HANDLE host = OpenProcess(SYNCHRONIZE, FALSE, shared->host_pid);
  bool ok = host && IsWindow(target_window) && pid == GetCurrentProcessId();
  bool subclassed = false;
  ime_message = RegisterWindowMessageW(L"XinGameMate.Overlay.IME.v1");
  const auto initialized = MH_Initialize();
  if (initialized == MH_ERROR_ALREADY_INITIALIZED) { for (void* target : hook_targets) MH_RemoveHook(target); hook_targets.clear(); ResetGraphicsHookTables(); }
  else ResetGraphicsHookTables();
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
  ResetHotkeyLatches();
  unsigned runtime_probe_ticks = 0;
  while (ok && Read(shared->alive) && IsWindow(target_window) && WaitForSingleObject(host, 0) == WAIT_TIMEOUT) {
    if (!Read(shared->presents) && (++runtime_probe_ticks % 20 == 0)) {
      InterlockedExchange(&shared->vulkan_runtime, GetModuleHandleW(L"vulkan-1.dll") ? 1 : 0);
      InterlockedExchange(&shared->vulkan_layer, VulkanLayerLoaded() ? 1 : 0);
      if (!d3d9_hooks_installed.load() && GetModuleHandleW(L"d3d9.dll")) EnsureD3D9Hooks(true);
      if (!opengl_hook_installed.load() && GetModuleHandleW(L"opengl32.dll")) EnsureOpenGLHook(true);
    }
    PollOverlayHotkeys(shared);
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
  {
    std::lock_guard install_lock(hook_install_mutex);
    MH_DisableHook(MH_ALL_HOOKS);
  }
  if (subclassed && IsWindow(target_window)) { SendMessageTimeoutW(target_window, ime_message, 4, 0, SMTO_ABORTIFHUNG, 1000, &response); if (subclass_installed.load()) retained_subclass = true; }
  while (callbacks.load()) Sleep(1);
  VulkanHostDisconnected();
  ClearBarrierTracking();
  { std::lock_guard lock(graphics_mutex); renderer.Reset(); d3d9_renderer.Reset(); opengl_renderer.Reset(); }
  InterlockedExchange(&shared->ready, 0);
  if (host) CloseHandle(host);
  UnmapViewOfFile(shared); CloseHandle(mapping); running = false;
  // Stay mapped but inert until the game exits. Unloading while a third-party
  // window subclass still chains to our procedure would invalidate its code.
  return ok ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
}
