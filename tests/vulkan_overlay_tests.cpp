#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <fstream>
#include <thread>
#include <vector>
#include <stdexcept>
#include "overlay_protocol.h"
#include "overlay_candidate_layout.h"
using namespace gamemate::overlay;
namespace {
int checks = 0;
bool explicit_layer = true;
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); ++checks; std::cout << "PASS " << message << std::endl; }
void Require(VkResult value) { if (value != VK_SUCCESS && value != VK_SUBOPTIMAL_KHR) throw std::runtime_error("Vulkan result " + std::to_string(value)); }
void Pump() { MSG message{}; while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); } }
bool Focus(HWND window) {
  ShowWindow(window, SW_SHOWNOACTIVATE); ShowWindow(window, SW_SHOW);
  const auto current = GetCurrentThreadId(), foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
  const bool attached = foreground && foreground != current && AttachThreadInput(current, foreground, TRUE);
  BringWindowToTop(window); SetForegroundWindow(window); SetFocus(window);
  if (attached) AttachThreadInput(current, foreground, FALSE);
  return GetForegroundWindow() == window;
}
bool game_key = false, disabled_ime = false, presentation_paused = false, ime_prepared = false;
unsigned game_down = 0, game_up = 0; HKL previous_layout = nullptr; BOOL previous_open = FALSE; DWORD previous_conversion = 0, previous_sentence = 0;
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_APP + 100) return game_key;
  if (message == WM_APP + 101) return MAKELONG(game_down, game_up);
  if (message == WM_APP + 102) { POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}; ClientToScreen(window, &point); HDC dc = GetDC(nullptr); const auto color = GetPixel(dc, point.x, point.y); ReleaseDC(nullptr, dc); return color; }
  if (message == WM_APP + 107) { presentation_paused = wparam != 0; return 1; }
  if (message == WM_APP + 105) { const auto context = ImmGetContext(window); if (context) ImmReleaseContext(window, context); return context ? 1 : 0; }
  if (message == WM_APP + 106) {
    const auto context = ImmGetContext(window); if (!context) return 0; DWORD conversion = 0, sentence = 0; const bool valid = ImmGetConversionStatus(context, &conversion, &sentence) != FALSE;
    const auto value = conversion | (static_cast<uint64_t>(ImmGetOpenStatus(context) != FALSE) << 32) | (static_cast<uint64_t>(valid) << 33); ImmReleaseContext(window, context); return static_cast<LRESULT>(value);
  }
  if (message == WM_APP + 103) {
    std::vector<HKL> layouts(GetKeyboardLayoutList(0, nullptr)); GetKeyboardLayoutList(static_cast<int>(layouts.size()), layouts.data()); HKL chinese = nullptr;
    for (auto layout : layouts) if (PRIMARYLANGID(LOWORD(reinterpret_cast<uintptr_t>(layout))) == LANG_CHINESE) { chinese = layout; break; }
    if (!chinese || ime_prepared) return 0; const auto context = ImmGetContext(window); if (!context) return 0;
    previous_layout = GetKeyboardLayout(0); previous_open = ImmGetOpenStatus(context); ImmGetConversionStatus(context, &previous_conversion, &previous_sentence); ime_prepared = true;
    ActivateKeyboardLayout(chinese, 0); ImmSetConversionStatus(context, IME_CMODE_ALPHANUMERIC, 0); ImmReleaseContext(window, context); return 1;
  }
  if (message == WM_APP + 104 && ime_prepared) {
    ActivateKeyboardLayout(previous_layout, 0); if (const auto context = ImmGetContext(window)) { ImmSetConversionStatus(context, previous_conversion, previous_sentence); ImmSetOpenStatus(context, previous_open); ImmReleaseContext(window, context); } ime_prepared = false; return 1;
  }
  if (message == WM_KEYDOWN && wparam == 'W') game_key = true;
  if (message == WM_KEYUP && wparam == 'W') game_key = false;
  if (message == WM_LBUTTONDOWN) ++game_down;
  if (message == WM_LBUTTONUP) ++game_up;
  if (disabled_ime && (message == WM_IME_SETCONTEXT || message == WM_IME_STARTCOMPOSITION || message == WM_IME_COMPOSITION || message == WM_IME_ENDCOMPOSITION)) return 0;
  return DefWindowProcW(window, message, wparam, lparam);
}
struct LoaderSettingsFixture {
  HKEY original = nullptr, redirected = nullptr;
  std::wstring key, directory; std::filesystem::path settings;
  static std::string Quote(const std::wstring& value) {
    const int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(length, 0); WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), utf8.data(), length, nullptr, nullptr);
    std::string result = "\""; for (const char c : utf8) { if (c == '\\' || c == '"') result += '\\'; result += c; } return result + '"';
  }
  LoaderSettingsFixture(const std::filesystem::path& library, bool match) {
    const auto suffix = std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
    wchar_t temporary[32768]{}, executable[32768]{}; GetTempPathW(static_cast<DWORD>(std::size(temporary)), temporary); GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    directory = std::wstring(temporary) + L"XinGameMate.Vulkan.LoaderTest." + suffix;
    Check(CreateDirectoryW(directory.c_str(), nullptr) != FALSE, "loader test owns its new temporary directory");
    settings = std::filesystem::path(directory) / L"vk_loader_settings.json";
    const auto manifest = library.parent_path() / L"XinGameMate.Vulkan.json";
    std::ofstream output(settings, std::ios::binary); output << "{\"file_format_version\":\"1.0.0\",\"settings_array\":[{\"app_keys\":[" << Quote(std::wstring(executable) + (match ? L"" : L".unimported")) << "],\"layers\":[{\"name\":\"VK_LAYER_XinGameMate_overlay\",\"path\":" << Quote(manifest.wstring()) << ",\"control\":\"on\",\"treat_as_implicit_manifest\":false},{\"control\":\"unordered_layer_location\"}]}]}"; output.close();
    key = L"Software\\XinGameMate\\IsolatedTests\\Vulkan." + suffix;
    Check(RegOpenKeyExW(HKEY_CURRENT_USER, L"", 0, KEY_READ | KEY_WRITE, &original) == ERROR_SUCCESS && RegCreateKeyExW(original, key.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &redirected, nullptr) == ERROR_SUCCESS, "loader test owns an isolated registry subtree");
    Check(RegOverridePredefKey(HKEY_CURRENT_USER, redirected) == ERROR_SUCCESS, "HKCU is redirected only within this verification process");
    HKEY loader = nullptr; Check(RegCreateKeyExW(HKEY_CURRENT_USER, L"SOFTWARE\\Khronos\\Vulkan\\LoaderSettings", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &loader, nullptr) == ERROR_SUCCESS, "isolated loader settings discovery key is created");
    DWORD zero = 0; const auto written = RegSetValueExW(loader, settings.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&zero), sizeof(zero)); RegCloseKey(loader); Check(written == ERROR_SUCCESS, "loader discovers the application-scoped settings through its official registry entry");
  }
  ~LoaderSettingsFixture() { RegOverridePredefKey(HKEY_CURRENT_USER, nullptr); if (redirected) RegCloseKey(redirected); if (original) { RegDeleteTreeW(original, key.c_str()); RegCloseKey(original); } if (!settings.empty()) DeleteFileW(settings.c_str()); if (!directory.empty()) RemoveDirectoryW(directory.c_str()); }
};
struct Target {
  HWND window = nullptr; HMODULE loader = nullptr;
  VkInstance instance = VK_NULL_HANDLE; VkPhysicalDevice physical = VK_NULL_HANDLE; VkDevice device = VK_NULL_HANDLE;
  VkSurfaceKHR surface = VK_NULL_HANDLE; VkSwapchainKHR swap = VK_NULL_HANDLE; VkQueue queue = VK_NULL_HANDLE; uint32_t family = 0;
  VkCommandPool pool = VK_NULL_HANDLE; VkCommandBuffer command = VK_NULL_HANDLE; VkSemaphore acquired = VK_NULL_HANDLE, rendered = VK_NULL_HANDLE; VkFence fence = VK_NULL_HANDLE;
  std::vector<VkImage> images; VkFormat format = VK_FORMAT_UNDEFINED;
  PFN_vkGetInstanceProcAddr gipa = nullptr; PFN_vkGetDeviceProcAddr gdpa = nullptr;
#define INSTANCE_FUNCTIONS(X) X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) X(CreateWin32SurfaceKHR) X(DestroySurfaceKHR) X(CreateDevice)
#define DEVICE_FUNCTIONS(X) X(DestroyDevice) X(GetDeviceQueue) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) X(QueueSubmit) X(QueueWaitIdle) X(DeviceWaitIdle) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer) X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) X(CmdClearColorImage) X(CreateSemaphore) X(DestroySemaphore) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences)
#define DECLARE(name) PFN_vk##name name = nullptr;
  INSTANCE_FUNCTIONS(DECLARE) DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE
  bool serving = false;
  bool benchmark_mode = false;
  explicit Target(bool serve = false, bool bench = false, int width = 900, int height = 700) : serving(serve), benchmark_mode(bench) {
    WNDCLASSW type{}; type.hInstance = GetModuleHandleW(nullptr); type.lpfnWndProc = WindowProc; type.lpszClassName = serve ? L"XinGameMate.OverlayTestTarget" : L"XinGameMate.VulkanVerification"; RegisterClassW(&type);
    window = CreateWindowW(type.lpszClassName, L"Xin GameMate Vulkan verification", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, width, height, nullptr, nullptr, type.hInstance, nullptr);
    if (!bench) {
      const bool focused = window && Focus(window); Pump();
      Check(focused, "isolated Vulkan target owns foreground focus");
    } else {
      ShowWindow(window, SW_SHOWNOACTIVATE); Pump();
    }
    loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); Check(loader != nullptr, "system Vulkan runtime is available");
    gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
    const char* extensions[]{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME}; const char* layer = "VK_LAYER_XinGameMate_overlay";
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.pApplicationName = "XinGameMate verification"; app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; info.pApplicationInfo = &app; info.enabledExtensionCount = 2; info.ppEnabledExtensionNames = extensions; info.enabledLayerCount = explicit_layer ? 1 : 0; info.ppEnabledLayerNames = explicit_layer ? &layer : nullptr;
    Require(create(&info, nullptr, &instance));
#define LOAD(name) name = reinterpret_cast<PFN_vk##name>(gipa(instance, "vk" #name));
    INSTANCE_FUNCTIONS(LOAD)
#undef LOAD
    gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    VkWin32SurfaceCreateInfoKHR win32{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR}; win32.hinstance = type.hInstance; win32.hwnd = window; Require(CreateWin32SurfaceKHR(instance, &win32, nullptr, &surface));
    uint32_t count = 0; Require(EnumeratePhysicalDevices(instance, &count, nullptr)); std::vector<VkPhysicalDevice> physicals(count); Require(EnumeratePhysicalDevices(instance, &count, physicals.data()));
    bool found = false;
    for (auto candidate : physicals) {
      GetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr); std::vector<VkQueueFamilyProperties> families(count); GetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
      for (uint32_t i = 0; i < count; ++i) { VkBool32 supports = VK_FALSE; Require(GetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &supports)); if (supports && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { physical = candidate; family = i; found = true; break; } }
      if (found) break;
    }
    Check(found, "a graphics and presentation queue is selected explicitly");
    const float priority = 1; VkDeviceQueueCreateInfo queues{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; queues.queueFamilyIndex = family; queues.queueCount = 1; queues.pQueuePriorities = &priority;
    const char* swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; device_info.queueCreateInfoCount = 1; device_info.pQueueCreateInfos = &queues; device_info.enabledExtensionCount = 1; device_info.ppEnabledExtensionNames = &swapchain; Require(CreateDevice(physical, &device_info, nullptr, &device));
#define LOAD(name) name = reinterpret_cast<PFN_vk##name>(gdpa(device, "vk" #name));
    DEVICE_FUNCTIONS(LOAD)
#undef LOAD
    GetDeviceQueue(device, family, 0, &queue); CreateChain();
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool_info.queueFamilyIndex = family; pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; Require(CreateCommandPool(device, &pool_info, nullptr, &pool));
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; allocate.commandPool = pool; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = 1; Require(AllocateCommandBuffers(device, &allocate, &command));
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; Require(CreateSemaphore(device, &semaphore, nullptr, &acquired)); Require(CreateSemaphore(device, &semaphore, nullptr, &rendered));
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT; Require(CreateFence(device, &fence_info, nullptr, &fence));
  }
  void CreateChain() {
    if (swap) Require(DeviceWaitIdle(device));
    VkSurfaceCapabilitiesKHR capabilities{}; Require(GetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities));
    uint32_t count = 0; Require(GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr)); std::vector<VkSurfaceFormatKHR> formats(count); Require(GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()));
    const auto chosen = formats.front(); format = chosen.format;
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR}; info.surface = surface; info.minImageCount = std::max(2u, capabilities.minImageCount); if (capabilities.maxImageCount) info.minImageCount = std::min(info.minImageCount, capabilities.maxImageCount);
    info.imageFormat = chosen.format; info.imageColorSpace = chosen.colorSpace; info.imageExtent = capabilities.currentExtent; info.imageArrayLayers = 1; info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; info.preTransform = capabilities.currentTransform; info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; info.presentMode = VK_PRESENT_MODE_FIFO_KHR; info.clipped = VK_TRUE; info.oldSwapchain = swap;
    VkSwapchainKHR created = VK_NULL_HANDLE; Require(CreateSwapchainKHR(device, &info, nullptr, &created)); if (swap) DestroySwapchainKHR(device, swap, nullptr); swap = created;
    Require(GetSwapchainImagesKHR(device, swap, &count, nullptr)); images.resize(count); Require(GetSwapchainImagesKHR(device, swap, &count, images.data()));
  }
  void Present() {
    Require(WaitForFences(device, 1, &fence, VK_TRUE, 1000000000)); uint32_t index = 0; Require(AcquireNextImageKHR(device, swap, 1000000000, acquired, VK_NULL_HANDLE, &index)); Require(ResetFences(device, 1, &fence)); Require(ResetCommandBuffer(command, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT; Require(BeginCommandBuffer(command, &begin));
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; barrier.image = images[index]; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier); const VkClearColorValue green{{0, serving ? 0.0f : 1.0f, 0, 1}}; CmdClearColorImage(command, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &green, 1, &barrier.subresourceRange);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = 0; barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier); Require(EndCommandBuffer(command));
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT; VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &acquired; submit.pWaitDstStageMask = &stage; submit.commandBufferCount = 1; submit.pCommandBuffers = &command; submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &rendered; Require(QueueSubmit(queue, 1, &submit, fence));
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; present.waitSemaphoreCount = 1; present.pWaitSemaphores = &rendered; present.swapchainCount = 1; present.pSwapchains = &swap; present.pImageIndices = &index; Require(QueuePresentKHR(queue, &present)); Require(QueueWaitIdle(queue)); Pump(); if (!benchmark_mode) Sleep(20);
  }
  COLORREF Pixel(int x, int y) { POINT point{x, y}; ClientToScreen(window, &point); HDC dc = GetDC(nullptr); const auto color = GetPixel(dc, point.x, point.y); ReleaseDC(nullptr, dc); return color; }
  ~Target() {
    if (device) { DeviceWaitIdle(device); if (fence) DestroyFence(device, fence, nullptr); if (acquired) DestroySemaphore(device, acquired, nullptr); if (rendered) DestroySemaphore(device, rendered, nullptr); if (pool) DestroyCommandPool(device, pool, nullptr); if (swap) DestroySwapchainKHR(device, swap, nullptr); DestroyDevice(device, nullptr); }
    if (surface) DestroySurfaceKHR(instance, surface, nullptr); if (instance) DestroyInstance(instance, nullptr); if (loader) FreeLibrary(loader); if (window) DestroyWindow(window);
  }
};
}
int wmain(int argc, wchar_t** argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  HANDLE mapping = nullptr; Shared* shared = nullptr; std::thread worker; std::unique_ptr<LoaderSettingsFixture> registry; std::unique_ptr<Target> owned;
  try {
    if (argc >= 3 && std::wstring(argv[1]) == L"--serve") {
      bool reset_ime = false;
      for (int i = 3; i < argc; ++i) { const std::wstring option(argv[i]); if (option == L"--ime-disabled") disabled_ime = true; else if (option == L"--ime-reset") { disabled_ime = true; reset_ime = true; } else if (option == L"--no-present") presentation_paused = true; else throw std::runtime_error("unsupported Vulkan fixture option"); }
      owned = std::make_unique<Target>(true); auto& target = *owned;
      const HIMC original = disabled_ime ? ImmAssociateContext(target.window, nullptr) : nullptr;
      const auto started = GetTickCount64();
      while (GetTickCount64() - started < 120000 && IsWindow(target.window)) { Pump(); if (reset_ime) ImmAssociateContext(target.window, nullptr); if (!presentation_paused) target.Present(); else Sleep(10); }
      if (disabled_ime && IsWindow(target.window)) ImmAssociateContext(target.window, original);
      return 0;
    }
    if (argc >= 3 && std::wstring(argv[1]) == L"--benchmark") {
      const std::filesystem::path overlay_path(argv[2]);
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

      // Use explicit layer only when measuring overlay; bare measures without layer enabled!
      explicit_layer = false;
      Stats bare{};
      {
        auto bare_target = std::make_unique<Target>(false, true, 1280, 720);
        for (int i = 0; i < 30; ++i) bare_target->Present();
        std::vector<double> samples; samples.reserve(frames);
        for (int i = 0; i < frames; ++i) {
          LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
          bare_target->Present();
          QueryPerformanceCounter(&t1);
          samples.push_back(to_ms(t1.QuadPart - t0.QuadPart));
        }
        bare = compute(samples);
      }

      explicit_layer = true;
      owned = std::make_unique<Target>(false, true, 1280, 720);
      auto& target = *owned;
      const auto library = GetModuleHandleW(overlay_path.filename().c_str());
      if (!library) throw std::runtime_error("Vulkan benchmark layer not loaded");
      const auto start_fn = reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(library, "StartOverlay"));
      const std::wstring name = L"Local\\XinGameMate.VulkanBench." + std::to_wstring(GetCurrentProcessId());
      mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name.c_str());
      shared = mapping ? static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr;
      if (!shared) throw std::runtime_error("Vulkan benchmark mapping failed");
      new (shared) Shared;
      shared->host_pid = GetCurrentProcessId();
      shared->target_window = reinterpret_cast<uint64_t>(target.window);
      shared->left = 24; shared->top = 24; shared->width = 960; shared->height = 640;
      shared->opacity = 96; shared->collapsed = 1; shared->visible = 1; shared->interactive = 0;
      std::vector<unsigned char> frame_buf(960 * 640 * 4, 0xCC);
      Publish(*shared, frame_buf.data(), 960, 640);
      worker = std::thread([&] { start_fn(const_cast<wchar_t*>(name.c_str())); });
      for (int i = 0; i < 400 && Read(shared->ready) == 0; ++i) { target.Present(); Sleep(5); }
      for (int i = 0; i < 30; ++i) target.Present();
      if (Read(shared->presents) == 0) throw std::runtime_error("Vulkan benchmark overlay never presented");

      std::vector<double> col_samples; col_samples.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
        target.Present();
        QueryPerformanceCounter(&t1);
        col_samples.push_back(to_ms(t1.QuadPart - t0.QuadPart));
      }
      const auto collapsed = compute(col_samples);

      shared->collapsed = 0;
      for (int i = 0; i < 30; ++i) target.Present();
      std::vector<double> exp_samples; exp_samples.reserve(frames);
      for (int i = 0; i < frames; ++i) {
        if ((i % 2) == 0) {
          frame_buf[0] = static_cast<unsigned char>(i & 0xFF);
          Publish(*shared, frame_buf.data(), 960, 640);
        }
        LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
        target.Present();
        QueryPerformanceCounter(&t1);
        exp_samples.push_back(to_ms(t1.QuadPart - t0.QuadPart));
      }
      const auto expanded = compute(exp_samples);

      const std::wstring cap_name = L"Local\\XinGameMate.VkBenchCap." + std::to_wstring(GetCurrentProcessId());
      HANDLE cap_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          static_cast<DWORD>(sizeof(CaptureFrame)), cap_name.c_str());
      auto* cap = cap_map ? static_cast<CaptureFrame*>(MapViewOfFile(cap_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CaptureFrame))) : nullptr;
      std::vector<double> cap_ms;
      if (cap) {
        wcsncpy_s(shared->capture_mapping, cap_name.c_str(), _TRUNCATE);
        for (int round = 0; round < 5; ++round) {
          const LONG seq = round + 1;
          std::memset(cap, 0, sizeof(CaptureFrame) - sizeof(cap->pixels));
          InterlockedExchange(&shared->capture_error, 0);
          LARGE_INTEGER t0{}, t1{}; QueryPerformanceCounter(&t0);
          InterlockedExchange(&shared->capture_request, seq);
          for (int step = 0; step < 30 && Read(shared->capture_done) != seq; ++step) target.Present();
          QueryPerformanceCounter(&t1);
          if (Read(shared->capture_done) == seq && Read(shared->capture_error) == 0 && cap->width > 0 && cap->height > 0) {
            cap_ms.push_back(to_ms(t1.QuadPart - t0.QuadPart));
          }
        }
        UnmapViewOfFile(cap);
      }
      if (cap_map) CloseHandle(cap_map);
      double cap_avg = 0, cap_max = 0;
      for (double v : cap_ms) { cap_avg += v; cap_max = std::max(cap_max, v); }
      if (!cap_ms.empty()) cap_avg /= static_cast<double>(cap_ms.size());

      shared->alive = 0;
      while (Read(shared->ready) != 0) { Pump(); Sleep(5); }
      worker.join();
      UnmapViewOfFile(shared); shared = nullptr; CloseHandle(mapping); mapping = nullptr;
      owned.reset();
      std::cout << std::fixed << std::setprecision(3)
                << "BENCHMARK_JSON:{\"api\":\"Vulkan\",\"resolution\":\"1280x720\",\"frames\":" << frames
                << ",\"bare\":{\"avgMs\":" << bare.avg << ",\"p95Ms\":" << bare.p95 << ",\"p99Ms\":" << bare.p99 << "}"
                << ",\"collapsed\":{\"avgMs\":" << collapsed.avg << ",\"p95Ms\":" << collapsed.p95 << ",\"p99Ms\":" << collapsed.p99
                << ",\"deltaAvgMs\":" << (collapsed.avg - bare.avg) << ",\"deltaP99Ms\":" << (collapsed.p99 - bare.p99) << "}"
                << ",\"expanded\":{\"avgMs\":" << expanded.avg << ",\"p95Ms\":" << expanded.p95 << ",\"p99Ms\":" << expanded.p99
                << ",\"deltaAvgMs\":" << (expanded.avg - bare.avg) << ",\"deltaP99Ms\":" << (expanded.p99 - bare.p99) << "}"
                << ",\"capture\":{\"rounds\":" << cap_ms.size() << ",\"avgMs\":" << cap_avg << ",\"maxMs\":" << cap_max << "}}\n";
      return 0;
    }
    const bool loader_test = argc == 3 && (std::wstring(argv[1]) == L"--loader-allowed" || std::wstring(argv[1]) == L"--loader-unimported");
    const bool unimported = loader_test && std::wstring(argv[1]) == L"--loader-unimported";
    Check(argc == 2 || loader_test, "explicit overlay library path supplied"); const std::filesystem::path overlay_path(argv[loader_test ? 2 : 1]);
    if (loader_test) { explicit_layer = false; registry = std::make_unique<LoaderSettingsFixture>(overlay_path, !unimported); }
    owned = std::make_unique<Target>(); auto& target = *owned;
    for (unsigned i = 0; i < 3; ++i) target.Present();
    Check(GetGValue(target.Pixel(32, 32)) > 240, "Vulkan target presents its own green scene before host attachment");
    const auto library = GetModuleHandleW(overlay_path.filename().c_str());
    if (unimported) { Check(library == nullptr, "the companion DLL is not loaded at all into an unmatched application"); owned.reset(); registry.reset(); return 0; }
    Check(library != nullptr, "official loader has loaded the companion Layer");
    const auto start = reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(library, "StartOverlay")); Check(start != nullptr, "Layer shares the existing host worker entry");
    const std::wstring name = L"Local\\XinGameMate.VulkanTest." + std::to_wstring(GetCurrentProcessId());
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name.c_str()); shared = mapping ? static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr; Check(shared != nullptr, "bounded host frame mapping created"); new(shared) Shared; shared->host_pid = GetCurrentProcessId(); shared->target_window = reinterpret_cast<uint64_t>(target.window);
    std::vector<unsigned char> red(256 * 128 * 4); for (size_t i = 0; i < red.size(); i += 4) { red[i + 2] = red[i + 3] = 255; } Check(Publish(*shared, red.data(), 256, 128), "companion BGRA frame is published");
    DWORD result = ERROR_IO_PENDING; worker = std::thread([&] { result = start(const_cast<wchar_t*>(name.c_str())); });
    for (unsigned i = 0; i < 500 && Read(shared->ready) == 0; ++i) { Pump(); Sleep(10); }
    Check(Read(shared->ready) == 1, "Vulkan overlay input and frame worker becomes ready");
    for (unsigned i = 0; i < 6; ++i) target.Present();
    Check(Read(shared->render_error) == 0 && Read(shared->presents) > 0 && Read(shared->api) == 100, "existing Vulkan swap chain accepts the host without recreation");
    Check(Read(shared->presents) == Read(shared->present_calls), "Vulkan WSI nested DXGI calls do not duplicate the overlay or change its backend");
    Check(GetRValue(target.Pixel(32, 32)) > 240 && GetGValue(target.Pixel(32, 32)) < 10, "the companion red pixels are actually displayed over Vulkan");
    Check(GetGValue(target.Pixel(350, 250)) > 240, "pixels outside the companion retain the game scene");
    Candidates candidates; candidates.count = 2; candidates.selected = 0; wcscpy_s(candidates.text[0], L"中文"); wcscpy_s(candidates.text[1], L"候选"); Check(MeasureCandidates(candidates, GetDpiForWindow(target.window)), "candidate fixture uses the normal font metrics");
    shared->ime_requested = 1; SendMessageW(target.window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(32, 32)); SendMessageW(target.window, WM_LBUTTONUP, 0, MAKELPARAM(32, 32)); SendMessageW(target.window, RegisterWindowMessageW(L"XinGameMate.Overlay.IME.v1"), 7, 0);
    shared->ime_x = 300; shared->ime_y = 100; WriteCandidates(*shared, candidates);
    for (unsigned i = 0; i < 4; ++i) target.Present();
    const auto candidate = target.Pixel(330, 144);
    const int cr = static_cast<int>(GetRValue(candidate)), cg = static_cast<int>(GetGValue(candidate)), cb = static_cast<int>(GetBValue(candidate));
    Check((cr != 0 || cg != 255 || cb != 0) && (cr > 12 || cg > 12 || cb > 12) && !(cr == 0 && cb == 0) && cg < 230, "Vulkan draws the same Chinese candidate bitmap outside the browser rectangle");
    shared->ime_requested = 0; WriteCandidates(*shared, {}); for (unsigned i = 0; i < 4; ++i) target.Present(); Check(GetRValue(target.Pixel(330, 144)) < 10 && GetGValue(target.Pixel(330, 144)) > 240, "closing Vulkan candidates restores the actual game pixels");
    shared->opacity = 50; for (unsigned i = 0; i < 4; ++i) target.Present();
    const auto mixed = target.Pixel(32, 32); Check(GetRValue(mixed) > 110 && GetGValue(mixed) > 110, "Vulkan premultiplied opacity preserves the game underneath");
    shared->opacity = 100; shared->collapsed = 1; for (unsigned i = 0; i < 4; ++i) target.Present();
    Check(GetRValue(target.Pixel(32, 32)) > 240 && GetGValue(target.Pixel(90, 32)) > 240, "Vulkan floating entry crops without shrinking the browser frame");
    shared->collapsed = 0; SetWindowPos(target.window, nullptr, 40, 40, 820, 640, SWP_NOZORDER | SWP_NOACTIVATE); Pump(); target.CreateChain(); for (unsigned i = 0; i < 4; ++i) target.Present();
    Check(GetRValue(target.Pixel(32, 32)) > 240, "Vulkan swap-chain replacement restores the companion");
    shared->alive = 0; while (Read(shared->ready) != 0) { Pump(); Sleep(10); } worker.join(); Check(result == ERROR_SUCCESS, "host disconnect ends its worker normally");
    for (unsigned i = 0; i < 3; ++i) target.Present(); Check(GetGValue(target.Pixel(32, 32)) > 240, "Vulkan game continues without companion pixels after host exit");
    for (size_t i = 0; i < red.size(); i += 4) { red[i] = 255; red[i + 2] = 0; }
    shared->frame_number = 0; Check(Publish(*shared, red.data(), 256, 128), "restarted host publishes a different frame with a reused frame number");
    shared->alive = 1; shared->presents = 0; worker = std::thread([&] { result = start(const_cast<wchar_t*>(name.c_str())); });
    for (unsigned i = 0; i < 500 && Read(shared->ready) == 0; ++i) { Pump(); Sleep(10); } for (unsigned i = 0; i < 4; ++i) target.Present();
    Check(Read(shared->presents) > 0 && GetBValue(target.Pixel(32, 32)) > 240 && GetRValue(target.Pixel(32, 32)) < 10, "host restart reconnects to the existing Vulkan swap chain without reusing stale content");
    shared->alive = 0; while (Read(shared->ready) != 0) { Pump(); Sleep(10); } worker.join();
    Require(target.DeviceWaitIdle(target.device)); target.DestroySwapchainKHR(target.device, target.swap, nullptr); target.swap = VK_NULL_HANDLE;
    shared->alive = 1; shared->presents = 0; worker = std::thread([&] { result = start(const_cast<wchar_t*>(name.c_str())); });
    for (unsigned i = 0; i < 500 && Read(shared->ready) == 0; ++i) { Pump(); Sleep(10); }
    Check(Read(shared->ready) == 1 && Read(shared->vulkan_layer) == 1 && Read(shared->presents) == 0, "a preloaded Vulkan instance awaiting its first swap chain is not misreported as needing restart");
    target.CreateChain(); for (unsigned i = 0; i < 4; ++i) target.Present(); Check(GetBValue(target.Pixel(32, 32)) > 240, "creating the delayed Vulkan swap chain continues the same host connection");
    shared->alive = 0; while (Read(shared->ready) != 0) { Pump(); Sleep(10); } worker.join(); UnmapViewOfFile(shared); shared = nullptr; CloseHandle(mapping); mapping = nullptr;
    std::cout << "Verified " << checks << " Vulkan checks; synthetic target only.\n"; return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    if (owned && owned->window) {
      const auto p32 = owned->Pixel(32, 32), p100 = owned->Pixel(100, 80), p350 = owned->Pixel(350, 250);
      RECT cr{}; GetClientRect(owned->window, &cr);
      std::cerr << "Vulkan pixel diagnostic: (32,32)=RGB(" << static_cast<int>(GetRValue(p32)) << "," << static_cast<int>(GetGValue(p32)) << "," << static_cast<int>(GetBValue(p32))
                << ") (100,80)=RGB(" << static_cast<int>(GetRValue(p100)) << "," << static_cast<int>(GetGValue(p100)) << "," << static_cast<int>(GetBValue(p100))
                << ") (350,250)=RGB(" << static_cast<int>(GetRValue(p350)) << "," << static_cast<int>(GetGValue(p350)) << "," << static_cast<int>(GetBValue(p350))
                << ") format=" << owned->format << " client=" << cr.right << "x" << cr.bottom << " dpi=" << GetDpiForWindow(owned->window)
                << " heybox_layer=" << (GetModuleHandleW(L"overlay-vk-layer.dll") != nullptr) << '\n';
    }
    if (shared) std::cerr << "Vulkan diagnostic: api=" << Read(shared->api) << " ready=" << Read(shared->ready) << " render_error=" << std::hex << Read(shared->render_error) << std::dec << " calls=" << Read(shared->present_calls) << " draws=" << Read(shared->presents) << " queue_pending=" << Read(shared->queue_pending) << '\n';
    if (shared) { shared->alive = 0; while (Read(shared->ready) == 1) { Pump(); Sleep(10); } } if (worker.joinable()) worker.join(); if (shared) UnmapViewOfFile(shared); if (mapping) CloseHandle(mapping); return 1;
  }
}
