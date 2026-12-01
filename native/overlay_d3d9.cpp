#include "overlay_d3d9.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include "overlay_candidate_bitmap.h"
#include "overlay_candidate_layout.h"

namespace gamemate::overlay {
using Microsoft::WRL::ComPtr;
namespace {
struct ScreenVertex {
  float x, y, z, rhw;
  DWORD color;
  float u, v;
};
constexpr DWORD kVertexFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

bool ResolveD3D9CaptureFormat(D3DFORMAT format, CapturePixelFormat& out) {
  switch (format) {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
      out = CapturePixelFormat::Bgra8;
      return true;
    case D3DFMT_A8B8G8R8:
    case D3DFMT_X8B8G8R8:
      out = CapturePixelFormat::Rgba8;
      return true;
    case D3DFMT_A2B10G10R10:
      out = CapturePixelFormat::Rgb10A2;
      return true;
    case D3DFMT_A16B16G16R16F:
      out = CapturePixelFormat::Rgba16F;
      return true;
    default:
      return false;
  }
}

HWND ResolveD3D9Window(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain, HWND dest_override, HWND root_window) {
  auto matches_root = [root_window](HWND candidate) {
    return candidate && IsWindow(candidate) && (candidate == root_window || GetAncestor(candidate, GA_ROOT) == root_window);
  };
  if (matches_root(dest_override)) return dest_override;
  if (swapchain) {
    D3DPRESENT_PARAMETERS pp{};
    if (SUCCEEDED(swapchain->GetPresentParameters(&pp)) && matches_root(pp.hDeviceWindow)) return pp.hDeviceWindow;
  }
  ComPtr<IDirect3DSwapChain9> primary;
  if (!swapchain && SUCCEEDED(device->GetSwapChain(0, &primary)) && primary) {
    D3DPRESENT_PARAMETERS pp{};
    if (SUCCEEDED(primary->GetPresentParameters(&pp)) && matches_root(pp.hDeviceWindow)) return pp.hDeviceWindow;
  }
  D3DDEVICE_CREATION_PARAMETERS params{};
  if (SUCCEEDED(device->GetCreationParameters(&params)) && matches_root(params.hFocusWindow)) return params.hFocusWindow;
  return nullptr;
}
}  // namespace

void D3D9Renderer::Reset() {
  texture_.Reset();
  for (int i = 0; i < kCursorCount; ++i) cursor_textures_[i].Reset();
  candidate_texture_.Reset();
  device_raw_ = nullptr;
  width_ = height_ = 0;
  frame_ = -1;
  candidates_ = {};
  candidate_frame_ = -1;
  candidate_dpi_ = 0;
  candidate_width_ = candidate_height_ = 0;
}

HRESULT D3D9Renderer::UploadTexture(IDirect3DTexture9* texture, const void* pixels, int width, int height) {
  if (!texture || !pixels || width <= 0 || height <= 0) return E_INVALIDARG;
  D3DLOCKED_RECT locked{};
  HRESULT hr = texture->LockRect(0, &locked, nullptr, D3DLOCK_DISCARD);
  if (FAILED(hr)) return hr;
  const auto* src = static_cast<const unsigned char*>(pixels);
  auto* dst = static_cast<unsigned char*>(locked.pBits);
  const size_t row_bytes = static_cast<size_t>(width) * 4;
  for (int y = 0; y < height; ++y) {
    std::memcpy(dst + static_cast<size_t>(y) * static_cast<size_t>(locked.Pitch),
                src + static_cast<size_t>(y) * row_bytes, row_bytes);
  }
  return texture->UnlockRect(0);
}

HRESULT D3D9Renderer::EnsureInitialized(IDirect3DDevice9* device) {
  if (device_raw_ == device && cursor_textures_[0]) return S_OK;
  Reset();
  device_raw_ = device;
  unsigned char cursor_pixels[kCursorSize * kCursorSize * 4]{};
  for (int i = 0; i < kCursorCount; ++i) {
    PaintCursorGlyph(i, cursor_pixels, kCursorSize * 4);
    HRESULT hr = device->CreateTexture(kCursorSize, kCursorSize, 1, D3DUSAGE_DYNAMIC,
                                       D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &cursor_textures_[i], nullptr);
    if (FAILED(hr)) { Reset(); return hr; }
    if (FAILED(hr = UploadTexture(cursor_textures_[i].Get(), cursor_pixels, kCursorSize, kCursorSize))) {
      Reset();
      return hr;
    }
  }
  return S_OK;
}

HRESULT D3D9Renderer::UpdateCandidates(Shared& shared, const RECT& client, UINT dpi) {
  Candidates snapshot;
  LONG frame = 0;
  if (!ReadCandidates(shared, snapshot, &frame)) return S_OK;
  const auto bounds = CandidateBounds(shared, snapshot, dpi, client);
  const int width = bounds.right - bounds.left;
  const int height = bounds.bottom - bounds.top;
  const bool light = Read(shared.ime_light_theme) != 0;
  if (candidate_frame_ == frame && candidate_dpi_ == dpi && candidate_width_ == width && candidate_height_ == height && candidate_light_ == light) return S_OK;
  candidates_ = snapshot;
  candidate_frame_ = frame;
  candidate_dpi_ = dpi;
  candidate_width_ = width;
  candidate_height_ = height;
  candidate_light_ = light;
  candidate_texture_.Reset();
  if (!snapshot.count || width <= 0 || height <= 0) return S_OK;
  const auto pixels = CandidateBitmap(snapshot, dpi, width, height, light);
  if (pixels.empty()) return E_OUTOFMEMORY;
  HRESULT hr = device_raw_->CreateTexture(width, height, 1, D3DUSAGE_DYNAMIC,
                                          D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &candidate_texture_, nullptr);
  if (SUCCEEDED(hr)) hr = UploadTexture(candidate_texture_.Get(), pixels.data(), width, height);
  return hr;
}

void D3D9Renderer::CaptureBackBuffer(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain, Shared& shared, LONG request_id) {
  HRESULT hr = E_FAIL;
  int out_w = 0, out_h = 0;
  ComPtr<IDirect3DSurface9> backbuffer;
  if (swapchain) hr = swapchain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer);
  else hr = device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer);
  if (SUCCEEDED(hr) && backbuffer) {
    D3DSURFACE_DESC desc{};
    hr = backbuffer->GetDesc(&desc);
    CapturePixelFormat capture_fmt = CapturePixelFormat::Bgra8;
    if (SUCCEEDED(hr) && desc.Width > 0 && desc.Height > 0 && ResolveD3D9CaptureFormat(desc.Format, capture_fmt)) {
      ComPtr<IDirect3DSurface9> src_rt = backbuffer;
      if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        ComPtr<IDirect3DSurface9> resolved;
        hr = device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr);
        if (SUCCEEDED(hr)) hr = device->StretchRect(backbuffer.Get(), nullptr, resolved.Get(), nullptr, D3DTEXF_NONE);
        if (SUCCEEDED(hr)) src_rt = resolved;
      }
      if (SUCCEEDED(hr)) {
        ComPtr<IDirect3DSurface9> sysmem;
        hr = device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &sysmem, nullptr);
        if (SUCCEEDED(hr)) hr = device->GetRenderTargetData(src_rt.Get(), sysmem.Get());
        if (SUCCEEDED(hr)) {
          D3DLOCKED_RECT locked{};
          hr = sysmem->LockRect(&locked, nullptr, D3DLOCK_READONLY);
          if (SUCCEEDED(hr)) {
            const bool wrote = WriteCaptureFrame(shared.capture_mapping, locked.pBits,
                                                 static_cast<int>(desc.Width), static_cast<int>(desc.Height),
                                                 static_cast<size_t>(locked.Pitch), capture_fmt, out_w, out_h);
            sysmem->UnlockRect();
            hr = wrote ? S_OK : E_HANDLE;
          }
        }
      }
    } else if (SUCCEEDED(hr)) {
      hr = D3DERR_NOTAVAILABLE;
    }
  }
  InterlockedExchange(&shared.capture_width, SUCCEEDED(hr) ? out_w : 0);
  InterlockedExchange(&shared.capture_height, SUCCEEDED(hr) ? out_h : 0);
  InterlockedExchange(&shared.capture_error, SUCCEEDED(hr) ? 0 : static_cast<LONG>(hr));
  InterlockedExchange(&shared.capture_done, request_id);
}

void D3D9Renderer::DrawQuad(IDirect3DDevice9* device, IDirect3DTexture9* texture, float x, float y, float w, float h, float opacity) {
  const BYTE c = static_cast<BYTE>(std::clamp(static_cast<int>(opacity * 255.0f + 0.5f), 0, 255));
  const DWORD color = D3DCOLOR_ARGB(c, c, c, c);
  const float x0 = x - 0.5f;
  const float y0 = y - 0.5f;
  const float x1 = x + w - 0.5f;
  const float y1 = y + h - 0.5f;
  const ScreenVertex verts[4] = {
      {x0, y0, 0.0f, 1.0f, color, 0.0f, 0.0f},
      {x1, y0, 0.0f, 1.0f, color, 1.0f, 0.0f},
      {x0, y1, 0.0f, 1.0f, color, 0.0f, 1.0f},
      {x1, y1, 0.0f, 1.0f, color, 1.0f, 1.0f},
  };
  device->SetTexture(0, texture);
  device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(ScreenVertex));
}

HRESULT D3D9Renderer::Draw(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain, HWND dest_window, Shared& shared) {
  if (!device || !Read(shared.visible)) return S_FALSE;
  const HWND root_window = UnpackHwnd(shared.target_window);
  const HWND target_win = ResolveD3D9Window(device, swapchain, dest_window, root_window);
  if (!target_win) return S_FALSE;

  HRESULT hr = EnsureInitialized(device);
  if (FAILED(hr)) return hr;

  if (InterlockedCompareExchange(&shared.frame_lock, 1, 0)) return S_FALSE;
  if (!ValidSize(shared.width, shared.height)) { InterlockedExchange(&shared.frame_lock, 0); return S_FALSE; }
  if (width_ != shared.width || height_ != shared.height || !texture_) {
    texture_.Reset();
    width_ = shared.width;
    height_ = shared.height;
    frame_ = -1;
    hr = device->CreateTexture(width_, height_, 1, D3DUSAGE_DYNAMIC,
                               D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture_, nullptr);
    if (FAILED(hr)) { width_ = height_ = 0; InterlockedExchange(&shared.frame_lock, 0); return hr; }
  }
  const LONG current_frame = Read(shared.frame_number);
  if (frame_ != current_frame) {
    hr = UploadTexture(texture_.Get(), shared.pixels, width_, height_);
    if (SUCCEEDED(hr)) frame_ = current_frame;
  }
  InterlockedExchange(&shared.frame_lock, 0);
  if (FAILED(hr)) return hr;

  ComPtr<IDirect3DSurface9> backbuffer;
  hr = swapchain ? swapchain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)
                 : device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer);
  if (FAILED(hr) || !backbuffer) return FAILED(hr) ? hr : E_FAIL;
  D3DSURFACE_DESC bb_desc{};
  if (FAILED(hr = backbuffer->GetDesc(&bb_desc)) || bb_desc.Width == 0 || bb_desc.Height == 0) return FAILED(hr) ? hr : S_FALSE;

  RECT client{};
  if (!GetClientRect(target_win, &client) || client.right <= 0 || client.bottom <= 0) return S_FALSE;
  POINT origin{0, 0};
  if (target_win != root_window) MapWindowPoints(root_window, target_win, &origin, 1);
  const LONG overlay_left = shared.left + origin.x;
  const LONG overlay_top = shared.top + origin.y;
  const float scale_x = static_cast<float>(bb_desc.Width) / static_cast<float>(client.right);
  const float scale_y = static_cast<float>(bb_desc.Height) / static_cast<float>(client.bottom);
  const UINT dpi = GetDpiForWindow(root_window);
  const bool candidate_overlay = Read(shared.ime_active) && !Read(shared.collapsed) && Read(shared.interactive);
  if (candidate_overlay && FAILED(hr = UpdateCandidates(shared, client, dpi))) return hr;

  // Capture clean game pixels BEFORE compositing the companion UI onto the backbuffer.
  const LONG capture_req = Read(shared.capture_request);
  if (capture_req != 0 && capture_req != Read(shared.capture_done)) {
    CaptureBackBuffer(device, swapchain, shared, capture_req);
  }

  ComPtr<IDirect3DStateBlock9> saved_state;
  if (FAILED(hr = device->CreateStateBlock(D3DSBT_ALL, &saved_state))) return hr;
  saved_state->Capture();
  ComPtr<IDirect3DSurface9> prev_rt, prev_ds;
  device->GetRenderTarget(0, &prev_rt);
  device->GetDepthStencilSurface(&prev_ds);

  hr = device->BeginScene();
  if (SUCCEEDED(hr)) {
    device->SetRenderTarget(0, backbuffer.Get());
    device->SetDepthStencilSurface(nullptr);
    D3DVIEWPORT9 vp{0, 0, bb_desc.Width, bb_desc.Height, 0.0f, 1.0f};
    device->SetViewport(&vp);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(kVertexFvf);

    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_CLIPPING, FALSE);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE,
                           D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);

    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

    const LONG entry_size = Read(shared.entry_size);
    const RECT clip{
        std::max(0L, static_cast<LONG>(std::floor(overlay_left * scale_x))),
        std::max(0L, static_cast<LONG>(std::floor(overlay_top * scale_y))),
        std::min<LONG>(static_cast<LONG>(bb_desc.Width),
                       static_cast<LONG>(std::ceil((overlay_left + (Read(shared.collapsed) ? std::min<LONG>(width_, entry_size) : width_)) * scale_x))),
        std::min<LONG>(static_cast<LONG>(bb_desc.Height),
                       static_cast<LONG>(std::ceil((overlay_top + (Read(shared.collapsed) ? std::min<LONG>(height_, entry_size) : height_)) * scale_y)))};
    if (clip.right > clip.left && clip.bottom > clip.top) {
      device->SetScissorRect(&clip);
      const float opacity = Read(shared.collapsed) ? 1.0f : std::clamp(Read(shared.opacity), 30L, 100L) / 100.0f;
      DrawQuad(device, texture_.Get(), overlay_left * scale_x, overlay_top * scale_y, width_ * scale_x, height_ * scale_y, opacity);
    }

    if (candidate_overlay && candidates_.count && candidate_texture_) {
      const auto bounds = CandidateBounds(shared, candidates_, dpi, client);
      const RECT full_clip{0, 0, static_cast<LONG>(bb_desc.Width), static_cast<LONG>(bb_desc.Height)};
      device->SetScissorRect(&full_clip);
      DrawQuad(device, candidate_texture_.Get(), (bounds.left + origin.x) * scale_x, (bounds.top + origin.y) * scale_y,
               candidate_width_ * scale_x, candidate_height_ * scale_y, 1.0f);
    }

    CURSORINFO cursor{sizeof(cursor)};
    if (!Read(shared.collapsed) && Read(shared.interactive) && GetForegroundWindow() == root_window &&
        GetCursorInfo(&cursor) && !(cursor.flags & CURSOR_SHOWING)) {
      POINT point{};
      GetCursorPos(&point);
      ScreenToClient(target_win, &point);
      const LONG kind = std::clamp(Read(shared.cursor_kind), 0L, static_cast<LONG>(kCursorCount - 1));
      if (cursor_textures_[kind]) {
        const float dim = static_cast<float>(MulDiv(kCursorSize, static_cast<int>(dpi ? dpi : 96), 96));
        const float ratio = dim / static_cast<float>(kCursorSize);
        const POINT hot = CursorHotspot(kind);
        const float draw_x = static_cast<float>(point.x) - static_cast<float>(hot.x) * ratio;
        const float draw_y = static_cast<float>(point.y) - static_cast<float>(hot.y) * ratio;
        const RECT pointer_clip{
            std::max(0L, static_cast<LONG>(std::floor(draw_x * scale_x))),
            std::max(0L, static_cast<LONG>(std::floor(draw_y * scale_y))),
            std::min<LONG>(static_cast<LONG>(bb_desc.Width), static_cast<LONG>(std::ceil((draw_x + dim) * scale_x))),
            std::min<LONG>(static_cast<LONG>(bb_desc.Height), static_cast<LONG>(std::ceil((draw_y + dim) * scale_y)))};
        if (pointer_clip.right > pointer_clip.left && pointer_clip.bottom > pointer_clip.top) {
          device->SetScissorRect(&pointer_clip);
          DrawQuad(device, cursor_textures_[kind].Get(), draw_x * scale_x, draw_y * scale_y, dim * scale_x, dim * scale_y, 1.0f);
        }
      }
    }
    device->EndScene();
  }

  device->SetRenderTarget(0, prev_rt.Get());
  device->SetDepthStencilSurface(prev_ds.Get());
  saved_state->Apply();

  if (SUCCEEDED(hr)) {
    InterlockedExchange(&shared.api, kApiD3D9);
    D3DPRESENT_PARAMETERS pp{};
    ComPtr<IDirect3DSwapChain9> sc = swapchain;
    if (!sc) device->GetSwapChain(0, &sc);
    if (sc && SUCCEEDED(sc->GetPresentParameters(&pp))) {
      InterlockedExchange(&shared.fullscreen, pp.Windowed ? 0 : 1);
    }
    InterlockedIncrement(&shared.presents);
  }
  return hr;
}
}  // namespace gamemate::overlay
