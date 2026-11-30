#pragma once

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include "overlay_protocol.h"

namespace gamemate {
inline constexpr int kLegacyDefaultCompanionWidthDip = 640;
inline constexpr int kLegacyDefaultCompanionHeightDip = 480;
inline constexpr int kDefaultCompanionWidthDip = 440;
inline constexpr int kDefaultCompanionHeightDip = 780;
inline constexpr int kMinCompanionWidthDip = 320;
inline constexpr int kMinCompanionHeightDip = 300;
inline constexpr int kDefaultPortraitMinWidthDip = 360;
inline constexpr int kDefaultPortraitMinHeightDip = 480;
inline constexpr int kDefaultCompanionRightMarginDip = 24;
inline constexpr int kRatioScale = 10000;
inline constexpr int kDefaultCompanionHeightBp = 7300;   // 73% of game height
inline constexpr int kDefaultCompanionAspectBp = 5625;   // 9:16 portrait aspect
inline constexpr int kMinCompanionAspectBp = 1000;       // 1:10 narrow guard
inline constexpr int kMaxCompanionAspectBp = 100000;     // 10:1 wide guard
inline constexpr int kCompanionSettingsVersion = 3;

struct WindowPlacement {
  int left = 24, top = 24, width = kDefaultCompanionWidthDip, height = kDefaultCompanionHeightDip, dpi = 96;
  bool saved = false;
};

// Resolution-independent placement relative to the target game client area.
// Stored in integer basis points (1/10000) to avoid locale-dependent float I/O.
struct GameWindowPlacement {
  int height_bp = kDefaultCompanionHeightBp;
  int aspect_bp = kDefaultCompanionAspectBp;
  int align_x_bp = kRatioScale;
  int align_y_bp = kRatioScale / 2;
  bool saved = false;
};

struct CompanionSettings {
  WindowPlacement desktop;
  GameWindowPlacement game;
  int opacity = 100;
  bool migrated_legacy_default = false;
};

inline RECT FitCompanionBounds(RECT bounds, const RECT& area,
                               int min_width = kMinCompanionWidthDip,
                               int min_height = kMinCompanionHeightDip) {
  const LONG available_width = std::max(1L, area.right - area.left);
  const LONG available_height = std::max(1L, area.bottom - area.top);
  const LONG max_width = std::min<LONG>(overlay::kMaxWidth, available_width);
  const LONG max_height = std::min<LONG>(overlay::kMaxHeight, available_height);
  const LONG width = std::clamp(bounds.right - bounds.left, std::min<LONG>(min_width, max_width), max_width);
  const LONG height = std::clamp(bounds.bottom - bounds.top, std::min<LONG>(min_height, max_height), max_height);
  const LONG left = std::clamp(bounds.left, area.left, area.right - width);
  const LONG top = std::clamp(bounds.top, area.top, area.bottom - height);
  return {left, top, left + width, top + height};
}

inline RECT DefaultCompanionBounds(const RECT& area, int dpi, bool game_area) {
  const int safe_dpi = dpi >= 48 ? dpi : 96;
  const LONG min_width = MulDiv(kDefaultPortraitMinWidthDip, safe_dpi, 96);
  const LONG min_height = MulDiv(kDefaultPortraitMinHeightDip, safe_dpi, 96);
  const LONG hard_min_width = MulDiv(kMinCompanionWidthDip, safe_dpi, 96);
  const LONG hard_min_height = MulDiv(kMinCompanionHeightDip, safe_dpi, 96);
  const LONG available_width = std::max(1L, area.right - area.left);
  const LONG available_height = std::max(1L, area.bottom - area.top);
  const LONG max_width = std::min<LONG>(overlay::kMaxWidth, available_width);
  const LONG max_height = std::min<LONG>(overlay::kMaxHeight, available_height);

  LONG height = static_cast<LONG>(std::lround(static_cast<double>(available_height) * kDefaultCompanionHeightBp / kRatioScale));
  height = std::clamp(height, std::min(min_height, max_height), max_height);
  LONG width = static_cast<LONG>(std::lround(static_cast<double>(height) * kDefaultCompanionAspectBp / kRatioScale));
  const LONG width_cap = game_area ? std::max(min_width, available_width * 72 / 100) : max_width;
  width = std::clamp(width, std::min(min_width, max_width), std::min(width_cap, max_width));

  const LONG margin = MulDiv(kDefaultCompanionRightMarginDip, safe_dpi, 96);
  const LONG slack_x = std::max(0L, available_width - width);
  const LONG right_margin = slack_x >= margin * 2 ? margin : slack_x / 2;
  const LONG left = area.right - width - right_margin;
  const LONG top = area.top + (available_height - height) / 2;
  return FitCompanionBounds({left, top, left + width, top + height}, area, hard_min_width, hard_min_height);
}

inline GameWindowPlacement CaptureGamePlacement(const RECT& bounds, const RECT& area) {
  const LONG area_width = std::max(1L, area.right - area.left);
  const LONG area_height = std::max(1L, area.bottom - area.top);
  const LONG width = std::max(1L, bounds.right - bounds.left);
  const LONG height = std::max(1L, bounds.bottom - bounds.top);
  const int height_bp = std::clamp(
      static_cast<int>(std::lround(static_cast<double>(height) * kRatioScale / area_height)),
      1, kRatioScale);
  const int aspect_bp = std::clamp(
      static_cast<int>(std::lround(static_cast<double>(width) * kRatioScale / height)),
      kMinCompanionAspectBp, kMaxCompanionAspectBp);
  const LONG slack_x = std::max(0L, area_width - width);
  const LONG slack_y = std::max(0L, area_height - height);
  const int align_x_bp = slack_x > 0
      ? std::clamp(static_cast<int>(std::lround(static_cast<double>(bounds.left - area.left) * kRatioScale / slack_x)), 0, kRatioScale)
      : kRatioScale / 2;
  const int align_y_bp = slack_y > 0
      ? std::clamp(static_cast<int>(std::lround(static_cast<double>(bounds.top - area.top) * kRatioScale / slack_y)), 0, kRatioScale)
      : kRatioScale / 2;
  return {height_bp, aspect_bp, align_x_bp, align_y_bp, true};
}

inline RECT RestoreGameBounds(const GameWindowPlacement& placement, const RECT& area, int dpi) {
  const int safe_dpi = dpi >= 48 ? dpi : 96;
  if (!placement.saved) return DefaultCompanionBounds(area, safe_dpi, true);
  const LONG min_width = MulDiv(kMinCompanionWidthDip, safe_dpi, 96);
  const LONG min_height = MulDiv(kMinCompanionHeightDip, safe_dpi, 96);
  const LONG available_width = std::max(1L, area.right - area.left);
  const LONG available_height = std::max(1L, area.bottom - area.top);
  const LONG max_width = std::min<LONG>(overlay::kMaxWidth, available_width);
  const LONG max_height = std::min<LONG>(overlay::kMaxHeight, available_height);

  LONG height = static_cast<LONG>(std::lround(static_cast<double>(available_height) * placement.height_bp / kRatioScale));
  height = std::clamp(height, std::min(min_height, max_height), max_height);
  LONG width = static_cast<LONG>(std::lround(static_cast<double>(height) * placement.aspect_bp / kRatioScale));
  width = std::clamp(width, std::min(min_width, max_width), max_width);

  const LONG slack_x = std::max(0L, available_width - width);
  const LONG slack_y = std::max(0L, available_height - height);
  const LONG left = area.left + static_cast<LONG>(std::lround(static_cast<double>(slack_x) * placement.align_x_bp / kRatioScale));
  const LONG top = area.top + static_cast<LONG>(std::lround(static_cast<double>(slack_y) * placement.align_y_bp / kRatioScale));
  return FitCompanionBounds({left, top, left + width, top + height}, area, min_width, min_height);
}

inline std::string EncodeCompanionSettings(const CompanionSettings& settings) {
  std::ostringstream text;
  text << kCompanionSettingsVersion << ' ' << settings.opacity
       << ' ' << (settings.desktop.saved ? 1 : 0) << ' ' << settings.desktop.left << ' ' << settings.desktop.top
       << ' ' << settings.desktop.width << ' ' << settings.desktop.height << ' ' << settings.desktop.dpi
       << ' ' << (settings.game.saved ? 1 : 0) << ' ' << settings.game.height_bp << ' ' << settings.game.aspect_bp
       << ' ' << settings.game.align_x_bp << ' ' << settings.game.align_y_bp;
  return text.str();
}

inline std::optional<CompanionSettings> DecodeCompanionSettings(const std::string& value) {
  std::istringstream text(value);
  CompanionSettings settings;
  int version = 0;
  if (!(text >> version >> settings.opacity) ||
      (version != 1 && version != 2 && version != kCompanionSettingsVersion) ||
      settings.opacity < 30 || settings.opacity > 100) {
    return {};
  }
  auto read_desktop = [&](WindowPlacement& p) -> bool {
    int saved = 0;
    if (!(text >> saved >> p.left >> p.top >> p.width >> p.height >> p.dpi) ||
        (saved != 0 && saved != 1) ||
        p.left < -100000 || p.left > 100000 || p.top < -100000 || p.top > 100000 ||
        p.width < 1 || p.width > overlay::kMaxWidth || p.height < 1 || p.height > overlay::kMaxHeight ||
        p.dpi < 48 || p.dpi > 768) {
      return false;
    }
    p.saved = saved != 0;
    return true;
  };

  if (version == 1 || version == 2) {
    WindowPlacement legacy_desktop, legacy_game;
    if (!read_desktop(legacy_desktop) || !read_desktop(legacy_game)) return {};
    text >> std::ws;
    if (!text.eof()) return {};
    // One-time migration from legacy landscape pixel settings (v1/v2) to portrait proportional v3:
    // reset landscape bounds/position to new portrait defaults while preserving opacity.
    settings.desktop = {};
    settings.game = {};
    settings.migrated_legacy_default = legacy_desktop.saved || legacy_game.saved;
    return settings;
  }

  if (!read_desktop(settings.desktop)) return {};
  int game_saved = 0;
  if (!(text >> game_saved >> settings.game.height_bp >> settings.game.aspect_bp >>
        settings.game.align_x_bp >> settings.game.align_y_bp) ||
      (game_saved != 0 && game_saved != 1) ||
      settings.game.height_bp < 1 || settings.game.height_bp > kRatioScale ||
      settings.game.aspect_bp < kMinCompanionAspectBp || settings.game.aspect_bp > kMaxCompanionAspectBp ||
      settings.game.align_x_bp < 0 || settings.game.align_x_bp > kRatioScale ||
      settings.game.align_y_bp < 0 || settings.game.align_y_bp > kRatioScale) {
    return {};
  }
  settings.game.saved = game_saved != 0;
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
