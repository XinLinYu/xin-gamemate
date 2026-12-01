#include "overlay_renderer.h"
#include <d3dcompiler.h>
#include <cmath>
#include <string>
#include "overlay_candidate_layout.h"
#include "overlay_candidate_bitmap.h"

namespace gamemate::overlay {
using Microsoft::WRL::ComPtr;
namespace {
bool ResolveCaptureFormat(DXGI_FORMAT format, CapturePixelFormat& out, DXGI_FORMAT& resolve_format) {
  resolve_format = format;
  switch (format) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
      out = CapturePixelFormat::Bgra8; return true;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
      out = CapturePixelFormat::Bgra8; resolve_format = DXGI_FORMAT_B8G8R8A8_UNORM; return true;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
      out = CapturePixelFormat::Rgba8; return true;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
      out = CapturePixelFormat::Rgba8; resolve_format = DXGI_FORMAT_R8G8B8A8_UNORM; return true;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
      out = CapturePixelFormat::Rgb10A2; return true;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
      out = CapturePixelFormat::Rgb10A2; resolve_format = DXGI_FORMAT_R10G10B10A2_UNORM; return true;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
      out = CapturePixelFormat::Rgba16F; return true;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
      out = CapturePixelFormat::Rgba16F; resolve_format = DXGI_FORMAT_R16G16B16A16_FLOAT; return true;
    default:
      return false;
  }
}

constexpr char kShader[] = R"(
struct Vertex { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
Vertex VSMain(uint id : SV_VertexID) {
  float2 uv = float2((id << 1) & 2, id & 2);
  Vertex o; o.position = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); o.uv = uv; return o;
}
Texture2D image : register(t0); SamplerState imageSampler : register(s0);
cbuffer WindowSettings : register(b0) { float opacity; float3 padding; };
float4 PSMain(Vertex input) : SV_TARGET { return image.Sample(imageSampler, input.uv) * opacity; }
)";
}
void Renderer::Reset() {
  texture_.Reset(); view_.Reset(); vertex_.Reset(); pixel_.Reset(); blend_.Reset(); opacity_.Reset();
  for (int i = 0; i < kCursorCount; ++i) { cursor_views_[i].Reset(); cursor_textures_[i].Reset(); }
  sampler_.Reset(); raster_.Reset(); state_.Reset(); on12_.Reset(); context_.Reset(); device_.Reset();
  width_ = height_ = 0; frame_ = -1;
  candidate_texture_.Reset(); candidate_view_.Reset(); candidates_ = {}; candidate_frame_ = -1;
  queue_.Reset();
}
HRESULT Renderer::Initialize(IDXGISwapChain* chain) {
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  HRESULT hr = chain->GetDevice(IID_PPV_ARGS(&device));
  if (SUCCEEDED(hr)) device->GetImmediateContext(&context);
  else {
    ComPtr<ID3D12Device> device12;
    if (FAILED(chain->GetDevice(IID_PPV_ARGS(&device12)))) return E_NOINTERFACE;
    queue_ = PresentationQueue(chain);
    if (!queue_) return E_PENDING;
    ComPtr<ID3D12Device> queue_device;
    if (FAILED(queue_->GetDevice(IID_PPV_ARGS(&queue_device))) || queue_device.Get() != device12.Get()) return E_INVALIDARG;
    IUnknown* queues[]{queue_.Get()};
    hr = D3D11On12CreateDevice(device12.Get(), D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, queues, 1, 0, &device, &context, nullptr);
    if (FAILED(hr)) return hr;
    if (FAILED(hr = device.As(&on12_))) return hr;
  }
  if (FAILED(hr = device.As(&device_)) || FAILED(hr = context.As(&context_))) return hr;
  const D3D_FEATURE_LEVEL level = device_->GetFeatureLevel();
  if (FAILED(hr = device_->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &state_))) return hr;
  ComPtr<ID3DBlob> vs, ps, error;
  if (FAILED(hr = D3DCompile(kShader, sizeof(kShader), nullptr, nullptr, nullptr, "VSMain", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &error)) ||
      FAILED(hr = D3DCompile(kShader, sizeof(kShader), nullptr, nullptr, nullptr, "PSMain", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &error))) return hr;
  if (FAILED(hr = device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex_)) ||
      FAILED(hr = device_->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel_))) return hr;
  unsigned char cursor_pixels[kCursorSize * kCursorSize * 4]{};
  for (int i = 0; i < kCursorCount; ++i) {
    PaintCursorGlyph(i, cursor_pixels, kCursorSize * 4);
    D3D11_TEXTURE2D_DESC cdesc{};
    cdesc.Width = kCursorSize; cdesc.Height = kCursorSize; cdesc.MipLevels = cdesc.ArraySize = 1;
    cdesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; cdesc.SampleDesc.Count = 1;
    cdesc.Usage = D3D11_USAGE_IMMUTABLE; cdesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA cdata{cursor_pixels, static_cast<UINT>(kCursorSize * 4), 0};
    if (FAILED(hr = device_->CreateTexture2D(&cdesc, &cdata, &cursor_textures_[i])) ||
        FAILED(hr = device_->CreateShaderResourceView(cursor_textures_[i].Get(), nullptr, &cursor_views_[i]))) return hr;
  }
  D3D11_BLEND_DESC blend{};
  auto& target = blend.RenderTarget[0]; target.BlendEnable = TRUE;
  target.SrcBlend = D3D11_BLEND_ONE; target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; target.BlendOp = D3D11_BLEND_OP_ADD;
  target.SrcBlendAlpha = D3D11_BLEND_ONE; target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
  target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
  if (FAILED(hr = device_->CreateBlendState(&blend, &blend_))) return hr;
  D3D11_SAMPLER_DESC sampler{}; sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sampler.MaxLOD = D3D11_FLOAT32_MAX;
  if (FAILED(hr = device_->CreateSamplerState(&sampler, &sampler_))) return hr;
  D3D11_BUFFER_DESC constant{}; constant.ByteWidth = 16; constant.Usage = D3D11_USAGE_DEFAULT; constant.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  if (FAILED(hr = device_->CreateBuffer(&constant, nullptr, &opacity_))) return hr;
  D3D11_RASTERIZER_DESC raster{}; raster.FillMode = D3D11_FILL_SOLID; raster.CullMode = D3D11_CULL_NONE; raster.DepthClipEnable = TRUE; raster.ScissorEnable = TRUE;
  return device_->CreateRasterizerState(&raster, &raster_);
}
HRESULT Renderer::UpdateCandidates(Shared& shared, const RECT& client, UINT dpi) {
  Candidates snapshot; LONG frame = 0;
  if (!ReadCandidates(shared, snapshot, &frame)) return S_OK;
  const auto bounds = CandidateBounds(shared, snapshot, dpi, client);
  const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
  const bool light = Read(shared.ime_light_theme) != 0;
  if (candidate_frame_ == frame && candidate_dpi_ == dpi && candidate_width_ == width && candidate_height_ == height && candidate_light_ == light) return S_OK;
  candidates_ = snapshot; candidate_frame_ = frame; candidate_dpi_ = dpi; candidate_width_ = width; candidate_height_ = height; candidate_light_ = light;
  candidate_view_.Reset(); candidate_texture_.Reset();
  if (!snapshot.count || width <= 0 || height <= 0) return S_OK;
  const auto pixels = CandidateBitmap(snapshot, dpi, width, height, light);
  if (pixels.empty()) return E_OUTOFMEMORY;
  D3D11_TEXTURE2D_DESC desc{}; desc.Width = width; desc.Height = height; desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1; desc.Usage = D3D11_USAGE_IMMUTABLE; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  const D3D11_SUBRESOURCE_DATA data{pixels.data(), static_cast<UINT>(width * 4), 0};
  HRESULT hr = device_->CreateTexture2D(&desc, &data, &candidate_texture_);
  if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(candidate_texture_.Get(), nullptr, &candidate_view_);
  return hr;
}
void Renderer::CaptureBackBuffer(ID3D11Resource* buffer, Shared& shared, LONG request_id) {
  HRESULT hr = E_FAIL;
  int out_w = 0, out_h = 0;
  ComPtr<ID3D11Texture2D> source;
  if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&source)))) {
    D3D11_TEXTURE2D_DESC src_desc{};
    source->GetDesc(&src_desc);
    CapturePixelFormat capture_fmt = CapturePixelFormat::Bgra8;
    DXGI_FORMAT resolve_fmt = src_desc.Format;
    if (src_desc.Width > 0 && src_desc.Height > 0 && ResolveCaptureFormat(src_desc.Format, capture_fmt, resolve_fmt)) {
      ComPtr<ID3D11Texture2D> copy_source = source;
      if (src_desc.SampleDesc.Count > 1) {
        D3D11_TEXTURE2D_DESC resolved_desc = src_desc;
        resolved_desc.SampleDesc.Count = 1;
        resolved_desc.SampleDesc.Quality = 0;
        resolved_desc.Usage = D3D11_USAGE_DEFAULT;
        resolved_desc.BindFlags = 0;
        resolved_desc.CPUAccessFlags = 0;
        resolved_desc.MiscFlags = 0;
        resolved_desc.Format = resolve_fmt;
        ComPtr<ID3D11Texture2D> resolved;
        hr = device_->CreateTexture2D(&resolved_desc, nullptr, &resolved);
        if (SUCCEEDED(hr)) {
          context_->ResolveSubresource(resolved.Get(), 0, source.Get(), 0, resolve_fmt);
          copy_source = resolved;
        }
      } else {
        hr = S_OK;
      }
      if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC staging_desc{};
        staging_desc.Width = src_desc.Width;
        staging_desc.Height = src_desc.Height;
        staging_desc.MipLevels = 1;
        staging_desc.ArraySize = 1;
        staging_desc.Format = src_desc.SampleDesc.Count > 1 ? resolve_fmt : src_desc.Format;
        staging_desc.SampleDesc.Count = 1;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        hr = device_->CreateTexture2D(&staging_desc, nullptr, &staging);
        if (SUCCEEDED(hr)) {
          context_->CopyResource(staging.Get(), copy_source.Get());
          D3D11_MAPPED_SUBRESOURCE mapped{};
          hr = context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
          if (SUCCEEDED(hr)) {
            const bool wrote = WriteCaptureFrame(shared.capture_mapping, mapped.pData,
                static_cast<int>(src_desc.Width), static_cast<int>(src_desc.Height),
                mapped.RowPitch, capture_fmt, out_w, out_h);
            context_->Unmap(staging.Get(), 0);
            hr = wrote ? S_OK : E_HANDLE;
          }
        }
      }
    } else {
      hr = DXGI_ERROR_UNSUPPORTED;
    }
  }
  InterlockedExchange(&shared.capture_width, SUCCEEDED(hr) ? out_w : 0);
  InterlockedExchange(&shared.capture_height, SUCCEEDED(hr) ? out_h : 0);
  InterlockedExchange(&shared.capture_error, SUCCEEDED(hr) ? 0 : static_cast<LONG>(hr));
  InterlockedExchange(&shared.capture_done, request_id);
}
HRESULT Renderer::Draw(IDXGISwapChain* chain, Shared& shared) {
  if (!Read(shared.visible)) return S_FALSE;
  HRESULT hr = S_OK;
  if (on12_ && PresentationQueue(chain).Get() != queue_.Get()) Reset();
  if (!device_) { if (FAILED(hr = Initialize(chain))) { Reset(); return hr; } }
  if (InterlockedCompareExchange(&shared.frame_lock, 1, 0)) return S_FALSE;
  if (!ValidSize(shared.width, shared.height)) { InterlockedExchange(&shared.frame_lock, 0); return S_FALSE; }
  if (width_ != shared.width || height_ != shared.height) {
    texture_.Reset(); view_.Reset(); width_ = shared.width; height_ = shared.height; frame_ = -1;
    D3D11_TEXTURE2D_DESC desc{}; desc.Width = width_; desc.Height = height_; desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1; desc.Usage = D3D11_USAGE_DEFAULT; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    hr = device_->CreateTexture2D(&desc, nullptr, &texture_);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(texture_.Get(), nullptr, &view_);
    if (FAILED(hr)) { width_ = height_ = 0; InterlockedExchange(&shared.frame_lock, 0); return hr; }
  }
  const LONG current_frame = Read(shared.frame_number);
  if (frame_ != current_frame) { context_->UpdateSubresource(texture_.Get(), 0, nullptr, shared.pixels, width_ * 4, 0); frame_ = current_frame; }
  InterlockedExchange(&shared.frame_lock, 0);
  ComPtr<ID3D11Resource> buffer;
  if (on12_) {
    ComPtr<IDXGISwapChain3> chain3; ComPtr<ID3D12Resource> resource;
    if (FAILED(hr = chain->QueryInterface(IID_PPV_ARGS(&chain3))) || FAILED(hr = chain->GetBuffer(chain3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&resource)))) return hr;
    D3D11_RESOURCE_FLAGS flags{D3D11_BIND_RENDER_TARGET};
    hr = on12_->CreateWrappedResource(resource.Get(), &flags, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT, IID_PPV_ARGS(&buffer));
  } else hr = chain->GetBuffer(0, IID_PPV_ARGS(&buffer));
  if (FAILED(hr)) return hr;
  ComPtr<ID3D11RenderTargetView> target;
  if (FAILED(hr = device_->CreateRenderTargetView(buffer.Get(), nullptr, &target))) return hr;
  const HWND root_window = UnpackHwnd(shared.target_window);
  SwapChainTarget target_info{};
  if (!ResolveSwapChainTarget(chain, root_window, target_info)) return S_FALSE;
  RECT client{};
  if (!GetClientRect(target_info.window, &client) || client.right <= 0 || client.bottom <= 0) return S_FALSE;
  POINT origin{0, 0};
  if (target_info.window != root_window) MapWindowPoints(root_window, target_info.window, &origin, 1);
  const LONG overlay_left = shared.left + origin.x;
  const LONG overlay_top = shared.top + origin.y;
  // Geometry and input use target client pixels; DXGI may stretch a buffer of
  // a different size. Apply that same mapping to content, clipping and cursor.
  const float scale_x = static_cast<float>(target_info.width) / client.right;
  const float scale_y = static_cast<float>(target_info.height) / client.bottom;
  const UINT dpi = GetDpiForWindow(root_window);
  const bool candidate_overlay = Read(shared.ime_active) && !Read(shared.collapsed) && Read(shared.interactive);
  if (candidate_overlay && FAILED(hr = UpdateCandidates(shared, client, dpi))) return hr;
  ComPtr<ID3DDeviceContextState> previous;
  context_->SwapDeviceContextState(state_.Get(), &previous);
  ID3D11Resource* wrapped[]{buffer.Get()};
  if (on12_) on12_->AcquireWrappedResources(wrapped, 1);
  // Capture clean game pixels BEFORE compositing the companion UI onto the backbuffer.
  const LONG capture_req = Read(shared.capture_request);
  if (capture_req != 0 && capture_req != Read(shared.capture_done)) {
    CaptureBackBuffer(buffer.Get(), shared, capture_req);
  }
  D3D11_VIEWPORT viewport{overlay_left * scale_x, overlay_top * scale_y, width_ * scale_x, height_ * scale_y, 0, 1};
  context_->RSSetViewports(1, &viewport); context_->RSSetState(raster_.Get());
  const LONG entry_size = Read(shared.entry_size);
  const D3D11_RECT clip{static_cast<LONG>(std::floor(overlay_left * scale_x)), static_cast<LONG>(std::floor(overlay_top * scale_y)),
      static_cast<LONG>(std::ceil((overlay_left + (Read(shared.collapsed) ? std::min<LONG>(width_, entry_size) : width_)) * scale_x)),
      static_cast<LONG>(std::ceil((overlay_top + (Read(shared.collapsed) ? std::min<LONG>(height_, entry_size) : height_)) * scale_y))};
  context_->RSSetScissorRects(1, &clip);
  auto* rtv = target.Get(); context_->OMSetRenderTargets(1, &rtv, nullptr); context_->OMSetBlendState(blend_.Get(), nullptr, ~0u);
  context_->OMSetDepthStencilState(nullptr, 0);
  context_->IASetInputLayout(nullptr); context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  context_->VSSetShader(vertex_.Get(), nullptr, 0); context_->PSSetShader(pixel_.Get(), nullptr, 0);
  const float opacity[]{Read(shared.collapsed) ? 1.0f : std::clamp(Read(shared.opacity), 30L, 100L) / 100.0f, 0, 0, 0};
  context_->UpdateSubresource(opacity_.Get(), 0, nullptr, opacity, 0, 0);
  auto* opacity_buffer = opacity_.Get(); context_->PSSetConstantBuffers(0, 1, &opacity_buffer);
  context_->GSSetShader(nullptr, nullptr, 0); context_->HSSetShader(nullptr, nullptr, 0); context_->DSSetShader(nullptr, nullptr, 0);
  auto* view = view_.Get(); auto* sampler = sampler_.Get(); context_->PSSetShaderResources(0, 1, &view); context_->PSSetSamplers(0, 1, &sampler);
  context_->Draw(3, 0);
  if (candidate_overlay && candidates_.count && candidate_view_) {
    const auto bounds = CandidateBounds(shared, candidates_, dpi, client);
    const D3D11_VIEWPORT candidate_viewport{(bounds.left + origin.x) * scale_x, (bounds.top + origin.y) * scale_y, candidate_width_ * scale_x, candidate_height_ * scale_y, 0, 1};
    const D3D11_RECT candidate_clip{0, 0, static_cast<LONG>(target_info.width), static_cast<LONG>(target_info.height)};
    context_->RSSetViewports(1, &candidate_viewport); context_->RSSetScissorRects(1, &candidate_clip);
    auto* candidate_view = candidate_view_.Get(); context_->PSSetShaderResources(0, 1, &candidate_view);
    const float solid[]{1, 0, 0, 0}; context_->UpdateSubresource(opacity_.Get(), 0, nullptr, solid, 0, 0);
    context_->Draw(3, 0);
  }
  CURSORINFO cursor{sizeof(cursor)};
  if (!Read(shared.collapsed) && Read(shared.interactive) && GetForegroundWindow() == root_window && GetCursorInfo(&cursor) && !(cursor.flags & CURSOR_SHOWING)) {
    POINT point{}; GetCursorPos(&point); ScreenToClient(target_info.window, &point);
    const LONG kind = std::clamp(Read(shared.cursor_kind), 0L, static_cast<LONG>(kCursorCount - 1));
    if (cursor_views_[kind]) {
      const float dim = static_cast<float>(MulDiv(kCursorSize, static_cast<int>(dpi ? dpi : 96), 96));
      const float ratio = dim / static_cast<float>(kCursorSize);
      const POINT hot = CursorHotspot(kind);
      const float draw_x = static_cast<float>(point.x) - static_cast<float>(hot.x) * ratio;
      const float draw_y = static_cast<float>(point.y) - static_cast<float>(hot.y) * ratio;
      const D3D11_VIEWPORT pointer{draw_x * scale_x, draw_y * scale_y, dim * scale_x, dim * scale_y, 0, 1};
      const D3D11_RECT pointer_clip{
          std::max(0L, static_cast<LONG>(std::floor(draw_x * scale_x))),
          std::max(0L, static_cast<LONG>(std::floor(draw_y * scale_y))),
          std::min<LONG>(static_cast<LONG>(target_info.width), static_cast<LONG>(std::ceil((draw_x + dim) * scale_x))),
          std::min<LONG>(static_cast<LONG>(target_info.height), static_cast<LONG>(std::ceil((draw_y + dim) * scale_y)))};
      context_->RSSetScissorRects(1, &pointer_clip);
      context_->RSSetViewports(1, &pointer);
      auto* cview = cursor_views_[kind].Get();
      context_->PSSetShaderResources(0, 1, &cview);
      const float solid[]{1, 0, 0, 0}; context_->UpdateSubresource(opacity_.Get(), 0, nullptr, solid, 0, 0);
      context_->PSSetShader(pixel_.Get(), nullptr, 0);
      context_->Draw(3, 0);
    }
  }
  context_->ClearState();
  if (on12_) { on12_->ReleaseWrappedResources(wrapped, 1); context_->Flush(); }
  context_->SwapDeviceContextState(previous.Get(), nullptr);
  InterlockedExchange(&shared.api, on12_ ? 12 : 11);
  BOOL fullscreen = FALSE; if (SUCCEEDED(chain->GetFullscreenState(&fullscreen, nullptr))) InterlockedExchange(&shared.fullscreen, fullscreen ? 1 : 0);
  InterlockedIncrement(&shared.presents);
  return S_OK;
}
}
