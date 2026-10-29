#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace gamemate::overlay {
constexpr uint32_t kMagic = 0x58474d32;
constexpr uint32_t kProtocol = 4;
constexpr int kMaxWidth = 2048;
constexpr int kMaxHeight = 1536;
constexpr unsigned kInputCapacity = 128;
constexpr UINT kImeUpdate = WM_APP + 41;
constexpr UINT kImeCommit = WM_APP + 42;
constexpr UINT kImeCancel = WM_APP + 43;
constexpr UINT kCaptureLost = WM_APP + 44;
constexpr UINT kExpand = WM_APP + 45;
constexpr UINT kMoveEntry = WM_APP + 46;

struct Input {
  UINT message = 0;
  uint32_t modifiers = 0;
  uint64_t wparam = 0;
  int64_t lparam = 0;
  int x = 0;
  int y = 0;
  unsigned length = 0;
  wchar_t text[128]{};
};

// The host owns this mapping. Neither URLs, credentials nor host methods travel
// through it. Game callbacks only exchange a bounded BGRA frame and input.
struct Shared {
  uint32_t magic = kMagic;
  uint32_t protocol = kProtocol;
  uint32_t size = sizeof(Shared);
  DWORD host_pid = 0;
  uint64_t target_window = 0;
  volatile LONG alive = 1;
  volatile LONG ready = 0;
  volatile LONG error = 0;
  volatile LONG visible = 1;
  volatile LONG interactive = 1;
  volatile LONG collapsed = 0;
  volatile LONG entry_size = 44;
  volatile LONG opacity = 100;
  volatile LONG frame_lock = 0;
  volatile LONG input_lock = 0;
  volatile LONG input_read = 0;
  volatile LONG input_write = 0;
  volatile LONG dropped_inputs = 0;
  volatile LONG presents = 0;
  volatile LONG render_error = 0;
  volatile LONG api = 0;
  volatile LONG fullscreen = 0;
  volatile LONG frame_number = 0;
  int left = 24;
  int top = 24;
  int width = 0;
  int height = 0;
  volatile LONG ime_x = 24;
  volatile LONG ime_y = 110;
  volatile LONG ime_requested = 0;
  volatile LONG ime_active = 0;
  volatile LONG ime_error = 0;
  Input inputs[kInputCapacity]{};
  unsigned char pixels[static_cast<size_t>(kMaxWidth) * kMaxHeight * 4]{};
};

inline LONG Read(volatile LONG& value) { return InterlockedCompareExchange(&value, 0, 0); }
inline bool ValidSize(int width, int height) {
  return width > 0 && height > 0 && width <= kMaxWidth && height <= kMaxHeight;
}
inline bool Valid(const Shared& shared) {
  return shared.magic == kMagic && shared.protocol == kProtocol && shared.size == sizeof(Shared);
}
inline bool Push(Shared& shared, const Input& input) {
  if (InterlockedCompareExchange(&shared.input_lock, 1, 0)) {
    InterlockedIncrement(&shared.dropped_inputs); return false;
  }
  const auto write = Read(shared.input_write);
  const LONG next = (write + 1) % static_cast<LONG>(kInputCapacity);
  const bool available = next != Read(shared.input_read);
  if (available) { shared.inputs[write] = input; InterlockedExchange(&shared.input_write, next); }
  else InterlockedIncrement(&shared.dropped_inputs);
  InterlockedExchange(&shared.input_lock, 0);
  return available;
}
inline bool Pop(Shared& shared, Input& input) {
  const auto read = Read(shared.input_read);
  if (read == Read(shared.input_write)) return false;
  input = shared.inputs[read];
  InterlockedExchange(&shared.input_read, (read + 1) % kInputCapacity);
  return true;
}
inline bool Publish(Shared& shared, const void* pixels, int width, int height) {
  if (!pixels || !ValidSize(width, height) || InterlockedCompareExchange(&shared.frame_lock, 1, 0)) return false;
  std::memcpy(shared.pixels, pixels, static_cast<size_t>(width) * height * 4);
  shared.width = width; shared.height = height;
  InterlockedIncrement(&shared.frame_number);
  InterlockedExchange(&shared.frame_lock, 0);
  return true;
}
}
