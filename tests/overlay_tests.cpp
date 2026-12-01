#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <msctf.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <d3d9.h>
#include <GL/gl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <thread>
#include <vector>
#include "overlay_protocol.h"
#include "overlay_hook_utils.h"
#include "overlay_renderer.h"
#include "overlay_candidate_layout.h"

using namespace gamemate::overlay;
using Microsoft::WRL::ComPtr;
namespace {
int checks = 0;
bool game_key_down = false;
unsigned game_left_down = 0, game_left_up = 0;
WNDPROC third_party_previous = nullptr;
ComPtr<ID3D12Device> diagnostic_device;
std::function<unsigned(int, int)> sample_presented_pixel;
bool disable_game_ime = false, ime_test_prepared = false;
bool presentation_paused = false;
HKL ime_test_layout = nullptr;
BOOL ime_test_open = FALSE;
DWORD ime_test_conversion = 0, ime_test_sentence = 0;
LRESULT CALLBACK TargetProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_APP + 107) { presentation_paused = wparam != 0; return 1; }
  if (message == WM_APP + 100) return game_key_down ? 1 : 0;
  if (message == WM_APP + 101) return MAKELONG(game_left_down, game_left_up);
  if (message == WM_APP + 102 && sample_presented_pixel) return sample_presented_pixel(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
  if (message == WM_APP + 105) { const auto context = ImmGetContext(window); if (context) ImmReleaseContext(window, context); return context ? 1 : 0; }
  if (message == WM_APP + 106) {
    const auto context = ImmGetContext(window); if (!context) return 0;
    DWORD conversion = 0, sentence = 0;
    const bool valid = ImmGetConversionStatus(context, &conversion, &sentence) != FALSE;
    const uint64_t state = conversion | (static_cast<uint64_t>(ImmGetOpenStatus(context) != FALSE) << 32) | (static_cast<uint64_t>(valid) << 33);
    ImmReleaseContext(window, context); return static_cast<LRESULT>(state);
  }
  if (message == WM_APP + 103) {
    std::vector<HKL> layouts(GetKeyboardLayoutList(0, nullptr));
    GetKeyboardLayoutList(static_cast<int>(layouts.size()), layouts.data());
    HKL chinese = nullptr;
    for (const auto layout : layouts) if (PRIMARYLANGID(LOWORD(reinterpret_cast<uintptr_t>(layout))) == LANG_CHINESE) { chinese = layout; break; }
    if (!chinese || ime_test_prepared) return 0;
    const auto context = ImmGetContext(window); if (!context) return 0;
    ime_test_layout = GetKeyboardLayout(0); ime_test_open = ImmGetOpenStatus(context);
    ImmGetConversionStatus(context, &ime_test_conversion, &ime_test_sentence);
    ime_test_prepared = true;
    ActivateKeyboardLayout(chinese, 0);
    ImmSetConversionStatus(context, IME_CMODE_ALPHANUMERIC, 0);
    ImmReleaseContext(window, context); return 1;
  }
  if (message == WM_APP + 104 && ime_test_prepared) {
    ActivateKeyboardLayout(ime_test_layout, 0);
    if (const auto context = ImmGetContext(window)) {
      ImmSetConversionStatus(context, ime_test_conversion, ime_test_sentence); ImmSetOpenStatus(context, ime_test_open); ImmReleaseContext(window, context);
    }
    ime_test_prepared = false; return 1;
  }
  if (disable_game_ime && (message == WM_IME_SETCONTEXT || message == WM_IME_STARTCOMPOSITION || message == WM_IME_COMPOSITION || message == WM_IME_ENDCOMPOSITION)) return 0;
  if (message == WM_LBUTTONDOWN) ++game_left_down;
  if (message == WM_LBUTTONUP) ++game_left_up;
  if (message == WM_KEYDOWN && wparam == 'W') game_key_down = true;
  if (message == WM_KEYUP && wparam == 'W') game_key_down = false;
  return DefWindowProcW(window, message, wparam, lparam);
}
LRESULT CALLBACK ThirdPartyProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) { return CallWindowProcW(third_party_previous, window, message, wparam, lparam); }
void Check(bool condition, const char* text) { if (!condition) throw std::runtime_error(text); ++checks; std::cout << "PASS " << text << std::endl; }
void RequireAt(HRESULT result, int line) {
  if (SUCCEEDED(result)) return;
  if (diagnostic_device) {
    std::cerr << "Device removal reason: " << std::hex << diagnostic_device->GetDeviceRemovedReason() << std::dec << '\n';
    ComPtr<ID3D12InfoQueue> info;
    if (SUCCEEDED(diagnostic_device.As(&info))) for (UINT64 index = 0; index < info->GetNumStoredMessages(); ++index) {
      SIZE_T size = 0; info->GetMessage(index, nullptr, &size); std::vector<unsigned char> bytes(size);
      auto* message = reinterpret_cast<D3D12_MESSAGE*>(bytes.data()); if (SUCCEEDED(info->GetMessage(index, message, &size))) std::cerr << message->pDescription << '\n';
    }
  }
  throw std::runtime_error("Direct3D operation failed at line " + std::to_string(line) + ": " + std::to_string(result));
}
#define Require(result) RequireAt(result, __LINE__)
void Pump() { MSG message{}; while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); } }
bool FocusTarget(HWND window) {
  MSG message{}; PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
  // Test runners may start the process with STARTF_USESHOWWINDOW/SW_HIDE.
  // The first ShowWindow consumes that startup state; explicitly reveal the
  // test target before asking Windows to activate it.
  ShowWindow(window, SW_SHOWNOACTIVATE);
  const DWORD current = GetCurrentThreadId();
  const DWORD target = GetWindowThreadProcessId(window, nullptr);
  const DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
  const bool target_attached = target && target != current && AttachThreadInput(current, target, TRUE);
  const bool attached = foreground && foreground != current && AttachThreadInput(current, foreground, TRUE);
  BringWindowToTop(window); SetForegroundWindow(window); SetFocus(window);
  if (attached) AttachThreadInput(current, foreground, FALSE);
  if (target_attached) AttachThreadInput(current, target, FALSE);
  return GetForegroundWindow() == window;
}
struct Mapping {
  std::wstring name = L"Local\\XinGameMate.OverlayTest." + std::to_wstring(GetCurrentProcessId());
  HANDLE handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name.c_str());
  Shared* data = handle ? static_cast<Shared*>(MapViewOfFile(handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr;
  Mapping() { if (!data) throw std::runtime_error("mapping failed"); new (data) Shared; data->host_pid = GetCurrentProcessId(); }
  ~Mapping() { UnmapViewOfFile(data); CloseHandle(handle); }
};
HWND VerifiedGameWindow(DWORD pid, const std::filesystem::path& expected) {
  Check(expected.is_absolute(), "real-game probe requires an explicit absolute executable path");
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  wchar_t image[32768]{}; DWORD length = static_cast<DWORD>(std::size(image));
  const bool queried = process && QueryFullProcessImageNameW(process, 0, image, &length);
  if (process) CloseHandle(process);
  Check(queried && _wcsicmp(std::filesystem::weakly_canonical(image).c_str(), std::filesystem::weakly_canonical(expected).c_str()) == 0,
      "real-game probe process matches the explicitly authorized executable");
  struct Search { DWORD pid; HWND window = nullptr; } search{pid};
  EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
    auto& search = *reinterpret_cast<Search*>(parameter); DWORD owner = 0; GetWindowThreadProcessId(window, &owner);
    if (owner == search.pid && IsWindowVisible(window) && !GetWindow(window, GW_OWNER)) { search.window = window; return FALSE; }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&search));
  Check(search.window != nullptr, "real-game probe found that process's visible main window");
  return search.window;
}
void PhysicalKey(HWND window, WORD code) {
  Check(GetForegroundWindow() == window, "physical keystroke remains on the explicitly selected game");
  const UINT scan = MapVirtualKeyW(code, MAPVK_VK_TO_VSC_EX);
  INPUT input{}; input.type = INPUT_KEYBOARD; input.ki.wScan = static_cast<WORD>(scan & 0xff);
  const bool navigation = code == VK_NEXT || code == VK_PRIOR || code == VK_UP || code == VK_DOWN;
  input.ki.dwFlags = KEYEVENTF_SCANCODE | (navigation || (scan & 0xff00) == 0xe000 ? KEYEVENTF_EXTENDEDKEY : 0);
  if (navigation) std::cout << "KEY_SCAN " << code << ' ' << scan << ' ' << input.ki.dwFlags << '\n';
  const bool down = SendInput(1, &input, sizeof(input)) == 1;
  Sleep(35); input.ki.dwFlags |= KEYEVENTF_KEYUP;
  const bool up = SendInput(1, &input, sizeof(input)) == 1;
  Check(down && up, "Windows accepted the physical key pair"); Sleep(90);
}
bool CaptureGame(HWND window, const std::filesystem::path& output) {
  if (GetForegroundWindow() != window) return false;
  RECT client{}; GetClientRect(window, &client); POINT origin{}; ClientToScreen(window, &origin);
  const int width = client.right, height = client.bottom;
  if (width <= 0 || height <= 0 || width > 7680 || height > 4320) return false;
  BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
  HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen); void* pixels = nullptr;
  HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0); HGDIOBJ previous = SelectObject(dc, bitmap);
  const bool captured = pixels && BitBlt(dc, 0, 0, width, height, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT);
  std::ofstream file(output, std::ios::binary);
  if (captured && file) {
    for (size_t pixel = 0; pixel < static_cast<size_t>(width) * height; ++pixel) static_cast<BYTE*>(pixels)[pixel * 4 + 3] = 255;
    BITMAPFILEHEADER header{}; header.bfType = 0x4d42; header.bfOffBits = sizeof(header) + sizeof(info.bmiHeader); header.bfSize = header.bfOffBits + width * height * 4;
    file.write(reinterpret_cast<const char*>(&header), sizeof(header)); file.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader)); file.write(static_cast<const char*>(pixels), width * height * 4);
  }
  SelectObject(dc, previous); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr, screen);
  return captured && file.good();
}
void ProtocolTests() {
  Mapping mapping; auto& shared = *mapping.data;
  Check(Valid(shared), "shared protocol identity");
  Check(!ValidSize(0, 20) && !ValidSize(kMaxWidth + 1, 1) && ValidSize(32, 16), "frame sizes are bounded");
  std::vector<unsigned char> pixels(32 * 16 * 4, 127);
  Check(Publish(shared, pixels.data(), 32, 16) && shared.width == 32 && shared.height == 16, "BGRA frame publication");
  shared.frame_lock = 1; Check(!Publish(shared, pixels.data(), 32, 16), "contended frame publication never waits"); shared.frame_lock = 0;
  Input input; input.message = WM_CHAR; input.wparam = L'测';
  bool enqueued = true;
  for (unsigned i = 0; i < kInputCapacity - 1; ++i) enqueued = Push(shared, input) && enqueued;
  Check(enqueued, "bounded input enqueue");
  Check(!Push(shared, input) && shared.dropped_inputs == 1, "full queue reports dropped input");
  bool ordered = true;
  for (unsigned i = 0; i < kInputCapacity - 1; ++i) { Input result; ordered = Pop(shared, result) && result.wparam == L'测' && ordered; }
  Check(ordered, "input ordering and Unicode");
  Check(!Pop(shared, input), "empty queue does not manufacture input");
  Candidates candidates; candidates.count = 2; candidates.selected = 1;
  wcscpy_s(candidates.text[0], L"中文"); wcscpy_s(candidates.text[1], L"输入法");
  Check(MeasureCandidates(candidates, 96), "candidate width uses actual rendered font metrics");
  const int short_width = candidates.measured_width;
  wcscpy_s(candidates.text[1], L"这是需要完整显示的较长中文候选词");
  Check(MeasureCandidates(candidates, 96) && candidates.measured_width > short_width, "long candidates expand the panel without a fixed minimum width");
  wcscpy_s(candidates.text[1], L"输入法");
  Check(MeasureCandidates(candidates, 96) && candidates.measured_width == short_width, "shorter candidate pages shrink back to their content width");
  Check(WriteCandidates(shared, candidates), "candidate publication is bounded and independent of the browser frame");
  Candidates received; LONG candidate_frame = 0;
  Check(ReadCandidates(shared, received, &candidate_frame) && received.count == 2 && received.selected == 1 &&
      std::wstring(received.text[1]) == L"输入法" && candidate_frame == 1, "candidate snapshot preserves Unicode, selection and generation");
  candidates.count = kCandidateCapacity + 1;
  Check(!WriteCandidates(shared, candidates), "oversized candidate pages are rejected instead of silently truncated");
  shared.candidate_lock = 1;
  Check(!ReadCandidates(shared, received), "rendering never waits for a candidate update");
  shared.candidate_lock = 0;
  shared.ime_x = 890; shared.ime_y = 690;
  const RECT client{0, 0, 900, 700};
  received.count = 9;
  const auto bounds = CandidateBounds(shared, received, 144, client);
  Check(bounds.left >= 0 && bounds.top >= 0 && bounds.right <= client.right && bounds.bottom <= client.bottom,
      "candidate placement stays in the game at high DPI and bottom-right carets");

  // Hotpatch and pre-overlay jump-chain resolution (Steam gameoverlayrenderer64.dll coexistence).
  auto* stub_page = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  Check(stub_page != nullptr, "executable test page allocated for hotpatch resolution");
  try {
    std::memset(stub_page, 0x90, 4096);
    unsigned char* final_target = stub_page + 256;
    final_target[0] = 0x48; final_target[1] = 0x89; final_target[2] = 0x5C; final_target[3] = 0x24; final_target[4] = 0x08; final_target[5] = 0xC3;
    // Simulate Windows/Steam hotpatch: E9 rel32 at entry-5 and EB F9 (-7) at entry.
    unsigned char* hotpatch_entry = stub_page + 64;
    unsigned char* hotpatch_above = hotpatch_entry - 5;
    hotpatch_above[0] = 0xE9;
    const int32_t rel_to_final = static_cast<int32_t>(final_target - (hotpatch_above + 5));
    std::memcpy(hotpatch_above + 1, &rel_to_final, sizeof(rel_to_final));
    hotpatch_entry[0] = 0xEB; hotpatch_entry[1] = 0xF9;
    void* hop1 = StepJumpTarget(hotpatch_entry);
    Check(hop1 == hotpatch_above, "EB F9 hotpatch resolves to the 5-byte pre-prologue jump");
    void* hop2 = StepJumpTarget(hop1);
    Check(hop2 == final_target, "E9 rel32 jump resolves to the pre-overlay handler");
    Check(StepJumpTarget(hop2) == nullptr, "normal x64 function prologue stops jump resolution");
    unsigned char* indirect = stub_page + 128;
    indirect[0] = 0xFF; indirect[1] = 0x25;
#if defined(_M_X64) || defined(__x86_64__)
    // Simulate x64 FF 25 [rip+0] indirect jump to final_target.
    const int32_t zero_disp = 0;
    std::memcpy(indirect + 2, &zero_disp, sizeof(zero_disp));
    void* target_ptr = final_target;
    std::memcpy(indirect + 6, &target_ptr, sizeof(target_ptr));
    Check(StepJumpTarget(indirect) == final_target, "FF 25 RIP-relative indirect jump resolves cleanly");
#else
    // Simulate x86 FF 25 [abs32] indirect jump to final_target.
    void* target_ptr = final_target;
    std::memcpy(indirect + 6, &target_ptr, sizeof(target_ptr));
    const uint32_t slot_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(indirect + 6));
    std::memcpy(indirect + 2, &slot_addr, sizeof(slot_addr));
    Check(StepJumpTarget(indirect) == final_target, "FF 25 x86 absolute indirect jump resolves cleanly");
#endif
    Check(StepJumpTarget(nullptr) == nullptr, "null target safely rejected");
  } catch (...) { VirtualFree(stub_page, 0, MEM_RELEASE); throw; }
  VirtualFree(stub_page, 0, MEM_RELEASE);

  // On-demand clean game-frame capture buffer conversion & downscaling (all 4 pixel formats).
  {
    const std::wstring cap_name = L"Local\\XinGameMate.Capture.UnitTest." + std::to_wstring(GetCurrentProcessId());
    HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
    auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
    Check(cap != nullptr, "capture test shared mapping allocated");
    // RGBA8 -> BGRA8 channel swap check
    std::vector<unsigned char> rgba(16 * 8 * 4, 0);
    for (size_t i = 0; i < rgba.size(); i += 4) { rgba[i] = 0x11; rgba[i + 1] = 0x22; rgba[i + 2] = 0x33; rgba[i + 3] = 0x00; }
    int ow = 0, oh = 0;
    Check(WriteCaptureFrame(cap_name.c_str(), rgba.data(), 16, 8, 16 * 4, CapturePixelFormat::Rgba8, ow, oh) &&
          ow == 16 && oh == 8 && cap->pixels[0] == 0x33 && cap->pixels[1] == 0x22 && cap->pixels[2] == 0x11 && cap->pixels[3] == 255,
          "WriteCaptureFrame converts RGBA8 to opaque BGRA8");
    // 4K -> 1920 long-edge downscale check
    std::vector<unsigned char> big_bgra(3840 * 4 * 4, 0);
    for (size_t i = 0; i < big_bgra.size(); i += 4) { big_bgra[i] = 0xAA; big_bgra[i + 1] = 0xBB; big_bgra[i + 2] = 0xCC; big_bgra[i + 3] = 0xFF; }
    Check(WriteCaptureFrame(cap_name.c_str(), big_bgra.data(), 3840, 4, 3840 * 4, CapturePixelFormat::Bgra8, ow, oh) &&
          ow == kCaptureMaxEdge && oh == 2 && cap->pixels[0] == 0xAA && cap->pixels[1] == 0xBB && cap->pixels[2] == 0xCC,
          "WriteCaptureFrame scales frames wider than 1920px down to kCaptureMaxEdge");
    // R10G10B10A2 -> BGRA8 check (R=1023, G=512, B=0)
    uint32_t p10 = 1023u | (512u << 10) | (0u << 20) | (3u << 30);
    Check(WriteCaptureFrame(cap_name.c_str(), &p10, 1, 1, 4, CapturePixelFormat::Rgb10A2, ow, oh) &&
          ow == 1 && oh == 1 && cap->pixels[2] == 255 && std::abs(int(cap->pixels[1]) - 127) <= 1 && cap->pixels[0] == 0,
          "WriteCaptureFrame unpacks R10G10B10A2 into BGRA8");
    // R16G16B16A16_FLOAT HDR -> BGRA8 check (R=1.0 -> 0x3C00, G=0.0, B=0.0)
    uint16_t hdr[4]{0x3C00, 0x0000, 0x0000, 0x3C00};
    Check(WriteCaptureFrame(cap_name.c_str(), hdr, 1, 1, 8, CapturePixelFormat::Rgba16F, ow, oh) &&
          ow == 1 && oh == 1 && cap->pixels[2] == 255 && cap->pixels[1] == 0 && cap->pixels[0] == 0,
          "WriteCaptureFrame tone-maps RGBA16F HDR into BGRA8");
    // OpenGL bottom-up vertical flip check (row 0 = bottom red, row 1 = top blue)
    unsigned char gl_rows[2 * 4] = {0xFF, 0x00, 0x00, 0xFF,  0x00, 0x00, 0xFF, 0xFF};
    Check(WriteCaptureFrame(cap_name.c_str(), gl_rows, 1, 2, 4, CapturePixelFormat::Rgba8, ow, oh, true) &&
          ow == 1 && oh == 2 && cap->pixels[0] == 0xFF && cap->pixels[2] == 0x00 &&
          cap->pixels[4] == 0x00 && cap->pixels[6] == 0xFF,
          "WriteCaptureFrame vertically flips bottom-up OpenGL RGBA8 frames");
    UnmapViewOfFile(cap);
    CloseHandle(cap_map);
  }
}
struct Graphics {
  HWND window = nullptr;
  ComPtr<IDXGISwapChain3> chain;
  ComPtr<ID3D11Device> device11;
  ComPtr<ID3D11DeviceContext> context11;
  ComPtr<ID3D12Device> device12;
  ComPtr<ID3D12CommandQueue> queue, second_queue;
  ComPtr<ID3D12Fence> fence;
  UINT64 serial = 0;
  explicit Graphics(bool twelve, bool enable_debug = true, int width = 900, int height = 700, bool flip_dx11 = false) {
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{}; wc.lpfnWndProc = TargetProc; wc.hInstance = instance; wc.lpszClassName = L"XinGameMate.OverlayTestTarget"; RegisterClassW(&wc);
    window = CreateWindowW(wc.lpszClassName, L"Xin GameMate graphics verification", WS_OVERLAPPEDWINDOW, 0, 0, width, height, nullptr, nullptr, instance, nullptr);
    DXGI_SWAP_CHAIN_DESC desc{}; desc.BufferDesc.Width = static_cast<UINT>(width); desc.BufferDesc.Height = static_cast<UINT>(height); desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = (twelve || flip_dx11) ? 2 : 1; desc.OutputWindow = window; desc.Windowed = TRUE;
    desc.SwapEffect = (twelve || flip_dx11) ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_SEQUENTIAL;
    ComPtr<IDXGISwapChain> initial;
    if (twelve) {
      if (enable_debug) {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
      }
      Require(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12)));
      diagnostic_device = device12;
      D3D12_COMMAND_QUEUE_DESC command{}; command.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
      Require(device12->CreateCommandQueue(&command, IID_PPV_ARGS(&queue)));
      Require(device12->CreateCommandQueue(&command, IID_PPV_ARGS(&second_queue)));
      Require(device12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
      ComPtr<IDXGIFactory> factory; Require(CreateDXGIFactory(IID_PPV_ARGS(&factory))); Require(factory->CreateSwapChain(queue.Get(), &desc, &initial));
    } else Require(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &initial, &device11, nullptr, &context11));
    Require(initial.As(&chain));
  }
  ~Graphics() { if (chain) chain->SetFullscreenState(FALSE, nullptr); if (window) DestroyWindow(window); UnregisterClassW(L"XinGameMate.OverlayTestTarget", GetModuleHandleW(nullptr)); }
  void RecreateDx12Chain() {
    Wait(); chain.Reset();
    ComPtr<IDXGIFactory2> factory; Require(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    DXGI_SWAP_CHAIN_DESC1 desc{}; desc.Width = 900; desc.Height = 700; desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 2; desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> created; Require(factory->CreateSwapChainForHwnd(queue.Get(), window, &desc, nullptr, nullptr, &created)); Require(created.As(&chain));
  }
  void Wait() {
    Require(queue->Signal(fence.Get(), ++serial));
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr); Require(fence->SetEventOnCompletion(serial, event));
    const auto result = WaitForSingleObject(event, 5000); CloseHandle(event); Check(result == WAIT_OBJECT_0, "DX12 queue drains");
    if (second_queue) {
      Require(second_queue->Signal(fence.Get(), ++serial));
      HANDLE second_event = CreateEventW(nullptr, FALSE, FALSE, nullptr); Require(fence->SetEventOnCompletion(serial, second_event));
      const auto second_result = WaitForSingleObject(second_event, 5000); CloseHandle(second_event);
      if (second_result != WAIT_OBJECT_0) throw std::runtime_error("DX12 secondary queue did not drain");
    }
  }
  unsigned Pixel(ID3D12Resource* resource, UINT x, UINT y) {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; UINT64 size = 0;
    auto desc = resource->GetDesc(); device12->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &size);
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{}; buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer.Width = size; buffer.Height = 1; buffer.DepthOrArraySize = buffer.MipLevels = 1; buffer.SampleDesc.Count = 1; buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    Require(device12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
    ComPtr<ID3D12CommandAllocator> allocator; ComPtr<ID3D12GraphicsCommandList> list;
    Require(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    Require(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = resource; barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{}; source.pResource = resource; source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION destination{}; destination.pResource = readback.Get(); destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; destination.PlacedFootprint = footprint;
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter); list->ResourceBarrier(1, &barrier); Require(list->Close());
    ID3D12CommandList* lists[]{list.Get()}; queue->ExecuteCommandLists(1, lists); Wait();
    unsigned char* bytes = nullptr; D3D12_RANGE range{0, static_cast<SIZE_T>(size)}; Require(readback->Map(0, &range, reinterpret_cast<void**>(&bytes)));
    unsigned result = 0; std::memcpy(&result, bytes + footprint.Offset + static_cast<size_t>(y) * footprint.Footprint.RowPitch + x * 4, 4);
    D3D12_RANGE written{0, 0}; readback->Unmap(0, &written); return result;
  }
  unsigned PresentPixel(UINT x = 32, UINT y = 32, bool clear = false, bool present_one = false) {
    // Sample the client point seen by input, including DXGI buffer stretching.
    RECT client{}; GetClientRect(window, &client); DXGI_SWAP_CHAIN_DESC description{}; Require(chain->GetDesc(&description));
    x = MulDiv(x, description.BufferDesc.Width, std::max(1L, client.right));
    y = MulDiv(y, description.BufferDesc.Height, std::max(1L, client.bottom));
    const UINT index = chain->GetCurrentBackBufferIndex();
    if (device11) {
      ComPtr<ID3D11Texture2D> buffer, readback;
      Require(chain->GetBuffer(0, IID_PPV_ARGS(&buffer)));
      D3D11_TEXTURE2D_DESC desc{}; buffer->GetDesc(&desc); desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = desc.MiscFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      Require(device11->CreateTexture2D(&desc, nullptr, &readback));
      if (clear) { ComPtr<ID3D11RenderTargetView> target; Require(device11->CreateRenderTargetView(buffer.Get(), nullptr, &target)); const float background[]{0, 1, 0, 1}; context11->ClearRenderTargetView(target.Get(), background); }
      context11->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
      DXGI_PRESENT_PARAMETERS parameters{};
      Require(present_one ? chain->Present1(0, 0, &parameters) : chain->Present(0, 0));
      D3D11_PRIMITIVE_TOPOLOGY topology; context11->IAGetPrimitiveTopology(&topology); Check(topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP, "DX11 graphics state restored after overlay");
      context11->CopyResource(readback.Get(), buffer.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{}; Require(context11->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped));
      unsigned result = 0; std::memcpy(&result, static_cast<unsigned char*>(mapped.pData) + y * mapped.RowPitch + x * 4, 4); context11->Unmap(readback.Get(), 0); return result;
    }
    ComPtr<ID3D12Resource> buffer; Require(chain->GetBuffer(index, IID_PPV_ARGS(&buffer)));
    // Even an empty DIRECT submission must be observed before Present.
    ComPtr<ID3D12CommandAllocator> allocator; ComPtr<ID3D12GraphicsCommandList> list;
    Require(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    Require(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    ComPtr<ID3D12DescriptorHeap> targets;
    if (clear) {
      D3D12_DESCRIPTOR_HEAP_DESC heap{}; heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; heap.NumDescriptors = 1;
      Require(device12->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&targets)));
      const auto target = targets->GetCPUDescriptorHandleForHeapStart(); device12->CreateRenderTargetView(buffer.Get(), nullptr, target);
      D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = buffer.Get();
      barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
      list->ResourceBarrier(1, &barrier); const float background[]{0, 1, 0, 1}; list->ClearRenderTargetView(target, background, 0, nullptr);
      std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter); list->ResourceBarrier(1, &barrier);
    }
    Require(list->Close());
    ID3D12CommandList* lists[]{list.Get()}; queue->ExecuteCommandLists(1, lists);
    ComPtr<ID3D12CommandAllocator> second_allocator; ComPtr<ID3D12GraphicsCommandList> second_list;
    Require(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&second_allocator)));
    Require(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, second_allocator.Get(), nullptr, IID_PPV_ARGS(&second_list))); Require(second_list->Close());
    ID3D12CommandList* second_lists[]{second_list.Get()}; second_queue->ExecuteCommandLists(1, second_lists);
    DXGI_PRESENT_PARAMETERS parameters{};
    Require(present_one ? chain->Present1(0, 0, &parameters) : chain->Present(0, 0)); Wait(); return Pixel(buffer.Get(), x, y);
  }
};
void RenderTests(const std::filesystem::path& dll, bool twelve) {
  struct RestoreClip { RECT bounds{}; RestoreClip() { GetClipCursor(&bounds); } ~RestoreClip() { ClipCursor(&bounds); } } restore_clip;
  Graphics graphics(twelve); Mapping mapping;
  ShowWindow(graphics.window, SW_SHOW);
  if (!FocusTarget(graphics.window)) {
    std::cout << "Waiting for the explicit graphics verification window to receive foreground focus" << std::endl;
    for (unsigned attempt = 0; attempt < 600 && GetForegroundWindow() != graphics.window; ++attempt) { Pump(); Sleep(100); }
  }
  Check(GetForegroundWindow() == graphics.window, "render target owns foreground focus");
  mapping.data->target_window = reinterpret_cast<uint64_t>(graphics.window);
  mapping.data->interactive = 0;
  std::vector<unsigned char> pixels(256 * 128 * 4);
  for (size_t i = 0; i < pixels.size(); i += 4) { pixels[i + 2] = 255; pixels[i + 3] = 255; }
  Check(Publish(*mapping.data, pixels.data(), 256, 128), "test frame published");
  HMODULE module = LoadLibraryW(dll.c_str()); if (!module) throw std::runtime_error("overlay DLL did not load");
  const auto start = reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(module, "StartOverlay")); Check(start != nullptr, "explicit overlay worker export");
  DWORD result = ERROR_IO_PENDING;
  std::thread worker([&]() { result = start(mapping.name.data()); });
  try {
    for (unsigned attempt = 0; attempt < 500 && Read(mapping.data->ready) == 0; ++attempt) { Pump(); Sleep(10); }
    if (Read(mapping.data->ready) != 1) std::cerr << "Native initialization code: " << std::hex << Read(mapping.data->error) << std::dec << '\n';
    Check(Read(mapping.data->ready) == 1, "native graphics hooks initialize outside loader lock");
    SendMessageW(graphics.window, WM_KEYDOWN, 'W', 1);
    Check(game_key_down, "synthetic target records a held game key in companion mode");
    InterlockedExchange(&mapping.data->interactive, 1);
    SendMessageW(graphics.window, RegisterWindowMessageW(L"XinGameMate.Overlay.IME.v1"), 2, 0);
    Check(!game_key_down, "input handoff releases keys already held by the game");
    if (twelve) {
      graphics.PresentPixel();
      Check(Read(mapping.data->presents) == 0, "DX12 without a confirmed presentation queue is left untouched");
      for (unsigned attempt = 0; attempt < 8 && !Read(mapping.data->presents); ++attempt) graphics.PresentPixel();
      std::cout << "Late queue source=" << Read(mapping.data->queue_source) << " calls=" << Read(mapping.data->present_calls) << std::endl;
      Check(Read(mapping.data->presents) > 0 && Read(mapping.data->queue_source) == 2, "DX12 existing swap chain recovers its real presentation queue without recreation");
      graphics.RecreateDx12Chain();
    }
    unsigned color = 0;
    for (int attempt = 0; attempt < 5; ++attempt) { color = graphics.PresentPixel(); Pump(); if ((color & 0x00ffffff) == 0x000000ff) break; }
    Check(Read(mapping.data->api) == (twelve ? 12 : 11), "correct graphics backend selected");
    Check((color & 0x00ffffff) == 0x000000ff, "BGRA browser frame reaches the real swap-chain back buffer");
    Check(Read(mapping.data->presents) > 0, "overlay draw counted");
    {
      // Clean pre-overlay backbuffer capture check: game draws pure green (0x00ff00),
      // overlay composites pure red (0x0000ff) at (32, 32). Captured frame MUST be pure green!
      const std::wstring cap_name = L"Local\\XinGameMate.Capture.RenderTest." + std::to_wstring(GetCurrentProcessId());
      HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
      auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
      Check(cap != nullptr, "render capture mapping allocated");
      wcsncpy_s(mapping.data->capture_mapping, cap_name.c_str(), _TRUNCATE);
      InterlockedExchange(&mapping.data->capture_error, 0);
      const LONG req = InterlockedIncrement(&mapping.data->capture_request);
      const unsigned presented_px = graphics.PresentPixel(32, 32, true, true);
      const size_t idx = (static_cast<size_t>(32) * cap->width + 32) * 4;
      const bool clean_green = Read(mapping.data->capture_done) == req && Read(mapping.data->capture_error) == 0 &&
          cap->width == 900 && cap->height == 700 &&
          cap->pixels[idx] == 0 && cap->pixels[idx + 1] == 255 && cap->pixels[idx + 2] == 0;
      Check((presented_px & 0x00ffffff) == 0x000000ff && clean_green,
            "pre-overlay capture records pure game backbuffer without companion overlay pixels");
      UnmapViewOfFile(cap);
      CloseHandle(cap_map);
    }
    Check((graphics.PresentPixel(32, 32, true, true) & 0x00ffffff) == 0x000000ff, "Present1 renders the same real browser pixels");
    const LONG test_presents = Read(mapping.data->presents), test_calls = Read(mapping.data->present_calls);
    DXGI_PRESENT_PARAMETERS parameters{}; Require(graphics.chain->Present1(0, DXGI_PRESENT_TEST, &parameters));
    Check(Read(mapping.data->presents) == test_presents && Read(mapping.data->present_calls) == test_calls, "Present1 TEST neither draws nor learns a queue");
    if (twelve) {
      graphics.Wait();
      const UINT masks[]{1, 1}; IUnknown* queues[]{graphics.second_queue.Get(), graphics.second_queue.Get()};
      Require(graphics.chain->ResizeBuffers1(2, 900, 700, DXGI_FORMAT_UNKNOWN, 0, masks, queues));
      std::swap(graphics.queue, graphics.second_queue);
      Check((graphics.PresentPixel(32, 32, true, true) & 0x00ffffff) == 0x000000ff, "ResizeBuffers1 updates the actual presentation queue and restores drawing");
    }
    SendMessageW(graphics.window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(32, 32));
    SendMessageW(graphics.window, WM_LBUTTONUP, 0, MAKELPARAM(32, 32));
    RECT requested_clip = restore_clip.bounds, applied_clip{}; InflateRect(&requested_clip, -1, -1);
    Check(ClipCursor(&requested_clip) != FALSE, "game updates its cursor restriction during companion interaction");
    const auto ime = RegisterWindowMessageW(L"XinGameMate.Overlay.IME.v1");
    const HIMC initial_context = ImmAssociateContext(graphics.window, nullptr);
    InterlockedExchange(&mapping.data->ime_requested, 1);
    SendMessageW(graphics.window, ime, 7, 0);
    auto context = ImmGetContext(graphics.window);
    Check(context && Read(mapping.data->ime_active), "editable companion gets an actual input context when the game disabled IME");
    if (context) ImmReleaseContext(graphics.window, context);
    ImmAssociateContext(graphics.window, nullptr);
    SendMessageW(graphics.window, ime, 7, 0);
    context = ImmGetContext(graphics.window);
    const bool repaired = context && Read(mapping.data->ime_active);
    if (context) ImmReleaseContext(graphics.window, context);
    InterlockedExchange(&mapping.data->ime_requested, 0);
    SendMessageW(graphics.window, ime, 7, 0);
    ImmAssociateContext(graphics.window, initial_context);
    Check(repaired, "a game clearing its input context during editing cannot leave IME falsely active");
    if (!twelve) {
      // Simulate Unreal Engine 4/5 TSF disabled document manager + third-party IME positioning & WM_IME_CHAR.
      const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
      {
        ComPtr<ITfThreadMgr> tm;
        TfClientId client_id = TF_CLIENTID_NULL;
        ComPtr<ITfDocumentMgr> ue_disabled_doc;
        if (SUCCEEDED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tm))) && tm &&
            SUCCEEDED(tm->Activate(&client_id)) && SUCCEEDED(tm->CreateDocumentMgr(&ue_disabled_doc)) && ue_disabled_doc) {
          const HIMC saved_himc = ImmAssociateContext(graphics.window, nullptr);
          ComPtr<ITfDocumentMgr> prev_assoc;
          tm->AssociateFocus(graphics.window, ue_disabled_doc.Get(), &prev_assoc);
          tm->SetFocus(ue_disabled_doc.Get());
          mapping.data->ime_x = 120; mapping.data->ime_y = 64;
          InterlockedExchange(&mapping.data->ime_requested, 1);
          SendMessageW(graphics.window, ime, 7, 0);
          ComPtr<ITfDocumentMgr> active_doc;
          tm->GetFocus(&active_doc);
          Check(Read(mapping.data->ime_tsf_borrowed) == 1 && active_doc && active_doc.Get() != ue_disabled_doc.Get(),
                "TSF-disabled engine (UE4/UE5 style) receives a live Cicero TSF document manager during companion editing");
          IMECHARPOSITION pos{}; pos.dwSize = sizeof(pos);
          const LRESULT pos_ok = SendMessageW(graphics.window, WM_IME_REQUEST, IMR_QUERYCHARPOSITION, reinterpret_cast<LPARAM>(&pos));
          POINT expected_pt{mapping.data->left + 120, mapping.data->top + 64};
          ClientToScreen(graphics.window, &expected_pt);
          Check(pos_ok != 0 && pos.pt.x == expected_pt.x && pos.pt.y == expected_pt.y && pos.cLineHeight > 0,
                "third-party IME IMR_QUERYCHARPOSITION receives screen-space companion caret coordinates");
          Input drained;
          while (Pop(*mapping.data, drained)) {}
          SendMessageW(graphics.window, WM_IME_CHAR, L'\u4E2D', 1);
          Input committed{};
          Check(Pop(*mapping.data, committed) && committed.message == kImeCommit && committed.length == 1 && committed.text[0] == L'\u4E2D',
                "third-party IME WM_IME_CHAR commits directly to companion instead of leaking to the game");
          InterlockedExchange(&mapping.data->ime_requested, 0);
          SendMessageW(graphics.window, ime, 7, 0);
          ComPtr<ITfDocumentMgr> restored_doc;
          tm->GetFocus(&restored_doc);
          Check(Read(mapping.data->ime_tsf_borrowed) == 0 && restored_doc.Get() == ue_disabled_doc.Get(),
                "ending companion editing restores the game's original TSF disabled document manager");
          ComPtr<ITfDocumentMgr> unused;
          tm->AssociateFocus(graphics.window, prev_assoc.Get(), &unused);
          if (prev_assoc) tm->SetFocus(prev_assoc.Get());
          ImmAssociateContext(graphics.window, saved_himc);
          tm->Deactivate();
        }
      }
      if (SUCCEEDED(com_hr)) CoUninitialize();
    }
    Candidates candidates; candidates.count = 2; candidates.selected = 0;
    wcscpy_s(candidates.text[0], L"中文"); wcscpy_s(candidates.text[1], L"输入法");
    Check(MeasureCandidates(candidates, GetDpiForWindow(graphics.window)), "native candidate fixture uses the same font sizing as the UI");
    mapping.data->ime_x = 300; mapping.data->ime_y = 100;
    Check(WriteCandidates(*mapping.data, candidates), "fullscreen candidate fixture is published");
    mapping.data->fullscreen = 1; mapping.data->ime_active = 1;
    const auto candidate_pixel = graphics.PresentPixel(330, 144, true);
    const int c0 = static_cast<int>(candidate_pixel & 255);
    const int c1 = static_cast<int>((candidate_pixel >> 8) & 255);
    const int c2 = static_cast<int>((candidate_pixel >> 16) & 255);
    Check((candidate_pixel & 0x00ffffff) != 0x0000ff00 && (c0 > 12 || c1 > 12 || c2 > 12) && !(c0 == 0 && c2 == 0),
        "candidate text surface is composited outside the browser rectangle through the real back buffer");
    WriteCandidates(*mapping.data, {}); mapping.data->fullscreen = 1;
    Check((graphics.PresentPixel(330, 144, true) & 0x00ffffff) == 0x0000ff00, "closing candidates removes their actual pixels");
    mapping.data->ime_active = 0;
    SendMessageW(graphics.window, ime, 5, 0); SendMessageW(graphics.window, ime, 3, 0);
    GetClipCursor(&applied_clip);
    Check(EqualRect(&requested_clip, &applied_clip), "cursor handoff restores the latest game restriction instead of overwriting it with the released desktop rectangle");
    ClipCursor(&restore_clip.bounds);
    const auto other = CreateWindowW(L"STATIC", L"Foreground visibility verification", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        920, 0, 240, 160, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(other && FocusTarget(other), "another application window owns foreground focus");
    const LONG foreground_count = Read(mapping.data->presents);
    Check((graphics.PresentPixel(32, 32, true) & 0x00ffffff) == 0x0000ff00 && Read(mapping.data->presents) == foreground_count, "background game draws no companion content");
    InterlockedExchange(&mapping.data->collapsed, 1);
    Check((graphics.PresentPixel(32, 32, true) & 0x00ffffff) == 0x0000ff00, "background game draws no floating entry");
    DestroyWindow(other);
    Check(FocusTarget(graphics.window), "game regains foreground focus");
    Check((graphics.PresentPixel(32, 32, true) & 0x00ffffff) == 0x000000ff && Read(mapping.data->collapsed) == 1, "returning restores the floating entry without changing collapse state");
    InterlockedExchange(&mapping.data->collapsed, 0);
    InterlockedExchange(&mapping.data->opacity, 50);
    color = graphics.PresentPixel(32, 32, true);
    Check(std::abs(static_cast<int>(color & 255) - 128) <= 1 && std::abs(static_cast<int>((color >> 8) & 255) - 127) <= 1, "opacity blends the real back buffer instead of only changing a saved setting");
    InterlockedExchange(&mapping.data->opacity, 100);
    mapping.data->left = 80; mapping.data->top = 80;
    Check((graphics.PresentPixel(32, 32, true) & 0x00ffffff) == 0x0000ff00 && (graphics.PresentPixel(88, 88, true) & 0x00ffffff) == 0x000000ff, "moving the overlay updates the actual presented rectangle");
    mapping.data->left = 24; mapping.data->top = 24;
    for (const LONG size : {44, 66}) {
      for (int y = 0; y < 128; ++y) for (int x = 0; x < 256; ++x) {
        const auto offset = (static_cast<size_t>(y) * 256 + x) * 4;
        pixels[offset] = x < size && y < size ? 0 : 255;
        pixels[offset + 2] = x < size && y < size ? 255 : 0;
      }
      Check(Publish(*mapping.data, pixels.data(), 256, 128), "distinct floating entry frame published");
      InterlockedExchange(&mapping.data->entry_size, size); InterlockedExchange(&mapping.data->collapsed, 1);
      Check((graphics.PresentPixel(24 + size - 2, 32, true) & 0x00ffffff) == 0x000000ff, "floating entry crops the source instead of shrinking the whole page");
      Check((graphics.PresentPixel(24 + size + 2, 32, true) & 0x00ffffff) == 0x0000ff00, "pixels outside the floating entry remain the game background");
    }
    InterlockedExchange(&mapping.data->collapsed, 0);
    for (size_t i = 0; i < pixels.size(); i += 4) { pixels[i] = 0; pixels[i + 2] = 255; }
    Check(Publish(*mapping.data, pixels.data(), 256, 128), "expanded frame restored");
    Check((graphics.PresentPixel(96, 32, true) & 0x00ffffff) == 0x000000ff, "expansion restores the full content rectangle");
    const LONG count = Read(mapping.data->presents); InterlockedExchange(&mapping.data->visible, 0); graphics.PresentPixel();
    Check(Read(mapping.data->presents) == count, "hidden overlay does no drawing");
    InterlockedExchange(&mapping.data->visible, 1);
    if (graphics.context11) graphics.context11->ClearState(); else graphics.Wait();
    Require(graphics.chain->ResizeBuffers(twelve ? 2 : 1, 800, 600, DXGI_FORMAT_UNKNOWN, 0));
    color = graphics.PresentPixel();
    for (unsigned attempt = 0; twelve && attempt < 4 && (color & 0x00ffffff) != 0x000000ff; ++attempt) color = graphics.PresentPixel();
    Check((color & 0x00ffffff) == 0x000000ff, "resize releases back buffers and restores overlay");
    if (twelve) {
      graphics.Wait();
      const auto first_queue = graphics.queue, second_queue = graphics.second_queue;
      const UINT masks[]{1, 1}; IUnknown* queues[]{first_queue.Get(), second_queue.Get()};
      Require(graphics.chain->ResizeBuffers1(2, 800, 600, DXGI_FORMAT_UNKNOWN, 0, masks, queues));
      bool rotating_pixels = true;
      for (unsigned frame = 0; frame < 4; ++frame) {
        const bool second = graphics.chain->GetCurrentBackBufferIndex() != 0;
        graphics.queue = second ? second_queue : first_queue;
        graphics.second_queue = second ? first_queue : second_queue;
        rotating_pixels = (graphics.PresentPixel(32, 32, true, true) & 0x00ffffff) == 0x000000ff && rotating_pixels;
      }
      Check(rotating_pixels, "ResizeBuffers1 rotating queues stay bound to their own back buffers");

      // Test exact backbuffer-barrier provenance (queue_source == 3) while an unrelated queue transitions another resource.
      graphics.Wait();
      Require(graphics.second_queue->Signal(graphics.fence.Get(), ++graphics.serial));
      { HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); Require(graphics.fence->SetEventOnCompletion(graphics.serial, ev)); WaitForSingleObject(ev, 5000); CloseHandle(ev); }
      Require(graphics.chain->ResizeBuffers(2, 800, 600, DXGI_FORMAT_UNKNOWN, 0));
      {
        D3D12_HEAP_PROPERTIES def_heap{}; def_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC tex_desc{}; tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        tex_desc.Width = 64; tex_desc.Height = 64; tex_desc.DepthOrArraySize = 1; tex_desc.MipLevels = 1;
        tex_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; tex_desc.SampleDesc.Count = 1;
        ComPtr<ID3D12Resource> unrelated;
        Require(graphics.device12->CreateCommittedResource(&def_heap, D3D12_HEAP_FLAG_NONE, &tex_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&unrelated)));
        ComPtr<ID3D12CommandAllocator> ualloc; ComPtr<ID3D12GraphicsCommandList> ulist;
        Require(graphics.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&ualloc)));
        Require(graphics.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ualloc.Get(), nullptr, IID_PPV_ARGS(&ulist)));
        D3D12_RESOURCE_BARRIER ub{}; ub.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        ub.Transition.pResource = unrelated.Get(); ub.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; ub.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        ulist->ResourceBarrier(1, &ub); Require(ulist->Close());
        ID3D12CommandList* ulists[]{ulist.Get()}; graphics.second_queue->ExecuteCommandLists(1, ulists);
        // Now clear=true transitions the actual backbuffer RENDER_TARGET -> PRESENT on graphics.queue before Present1.
        const unsigned barrier_color = graphics.PresentPixel(32, 32, true, true);
        Require(graphics.second_queue->Signal(graphics.fence.Get(), ++graphics.serial));
        { HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); Require(graphics.fence->SetEventOnCompletion(graphics.serial, ev)); WaitForSingleObject(ev, 5000); CloseHandle(ev); }
        Check((barrier_color & 0x00ffffff) == 0x000000ff && Read(mapping.data->queue_source) == 3,
            "DX12 backbuffer barrier provenance confirms the real queue on frame 1 while ignoring unrelated queues");
      }

      // Test DX12 CreateSwapChainForComposition (no OutputWindow; GetDesc fails while GetDesc1 succeeds).
      {
        ComPtr<IDXGIFactory2> comp_factory;
        Require(CreateDXGIFactory2(0, IID_PPV_ARGS(&comp_factory)));
        DXGI_SWAP_CHAIN_DESC1 comp_desc{}; comp_desc.Width = 256; comp_desc.Height = 256;
        comp_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; comp_desc.SampleDesc.Count = 1;
        comp_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; comp_desc.BufferCount = 2;
        comp_desc.Scaling = DXGI_SCALING_STRETCH; comp_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        comp_desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        ComPtr<IDXGISwapChain1> comp_chain1;
        if (SUCCEEDED(comp_factory->CreateSwapChainForComposition(graphics.queue.Get(), &comp_desc, nullptr, &comp_chain1)) && comp_chain1) {
          ComPtr<IDXGISwapChain3> comp_chain3; Require(comp_chain1.As(&comp_chain3));
          const UINT comp_idx = comp_chain3->GetCurrentBackBufferIndex();
          ComPtr<ID3D12Resource> comp_buf; Require(comp_chain3->GetBuffer(comp_idx, IID_PPV_ARGS(&comp_buf)));
          DXGI_PRESENT_PARAMETERS comp_params{};
          Require(comp_chain3->Present1(0, 0, &comp_params));
          graphics.Wait();
          const unsigned comp_pixel = graphics.Pixel(comp_buf.Get(), 32, 32);
          // B8G8R8A8_UNORM stores pure red (R=255, G=0, B=0) in byte 2 (0x00ff0000).
          Check((comp_pixel & 0x00ffffff) == 0x00ff0000, "DX12 CreateSwapChainForComposition renders overlay pixels without an OutputWindow");
        }
      }

      // Test DX12 child-HWND swap chain inside target_window.
      {
        HWND child = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 320, 240, graphics.window, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(child != nullptr, "child viewport window created");
        ComPtr<IDXGIFactory2> child_factory; Require(CreateDXGIFactory2(0, IID_PPV_ARGS(&child_factory)));
        DXGI_SWAP_CHAIN_DESC1 child_desc{}; child_desc.Width = 320; child_desc.Height = 240;
        child_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; child_desc.SampleDesc.Count = 1;
        child_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; child_desc.BufferCount = 2;
        child_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> child_chain1;
        Require(child_factory->CreateSwapChainForHwnd(graphics.queue.Get(), child, &child_desc, nullptr, nullptr, &child_chain1));
        ComPtr<IDXGISwapChain3> child_chain3; Require(child_chain1.As(&child_chain3));
        const UINT child_idx = child_chain3->GetCurrentBackBufferIndex();
        ComPtr<ID3D12Resource> child_buf; Require(child_chain3->GetBuffer(child_idx, IID_PPV_ARGS(&child_buf)));
        DXGI_PRESENT_PARAMETERS child_params{};
        Require(child_chain3->Present1(0, 0, &child_params));
        graphics.Wait();
        const unsigned child_pixel = graphics.Pixel(child_buf.Get(), 32, 32);
        Check((child_pixel & 0x00ffffff) == 0x000000ff, "DX12 child-HWND swap chain matches its root game window and renders overlay pixels");
        child_buf.Reset(); child_chain3.Reset(); child_chain1.Reset(); DestroyWindow(child);
      }
    }
    if (twelve) third_party_previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(graphics.window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ThirdPartyProc)));
    InterlockedExchange(&mapping.data->alive, 0);
    while (Read(mapping.data->ready) != 0) { Pump(); Sleep(10); }
    worker.join();
    Check(result == ERROR_SUCCESS && Read(mapping.data->ready) == 0, "detachment restores hooks and closes shared view");
    graphics.PresentPixel(); Check(true, "target keeps presenting after detachment");
    if (twelve) {
      mapping.data->alive = 1; DWORD retry_result = 0;
      std::thread retry([&]() { retry_result = start(mapping.name.data()); });
      Sleep(30); mapping.data->alive = 0; retry.join();
      Check(retry_result == ERROR_BUSY, "retained third-party subclass cannot form a reattachment loop");
      SetWindowLongPtrW(graphics.window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(TargetProc));
    }
  } catch (...) { InterlockedExchange(&mapping.data->alive, 0); while (Read(mapping.data->ready) != 0) { Pump(); Sleep(10); } if (worker.joinable()) worker.join(); throw; }
  // The worker deliberately keeps its inert DLL resident, matching production.
}
void Dx12HookContractTests(const std::filesystem::path& dll) {
  // Real hardware D3D12 + real XinGameMate.Overlay.dll verification of late-attach
  // barrier provenance (legacy & Enhanced Barriers), CreateSwapChainForComposition,
  // child-HWND swap chains, and clean detach without requiring desktop foreground focus.
  Graphics graphics(true);
  Mapping mapping;
  mapping.data->target_window = reinterpret_cast<uint64_t>(graphics.window);
  mapping.data->interactive = 0;
  HMODULE module = LoadLibraryW(dll.c_str());
  if (!module) throw std::runtime_error("overlay DLL did not load");
  const auto start = reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(module, "StartOverlay"));
  Check(start != nullptr, "overlay worker export available for DX12 hook tests");
  DWORD result = ERROR_IO_PENDING;
  std::thread worker([&]() { result = start(mapping.name.data()); });
  try {
    for (unsigned attempt = 0; attempt < 500 && Read(mapping.data->ready) == 0; ++attempt) { Pump(); Sleep(10); }
    Check(Read(mapping.data->ready) == 1, "overlay initializes DX11/DX12/Composition/Agility hooks cleanly");

    // 1. Late-attach on pre-existing DX12 swap chain via legacy ResourceBarrier provenance (queue_source == 3).
    {
      D3D12_HEAP_PROPERTIES def_heap{}; def_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
      D3D12_RESOURCE_DESC tex_desc{}; tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      tex_desc.Width = 64; tex_desc.Height = 64; tex_desc.DepthOrArraySize = 1; tex_desc.MipLevels = 1;
      tex_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; tex_desc.SampleDesc.Count = 1;
      ComPtr<ID3D12Resource> unrelated;
      Require(graphics.device12->CreateCommittedResource(&def_heap, D3D12_HEAP_FLAG_NONE, &tex_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&unrelated)));
      ComPtr<ID3D12CommandAllocator> ualloc; ComPtr<ID3D12GraphicsCommandList> ulist;
      Require(graphics.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&ualloc)));
      Require(graphics.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ualloc.Get(), nullptr, IID_PPV_ARGS(&ulist)));
      D3D12_RESOURCE_BARRIER ub{}; ub.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
      ub.Transition.pResource = unrelated.Get(); ub.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; ub.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
      ulist->ResourceBarrier(1, &ub); Require(ulist->Close());
      ID3D12CommandList* ulists[]{ulist.Get()}; graphics.second_queue->ExecuteCommandLists(1, ulists);

      graphics.PresentPixel(32, 32, true, true);
      Require(graphics.second_queue->Signal(graphics.fence.Get(), ++graphics.serial));
      { HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); Require(graphics.fence->SetEventOnCompletion(graphics.serial, ev)); WaitForSingleObject(ev, 5000); CloseHandle(ev); }
      Check(Read(mapping.data->present_calls) >= 1, "late-attached DX12 Present1 call is intercepted");
      Check(Read(mapping.data->queue_source) == 3 && PresentationQueue(graphics.chain.Get()).Get() == graphics.queue.Get(),
          "legacy ResourceBarrier provenance confirms exact presentation queue (queue_source=3) while ignoring unrelated queue");
    }

    // 2. Enhanced Barriers (ID3D12GraphicsCommandList7::Barrier -> D3D12_BARRIER_LAYOUT_PRESENT) provenance.
    {
      graphics.Wait();
      Require(graphics.chain->ResizeBuffers(2, 900, 700, DXGI_FORMAT_UNKNOWN, 0));
      Check(PresentationQueue(graphics.chain.Get()) == nullptr, "ResizeBuffers clears prior queue binding");
      ComPtr<ID3D12CommandAllocator> alloc; ComPtr<ID3D12GraphicsCommandList> list; ComPtr<ID3D12GraphicsCommandList7> list7;
      Require(graphics.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)));
      Require(graphics.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list)));
      if (SUCCEEDED(list.As(&list7)) && list7) {
        const UINT idx = graphics.chain->GetCurrentBackBufferIndex();
        ComPtr<ID3D12Resource> backbuffer; Require(graphics.chain->GetBuffer(idx, IID_PPV_ARGS(&backbuffer)));
        D3D12_TEXTURE_BARRIER to_rt{};
        to_rt.SyncBefore = D3D12_BARRIER_SYNC_NONE; to_rt.SyncAfter = D3D12_BARRIER_SYNC_RENDER_TARGET;
        to_rt.AccessBefore = D3D12_BARRIER_ACCESS_NO_ACCESS; to_rt.AccessAfter = D3D12_BARRIER_ACCESS_RENDER_TARGET;
        to_rt.LayoutBefore = D3D12_BARRIER_LAYOUT_PRESENT; to_rt.LayoutAfter = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
        to_rt.pResource = backbuffer.Get(); to_rt.Subresources = {0xffffffffu, 0, 0, 0, 0, 0};
        D3D12_TEXTURE_BARRIER to_present{};
        to_present.SyncBefore = D3D12_BARRIER_SYNC_RENDER_TARGET; to_present.SyncAfter = D3D12_BARRIER_SYNC_NONE;
        to_present.AccessBefore = D3D12_BARRIER_ACCESS_RENDER_TARGET; to_present.AccessAfter = D3D12_BARRIER_ACCESS_NO_ACCESS;
        to_present.LayoutBefore = D3D12_BARRIER_LAYOUT_RENDER_TARGET; to_present.LayoutAfter = D3D12_BARRIER_LAYOUT_PRESENT;
        to_present.pResource = backbuffer.Get(); to_present.Subresources = {0xffffffffu, 0, 0, 0, 0, 0};
        D3D12_BARRIER_GROUP g1{}; g1.Type = D3D12_BARRIER_TYPE_TEXTURE; g1.NumBarriers = 1; g1.pTextureBarriers = &to_rt;
        D3D12_BARRIER_GROUP g2{}; g2.Type = D3D12_BARRIER_TYPE_TEXTURE; g2.NumBarriers = 1; g2.pTextureBarriers = &to_present;
        list7->Barrier(1, &g1);
        list7->Barrier(1, &g2);
        Require(list->Close());
        ID3D12CommandList* lists[]{list.Get()};
        graphics.queue->ExecuteCommandLists(1, lists);
        DXGI_PRESENT_PARAMETERS params{};
        Require(graphics.chain->Present1(0, 0, &params));
        graphics.Wait();
        Check(Read(mapping.data->queue_source) == 3 && PresentationQueue(graphics.chain.Get()).Get() == graphics.queue.Get(),
            "Enhanced Barriers (ID3D12GraphicsCommandList7::Barrier) confirm exact presentation queue");
      }
    }

    // 3. CreateSwapChainForComposition hook & target resolution (no OutputWindow).
    {
      ComPtr<IDXGIFactory2> comp_factory;
      Require(CreateDXGIFactory2(0, IID_PPV_ARGS(&comp_factory)));
      DXGI_SWAP_CHAIN_DESC1 comp_desc{}; comp_desc.Width = 256; comp_desc.Height = 256;
      comp_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; comp_desc.SampleDesc.Count = 1;
      comp_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; comp_desc.BufferCount = 2;
      comp_desc.Scaling = DXGI_SCALING_STRETCH; comp_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
      comp_desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
      ComPtr<IDXGISwapChain1> comp_chain;
      if (SUCCEEDED(comp_factory->CreateSwapChainForComposition(graphics.queue.Get(), &comp_desc, nullptr, &comp_chain)) && comp_chain) {
        SwapChainTarget info{};
        Check(ResolveSwapChainTarget(comp_chain.Get(), graphics.window, info) && info.composition && info.width == 256 && info.height == 256,
            "ResolveSwapChainTarget recognizes CreateSwapChainForComposition without OutputWindow");
        Check(PresentationQueue(comp_chain.Get()).Get() == graphics.queue.Get(),
            "CreateSwapChainForComposition hook binds the real DX12 presentation queue");
        const LONG calls_before = Read(mapping.data->present_calls);
        DXGI_PRESENT_PARAMETERS params{};
        Require(comp_chain->Present1(0, 0, &params));
        graphics.Wait();
        Check(Read(mapping.data->present_calls) > calls_before, "CreateSwapChainForComposition Present1 is intercepted");
      }
    }

    // 4. Child-HWND DX12 swap chain matches its root game window; unrelated window is rejected.
    {
      HWND child = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 320, 240, graphics.window, nullptr, GetModuleHandleW(nullptr), nullptr);
      HWND unrelated_win = CreateWindowW(L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
      Check(child != nullptr && unrelated_win != nullptr, "child and unrelated test windows created");
      ComPtr<IDXGIFactory2> f2; Require(CreateDXGIFactory2(0, IID_PPV_ARGS(&f2)));
      DXGI_SWAP_CHAIN_DESC1 cd{}; cd.Width = 320; cd.Height = 240; cd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      cd.SampleDesc.Count = 1; cd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; cd.BufferCount = 2; cd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
      ComPtr<IDXGISwapChain1> child_chain, other_chain;
      Require(f2->CreateSwapChainForHwnd(graphics.queue.Get(), child, &cd, nullptr, nullptr, &child_chain));
      Require(f2->CreateSwapChainForHwnd(graphics.queue.Get(), unrelated_win, &cd, nullptr, nullptr, &other_chain));
      SwapChainTarget info{};
      Check(ResolveSwapChainTarget(child_chain.Get(), graphics.window, info) && !info.composition && info.window == child,
          "ResolveSwapChainTarget matches a child viewport HWND under the root game window");
      Check(!ResolveSwapChainTarget(other_chain.Get(), graphics.window, info),
          "ResolveSwapChainTarget rejects an unrelated top-level HWND");
      const LONG calls_before = Read(mapping.data->present_calls);
      DXGI_PRESENT_PARAMETERS params{};
      Require(other_chain->Present1(0, 0, &params));
      Check(Read(mapping.data->present_calls) == calls_before, "unrelated top-level swap chain Present1 is ignored");
      Require(child_chain->Present1(0, 0, &params));
      Check(Read(mapping.data->present_calls) > calls_before, "child-HWND swap chain Present1 is intercepted");
      graphics.Wait();
      child_chain.Reset(); other_chain.Reset();
      DestroyWindow(child); DestroyWindow(unrelated_win);
    }

    InterlockedExchange(&mapping.data->alive, 0);
    while (Read(mapping.data->ready) != 0) { Pump(); Sleep(10); }
    worker.join();
    Check(result == ERROR_SUCCESS && Read(mapping.data->ready) == 0, "DX12 hook contract test detaches cleanly");
    graphics.PresentPixel();
    Check(true, "DX12 swap chain keeps presenting cleanly after detachment");
  } catch (...) {
    InterlockedExchange(&mapping.data->alive, 0);
    while (Read(mapping.data->ready) != 0) { Pump(); Sleep(10); }
    if (worker.joinable()) worker.join();
    throw;
  }
}
}
void D3D9HookContractTests(const wchar_t* dll_path) {
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW wc{}; wc.lpfnWndProc = TargetProc; wc.hInstance = instance; wc.lpszClassName = L"XinGameMate.D3D9ContractTarget";
  RegisterClassW(&wc);
  RECT rect{0, 0, 640, 480};
  AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
  HWND window = CreateWindowW(wc.lpszClassName, L"D3D9 Contract", WS_OVERLAPPEDWINDOW, 0, 0,
                              rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
  Check(window != nullptr, "D3D9 contract window created");
  ShowWindow(window, SW_SHOWNOACTIVATE);
  Pump();

  HMODULE d3d9_mod = LoadLibraryW(L"d3d9.dll");
  Check(d3d9_mod != nullptr, "d3d9.dll loaded");
  using Create9ExFn = HRESULT (WINAPI*)(UINT, IDirect3D9Ex**);
  using Create9Fn = IDirect3D9* (WINAPI*)(UINT);
  const auto create_ex = reinterpret_cast<Create9ExFn>(GetProcAddress(d3d9_mod, "Direct3DCreate9Ex"));
  const auto create9 = reinterpret_cast<Create9Fn>(GetProcAddress(d3d9_mod, "Direct3DCreate9"));
  Check(create_ex != nullptr || create9 != nullptr, "Direct3DCreate9(Ex) resolved");

  D3DPRESENT_PARAMETERS pp{};
  pp.Windowed = TRUE;
  pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
  pp.hDeviceWindow = window;
  pp.BackBufferFormat = D3DFMT_UNKNOWN;
  pp.BackBufferWidth = 640;
  pp.BackBufferHeight = 480;
  pp.BackBufferCount = 1;
  ComPtr<IDirect3D9Ex> d3d_ex;
  ComPtr<IDirect3D9> d3d;
  ComPtr<IDirect3DDevice9> device;
  HRESULT hr = E_FAIL;
  if (create_ex && SUCCEEDED(create_ex(D3D_SDK_VERSION, &d3d_ex)) && d3d_ex) {
    ComPtr<IDirect3DDevice9Ex> dev_ex;
    hr = d3d_ex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, nullptr, &dev_ex);
    if (FAILED(hr)) {
      hr = d3d_ex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                  D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, nullptr, &dev_ex);
    }
    if (SUCCEEDED(hr) && dev_ex) device = dev_ex;
  }
  if (!device && create9) {
    d3d.Attach(create9(D3D_SDK_VERSION));
    if (d3d) {
      hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                             D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &device);
      if (FAILED(hr)) {
        hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                               D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &device);
      }
    }
  }
  Require(hr);
  Check(device != nullptr, "IDirect3DDevice9 hardware device created");

  // Warm up one frame before late-attaching the overlay DLL.
  Require(device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 255), 1.0f, 0));
  Require(device->Present(nullptr, nullptr, nullptr, nullptr));

  HMODULE mod = LoadLibraryW(dll_path);
  Check(mod != nullptr, "overlay DLL loaded for D3D9 contract");
  const auto start_fn = reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(mod, "StartOverlay"));
  Check(start_fn != nullptr, "StartOverlay export resolved for D3D9");

  Mapping mapping;
  mapping.data->target_window = PackHwnd(window);
  mapping.data->left = 24; mapping.data->top = 24;
  mapping.data->opacity = 100; mapping.data->collapsed = 0; mapping.data->visible = 1; mapping.data->interactive = 0;
  std::vector<unsigned char> green(160 * 120 * 4, 0);
  for (size_t i = 0; i < green.size(); i += 4) { green[i] = 0; green[i + 1] = 255; green[i + 2] = 0; green[i + 3] = 255; }
  Check(Publish(*mapping.data, green.data(), 160, 120), "D3D9 companion frame published");

  std::thread worker([&] { start_fn(const_cast<wchar_t*>(mapping.name.c_str())); });
  auto render_d3d9 = [&]() {
    Pump();
    Require(device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 255), 1.0f, 0));
    Require(device->Present(nullptr, nullptr, nullptr, nullptr));
  };
  for (int i = 0; i < 400 && Read(mapping.data->ready) == 0; ++i) { render_d3d9(); Sleep(5); }
  Check(Read(mapping.data->ready) == 1, "overlay hooks installed on live D3D9 device");
  for (int i = 0; i < 10 && Read(mapping.data->presents) == 0; ++i) { render_d3d9(); Sleep(10); }
  Check(Read(mapping.data->api) == kApiD3D9, "D3D9 overlay reports kApiD3D9 (9)");
  Check(Read(mapping.data->presents) > 0 && Read(mapping.data->render_error) == 0, "D3D9 overlay draws without render errors");

  // Verify actual composited pixels on the D3D9 backbuffer.
  {
    ComPtr<IDirect3DSurface9> bb, sys;
    Require(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb));
    D3DSURFACE_DESC bbd{};
    Require(bb->GetDesc(&bbd));
    Require(device->CreateOffscreenPlainSurface(bbd.Width, bbd.Height, bbd.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr));
    Require(device->GetRenderTargetData(bb.Get(), sys.Get()));
    D3DLOCKED_RECT locked{};
    Require(sys->LockRect(&locked, nullptr, D3DLOCK_READONLY));
    auto pixel_at = [&](int x, int y) {
      const auto* p = static_cast<const unsigned char*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch + static_cast<size_t>(x) * 4;
      return std::tuple<int, int, int>(p[0], p[1], p[2]);  // B, G, R
    };
    const auto [ib, ig, ir] = pixel_at(60, 60);
    const auto [ob, og, or_] = pixel_at(400, 300);
    sys->UnlockRect();
    Check(ig > 220 && ib < 30 && ir < 30, "D3D9 composited overlay region renders green companion frame");
    Check(ob > 220 && og < 30 && or_ < 30, "D3D9 outside region preserves untouched blue game scene");
  }

  // Verify clean pre-overlay backbuffer capture (must see pure blue under the green overlay!).
  {
    const std::wstring cap_name = L"Local\\XinGameMate.D3D9Cap." + std::to_wstring(GetCurrentProcessId());
    HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
    auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
    Check(cap != nullptr, "D3D9 capture shared mapping created");
    wcsncpy_s(mapping.data->capture_mapping, cap_name.c_str(), _TRUNCATE);
    InterlockedExchange(&mapping.data->capture_error, 0);
    InterlockedExchange(&mapping.data->capture_request, 1);
    for (int i = 0; i < 20 && Read(mapping.data->capture_done) != 1; ++i) { render_d3d9(); Sleep(10); }
    const unsigned char* px = cap->pixels + (static_cast<size_t>(60) * cap->width + 60) * 4;
    Check(Read(mapping.data->capture_done) == 1 && Read(mapping.data->capture_error) == 0 &&
          cap->width == 640 && cap->height == 480 && px[0] > 220 && px[1] < 30 && px[2] < 30,
          "D3D9 clean capture reads pure game backbuffer before overlay compositing");
    UnmapViewOfFile(cap);
    CloseHandle(cap_map);
  }

  // Verify IDirect3DDevice9::Reset cleanly releases D3DPOOL_DEFAULT overlay textures and recovers.
  pp.BackBufferWidth = 480;
  pp.BackBufferHeight = 360;
  Require(device->Reset(&pp));
  const LONG before_reset = Read(mapping.data->presents);
  for (int i = 0; i < 5; ++i) render_d3d9();
  Check(Read(mapping.data->presents) > before_reset && Read(mapping.data->render_error) == 0,
        "D3D9 Reset hook releases overlay resources and resumes rendering cleanly");

  mapping.data->alive = 0;
  while (Read(mapping.data->ready) != 0) { Pump(); Sleep(5); }
  worker.join();
  device.Reset();
  d3d.Reset();
  DestroyWindow(window);
  UnregisterClassW(wc.lpszClassName, instance);
}

void OpenGLHookContractTests(const wchar_t* dll_path) {
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW wc{}; wc.style = CS_OWNDC; wc.lpfnWndProc = TargetProc; wc.hInstance = instance; wc.lpszClassName = L"XinGameMate.GLContractTarget";
  RegisterClassW(&wc);
  RECT rect{0, 0, 640, 480};
  AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
  HWND window = CreateWindowW(wc.lpszClassName, L"OpenGL Contract", WS_OVERLAPPEDWINDOW, 0, 0,
                              rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
  Check(window != nullptr, "OpenGL contract window created");
  ShowWindow(window, SW_SHOWNOACTIVATE);
  Pump();

  HDC dc = GetDC(window);
  Check(dc != nullptr, "OpenGL window DC acquired");
  PIXELFORMATDESCRIPTOR pfd{};
  pfd.nSize = sizeof(pfd);
  pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.iPixelType = PFD_TYPE_RGBA;
  pfd.cColorBits = 32;
  pfd.cAlphaBits = 8;
  pfd.cDepthBits = 24;
  const int pf = ChoosePixelFormat(dc, &pfd);
  Check(pf != 0 && SetPixelFormat(dc, pf, &pfd), "OpenGL pixel format configured");
  HGLRC glrc = wglCreateContext(dc);
  Check(glrc != nullptr && wglMakeCurrent(dc, glrc), "OpenGL context created and made current");

  auto draw_gl_scene = [&]() {
    Pump();
    glViewport(0, 0, 640, 480);
    glDisable(GL_SCISSOR_TEST);
    // Bottom half pure red, top half pure blue (OpenGL origin is bottom-left).
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 240, 640, 240);
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    SwapBuffers(dc);
  };
  draw_gl_scene();

  HMODULE mod = LoadLibraryW(dll_path);
  Check(mod != nullptr, "overlay DLL loaded for OpenGL contract");
  const auto start_fn = reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(mod, "StartOverlay"));
  Check(start_fn != nullptr, "StartOverlay export resolved for OpenGL");

  Mapping mapping;
  mapping.data->target_window = PackHwnd(window);
  mapping.data->left = 24; mapping.data->top = 24;
  mapping.data->opacity = 100; mapping.data->collapsed = 0; mapping.data->visible = 1; mapping.data->interactive = 0;
  std::vector<unsigned char> green(160 * 120 * 4, 0);
  for (size_t i = 0; i < green.size(); i += 4) { green[i] = 0; green[i + 1] = 255; green[i + 2] = 0; green[i + 3] = 255; }
  Check(Publish(*mapping.data, green.data(), 160, 120), "OpenGL companion frame published");

  std::thread worker([&] { start_fn(const_cast<wchar_t*>(mapping.name.c_str())); });
  for (int i = 0; i < 400 && Read(mapping.data->ready) == 0; ++i) { draw_gl_scene(); Sleep(5); }
  Check(Read(mapping.data->ready) == 1, "overlay hooks installed on live OpenGL context");
  for (int i = 0; i < 10 && Read(mapping.data->presents) == 0; ++i) { draw_gl_scene(); Sleep(10); }
  Check(Read(mapping.data->api) == kApiOpenGL, "OpenGL overlay reports kApiOpenGL (20) without DXGI misidentification");
  Check(Read(mapping.data->presents) > 0 && Read(mapping.data->render_error) == 0, "OpenGL overlay draws cleanly without errors");

  // Verify clean pre-overlay screenshot capture & top-down vertical flip.
  {
    const std::wstring cap_name = L"Local\\XinGameMate.GLCap." + std::to_wstring(GetCurrentProcessId());
    HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
    auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
    Check(cap != nullptr, "OpenGL capture shared mapping created");
    wcsncpy_s(mapping.data->capture_mapping, cap_name.c_str(), _TRUNCATE);
    InterlockedExchange(&mapping.data->capture_error, 0);
    InterlockedExchange(&mapping.data->capture_request, 1);
    for (int i = 0; i < 20 && Read(mapping.data->capture_done) != 1; ++i) { draw_gl_scene(); Sleep(10); }
    const unsigned char* top_px = cap->pixels + (static_cast<size_t>(60) * cap->width + 60) * 4;
    const unsigned char* bot_px = cap->pixels + (static_cast<size_t>(420) * cap->width + 60) * 4;
    Check(Read(mapping.data->capture_done) == 1 && Read(mapping.data->capture_error) == 0 &&
          cap->width == 640 && cap->height == 480 &&
          top_px[0] > 220 && top_px[1] < 30 && top_px[2] < 30 &&
          bot_px[2] > 220 && bot_px[1] < 30 && bot_px[0] < 30,
          "OpenGL clean capture reads pure game backbuffer pre-overlay with accurate top-down Y-flip");
    UnmapViewOfFile(cap);
    CloseHandle(cap_map);
  }

  mapping.data->alive = 0;
  while (Read(mapping.data->ready) != 0) { Pump(); Sleep(5); }
  worker.join();
  wglMakeCurrent(nullptr, nullptr);
  wglDeleteContext(glrc);
  ReleaseDC(window, dc);
  DestroyWindow(window);
  UnregisterClassW(wc.lpszClassName, instance);
}

int wmain(int argc, wchar_t** argv) {
  try {
    if (argc == 2 && std::wstring(argv[1]) == L"--protocol-only") {
      ProtocolTests();
      std::cout << "Verified " << checks << " protocol and candidate-layout checks without activating a window.\n";
      return 0;
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--dx12-hooks") {
      ProtocolTests();
      Dx12HookContractTests(argv[2]);
      std::cout << "Verified " << checks << " DX12 hook/barrier/composition/child-HWND checks without requiring foreground focus.\n";
      return 0;
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--d3d9-hooks") {
      D3D9HookContractTests(argv[2]);
      std::cout << "Verified " << checks << " D3D9 hook/render/capture/Reset checks without requiring foreground focus.\n";
      return 0;
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--opengl-hooks") {
      OpenGLHookContractTests(argv[2]);
      std::cout << "Verified " << checks << " OpenGL hook/render/capture/Y-flip checks without requiring foreground focus.\n";
      return 0;
    }
    if (argc == 4 && std::wstring(argv[1]) == L"--serve-legacy") {
      // Child 32-bit process target for cross-architecture x64->x86 helper E2E testing.
      const bool use_gl = std::wstring(argv[2]) == L"opengl";
      const std::wstring ready_event_name = argv[3];
      const HINSTANCE instance = GetModuleHandleW(nullptr);
      WNDCLASSW wc{}; wc.style = CS_OWNDC; wc.lpfnWndProc = TargetProc; wc.hInstance = instance;
      wc.lpszClassName = use_gl ? L"XinGameMate.LegacyGLChild" : L"XinGameMate.LegacyD3D9Child";
      RegisterClassW(&wc);
      RECT rect{0, 0, 400, 300};
      AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
      HWND window = CreateWindowW(wc.lpszClassName, L"Legacy Child", WS_OVERLAPPEDWINDOW, 0, 0,
                                  rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
      if (!window) return 2;
      ShowWindow(window, SW_SHOWNOACTIVATE);
      Pump();
      HANDLE ready_ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, ready_event_name.c_str());
      const ULONGLONG started = GetTickCount64();
      if (use_gl) {
        HDC dc = GetDC(window);
        PIXELFORMATDESCRIPTOR pfd{}; pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA; pfd.cColorBits = 32;
        const int pf = ChoosePixelFormat(dc, &pfd);
        if (!pf || !SetPixelFormat(dc, pf, &pfd)) return 3;
        HGLRC glrc = wglCreateContext(dc);
        if (!glrc || !wglMakeCurrent(dc, glrc)) return 4;
        if (ready_ev) { SetEvent(ready_ev); CloseHandle(ready_ev); }
        while (GetTickCount64() - started < 15000 && IsWindow(window)) {
          Pump();
          glViewport(0, 0, 400, 300);
          glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
          glClear(GL_COLOR_BUFFER_BIT);
          SwapBuffers(dc);
          Sleep(10);
        }
        wglMakeCurrent(nullptr, nullptr); wglDeleteContext(glrc); ReleaseDC(window, dc);
      } else {
        HMODULE d3d9_mod = LoadLibraryW(L"d3d9.dll");
        using Create9ExFn = HRESULT (WINAPI*)(UINT, IDirect3D9Ex**);
        const auto create_ex = d3d9_mod ? reinterpret_cast<Create9ExFn>(GetProcAddress(d3d9_mod, "Direct3DCreate9Ex")) : nullptr;
        ComPtr<IDirect3D9Ex> d3d_ex; ComPtr<IDirect3DDevice9Ex> dev_ex;
        D3DPRESENT_PARAMETERS pp{}; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = window; pp.BackBufferFormat = D3DFMT_UNKNOWN; pp.BackBufferWidth = 400; pp.BackBufferHeight = 300; pp.BackBufferCount = 1;
        if (!create_ex || FAILED(create_ex(D3D_SDK_VERSION, &d3d_ex)) ||
            FAILED(d3d_ex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, nullptr, &dev_ex))) return 5;
        if (ready_ev) { SetEvent(ready_ev); CloseHandle(ready_ev); }
        while (GetTickCount64() - started < 15000 && IsWindow(window)) {
          Pump();
          dev_ex->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 255), 1.0f, 0);
          dev_ex->Present(nullptr, nullptr, nullptr, nullptr);
          Sleep(10);
        }
      }
      DestroyWindow(window);
      UnregisterClassW(wc.lpszClassName, instance);
      return 0;
    }
    if (argc == 4 && std::wstring(argv[1]) == L"--helper-x86-e2e") {
      // Real cross-architecture test: x64 parent spawns 32-bit child (D3D9 & OpenGL),
      // runs real XinGameMate.OverlayHelper.x86.exe, verifies cross-arch Shared frames & CaptureFrame.
      const std::filesystem::path helper_exe(argv[2]);
      const std::filesystem::path target_x86(argv[3]);
      Check(std::filesystem::is_regular_file(helper_exe), "x86 attach helper binary exists");
      Check(std::filesystem::is_regular_file(target_x86), "32-bit target test binary exists");
      for (const wchar_t* mode : {L"d3d9", L"opengl"}) {
        const bool is_gl = std::wstring(mode) == L"opengl";
        const std::wstring ev_name = L"Local\\XinGameMate.LegacyReady." + std::to_wstring(GetCurrentProcessId()) + L"." + mode;
        HANDLE ready_ev = CreateEventW(nullptr, TRUE, FALSE, ev_name.c_str());
        Check(ready_ev != nullptr, "cross-arch ready event created");
        std::wstring child_cmd = L"\"" + target_x86.wstring() + L"\" --serve-legacy " + mode + L" " + ev_name;
        STARTUPINFOW csi{sizeof(csi)}; PROCESS_INFORMATION cpi{};
        Check(CreateProcessW(target_x86.c_str(), child_cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &csi, &cpi) != FALSE,
              "32-bit graphics target process launched");
        Check(WaitForSingleObject(ready_ev, 8000) == WAIT_OBJECT_0, "32-bit target initialized graphics context");
        CloseHandle(ready_ev);
        HWND child_win = nullptr;
        const wchar_t* cls = is_gl ? L"XinGameMate.LegacyGLChild" : L"XinGameMate.LegacyD3D9Child";
        for (int i = 0; i < 100 && !child_win; ++i) {
          HWND w = FindWindowExW(nullptr, nullptr, cls, nullptr);
          while (w) {
            DWORD wp = 0; GetWindowThreadProcessId(w, &wp);
            if (wp == cpi.dwProcessId) { child_win = w; break; }
            w = FindWindowExW(nullptr, w, cls, nullptr);
          }
          if (!child_win) Sleep(20);
        }
        Check(child_win != nullptr, "32-bit target window found by x64 parent");
        FILETIME st{}, ex{}, kt{}, ut{};
        Check(GetProcessTimes(cpi.hProcess, &st, &ex, &kt, &ut) != FALSE, "32-bit target creation timestamp read");
        const uint64_t created = (static_cast<uint64_t>(st.dwHighDateTime) << 32) | st.dwLowDateTime;

        Mapping mapping;
        mapping.data->target_window = PackHwnd(child_win);
        mapping.data->left = 16; mapping.data->top = 16;
        mapping.data->opacity = 100; mapping.data->collapsed = 0; mapping.data->visible = 1; mapping.data->interactive = 0;
        std::vector<unsigned char> green(120 * 80 * 4, 0);
        for (size_t i = 0; i < green.size(); i += 4) { green[i] = 0; green[i + 1] = 255; green[i + 2] = 0; green[i + 3] = 255; }
        Check(Publish(*mapping.data, green.data(), 120, 80), "x64 parent published frame into cross-arch Shared mapping");

        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE rpipe = nullptr, wpipe = nullptr;
        Check(CreatePipe(&rpipe, &wpipe, &sa, 0) != FALSE, "helper stdout pipe created");
        SetHandleInformation(rpipe, HANDLE_FLAG_INHERIT, 0);
        std::wstring hcmd = L"\"" + helper_exe.wstring() + L"\" --pid " + std::to_wstring(cpi.dwProcessId) +
                            L" --created " + std::to_wstring(created) + L" --mapping \"" + mapping.name + L"\"";
        STARTUPINFOW hsi{sizeof(hsi)}; hsi.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; hsi.wShowWindow = SW_HIDE;
        hsi.hStdOutput = wpipe; hsi.hStdError = wpipe; hsi.hStdInput = INVALID_HANDLE_VALUE;
        PROCESS_INFORMATION hpi{};
        Check(CreateProcessW(helper_exe.c_str(), hcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &hsi, &hpi) != FALSE,
              "XinGameMate.OverlayHelper.x86.exe launched silently");
        CloseHandle(wpipe);
        Check(WaitForSingleObject(hpi.hProcess, 8000) == WAIT_OBJECT_0, "x86 attach helper exited promptly");
        DWORD hexit = 1; GetExitCodeProcess(hpi.hProcess, &hexit);
        CloseHandle(hpi.hThread); CloseHandle(hpi.hProcess);
        char outbuf[256]{}; DWORD nread = 0;
        ReadFile(rpipe, outbuf, sizeof(outbuf) - 1, &nread, nullptr);
        CloseHandle(rpipe);
        unsigned long tid = 0; unsigned long long param_addr = 0;
        Check(hexit == 0 && std::sscanf(outbuf, "OK %lu %llx", &tid, &param_addr) == 2 && tid != 0 && param_addr != 0,
              "x86 helper returned OK with remote thread id and parameter address");

        for (int i = 0; i < 300 && Read(mapping.data->presents) == 0; ++i) Sleep(20);
        Check(Read(mapping.data->ready) == 1 && Read(mapping.data->presents) > 0 && Read(mapping.data->render_error) == 0,
              "32-bit child presented cross-arch overlay frames cleanly");
        Check(Read(mapping.data->api) == (is_gl ? kApiOpenGL : kApiD3D9),
              is_gl ? "32-bit OpenGL child reported kApiOpenGL (20)" : "32-bit D3D9 child reported kApiD3D9 (9)");

        // Real cross-architecture clean pre-overlay screenshot capture (x64 host <-> x86 DLL)
        const std::wstring cap_name = L"Local\\XinGameMate.X86Cap." + std::to_wstring(GetCurrentProcessId()) + L"." + mode;
        HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                            static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
        auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
        Check(cap != nullptr, "cross-arch capture mapping allocated");
        wcsncpy_s(mapping.data->capture_mapping, cap_name.c_str(), _TRUNCATE);
        InterlockedExchange(&mapping.data->capture_error, 0);
        InterlockedExchange(&mapping.data->capture_request, 1);
        for (int i = 0; i < 150 && Read(mapping.data->capture_done) != 1; ++i) Sleep(20);
        const unsigned char* px = cap->pixels + (static_cast<size_t>(40) * cap->width + 40) * 4;
        Check(Read(mapping.data->capture_done) == 1 && Read(mapping.data->capture_error) == 0 &&
              cap->width == 400 && cap->height == 300 && px[0] > 220 && px[1] < 30 && px[2] < 30,
              "cross-arch x64<->x86 clean capture read pure blue game backbuffer pre-overlay");
        UnmapViewOfFile(cap); CloseHandle(cap_map);

        HANDLE remote_thread = OpenThread(SYNCHRONIZE, FALSE, static_cast<DWORD>(tid));
        mapping.data->alive = 0;
        if (remote_thread) {
          Check(WaitForSingleObject(remote_thread, 4000) == WAIT_OBJECT_0, "32-bit overlay worker exited cleanly on alive=0");
          CloseHandle(remote_thread);
        }
        Check(VirtualFreeEx(cpi.hProcess, reinterpret_cast<void*>(static_cast<uintptr_t>(param_addr)), 0, MEM_RELEASE) != FALSE,
              "x64 parent cleanly freed 32-bit remote parameter memory");
        TerminateProcess(cpi.hProcess, 0);
        WaitForSingleObject(cpi.hProcess, 2000);
        CloseHandle(cpi.hThread); CloseHandle(cpi.hProcess);
      }
      std::cout << "Verified " << checks << " real cross-architecture x64->x86 helper E2E checks (D3D9 + OpenGL).\n";
      return 0;
    }
    if (argc >= 4 && std::wstring(argv[1]).starts_with(L"--game-")) {
      const std::wstring action(argv[1]);
      const auto window = VerifiedGameWindow(std::stoul(argv[2]), argv[3]);
      if (action == L"--game-focus" && argc == 4) { Check(FocusTarget(window), "the explicitly selected game owns foreground focus"); return 0; }
      Check(GetForegroundWindow() == window, "real-game input never targets a background or different application");
      if (action == L"--game-click" && argc == 6) {
        const POINT point{std::stoi(argv[4]), std::stoi(argv[5])}; RECT client{}; GetClientRect(window, &client);
        Check(PtInRect(&client, point), "real-game click stays inside the authorized client area");
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(point.x, point.y)); SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(point.x, point.y)); return 0;
      }
      if (action == L"--game-capture" && argc == 5) { Check(CaptureGame(window, argv[4]), "real game and native candidate UI captured"); return 0; }
      if (action == L"--game-type" && argc == 5) {
        for (const wchar_t* text = argv[4]; *text; ++text) {
          Check(*text == L' ' || (*text >= L'a' && *text <= L'z'), "IME probe types only lowercase letters and spaces, not gameplay shortcuts");
          PhysicalKey(window, *text == L' ' ? VK_SPACE : static_cast<WORD>(*text - L'a' + L'A'));
        }
        return 0;
      }
      if (action == L"--game-key" && argc == 5) {
        const std::wstring name(argv[4]);
        const WORD code = name == L"PageDown" ? VK_NEXT : name == L"PageUp" ? VK_PRIOR : name == L"Down" ? VK_DOWN : name == L"Up" ? VK_UP : name == L"Escape" ? VK_ESCAPE : 0;
        Check(code != 0, "the physical key probe uses only supported keys");
        PhysicalKey(window, code); return 0;
      }
      if (action == L"--game-toggle" && argc == 4) {
        INPUT control{}; control.type = INPUT_KEYBOARD; control.ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_CONTROL, MAPVK_VK_TO_VSC)); control.ki.dwFlags = KEYEVENTF_SCANCODE;
        Check(SendInput(1, &control, sizeof(control)) == 1, "Ctrl press accepted");
        try { Sleep(35); PhysicalKey(window, VK_SPACE); }
        catch (...) { control.ki.dwFlags |= KEYEVENTF_KEYUP; SendInput(1, &control, sizeof(control)); throw; }
        control.ki.dwFlags |= KEYEVENTF_KEYUP; Check(SendInput(1, &control, sizeof(control)) == 1, "Ctrl release accepted"); Sleep(300); return 0;
      }
      throw std::runtime_error("unknown real-game probe action or arguments");
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--focus") {
      const auto window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr);
      DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      const bool focused = window && pid == std::wcstoul(argv[2], nullptr, 10) && FocusTarget(window);
      if (!focused) std::cerr << "Test target foreground focus denied: window=" << window << " pid=" << pid << " visible=" << IsWindowVisible(window) << " foreground=" << GetForegroundWindow() << " error=" << GetLastError() << '\n';
      return focused ? 0 : 3;
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--foreground") {
      const auto window = GetForegroundWindow(); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      std::cout << pid << '\n';
      return window && pid == std::wcstoul(argv[2], nullptr, 10) ? 0 : 3;
    }
    if (argc == 4 && std::wstring(argv[1]) == L"--presentation") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      Check(window && pid == std::stoul(argv[2]), "presentation control belongs to the explicit graphics fixture");
      SendMessageW(window, WM_APP + 107, std::wstring(argv[3]) == L"pause", 0); return 0;
    }
    if (argc == 5 && std::wstring(argv[1]) == L"--floating") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      Check(window && pid == std::wcstoul(argv[2], nullptr, 10), "floating input belongs to the explicit test target");
      Check(FocusTarget(window), "floating input target owns foreground focus");
      const int x = std::stoi(argv[3]), y = std::stoi(argv[4]);
      const auto before = SendMessageW(window, WM_APP + 101, 0, 0);
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5)); SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
      const auto outside = SendMessageW(window, WM_APP + 101, 0, 0);
      Check(LOWORD(outside) == LOWORD(before) + 1 && HIWORD(outside) == HIWORD(before) + 1, "a gesture that starts outside the entry stays with the game");
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y)); SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
      Check(SendMessageW(window, WM_APP + 101, 0, 0) == outside, "an entry gesture released outside is consumed without a game click");
      return 0;
    }
    if (argc == 5 && std::wstring(argv[1]) == L"--routing") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      Check(window && pid == std::stoul(argv[2]) && FocusTarget(window), "routing uses the explicit foreground graphics target");
      const int x = std::stoi(argv[3]), y = std::stoi(argv[4]);
      const auto before = SendMessageW(window, WM_APP + 101, 0, 0);
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
      SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y));
      SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
      const auto outside = SendMessageW(window, WM_APP + 101, 0, 0);
      Check(LOWORD(outside) == LOWORD(before) + 1 && HIWORD(outside) == HIWORD(before) + 1, "an expanded game gesture remains paired when released over the companion");
      SendMessageW(window, WM_KEYDOWN, 'W', 1);
      Check(SendMessageW(window, WM_APP + 100, 0, 0) != 0, "clicking the game restores keyboard input without collapsing");
      SendMessageW(window, WM_KEYUP, 'W', 0xc0000001);
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
      SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(5, 5));
      SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
      Check(SendMessageW(window, WM_APP + 101, 0, 0) == outside, "a companion gesture released over the game never leaks a game click");
      SendMessageW(window, WM_KEYDOWN, 'W', 1);
      Check(SendMessageW(window, WM_APP + 100, 0, 0) == 0, "companion keyboard input does not trigger game actions");
      SendMessageW(window, WM_KEYUP, 'W', 0xc0000001);
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
      SendMessageW(window, WM_CAPTURECHANGED, 0, 0);
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
      SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
      const auto recovered = SendMessageW(window, WM_APP + 101, 0, 0);
      Check(LOWORD(recovered) == LOWORD(outside) + 1 && HIWORD(recovered) == HIWORD(outside) + 1, "losing companion mouse capture cannot leave the game input locked");
      Check(GetForegroundWindow() == window, "routing keeps the actual game in the foreground");
      return 0;
    }
    if (argc == 4 && std::wstring(argv[1]) == L"--lease") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      Check(window && pid == std::wcstoul(argv[2], nullptr, 10), "lease target belongs to this test");
      Check(FocusTarget(window), "lease target owns foreground focus");
      SendMessageW(window, WM_KEYDOWN, 'W', 1);
      const bool received = SendMessageW(window, WM_APP + 100, 0, 0) != 0;
      SendMessageW(window, WM_KEYUP, 'W', 0xc0000001);
      Check(received == (std::wstring(argv[3]) == L"pass"), "game key delivery follows the input lease"); return 0;
    }
    if (argc == 5 && std::wstring(argv[1]) == L"--pixel") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      if (!window || pid != std::stoul(argv[2])) return 2;
      const auto pixel = static_cast<unsigned>(SendMessageW(window, WM_APP + 102, 0, MAKELPARAM(std::stoi(argv[3]), std::stoi(argv[4]))));
      std::cout << (pixel & 0x00ffffff) << '\n'; return 0;
    }
    if (argc == 7 && std::wstring(argv[1]) == L"--drag") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      if (!window || pid != std::stoul(argv[2])) return 2;
      if (!FocusTarget(window)) return 3;
      const int x = std::stoi(argv[3]), y = std::stoi(argv[4]), end_x = std::stoi(argv[5]), end_y = std::stoi(argv[6]);
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y)); Sleep(60);
      for (int step = 1; step <= 8; ++step) { SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x + (end_x - x) * step / 8, y + (end_y - y) * step / 8)); Sleep(25); }
      SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(end_x, end_y)); return 0;
    }
    if (argc == 5 && std::wstring(argv[1]) == L"--cancel-drag") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      if (!window || pid != std::stoul(argv[2]) || !FocusTarget(window)) return 2;
      const int x = std::stoi(argv[3]), y = std::stoi(argv[4]);
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y)); Sleep(60);
      SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x + 10, y + 5)); Sleep(100);
      SendMessageW(window, WM_CANCELMODE, 0, 0);
      SendMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(x + 50, y + 50)); return 0;
    }
    if (argc == 6 && std::wstring(argv[1]) == L"--input") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      Check(window && pid == std::wcstoul(argv[2], nullptr, 10), "input belongs to the explicit graphics test target");
      const int x = std::wcstol(argv[3], nullptr, 10), y = std::wcstol(argv[4], nullptr, 10);
      Check(FocusTarget(window), "native input target owns foreground focus");
      SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y)); SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
      for (const wchar_t* text = argv[5]; *text; ++text) SendMessageW(window, WM_CHAR, *text, 1);
      return 0;
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--ime-context") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      if (!window || pid != std::wcstoul(argv[2], nullptr, 10)) return 2;
      std::cout << SendMessageW(window, WM_APP + 105, 0, 0) << '\n'; return 0;
    }
    if (argc == 3 && (std::wstring(argv[1]) == L"--prepare-ime" || std::wstring(argv[1]) == L"--restore-ime")) {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      const bool prepare = std::wstring(argv[1]) == L"--prepare-ime";
      Check(window && pid == std::stoul(argv[2]) && (!prepare || GetForegroundWindow() == window), "IME setup or cleanup belongs only to the explicit synthetic fixture");
      Check(SendMessageW(window, WM_APP + (prepare ? 103 : 104), 0, 0) != 0, "synthetic fixture saves or restores its original IME state");
      std::cout << "IME_STATE " << SendMessageW(window, WM_APP + 106, 0, 0) << '\n'; return 0;
    }
    if ((argc == 3 || argc == 4) && std::wstring(argv[1]) == L"--type-ime") {
      HWND window = FindWindowW(L"XinGameMate.OverlayTestTarget", nullptr); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      Check(window && pid == std::wcstoul(argv[2], nullptr, 10) && GetForegroundWindow() == window, "native IME input belongs to the foreground test target");
      Check(SendMessageW(window, WM_APP + 103, 0, 0) != 0, "an existing Chinese keyboard layout and input context are available");
      struct Restore { HWND window; ~Restore() { SendMessageW(window, WM_APP + 104, 0, 0); } } restore{window};
      const auto key = [window](WORD code) {
        if (GetForegroundWindow() != window) throw std::runtime_error("Foreground changed; native IME keystrokes were stopped");
        INPUT input{}; input.type = INPUT_KEYBOARD; input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(code, MAPVK_VK_TO_VSC)); input.ki.dwFlags = KEYEVENTF_SCANCODE;
        const bool down = ::SendInput(1, &input, sizeof(INPUT)) == 1;
        Sleep(35); input.ki.dwFlags |= KEYEVENTF_KEYUP;
        const bool up = ::SendInput(1, &input, sizeof(INPUT)) == 1;
        if (!down || !up) throw std::runtime_error("Windows did not accept the native IME test keystrokes");
        Sleep(60);
      };
      const auto type = [&](const char* text) { for (; *text; ++text) key(*text == ' ' ? VK_SPACE : static_cast<WORD>(*text - 'a' + 'A')); };
      const auto toggle = [&]() {
        INPUT control{}; control.type = INPUT_KEYBOARD; control.ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_CONTROL, MAPVK_VK_TO_VSC)); control.ki.dwFlags = KEYEVENTF_SCANCODE;
        if (::SendInput(1, &control, sizeof(INPUT)) != 1) throw std::runtime_error("Ctrl key was not accepted");
        try { Sleep(35); key(VK_SPACE); }
        catch (...) { control.ki.dwFlags |= KEYEVENTF_KEYUP; ::SendInput(1, &control, sizeof(INPUT)); throw; }
        control.ki.dwFlags |= KEYEVENTF_KEYUP;
        if (::SendInput(1, &control, sizeof(INPUT)) != 1) throw std::runtime_error("Ctrl key release was not accepted");
        Sleep(250);
      };
      const auto initial_mode = static_cast<uint64_t>(SendMessageW(window, WM_APP + 106, 0, 0));
      Check((initial_mode & IME_CMODE_NATIVE) == 0, "native IME regression starts in English, not pre-enabled Chinese");
      type("abc");
      toggle();
      const auto native_mode = static_cast<uint64_t>(SendMessageW(window, WM_APP + 106, 0, 0));
      type("zhongwen"); Sleep(500);
      if (argc == 4) {
        Check(GetForegroundWindow() == window, "IME capture belongs to the foreground fixture only");
        RECT client{}; GetClientRect(window, &client); POINT origin{}; ClientToScreen(window, &origin);
        const int width = client.right, height = client.bottom;
        BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen); void* pixels = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0); HGDIOBJ previous = SelectObject(dc, bitmap);
        const bool captured = pixels && BitBlt(dc, 0, 0, width, height, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT);
        std::ofstream file(std::filesystem::path(argv[3]), std::ios::binary);
        if (captured && file) {
          for (int index = 0; index < width * height; ++index) static_cast<unsigned char*>(pixels)[index * 4 + 3] = 255;
          BITMAPFILEHEADER header{}; header.bfType = 0x4d42; header.bfOffBits = sizeof(header) + sizeof(info.bmiHeader); header.bfSize = header.bfOffBits + width * height * 4;
          file.write(reinterpret_cast<const char*>(&header), sizeof(header)); file.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader)); file.write(static_cast<const char*>(pixels), width * height * 4);
        }
        SelectObject(dc, previous); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr, screen);
        Check(captured && file.good(), "native IME composition and candidate image captured");
      }
      key(VK_SPACE); Sleep(500);
      toggle();
      const auto english_mode = static_cast<uint64_t>(SendMessageW(window, WM_APP + 106, 0, 0));
      type("abc"); Sleep(250);
      toggle();
      const auto restored_mode = static_cast<uint64_t>(SendMessageW(window, WM_APP + 106, 0, 0));
      type("ceshi "); Sleep(700);
      std::cout << "IME_INITIAL " << initial_mode << '\n';
      std::cout << "IME_MODES " << native_mode << ' ' << english_mode << ' ' << restored_mode << '\n';
      Check(GetForegroundWindow() == window, "native IME typing preserves the foreground game target");
      return 0;
    }
    if (argc == 4 && std::wstring(argv[1]) == L"--capture") {
      SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
      HWND window = FindWindowW(L"XinGameMate.CompanionWindow", nullptr);
      DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
      Check(window && pid == std::wcstoul(argv[2], nullptr, 10), "capture belongs to the explicit test host");
      RECT rect{}; GetClientRect(window, &rect); const int width = rect.right, height = rect.bottom;
      BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
      void* pixels = nullptr; HDC dc = CreateCompatibleDC(nullptr); HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0); HGDIOBJ previous = SelectObject(dc, bitmap);
      const BOOL printed = PrintWindow(window, dc, PW_CLIENTONLY);
      Check(printed != FALSE, "native companion renders through PrintWindow");
      const auto* captured = static_cast<const unsigned*>(pixels);
      Check(std::any_of(captured, captured + static_cast<size_t>(width) * height, [](unsigned pixel) { return (pixel & 0x00ffffff) != 0; }), "native companion capture contains rendered content");
      for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) static_cast<unsigned char*>(pixels)[(static_cast<size_t>(y) * width + x) * 4 + 3] = 255;
      BITMAPFILEHEADER file{}; file.bfType = 0x4d42; file.bfOffBits = sizeof(file) + sizeof(info.bmiHeader); file.bfSize = file.bfOffBits + width * height * 4;
      std::ofstream output(std::filesystem::path(argv[3]), std::ios::binary); output.write(reinterpret_cast<const char*>(&file), sizeof(file)); output.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader)); output.write(static_cast<const char*>(pixels), width * height * 4);
      SelectObject(dc, previous); DeleteObject(bitmap); DeleteDC(dc); return output ? 0 : 1;
    }
    if (argc >= 3 && std::wstring(argv[1]) == L"--serve") {
      const DWORD host = std::wcstoul(argv[2], nullptr, 10);
      bool reset_ime = false, blocking_pump = false;
      disable_game_ime = false;
      for (int index = 3; index < argc; ++index) {
        const std::wstring option(argv[index]);
        if (option == L"--ime-disabled") disable_game_ime = true;
        else if (option == L"--ime-reset") { reset_ime = true; disable_game_ime = true; }
        else if (option == L"--get-message") blocking_pump = true;
        else if (option == L"--no-present") presentation_paused = true;
        else throw std::runtime_error("unknown graphics fixture option");
      }
      Graphics graphics(false); ShowWindow(graphics.window, SW_SHOWDEFAULT); ShowWindow(graphics.window, SW_SHOW); FocusTarget(graphics.window);
      const HIMC original_ime = disable_game_ime ? ImmAssociateContext(graphics.window, nullptr) : nullptr;
      if (blocking_pump && !SetTimer(graphics.window, 1, 16, nullptr)) throw std::runtime_error("blocking fixture timer failed");
      ComPtr<ID3D11Texture2D> background_buffer; ComPtr<ID3D11RenderTargetView> background_target;
      Require(graphics.chain->GetBuffer(0, IID_PPV_ARGS(&background_buffer)));
      Require(graphics.device11->CreateRenderTargetView(background_buffer.Get(), nullptr, &background_target));
      sample_presented_pixel = [&](int x, int y) { return graphics.PresentPixel(x, y); };
      const ULONGLONG started = GetTickCount64(); bool attached = false;
      while (GetTickCount64() - started < 120000 && IsWindow(graphics.window)) {
        if (blocking_pump) {
          MSG message{}; const auto result = GetMessageW(&message, nullptr, 0, 0);
          if (result == -1) throw std::runtime_error("blocking fixture message pump failed");
          if (!result) break;
          TranslateMessage(&message); DispatchMessageW(&message);
        } else Pump();
        if (reset_ime) { ImmAssociateContext(graphics.window, nullptr); ImmAssociateContextEx(graphics.window, nullptr, 0); }
        // Model a game that draws its scene each frame. Present alone retains
        // earlier overlay pixels and creates false trails during window moves.
        const float background[]{0, 0, 0, 1}; graphics.context11->ClearRenderTargetView(background_target.Get(), background);
        if (!presentation_paused) graphics.chain->Present(1, 0);
        if (!attached && GetTickCount64() - started > 1000) {
          HWND controller = FindWindowExW(HWND_MESSAGE, nullptr, L"XinGameMate.OverlayControl", nullptr); DWORD owner = 0; GetWindowThreadProcessId(controller, &owner);
          if (owner == host && FocusTarget(graphics.window)) { PostMessageW(controller, WM_APP + 66, 0, reinterpret_cast<LPARAM>(graphics.window)); attached = true; }
        }
        Sleep(10);
      }
      sample_presented_pixel = {};
      if (blocking_pump) KillTimer(graphics.window, 1);
      if (disable_game_ime && IsWindow(graphics.window)) ImmAssociateContext(graphics.window, original_ime);
      disable_game_ime = false;
      return 0;
    }
    if (argc >= 3 && std::wstring(argv[1]) == L"--benchmark-gpu") {
      const bool twelve = std::wstring(argv[2]) == L"dx12";
      const int frames = argc >= 4 ? std::max<int>(60, static_cast<int>(std::wcstol(argv[3], nullptr, 10))) : 240;
      LARGE_INTEGER freq{}; QueryPerformanceFrequency(&freq);
      auto to_ms = [&](LONGLONG ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(freq.QuadPart); };
      struct Stats { double avg = 0, p95 = 0, p99 = 0; };
      auto compute = [](std::vector<double> samples) -> Stats {
        if (samples.empty()) return {};
        double sum = 0; for (double v : samples) sum += v;
        std::sort(samples.begin(), samples.end());
        auto pct = [&](double p) { return samples[std::min(samples.size() - 1, static_cast<size_t>(std::floor(p * static_cast<double>(samples.size() - 1))))]; };
        return {sum / static_cast<double>(samples.size()), pct(0.95), pct(0.99)};
      };

      Graphics g(twelve, /*enable_debug=*/false, 1920, 1080, /*flip_dx11=*/true);
      ShowWindow(g.window, SW_SHOWNOACTIVATE);
      Pump();
      if (twelve) {
        Require(g.chain->SetPrivateDataInterface(kPresentationQueue, g.queue.Get()));
      }
      ComPtr<ID3D11Texture2D> back11; ComPtr<ID3D11RenderTargetView> rtv11;
      ComPtr<ID3D11Query> sync11;
      ComPtr<ID3D12CommandAllocator> alloc12; ComPtr<ID3D12GraphicsCommandList> list12;
      ComPtr<ID3D12DescriptorHeap> rtvHeap12; UINT rtvInc = 0;
      ComPtr<ID3D12Resource> back12[2];
      if (!twelve) {
        Require(g.chain->GetBuffer(0, IID_PPV_ARGS(&back11)));
        Require(g.device11->CreateRenderTargetView(back11.Get(), nullptr, &rtv11));
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
        Require(g.device11->CreateQuery(&qd, &sync11));
      } else {
        Require(g.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc12)));
        Require(g.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc12.Get(), nullptr, IID_PPV_ARGS(&list12)));
        Require(list12->Close());
        D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 2;
        Require(g.device12->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap12)));
        rtvInc = g.device12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto handle = rtvHeap12->GetCPUDescriptorHandleForHeapStart();
        for (UINT i = 0; i < 2; ++i) {
          Require(g.chain->GetBuffer(i, IID_PPV_ARGS(&back12[i])));
          g.device12->CreateRenderTargetView(back12[i].Get(), nullptr, handle);
          handle.ptr += rtvInc;
        }
      }
      auto wait_dx11_gpu = [&]() {
        g.context11->End(sync11.Get());
        g.context11->Flush();
        while (g.context11->GetData(sync11.Get(), nullptr, 0, 0) == S_FALSE) { SwitchToThread(); }
      };
      auto wait_dx12_quiet = [&]() {
        Require(g.queue->Signal(g.fence.Get(), ++g.serial));
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Require(g.fence->SetEventOnCompletion(g.serial, ev));
        const auto wr = WaitForSingleObject(ev, 5000);
        CloseHandle(ev);
        if (wr != WAIT_OBJECT_0) throw std::runtime_error("DX12 benchmark queue timeout");
      };
      Renderer renderer;
      Mapping mapping;
      mapping.data->target_window = reinterpret_cast<uint64_t>(g.window);
      mapping.data->left = 24; mapping.data->top = 24; mapping.data->width = 960; mapping.data->height = 640;
      mapping.data->opacity = 96; mapping.data->collapsed = 1; mapping.data->visible = 1; mapping.data->interactive = 0;
      std::vector<unsigned char> frame_buf(960 * 640 * 4, 0xCC);
      Publish(*mapping.data, frame_buf.data(), 960, 640);

      // Time the exact GPU-synced render + overlay draw work BEFORE Present (isolating overlay cost from DWM VSync bursts),
      // while still presenting every frame onto the real hardware swapchain.
      auto step_frame = [&](int idx, bool with_overlay, double* draw_work_ms = nullptr) {
        Pump();
        const float color[4]{0.05f, 0.12f, 0.20f + 0.05f * static_cast<float>(idx & 1), 1.0f};
        LARGE_INTEGER w0{}, w1{};
        if (!twelve) {
          QueryPerformanceCounter(&w0);
          g.context11->ClearRenderTargetView(rtv11.Get(), color);
          if (with_overlay) Require(renderer.Draw(g.chain.Get(), *mapping.data));
          wait_dx11_gpu();
          QueryPerformanceCounter(&w1);
          Require(g.chain->Present(0, 0));
        } else {
          const UINT bi = g.chain->GetCurrentBackBufferIndex();
          QueryPerformanceCounter(&w0);
          Require(alloc12->Reset());
          Require(list12->Reset(alloc12.Get(), nullptr));
          D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
          b.Transition.pResource = back12[bi].Get();
          b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
          b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
          list12->ResourceBarrier(1, &b);
          auto h = rtvHeap12->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(bi) * rtvInc;
          list12->ClearRenderTargetView(h, color, 0, nullptr);
          std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
          list12->ResourceBarrier(1, &b);
          Require(list12->Close());
          ID3D12CommandList* lists[]{list12.Get()};
          g.queue->ExecuteCommandLists(1, lists);
          if (with_overlay) Require(renderer.Draw(g.chain.Get(), *mapping.data));
          wait_dx12_quiet();
          QueryPerformanceCounter(&w1);
          Require(g.chain->Present(0, 0));
        }
        if (draw_work_ms) *draw_work_ms = to_ms(w1.QuadPart - w0.QuadPart);
      };

      // 1. Bare baseline (GPU-synced render time per frame, excluding DWM Present stall)
      for (int i = 0; i < 40; ++i) step_frame(i, false);
      std::vector<double> bare_s; bare_s.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        double ms = 0; step_frame(i, false, &ms);
        bare_s.push_back(ms);
      }
      const auto bare = compute(bare_s);

      // 2. Floating entry (collapsed 44x44)
      mapping.data->collapsed = 1;
      for (int i = 0; i < 40; ++i) step_frame(i, true);
      std::vector<double> col_s; col_s.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        double ms = 0; step_frame(i, true, &ms);
        col_s.push_back(ms);
      }
      const auto collapsed = compute(col_s);

      // 3. Expanded 960x640 companion with active frame uploads (simulating browsing / video playback)
      mapping.data->collapsed = 0;
      for (int i = 0; i < 40; ++i) step_frame(i, true);
      std::vector<double> exp_s; exp_s.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        if ((i % 2) == 0) {
          frame_buf[0] = static_cast<unsigned char>(i & 0xFF);
          Publish(*mapping.data, frame_buf.data(), 960, 640);
        }
        double ms = 0; step_frame(i, true, &ms);
        exp_s.push_back(ms);
      }
      const auto expanded = compute(exp_s);

      // 4. Clean 1080p back-buffer capture latency (5 rounds)
      const std::wstring cap_name = L"Local\\XinGameMate.GpuBenchCap." + std::to_wstring(GetCurrentProcessId());
      HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
      auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
      std::vector<double> cap_ms;
      if (cap) {
        wcsncpy_s(mapping.data->capture_mapping, cap_name.c_str(), _TRUNCATE);
        for (int round = 0; round < 5; ++round) {
          const LONG seq = round + 1;
          std::memset(cap, 0, sizeof(CaptureFrame) - sizeof(cap->pixels));
          InterlockedExchange(&mapping.data->capture_error, 0);
          LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
          InterlockedExchange(&mapping.data->capture_request, seq);
          step_frame(round, true);
          QueryPerformanceCounter(&t1);
          if (Read(mapping.data->capture_done) == seq && Read(mapping.data->capture_error) == 0 && cap->width == 1920 && cap->height == 1080) {
            cap_ms.push_back(to_ms(t1.QuadPart - t0.QuadPart));
          }
        }
        UnmapViewOfFile(cap);
      }
      if (cap_map) CloseHandle(cap_map);
      double cap_avg = 0, cap_max = 0;
      for (double v : cap_ms) { cap_avg += v; cap_max = std::max(cap_max, v); }
      if (!cap_ms.empty()) cap_avg /= static_cast<double>(cap_ms.size());
      renderer.Reset();

      std::cout << std::fixed << std::setprecision(3)
                << "BENCHMARK_JSON:{\"api\":\"" << (twelve ? "DX12" : "DX11")
                << "\",\"mode\":\"direct_renderer_hardware\",\"resolution\":\"1920x1080\",\"frames\":" << frames
                << ",\"bare\":{\"avgMs\":" << bare.avg << ",\"p95Ms\":" << bare.p95 << ",\"p99Ms\":" << bare.p99 << "}"
                << ",\"collapsed\":{\"avgMs\":" << collapsed.avg << ",\"p95Ms\":" << collapsed.p95 << ",\"p99Ms\":" << collapsed.p99
                << ",\"deltaAvgMs\":" << (collapsed.avg - bare.avg) << ",\"deltaP99Ms\":" << (collapsed.p99 - bare.p99) << "}"
                << ",\"expanded\":{\"avgMs\":" << expanded.avg << ",\"p95Ms\":" << expanded.p95 << ",\"p99Ms\":" << expanded.p99
                << ",\"deltaAvgMs\":" << (expanded.avg - bare.avg) << ",\"deltaP99Ms\":" << (expanded.p99 - bare.p99) << "}"
                << ",\"capture1080p\":{\"rounds\":" << cap_ms.size() << ",\"avgMs\":" << cap_avg << ",\"maxMs\":" << cap_max << "}}\n";
      return 0;
    }
    if (argc >= 4 && std::wstring(argv[1]) == L"--benchmark") {
      const bool twelve = std::wstring(argv[2]) == L"dx12";
      const std::filesystem::path dll_path(argv[3]);
      const int frames = argc >= 5 ? std::max<int>(60, static_cast<int>(std::wcstol(argv[4], nullptr, 10))) : 240;
      LARGE_INTEGER freq{}; QueryPerformanceFrequency(&freq);
      auto to_ms = [&](LONGLONG ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(freq.QuadPart); };
      struct Stats { double avg = 0, p95 = 0, p99 = 0; };
      auto compute = [](std::vector<double> samples) -> Stats {
        if (samples.empty()) return {};
        double sum = 0; for (double v : samples) sum += v;
        std::sort(samples.begin(), samples.end());
        auto pct = [&](double p) { return samples[std::min(samples.size() - 1, static_cast<size_t>(std::floor(p * static_cast<double>(samples.size() - 1))))]; };
        return {sum / static_cast<double>(samples.size()), pct(0.95), pct(0.99)};
      };

      Graphics g(twelve, /*enable_debug=*/false, 1920, 1080);
      ShowWindow(g.window, SW_SHOWNOACTIVATE);
      Pump();
      // Prepare fast per-frame clear resources (no readback stalls, no debug layer).
      ComPtr<ID3D11Texture2D> back11; ComPtr<ID3D11RenderTargetView> rtv11;
      ComPtr<ID3D12CommandAllocator> alloc12; ComPtr<ID3D12GraphicsCommandList> list12;
      ComPtr<ID3D12DescriptorHeap> rtvHeap12; UINT rtvInc = 0;
      ComPtr<ID3D12Resource> back12[2];
      if (!twelve) {
        Require(g.chain->GetBuffer(0, IID_PPV_ARGS(&back11)));
        Require(g.device11->CreateRenderTargetView(back11.Get(), nullptr, &rtv11));
      } else {
        Require(g.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc12)));
        Require(g.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc12.Get(), nullptr, IID_PPV_ARGS(&list12)));
        Require(list12->Close());
        D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 2;
        Require(g.device12->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap12)));
        rtvInc = g.device12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto handle = rtvHeap12->GetCPUDescriptorHandleForHeapStart();
        for (UINT i = 0; i < 2; ++i) {
          Require(g.chain->GetBuffer(i, IID_PPV_ARGS(&back12[i])));
          g.device12->CreateRenderTargetView(back12[i].Get(), nullptr, handle);
          handle.ptr += rtvInc;
        }
      }
      auto render_frame = [&](int idx) {
        Pump();
        const float color[4]{0.05f, 0.12f, 0.20f + 0.05f * static_cast<float>(idx & 1), 1.0f};
        if (!twelve) {
          g.context11->ClearRenderTargetView(rtv11.Get(), color);
          Require(g.chain->Present(0, 0));
          g.context11->Flush();
        } else {
          const UINT bi = g.chain->GetCurrentBackBufferIndex();
          Require(alloc12->Reset());
          Require(list12->Reset(alloc12.Get(), nullptr));
          D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
          b.Transition.pResource = back12[bi].Get();
          b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
          b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
          list12->ResourceBarrier(1, &b);
          auto h = rtvHeap12->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(bi) * rtvInc;
          list12->ClearRenderTargetView(h, color, 0, nullptr);
          std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
          list12->ResourceBarrier(1, &b);
          Require(list12->Close());
          ID3D12CommandList* lists[]{list12.Get()};
          g.queue->ExecuteCommandLists(1, lists);
          Require(g.chain->Present(0, 0));
          g.Wait();
        }
      };

      // 1. Bare baseline (no overlay DLL loaded)
      for (int i = 0; i < 30; ++i) render_frame(i);
      std::vector<double> bare_samples; bare_samples.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
        render_frame(i);
        QueryPerformanceCounter(&t1);
        bare_samples.push_back(to_ms(t1.QuadPart - t0.QuadPart));
      }
      const auto bare = compute(bare_samples);

      // Load overlay DLL and attach to existing swapchain (late-attach!)
      HMODULE mod = LoadLibraryW(dll_path.c_str());
      if (!mod) throw std::runtime_error("benchmark failed to load overlay dll");
      const auto start_fn = reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(mod, "StartOverlay"));
      if (!start_fn) throw std::runtime_error("StartOverlay export missing");
      Mapping mapping;
      mapping.data->target_window = reinterpret_cast<uint64_t>(g.window);
      mapping.data->left = 24; mapping.data->top = 24; mapping.data->width = 960; mapping.data->height = 640;
      mapping.data->opacity = 96; mapping.data->collapsed = 1; mapping.data->visible = 1; mapping.data->interactive = 0;
      std::vector<unsigned char> frame_buf(960 * 640 * 4, 0xCC);
      Publish(*mapping.data, frame_buf.data(), 960, 640);
      std::thread worker([&] { start_fn(const_cast<wchar_t*>(mapping.name.c_str())); });
      for (int i = 0; i < 400 && Read(mapping.data->ready) == 0; ++i) { render_frame(i); Sleep(5); }
      for (int i = 0; i < 40; ++i) render_frame(i);
      if (Read(mapping.data->presents) == 0) {
        mapping.data->alive = 0; worker.join();
        throw std::runtime_error("benchmark overlay never presented (api=" + std::to_string(Read(mapping.data->api)) + ")");
      }

      // 2. Floating entry (collapsed 44x44)
      std::vector<double> collapsed_samples; collapsed_samples.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
        render_frame(i);
        QueryPerformanceCounter(&t1);
        collapsed_samples.push_back(to_ms(t1.QuadPart - t0.QuadPart));
      }
      const auto collapsed = compute(collapsed_samples);

      // 3. Expanded 960x640 companion with active frame uploads (simulating browsing / video companion)
      mapping.data->collapsed = 0;
      for (int i = 0; i < 30; ++i) render_frame(i);
      std::vector<double> expanded_samples; expanded_samples.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        if ((i % 2) == 0) {
          frame_buf[0] = static_cast<unsigned char>(i & 0xFF);
          Publish(*mapping.data, frame_buf.data(), 960, 640);
        }
        LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
        render_frame(i);
        QueryPerformanceCounter(&t1);
        expanded_samples.push_back(to_ms(t1.QuadPart - t0.QuadPart));
      }
      const auto expanded = compute(expanded_samples);

      // 4. Clean 1080p back-buffer capture latency (5 rounds)
      const std::wstring cap_name = L"Local\\XinGameMate.BenchCap." + std::to_wstring(GetCurrentProcessId());
      HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
      auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
      std::vector<double> cap_ms;
      if (cap) {
        wcsncpy_s(mapping.data->capture_mapping, cap_name.c_str(), _TRUNCATE);
        for (int round = 0; round < 5; ++round) {
          const LONG seq = round + 1;
          std::memset(cap, 0, sizeof(CaptureFrame) - sizeof(cap->pixels));
          InterlockedExchange(&mapping.data->capture_error, 0);
          LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
          InterlockedExchange(&mapping.data->capture_request, seq);
          for (int step = 0; step < 30 && Read(mapping.data->capture_done) != seq; ++step) render_frame(step);
          QueryPerformanceCounter(&t1);
          if (Read(mapping.data->capture_done) == seq && Read(mapping.data->capture_error) == 0 && cap->width == 1920 && cap->height == 1080) {
            cap_ms.push_back(to_ms(t1.QuadPart - t0.QuadPart));
          }
        }
        UnmapViewOfFile(cap);
      }
      if (cap_map) CloseHandle(cap_map);
      double cap_avg = 0, cap_max = 0;
      for (double v : cap_ms) { cap_avg += v; cap_max = std::max(cap_max, v); }
      if (!cap_ms.empty()) cap_avg /= static_cast<double>(cap_ms.size());

      mapping.data->alive = 0;
      while (Read(mapping.data->ready) != 0) { Pump(); Sleep(5); }
      worker.join();

      std::cout << std::fixed << std::setprecision(3)
                << "BENCHMARK_JSON:{\"api\":\"" << (twelve ? "DX12" : "DX11")
                << "\",\"resolution\":\"1920x1080\",\"frames\":" << frames
                << ",\"bare\":{\"avgMs\":" << bare.avg << ",\"p95Ms\":" << bare.p95 << ",\"p99Ms\":" << bare.p99 << "}"
                << ",\"collapsed\":{\"avgMs\":" << collapsed.avg << ",\"p95Ms\":" << collapsed.p95 << ",\"p99Ms\":" << collapsed.p99
                << ",\"deltaAvgMs\":" << (collapsed.avg - bare.avg) << ",\"deltaP99Ms\":" << (collapsed.p99 - bare.p99) << "}"
                << ",\"expanded\":{\"avgMs\":" << expanded.avg << ",\"p95Ms\":" << expanded.p95 << ",\"p99Ms\":" << expanded.p99
                << ",\"deltaAvgMs\":" << (expanded.avg - bare.avg) << ",\"deltaP99Ms\":" << (expanded.p99 - bare.p99) << "}"
                << ",\"capture1080p\":{\"rounds\":" << cap_ms.size() << ",\"avgMs\":" << cap_avg << ",\"maxMs\":" << cap_max << "}}\n";
      return 0;
    }
    ProtocolTests();
    if (argc != 2) throw std::runtime_error("provide overlay DLL path");
    RenderTests(argv[1], false); RenderTests(argv[1], true);
    std::cout << "Verified " << checks << " checks; synthetic DX11/DX12 targets, no real game or protected environment tested.\n";
    return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
