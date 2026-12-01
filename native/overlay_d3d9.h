#pragma once

#include <d3d9.h>
#include <wrl/client.h>
#include "overlay_protocol.h"

namespace gamemate::overlay {
class D3D9Renderer {
 public:
  HRESULT Draw(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain, HWND dest_window, Shared& shared);
  void Reset();

 private:
  HRESULT EnsureInitialized(IDirect3DDevice9* device);
  HRESULT UploadTexture(IDirect3DTexture9* texture, const void* pixels, int width, int height);
  HRESULT UpdateCandidates(Shared& shared, const RECT& client, UINT dpi);
  void CaptureBackBuffer(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain, Shared& shared, LONG request_id);
  void DrawQuad(IDirect3DDevice9* device, IDirect3DTexture9* texture, float x, float y, float w, float h, float opacity);

  IDirect3DDevice9* device_raw_ = nullptr;
  Microsoft::WRL::ComPtr<IDirect3DTexture9> texture_;
  Microsoft::WRL::ComPtr<IDirect3DTexture9> cursor_textures_[kCursorCount];
  Microsoft::WRL::ComPtr<IDirect3DTexture9> candidate_texture_;
  int width_ = 0, height_ = 0;
  LONG frame_ = -1;
  Candidates candidates_{};
  LONG candidate_frame_ = -1;
  UINT candidate_dpi_ = 0;
  int candidate_width_ = 0, candidate_height_ = 0;
  bool candidate_light_ = false;
};
}  // namespace gamemate::overlay
