#pragma once

#include <string>
#include "overlay_protocol.h"

namespace gamemate::overlay {
inline HFONT CandidateFont(UINT dpi) {
  return CreateFontW(-MulDiv(16, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
}
inline std::wstring CandidateLabel(const Candidates& candidates, unsigned row) {
  return std::to_wstring(row + 1) + L".  " + std::wstring(candidates.text[row], wcsnlen_s(candidates.text[row], std::size(candidates.text[row])));
}
inline bool MeasureCandidates(Candidates& candidates, UINT dpi) {
  if (candidates.count > kCandidateCapacity || !dpi) return false;
  HDC dc = CreateCompatibleDC(nullptr); HFONT font = CandidateFont(dpi);
  if (!dc || !font) { if (dc) DeleteDC(dc); if (font) DeleteObject(font); return false; }
  const auto previous = SelectObject(dc, font);
  LONG width = 0; bool measured = true;
  for (unsigned row = 0; row < candidates.count; ++row) {
    const auto label = CandidateLabel(candidates, row); SIZE extent{};
    if (!GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &extent)) { measured = false; break; }
    width = std::max(width, extent.cx);
  }
  SelectObject(dc, previous); DeleteObject(font); DeleteDC(dc);
  if (measured) { candidates.measured_width = width + MulDiv(28, dpi, 96); candidates.measured_dpi = dpi; }
  return measured;
}
}
