#pragma once

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gamemate::overlay {
constexpr uint32_t kMagic = 0x58474d32;
constexpr uint32_t kProtocol = 11;
constexpr LONG kApiNone = 0;
constexpr LONG kApiD3D9 = 9;
constexpr LONG kApiD3D11 = 11;
constexpr LONG kApiD3D12 = 12;
constexpr LONG kApiOpenGL = 20;
constexpr LONG kApiVulkan = 100;
constexpr int kMaxWidth = 2560;
constexpr int kMaxHeight = 2160;
constexpr int kCaptureMaxEdge = 1920;
constexpr size_t kCaptureBufferBytes = static_cast<size_t>(kCaptureMaxEdge) * kCaptureMaxEdge * 4;
constexpr unsigned kInputCapacity = 128;
constexpr int kCursorSize = 24;
constexpr int kCursorCount = 5;
inline uint64_t PackHwnd(HWND window) {
  return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(window));
}
inline HWND UnpackHwnd(uint64_t value) {
  return reinterpret_cast<HWND>(static_cast<uintptr_t>(value));
}
enum CursorKind : LONG {
  kCursorArrow = 0,
  kCursorSizeWE = 1,
  kCursorSizeNS = 2,
  kCursorSizeNWSE = 3,
  kCursorSizeNESW = 4,
};
constexpr UINT kImeUpdate = WM_APP + 41;
constexpr UINT kImeCommit = WM_APP + 42;
constexpr UINT kImeCancel = WM_APP + 43;
constexpr UINT kCaptureLost = WM_APP + 44;
constexpr UINT kExpand = WM_APP + 45;
constexpr UINT kMoveEntry = WM_APP + 46;
constexpr UINT kHotkeyToggle = WM_APP + 47;
constexpr UINT kHotkeyMode = WM_APP + 48;
constexpr unsigned kCandidateCapacity = 9;
struct Candidates {
  unsigned count = 0, selected = UINT_MAX;
  int measured_width = 0;
  UINT measured_dpi = 96;
  wchar_t text[kCandidateCapacity][128]{};
};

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
  volatile LONG cursor_kind = kCursorArrow;
  volatile LONG frame_lock = 0;
  volatile LONG input_lock = 0;
  volatile LONG input_read = 0;
  volatile LONG input_write = 0;
  volatile LONG dropped_inputs = 0;
  volatile LONG presents = 0;
  volatile LONG present_calls = 0;
  volatile LONG queue_source = 0; // 1: creation/resize, 2: observed inside this chain's Present, 3: observed via exact backbuffer barrier.
  volatile LONG queue_pending = 0;
  volatile LONG vulkan_runtime = 0;
  volatile LONG vulkan_layer = 0;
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
  volatile LONG ime_state = 0;
  volatile LONG ime_conversion = 0;
  volatile LONG ime_layout = 0;
  volatile LONG ime_reassociations = 0;
  volatile LONG ime_previous_self = 0;
  volatile LONG ime_reset_in_update = 0;
  volatile LONG ime_game_associations = 0;
  volatile LONG ime_deferred_associations = 0;
  volatile LONG ime_associate_flags = 0;
  volatile LONG ime_tsf_state = 0;
  volatile LONG ime_tsf_borrowed = 0;
  volatile LONG ime_tsf_reassociations = 0;
  volatile LONG ime_candidate_events = 0;
  volatile LONG ime_candidate_bytes = 0;
  volatile LONG ime_light_theme = 0;
  volatile LONG reserved_flags = 0;
  volatile LONG toggle_modifiers = 0;
  volatile LONG toggle_vk = 0;
  volatile LONG mode_modifiers = 0;
  volatile LONG mode_vk = 0;
  volatile LONG candidate_lock = 0;
  volatile LONG candidate_frame = 0;
  volatile LONG capture_request = 0;
  volatile LONG capture_done = 0;
  volatile LONG capture_error = 0;
  volatile LONG capture_width = 0;
  volatile LONG capture_height = 0;
  wchar_t capture_mapping[96]{};
  Candidates candidates;
  Input inputs[kInputCapacity]{};
  unsigned char pixels[static_cast<size_t>(kMaxWidth) * kMaxHeight * 4]{};
};

// On-demand temporary mapping created only while fulfilling a single clean game-frame capture.
struct CaptureFrame {
  uint32_t magic = kMagic;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t reserved = 0;
  unsigned char pixels[kCaptureBufferBytes]{};
};

// Cross-architecture ABI contract shared verbatim between the x64 host and both
// x64 and x86 overlay DLLs (ADR 0017). Any layout change must preserve exact
// fixed-width alignment on both 32-bit and 64-bit MSVC builds.
static_assert(sizeof(Candidates) == 2320, "Candidates ABI size mismatch across x86/x64");
static_assert(sizeof(Input) == 296, "Input ABI size mismatch across x86/x64");
static_assert(offsetof(Input, wparam) == 8, "Input::wparam ABI offset mismatch");
static_assert(offsetof(Input, lparam) == 16, "Input::lparam ABI offset mismatch");
static_assert(offsetof(Input, text) == 36, "Input::text ABI offset mismatch");
static_assert(offsetof(Shared, target_window) == 16, "Shared::target_window ABI offset mismatch");
static_assert(offsetof(Shared, capture_mapping) == 264, "Shared::capture_mapping ABI offset mismatch");
static_assert(offsetof(Shared, candidates) == 456, "Shared::candidates ABI offset mismatch");
static_assert(offsetof(Shared, inputs) == 2776, "Shared::inputs ABI offset mismatch");
static_assert(offsetof(Shared, pixels) == 40664, "Shared::pixels ABI offset mismatch");
static_assert(sizeof(Shared) == 40664 + static_cast<size_t>(kMaxWidth) * kMaxHeight * 4, "Shared ABI size mismatch across x86/x64");
static_assert(offsetof(CaptureFrame, pixels) == 16, "CaptureFrame::pixels ABI offset mismatch");
static_assert(sizeof(CaptureFrame) == 16 + kCaptureBufferBytes, "CaptureFrame ABI size mismatch across x86/x64");

enum class CapturePixelFormat {
  Bgra8 = 0,
  Rgba8 = 1,
  Rgb10A2 = 2,
  Rgba16F = 3,
};

inline float HalfToFloat(uint16_t h) {
  const uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
  const uint32_t exp = (h >> 10) & 0x1Fu;
  const uint32_t mant = h & 0x03FFu;
  uint32_t bits = 0;
  if (exp == 0) {
    if (mant == 0) bits = sign;
    else {
      uint32_t m = mant;
      int e = -14;
      while ((m & 0x0400u) == 0) { m <<= 1; --e; }
      m &= 0x03FFu;
      bits = sign | (static_cast<uint32_t>(e + 127) << 23) | (m << 13);
    }
  } else if (exp == 31) {
    bits = sign | 0x7F800000u | (mant << 13);
  } else {
    bits = sign | ((exp + 112u) << 23) | (mant << 13);
  }
  float out = 0.0f;
  std::memcpy(&out, &bits, sizeof(out));
  return out;
}

inline unsigned char LinearToSrgbByte(float v) {
  if (!(v > 0.0f)) return 0;
  // Soft Reinhard tone-map for scRGB values > 1.0 so HDR games stay legible.
  if (v > 1.0f) v = v / (1.0f + v * 0.5f);
  v = std::clamp(v, 0.0f, 1.0f);
  const float s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
  return static_cast<unsigned char>(std::clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
}

inline bool WriteCaptureFrame(const wchar_t* mapping_name, const void* src_data, int src_width, int src_height,
                              size_t src_pitch, CapturePixelFormat format, int& out_width, int& out_height,
                              bool flip_y = false) {
  if (!mapping_name || !mapping_name[0] || !src_data || src_width <= 0 || src_height <= 0) return false;
  HANDLE map = OpenFileMappingW(FILE_MAP_WRITE, FALSE, mapping_name);
  if (!map) return false;
  auto* frame = static_cast<CaptureFrame*>(MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(CaptureFrame)));
  if (!frame) { CloseHandle(map); return false; }

  int dst_w = src_width;
  int dst_h = src_height;
  if (dst_w > kCaptureMaxEdge || dst_h > kCaptureMaxEdge) {
    const double scale = static_cast<double>(kCaptureMaxEdge) / static_cast<double>(std::max(dst_w, dst_h));
    dst_w = std::max(1, static_cast<int>(dst_w * scale + 0.5));
    dst_h = std::max(1, static_cast<int>(dst_h * scale + 0.5));
  }

  const auto* base = static_cast<const unsigned char*>(src_data);
  const auto read_bgra = [&](int sx, int sy, unsigned char* dst) {
    const unsigned char* row = base + static_cast<size_t>(sy) * src_pitch;
    if (format == CapturePixelFormat::Bgra8) {
      const unsigned char* p = row + static_cast<size_t>(sx) * 4;
      dst[0] = p[0]; dst[1] = p[1]; dst[2] = p[2]; dst[3] = 255;
    } else if (format == CapturePixelFormat::Rgba8) {
      const unsigned char* p = row + static_cast<size_t>(sx) * 4;
      dst[0] = p[2]; dst[1] = p[1]; dst[2] = p[0]; dst[3] = 255;
    } else if (format == CapturePixelFormat::Rgb10A2) {
      uint32_t v = 0;
      std::memcpy(&v, row + static_cast<size_t>(sx) * 4, 4);
      dst[2] = static_cast<unsigned char>(((v) & 0x3FFu) * 255u / 1023u);
      dst[1] = static_cast<unsigned char>(((v >> 10) & 0x3FFu) * 255u / 1023u);
      dst[0] = static_cast<unsigned char>(((v >> 20) & 0x3FFu) * 255u / 1023u);
      dst[3] = 255;
    } else {
      uint16_t h[4]{};
      std::memcpy(h, row + static_cast<size_t>(sx) * 8, 8);
      dst[2] = LinearToSrgbByte(HalfToFloat(h[0]));
      dst[1] = LinearToSrgbByte(HalfToFloat(h[1]));
      dst[0] = LinearToSrgbByte(HalfToFloat(h[2]));
      dst[3] = 255;
    }
  };

  for (int dy = 0; dy < dst_h; ++dy) {
    int sy = dst_h == src_height ? dy : std::min(src_height - 1, static_cast<int>((static_cast<int64_t>(dy) * src_height) / dst_h));
    if (flip_y) sy = src_height - 1 - sy;
    unsigned char* dst_row = frame->pixels + static_cast<size_t>(dy) * static_cast<size_t>(dst_w) * 4;
    if (dst_w == src_width && format == CapturePixelFormat::Bgra8) {
      std::memcpy(dst_row, base + static_cast<size_t>(sy) * src_pitch, static_cast<size_t>(dst_w) * 4);
      for (int x = 0; x < dst_w; ++x) dst_row[x * 4 + 3] = 255;
    } else {
      for (int dx = 0; dx < dst_w; ++dx) {
        const int sx = dst_w == src_width ? dx : std::min(src_width - 1, static_cast<int>((static_cast<int64_t>(dx) * src_width) / dst_w));
        read_bgra(sx, sy, dst_row + static_cast<size_t>(dx) * 4);
      }
    }
  }
  frame->magic = kMagic;
  frame->width = static_cast<uint32_t>(dst_w);
  frame->height = static_cast<uint32_t>(dst_h);
  UnmapViewOfFile(frame);
  CloseHandle(map);
  out_width = dst_w;
  out_height = dst_h;
  return true;
}

inline LONG Read(volatile LONG& value) { return InterlockedCompareExchange(&value, 0, 0); }
inline bool ReadCandidates(Shared& shared, Candidates& result, LONG* frame = nullptr) {
  if (InterlockedCompareExchange(&shared.candidate_lock, 1, 0)) return false;
  result = shared.candidates;
  if (frame) *frame = Read(shared.candidate_frame);
  InterlockedExchange(&shared.candidate_lock, 0);
  return result.count <= kCandidateCapacity;
}
inline bool WriteCandidates(Shared& shared, const Candidates& value) {
  if (value.count > kCandidateCapacity || InterlockedCompareExchange(&shared.candidate_lock, 1, 0)) return false;
  shared.candidates = value;
  InterlockedIncrement(&shared.candidate_frame);
  InterlockedExchange(&shared.candidate_lock, 0);
  return true;
}
inline RECT CandidateBounds(const Shared& shared, const Candidates& candidates, UINT dpi, const RECT& client) {
  const LONG width = std::min<LONG>(client.right, MulDiv(candidates.measured_width, dpi, candidates.measured_dpi));
  const LONG height = std::min<LONG>(client.bottom, MulDiv(30 * static_cast<int>(candidates.count) + 12, dpi, 96));
  const LONG left = std::clamp(shared.left + shared.ime_x, 0L, std::max(0L, client.right - width));
  LONG top = shared.top + shared.ime_y + MulDiv(4, dpi, 96);
  if (top + height > client.bottom) top -= height + MulDiv(28, dpi, 96);
  top = std::clamp(top, 0L, std::max(0L, client.bottom - height));
  return {left, top, left + width, top + height};
}
inline bool ValidSize(int width, int height) {
  return width > 0 && height > 0 && width <= kMaxWidth && height <= kMaxHeight;
}
inline int EdgeHitTest(int x, int y, int width, int height, UINT dpi) {
  if (x < 0 || y < 0 || x >= width || y >= height || width <= 0 || height <= 0) return 0;
  const int safe_dpi = dpi >= 48 ? static_cast<int>(dpi) : 96;
  const int edge = std::max(4, MulDiv(8, safe_dpi, 96));
  const int corner = std::max(edge, MulDiv(12, safe_dpi, 96));
  const bool left = x < edge;
  const bool right = x >= width - edge;
  const bool top = y < edge;
  const bool bottom = y >= height - edge;
  const bool near_left = x < corner;
  const bool near_right = x >= width - corner;
  const bool near_top = y < corner;
  const bool near_bottom = y >= height - corner;
  if ((left && near_top) || (top && near_left)) return HTTOPLEFT;
  if ((right && near_top) || (top && near_right)) return HTTOPRIGHT;
  if ((left && near_bottom) || (bottom && near_left)) return HTBOTTOMLEFT;
  if ((right && near_bottom) || (bottom && near_right)) return HTBOTTOMRIGHT;
  if (left) return HTLEFT;
  if (right) return HTRIGHT;
  if (top) return HTTOP;
  if (bottom) return HTBOTTOM;
  return 0;
}
inline LONG HitTestToCursorKind(int hit) {
  switch (hit) {
    case HTLEFT:
    case HTRIGHT:
      return kCursorSizeWE;
    case HTTOP:
    case HTBOTTOM:
      return kCursorSizeNS;
    case HTTOPLEFT:
    case HTBOTTOMRIGHT:
      return kCursorSizeNWSE;
    case HTTOPRIGHT:
    case HTBOTTOMLEFT:
      return kCursorSizeNESW;
    default:
      return kCursorArrow;
  }
}
inline LPCWSTR CursorResource(LONG kind) {
  switch (kind) {
    case kCursorSizeWE: return IDC_SIZEWE;
    case kCursorSizeNS: return IDC_SIZENS;
    case kCursorSizeNWSE: return IDC_SIZENWSE;
    case kCursorSizeNESW: return IDC_SIZENESW;
    default: return IDC_ARROW;
  }
}
inline POINT CursorHotspot(LONG kind) {
  return kind == kCursorArrow ? POINT{1, 1} : POINT{kCursorSize / 2, kCursorSize / 2};
}
inline void PaintCursorGlyph(LONG kind, unsigned char* dst_bgra, int stride_bytes) {
  const auto double_arrow_sdf = [](float u, float v) {
    const float au = std::fabs(u);
    const float av = std::fabs(v);
    // Horizontal shaft centered on v=0, plus two opposing arrowheads along +/-u.
    const float shaft = std::min(5.2f - au, 1.35f - av);
    const float head = std::min(std::min(au - 4.2f, 9.6f - au), (9.6f - au) - av);
    return std::max(shaft, head);
  };
  for (int y = 0; y < kCursorSize; ++y) {
    auto* row = dst_bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
    for (int x = 0; x < kCursorSize; ++x) {
      float edge = -10.0f;
      if (kind == kCursorArrow) {
        const float px = static_cast<float>(x) - 1.0f;
        const float py = static_cast<float>(y) - 1.0f;
        edge = std::min(px, std::min(py * 0.75f - px, 20.0f - px * 0.4f - py));
      } else {
        const float dx = static_cast<float>(x) - 11.5f;
        const float dy = static_cast<float>(y) - 11.5f;
        constexpr float kInvSqrt2 = 0.70710678f;
        if (kind == kCursorSizeWE) edge = double_arrow_sdf(dx, dy);
        else if (kind == kCursorSizeNS) edge = double_arrow_sdf(dy, dx);
        else if (kind == kCursorSizeNWSE) edge = double_arrow_sdf((dx + dy) * kInvSqrt2, (-dx + dy) * kInvSqrt2);
        else if (kind == kCursorSizeNESW) edge = double_arrow_sdf((dx - dy) * kInvSqrt2, (dx + dy) * kInvSqrt2);
      }
      // Crisp 1px dark outline + solid white interior (premultiplied BGRA).
      const float alpha_f = std::clamp(edge + 1.15f, 0.0f, 1.0f);
      const float fill_f = std::clamp(edge - 0.15f, 0.0f, 1.0f);
      const auto alpha = static_cast<unsigned char>(alpha_f * 255.0f + 0.5f);
      const auto color = static_cast<unsigned char>(fill_f * alpha_f * 255.0f + 0.5f);
      auto* pixel = row + static_cast<size_t>(x) * 4;
      pixel[0] = color;
      pixel[1] = color;
      pixel[2] = color;
      pixel[3] = alpha;
    }
  }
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
