#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include "overlay_protocol.h"

namespace gamemate {
inline constexpr int kLegacyDefaultCompanionWidthDip = 640;
inline constexpr int kLegacyDefaultCompanionHeightDip = 480;
inline constexpr int kDefaultCompanionWidthDip = 960;
inline constexpr int kDefaultCompanionHeightDip = 640;
inline constexpr int kCompanionSettingsVersion = 2;

struct WindowPlacement {
  int left = 24, top = 24, width = kDefaultCompanionWidthDip, height = kDefaultCompanionHeightDip, dpi = 96;
  bool saved = false;
};
struct CompanionSettings {
  WindowPlacement desktop, game;
  int opacity = 100;
  bool migrated_legacy_default = false;
};

inline bool IsLegacyDefaultPlacementSize(const WindowPlacement& p) {
  const int expected_w = MulDiv(kLegacyDefaultCompanionWidthDip, p.dpi, 96);
  const int expected_h = MulDiv(kLegacyDefaultCompanionHeightDip, p.dpi, 96);
  return std::abs(p.width - expected_w) <= 2 && std::abs(p.height - expected_h) <= 2;
}

inline RECT FitCompanionBounds(RECT bounds, const RECT& area, int min_width = 400, int min_height = 300) {
  const LONG available_width = std::max(1L, area.right - area.left), available_height = std::max(1L, area.bottom - area.top);
  const LONG max_width = std::min<LONG>(overlay::kMaxWidth, available_width), max_height = std::min<LONG>(overlay::kMaxHeight, available_height);
  const LONG width = std::clamp(bounds.right - bounds.left, std::min<LONG>(min_width, max_width), max_width);
  const LONG height = std::clamp(bounds.bottom - bounds.top, std::min<LONG>(min_height, max_height), max_height);
  const LONG left = std::clamp(bounds.left, area.left, area.right - width), top = std::clamp(bounds.top, area.top, area.bottom - height);
  return {left, top, left + width, top + height};
}

inline RECT DefaultCompanionBounds(const RECT& area, int dpi, bool game_area) {
  const LONG min_width = MulDiv(400, dpi, 96), min_height = MulDiv(300, dpi, 96);
  const LONG available_width = std::max(1L, area.right - area.left);
  const LONG available_height = std::max(1L, area.bottom - area.top);
  LONG width = MulDiv(kDefaultCompanionWidthDip, dpi, 96);
  LONG height = MulDiv(kDefaultCompanionHeightDip, dpi, 96);
  if (game_area) {
    const LONG cap_width = std::max(min_width, available_width * 72 / 100);
    const LONG cap_height = std::max(min_height, available_height * 78 / 100);
    width = std::min(width, cap_width);
    height = std::min(height, cap_height);
  }
  const LONG max_width = std::min<LONG>(overlay::kMaxWidth, available_width);
  const LONG max_height = std::min<LONG>(overlay::kMaxHeight, available_height);
  width = std::clamp(width, std::min(min_width, max_width), max_width);
  height = std::clamp(height, std::min(min_height, max_height), max_height);
  const LONG left = area.left + (available_width - width) / 2;
  const LONG top = area.top + (available_height - height) / 2;
  return FitCompanionBounds({left, top, left + width, top + height}, area, min_width, min_height);
}

inline std::string EncodeCompanionSettings(const CompanionSettings& settings) {
  std::ostringstream text;
  text << kCompanionSettingsVersion << ' ' << settings.opacity;
  for (const auto& p : {settings.desktop, settings.game}) text << ' ' << p.saved << ' ' << p.left << ' ' << p.top << ' ' << p.width << ' ' << p.height << ' ' << p.dpi;
  return text.str();
}
inline std::optional<CompanionSettings> DecodeCompanionSettings(const std::string& value) {
  std::istringstream text(value); CompanionSettings settings; int version = 0;
  if (!(text >> version >> settings.opacity) || (version != 1 && version != kCompanionSettingsVersion) || settings.opacity < 30 || settings.opacity > 100) return {};
  for (auto* p : {&settings.desktop, &settings.game}) {
    int saved = 0;
    if (!(text >> saved >> p->left >> p->top >> p->width >> p->height >> p->dpi) || (saved != 0 && saved != 1) ||
        p->left < -100000 || p->left > 100000 || p->top < -100000 || p->top > 100000 ||
        p->width < 1 || p->width > overlay::kMaxWidth || p->height < 1 || p->height > overlay::kMaxHeight || p->dpi < 48 || p->dpi > 768) return {};
    p->saved = saved != 0;
    if (version == 1 && (!p->saved || IsLegacyDefaultPlacementSize(*p))) {
      if (p->saved) settings.migrated_legacy_default = true;
      p->saved = false;
      p->width = kDefaultCompanionWidthDip;
      p->height = kDefaultCompanionHeightDip;
      p->dpi = 96;
    }
  }
  text >> std::ws;
  return text.eof() ? std::optional(settings) : std::nullopt;
}

struct Shortcut { UINT modifiers = 0, key = 0; };
inline std::optional<Shortcut> ParseShortcut(std::string_view value) {
  Shortcut result; size_t offset = 0;
  while (true) {
    const auto end = value.find('+', offset);
    const auto part = value.substr(offset, end == std::string_view::npos ? end : end - offset);
    if (end == std::string_view::npos) {
      if (part.size() == 1 && ((part[0] >= 'A' && part[0] <= 'Z') || (part[0] >= '0' && part[0] <= '9'))) result.key = part[0];
      else if (part == "Space") result.key = VK_SPACE;
      else if (part == "Enter") result.key = VK_RETURN;
      else if (part == "Tab") result.key = VK_TAB;
      else if (part == "Home") result.key = VK_HOME;
      else if (part == "End") result.key = VK_END;
      else if (part == "PageUp") result.key = VK_PRIOR;
      else if (part == "PageDown") result.key = VK_NEXT;
      else if (part == "ArrowUp") result.key = VK_UP;
      else if (part == "ArrowDown") result.key = VK_DOWN;
      else if (part == "ArrowLeft") result.key = VK_LEFT;
      else if (part == "ArrowRight") result.key = VK_RIGHT;
      else if (part.size() >= 2 && part.size() <= 3 && part[0] == 'F') {
        unsigned number = 0;
        for (const char digit : part.substr(1)) { if (digit < '0' || digit > '9') return {}; number = number * 10 + digit - '0'; }
        if (number >= 1 && number <= 24 && number != 12 && part[1] != '0') result.key = VK_F1 + number - 1;
      }
      break;
    }
    const UINT modifier = part == "Ctrl" ? MOD_CONTROL : part == "Alt" ? MOD_ALT : part == "Shift" ? MOD_SHIFT : part == "Win" ? MOD_WIN : 0;
    if (!modifier || (result.modifiers & modifier)) return {};
    result.modifiers |= modifier; offset = end + 1;
  }
  return result.modifiers && result.key ? std::optional(result) : std::nullopt;
}
inline bool SameShortcut(const Shortcut& first, const Shortcut& second) { return first.key == second.key && first.modifiers == second.modifiers; }

struct RawHotkeyTracker {
  bool lctrl = false, rctrl = false;
  bool lalt = false, ralt = false;
  bool lshift = false, rshift = false;
  bool lwin = false, rwin = false;
  bool toggle_down = false, mode_down = false;

  UINT Modifiers() const {
    UINT mods = 0;
    if (lctrl || rctrl) mods |= MOD_CONTROL;
    if (lalt || ralt) mods |= MOD_ALT;
    if (lshift || rshift) mods |= MOD_SHIFT;
    if (lwin || rwin) mods |= MOD_WIN;
    return mods;
  }

  void Reset() {
    lctrl = rctrl = lalt = ralt = lshift = rshift = lwin = rwin = false;
    toggle_down = mode_down = false;
  }

  void ReconcileReleased(bool ctrl_down, bool alt_down, bool shift_down, bool win_down) {
    if (!ctrl_down) { lctrl = false; rctrl = false; }
    if (!alt_down) { lalt = false; ralt = false; }
    if (!shift_down) { lshift = false; rshift = false; }
    if (!win_down) { lwin = false; rwin = false; }
  }

  // Returns: 0 = none, 1 = toggle shortcut triggered, 2 = mode shortcut triggered.
  int Process(USHORT vkey, USHORT make_code, USHORT flags,
              const std::optional<Shortcut>& toggle,
              const std::optional<Shortcut>& mode) {
    if (vkey == 0 || vkey >= 255) return 0;
    const bool up = (flags & RI_KEY_BREAK) != 0;
    const bool e0 = (flags & RI_KEY_E0) != 0;
    if (vkey == VK_CONTROL) { (e0 ? rctrl : lctrl) = !up; return 0; }
    if (vkey == VK_LCONTROL) { lctrl = !up; return 0; }
    if (vkey == VK_RCONTROL) { rctrl = !up; return 0; }
    if (vkey == VK_MENU) { (e0 ? ralt : lalt) = !up; return 0; }
    if (vkey == VK_LMENU) { lalt = !up; return 0; }
    if (vkey == VK_RMENU) { ralt = !up; return 0; }
    if (vkey == VK_SHIFT) {
      const bool right = make_code == 0x36;
      (right ? rshift : lshift) = !up;
      return 0;
    }
    if (vkey == VK_LSHIFT) { lshift = !up; return 0; }
    if (vkey == VK_RSHIFT) { rshift = !up; return 0; }
    if (vkey == VK_LWIN) { lwin = !up; return 0; }
    if (vkey == VK_RWIN) { rwin = !up; return 0; }

    if (up) {
      if (toggle && vkey == toggle->key) toggle_down = false;
      if (mode && vkey == mode->key) mode_down = false;
      return 0;
    }
    const UINT mods = Modifiers();
    if (toggle && vkey == toggle->key) {
      const bool fire = !toggle_down && mods == toggle->modifiers;
      toggle_down = true;
      return fire ? 1 : 0;
    }
    if (mode && vkey == mode->key) {
      const bool fire = !mode_down && mods == mode->modifiers;
      mode_down = true;
      return fire ? 2 : 0;
    }
    return 0;
  }
};
}  // namespace gamemate
