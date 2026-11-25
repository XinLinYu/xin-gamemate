#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <thread>
#include <vector>
#include "overlay_protocol.h"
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
void Check(bool condition, const char* text) { if (!condition) throw std::runtime_error(text); ++checks; std::cout << "PASS " << text << '\n'; }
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
  explicit Graphics(bool twelve) {
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{}; wc.lpfnWndProc = TargetProc; wc.hInstance = instance; wc.lpszClassName = L"XinGameMate.OverlayTestTarget"; RegisterClassW(&wc);
    window = CreateWindowW(wc.lpszClassName, L"Xin GameMate graphics verification", WS_OVERLAPPEDWINDOW, 0, 0, 900, 700, nullptr, nullptr, instance, nullptr);
    DXGI_SWAP_CHAIN_DESC desc{}; desc.BufferDesc.Width = 900; desc.BufferDesc.Height = 700; desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = twelve ? 2 : 1; desc.OutputWindow = window; desc.Windowed = TRUE;
    desc.SwapEffect = twelve ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_SEQUENTIAL;
    ComPtr<IDXGISwapChain> initial;
    if (twelve) {
      ComPtr<ID3D12Debug> debug; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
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
}
int wmain(int argc, wchar_t** argv) {
  try {
    if (argc == 2 && std::wstring(argv[1]) == L"--protocol-only") {
      ProtocolTests();
      std::cout << "Verified " << checks << " protocol and candidate-layout checks without activating a window.\n";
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
    ProtocolTests();
    if (argc != 2) throw std::runtime_error("provide overlay DLL path");
    RenderTests(argv[1], false); RenderTests(argv[1], true);
    std::cout << "Verified " << checks << " checks; synthetic DX11/DX12 targets, no real game or protected environment tested.\n";
    return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
