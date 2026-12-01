#pragma once
#include "overlay_candidate_layout.h"
#include <vector>
namespace gamemate::overlay {
inline std::vector<unsigned char> CandidateBitmap(const Candidates& snapshot, UINT dpi, int width, int height, bool light = false) {
  if (!snapshot.count || width <= 0 || height <= 0) return {};
  const size_t bytes = static_cast<size_t>(width) * height * 4;
  std::vector<unsigned char> result(bytes);
  BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
  HDC dc = CreateCompatibleDC(nullptr); void* pixels = nullptr;
  HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0) : nullptr;
  HFONT font = CandidateFont(dpi);
  if (!bitmap || !font) { if (bitmap) DeleteObject(bitmap); if (font) DeleteObject(font); if (dc) DeleteDC(dc); return {}; }
  const auto previous_bitmap = SelectObject(dc, bitmap), previous_font = SelectObject(dc, font);
  RECT background{0, 0, width, height};
  HBRUSH paper = CreateSolidBrush(light ? RGB(255, 255, 255) : RGB(17, 22, 34));
  HBRUSH selected = CreateSolidBrush(light ? RGB(229, 240, 255) : RGB(26, 58, 106));
  HBRUSH border = CreateSolidBrush(light ? RGB(205, 214, 228) : RGB(48, 60, 82));
  FillRect(dc, &background, paper); FrameRect(dc, &background, border); SetBkMode(dc, TRANSPARENT);
  const int row_height = MulDiv(30, dpi, 96), inset = MulDiv(6, dpi, 96);
  const COLORREF active_ink = light ? RGB(11, 102, 255) : RGB(130, 204, 255);
  const COLORREF normal_ink = light ? RGB(18, 24, 36) : RGB(238, 243, 252);
  for (unsigned row = 0; row < snapshot.count; ++row) {
    RECT rect{inset, inset + static_cast<LONG>(row) * row_height, width - inset, inset + static_cast<LONG>(row + 1) * row_height};
    if (row == snapshot.selected) FillRect(dc, &rect, selected);
    SetTextColor(dc, row == snapshot.selected ? active_ink : normal_ink); rect.left += MulDiv(8, dpi, 96);
    const auto text = CandidateLabel(snapshot, row); DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  for (size_t i = 3; i < bytes; i += 4) static_cast<BYTE*>(pixels)[i] = 255;
  std::memcpy(result.data(), pixels, bytes);
  DeleteObject(border); DeleteObject(paper); DeleteObject(selected); SelectObject(dc, previous_font); SelectObject(dc, previous_bitmap); DeleteObject(font); DeleteObject(bitmap); DeleteDC(dc);
  return result;
}
}
