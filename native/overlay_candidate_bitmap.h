#pragma once
#include "overlay_candidate_layout.h"
#include <vector>
namespace gamemate::overlay {
inline std::vector<unsigned char> CandidateBitmap(const Candidates& snapshot, UINT dpi, int width, int height) {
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
  HBRUSH paper = CreateSolidBrush(RGB(249, 251, 255)), selected = CreateSolidBrush(RGB(225, 236, 255));
  FillRect(dc, &background, paper); SetBkMode(dc, TRANSPARENT);
  const int row_height = MulDiv(30, dpi, 96), inset = MulDiv(6, dpi, 96);
  for (unsigned row = 0; row < snapshot.count; ++row) {
    RECT rect{inset, inset + static_cast<LONG>(row) * row_height, width - inset, inset + static_cast<LONG>(row + 1) * row_height};
    if (row == snapshot.selected) FillRect(dc, &rect, selected);
    SetTextColor(dc, row == snapshot.selected ? RGB(32, 85, 190) : RGB(31, 45, 66)); rect.left += MulDiv(8, dpi, 96);
    const auto text = CandidateLabel(snapshot, row); DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  for (size_t i = 3; i < bytes; i += 4) static_cast<BYTE*>(pixels)[i] = 255;
  std::memcpy(result.data(), pixels, bytes);
  DeleteObject(paper); DeleteObject(selected); SelectObject(dc, previous_font); SelectObject(dc, previous_bitmap); DeleteObject(font); DeleteObject(bitmap); DeleteDC(dc);
  return result;
}
}
