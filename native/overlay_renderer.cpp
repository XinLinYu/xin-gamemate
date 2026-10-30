#include "overlay_renderer.h"
#include <d3dcompiler.h>
#include <cmath>
#include <string>
#include "overlay_candidate_layout.h"

namespace gamemate::overlay {
using Microsoft::WRL::ComPtr;
namespace {
constexpr char kShader[] = R"(
struct Vertex { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
Vertex VSMain(uint id : SV_VertexID) {
  float2 uv = float2((id << 1) & 2, id & 2);
  Vertex o; o.position = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); o.uv = uv; return o;
}
Texture2D image : register(t0); SamplerState imageSampler : register(s0);
cbuffer WindowSettings : register(b0) { float opacity; float3 padding; };
float4 PSMain(Vertex input) : SV_TARGET { return image.Sample(imageSampler, input.uv) * opacity; }
float4 CursorMain(Vertex input) : SV_TARGET {
  float2 p = input.uv * float2(18, 24);
  float edge = min(p.x, min(p.y * .75 - p.x, 20 - p.x * .4 - p.y));
  float alpha = saturate(edge + .5); if (alpha == 0) discard;
  float value = saturate(edge - .8); return float4(value, value, value, 1) * alpha;
}
)";
}
void Renderer::Reset() {
  texture_.Reset(); view_.Reset(); vertex_.Reset(); pixel_.Reset(); cursor_.Reset(); blend_.Reset(); opacity_.Reset();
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
    UINT size = sizeof(ID3D12CommandQueue*);
    if (FAILED(chain->GetPrivateData(kPresentationQueue, &size, queue_.GetAddressOf())) || !queue_) return E_PENDING;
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
  ComPtr<ID3DBlob> cursor;
  if (FAILED(hr = D3DCompile(kShader, sizeof(kShader), nullptr, nullptr, nullptr, "CursorMain", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cursor, &error)) ||
      FAILED(hr = device_->CreatePixelShader(cursor->GetBufferPointer(), cursor->GetBufferSize(), nullptr, &cursor_))) return hr;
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
  if (candidate_frame_ == frame && candidate_dpi_ == dpi && candidate_width_ == width && candidate_height_ == height) return S_OK;
  candidates_ = snapshot; candidate_frame_ = frame; candidate_dpi_ = dpi; candidate_width_ = width; candidate_height_ = height;
  candidate_view_.Reset(); candidate_texture_.Reset();
  if (!snapshot.count || width <= 0 || height <= 0) return S_OK;
  BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
  HDC dc = CreateCompatibleDC(nullptr); void* pixels = nullptr;
  HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0) : nullptr;
  if (!bitmap) { if (dc) DeleteDC(dc); return E_OUTOFMEMORY; }
  const auto previous_bitmap = SelectObject(dc, bitmap);
  HFONT font = CandidateFont(dpi);
  if (!font) { SelectObject(dc, previous_bitmap); DeleteObject(bitmap); DeleteDC(dc); return E_OUTOFMEMORY; }
  const auto previous_font = SelectObject(dc, font);
  RECT background{0, 0, width, height};
  HBRUSH paper = CreateSolidBrush(RGB(249, 251, 255)), selected = CreateSolidBrush(RGB(225, 236, 255));
  FillRect(dc, &background, paper); SetBkMode(dc, TRANSPARENT);
  const int row_height = MulDiv(30, dpi, 96), inset = MulDiv(6, dpi, 96);
  for (unsigned row = 0; row < snapshot.count; ++row) {
    RECT rect{inset, inset + static_cast<LONG>(row) * row_height, width - inset, inset + static_cast<LONG>(row + 1) * row_height};
    if (row == snapshot.selected) FillRect(dc, &rect, selected);
    SetTextColor(dc, row == snapshot.selected ? RGB(32, 85, 190) : RGB(31, 45, 66));
    rect.left += MulDiv(8, dpi, 96);
    const auto text = CandidateLabel(snapshot, row);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  for (size_t pixel = 0; pixel < static_cast<size_t>(width) * height; ++pixel) static_cast<BYTE*>(pixels)[pixel * 4 + 3] = 255;
  D3D11_TEXTURE2D_DESC desc{}; desc.Width = width; desc.Height = height; desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1; desc.Usage = D3D11_USAGE_IMMUTABLE; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  const D3D11_SUBRESOURCE_DATA data{pixels, static_cast<UINT>(width * 4), 0};
  HRESULT hr = device_->CreateTexture2D(&desc, &data, &candidate_texture_);
  if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(candidate_texture_.Get(), nullptr, &candidate_view_);
  DeleteObject(paper); DeleteObject(selected);
  SelectObject(dc, previous_font); DeleteObject(font);
  SelectObject(dc, previous_bitmap); DeleteObject(bitmap); DeleteDC(dc);
  return hr;
}
HRESULT Renderer::Draw(IDXGISwapChain* chain, Shared& shared) {
  if (!Read(shared.visible)) return S_FALSE;
  HRESULT hr = S_OK;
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
  DXGI_SWAP_CHAIN_DESC description{}; RECT client{};
  if (FAILED(hr = chain->GetDesc(&description))) return hr;
  if (!GetClientRect(reinterpret_cast<HWND>(shared.target_window), &client) || client.right <= 0 || client.bottom <= 0) return S_FALSE;
  // Geometry and input use target client pixels; DXGI may stretch a buffer of
  // a different size. Apply that same mapping to content, clipping and cursor.
  const float scale_x = static_cast<float>(description.BufferDesc.Width) / client.right;
  const float scale_y = static_cast<float>(description.BufferDesc.Height) / client.bottom;
  const UINT dpi = GetDpiForWindow(reinterpret_cast<HWND>(shared.target_window));
  const bool candidate_overlay = Read(shared.ime_active) && !Read(shared.collapsed) && Read(shared.interactive);
  if (candidate_overlay && FAILED(hr = UpdateCandidates(shared, client, dpi))) return hr;
  ComPtr<ID3DDeviceContextState> previous;
  context_->SwapDeviceContextState(state_.Get(), &previous);
  ID3D11Resource* wrapped[]{buffer.Get()};
  if (on12_) on12_->AcquireWrappedResources(wrapped, 1);
  D3D11_VIEWPORT viewport{shared.left * scale_x, shared.top * scale_y, width_ * scale_x, height_ * scale_y, 0, 1};
  context_->RSSetViewports(1, &viewport); context_->RSSetState(raster_.Get());
  const LONG entry_size = Read(shared.entry_size);
  const D3D11_RECT clip{static_cast<LONG>(std::floor(shared.left * scale_x)), static_cast<LONG>(std::floor(shared.top * scale_y)),
      static_cast<LONG>(std::ceil((shared.left + (Read(shared.collapsed) ? std::min<LONG>(width_, entry_size) : width_)) * scale_x)),
      static_cast<LONG>(std::ceil((shared.top + (Read(shared.collapsed) ? std::min<LONG>(height_, entry_size) : height_)) * scale_y))};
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
    const D3D11_VIEWPORT candidate_viewport{bounds.left * scale_x, bounds.top * scale_y, candidate_width_ * scale_x, candidate_height_ * scale_y, 0, 1};
    const D3D11_RECT candidate_clip{0, 0, static_cast<LONG>(description.BufferDesc.Width), static_cast<LONG>(description.BufferDesc.Height)};
    context_->RSSetViewports(1, &candidate_viewport); context_->RSSetScissorRects(1, &candidate_clip);
    auto* candidate_view = candidate_view_.Get(); context_->PSSetShaderResources(0, 1, &candidate_view);
    const float solid[]{1, 0, 0, 0}; context_->UpdateSubresource(opacity_.Get(), 0, nullptr, solid, 0, 0);
    context_->Draw(3, 0);
  }
  const HWND window = reinterpret_cast<HWND>(shared.target_window);
  CURSORINFO cursor{sizeof(cursor)};
  if (!Read(shared.collapsed) && Read(shared.interactive) && GetForegroundWindow() == window && GetCursorInfo(&cursor) && !(cursor.flags & CURSOR_SHOWING)) {
    POINT point{}; GetCursorPos(&point); ScreenToClient(window, &point);
    const D3D11_VIEWPORT pointer{point.x * scale_x, point.y * scale_y, 18 * scale_x, 24 * scale_y, 0, 1};
    const D3D11_RECT pointer_clip{static_cast<LONG>(std::floor(point.x * scale_x)), static_cast<LONG>(std::floor(point.y * scale_y)),
        static_cast<LONG>(std::ceil((point.x + 18) * scale_x)), static_cast<LONG>(std::ceil((point.y + 24) * scale_y))}; context_->RSSetScissorRects(1, &pointer_clip);
    context_->RSSetViewports(1, &pointer); context_->PSSetShader(cursor_.Get(), nullptr, 0); context_->Draw(3, 0);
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
