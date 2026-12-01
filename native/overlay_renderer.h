#pragma once

#include <d3d11_1.h>
#include <d3d12.h>
#include <d3d11on12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include "overlay_protocol.h"

namespace gamemate::overlay {
inline constexpr GUID kPresentationQueue{0x67d3504a, 0x25df, 0x4e90, {0x9c, 0x4b, 0xc7, 0x26, 0x80, 0xac, 0x7b, 0x2f}};
inline constexpr GUID kPresentationQueueCount{0x67d3504b, 0x25df, 0x4e90, {0x9c, 0x4b, 0xc7, 0x26, 0x80, 0xac, 0x7b, 0x2f}};
inline GUID PresentationQueueKey(UINT index) { GUID key = kPresentationQueue; key.Data1 += 2 + index; return key; }
inline Microsoft::WRL::ComPtr<ID3D12CommandQueue> PresentationQueue(IDXGISwapChain* chain) {
  UINT count = 0, size = sizeof(count); chain->GetPrivateData(kPresentationQueueCount, &size, &count);
  GUID key = kPresentationQueue;
  if (count) {
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&chain3)))) return {};
    key = PresentationQueueKey(chain3->GetCurrentBackBufferIndex());
  }
  Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue; size = sizeof(ID3D12CommandQueue*);
  chain->GetPrivateData(key, &size, queue.GetAddressOf()); return queue;
}
inline void ClearPresentationQueues(IDXGISwapChain* chain) {
  UINT count = 0, size = sizeof(count); chain->GetPrivateData(kPresentationQueueCount, &size, &count);
  for (UINT i = 0; i < std::min(count, static_cast<UINT>(DXGI_MAX_SWAP_CHAIN_BUFFERS)); ++i) chain->SetPrivateDataInterface(PresentationQueueKey(i), nullptr);
  chain->SetPrivateData(kPresentationQueueCount, 0, nullptr); chain->SetPrivateDataInterface(kPresentationQueue, nullptr);
}
struct SwapChainTarget {
  HWND window = nullptr;
  UINT width = 0;
  UINT height = 0;
  bool composition = false;
};
inline bool ResolveSwapChainTarget(IDXGISwapChain* chain, HWND target_window, SwapChainTarget& out) {
  if (!chain || !target_window) return false;
  DXGI_SWAP_CHAIN_DESC desc{};
  if (SUCCEEDED(chain->GetDesc(&desc)) && desc.OutputWindow) {
    const bool matches = desc.OutputWindow == target_window || GetAncestor(desc.OutputWindow, GA_ROOT) == target_window;
    if (!matches || !desc.BufferDesc.Width || !desc.BufferDesc.Height) return false;
    out = {desc.OutputWindow, desc.BufferDesc.Width, desc.BufferDesc.Height, false};
    return true;
  }
  // CreateSwapChainForComposition has no OutputWindow (GetDesc either fails or returns OutputWindow == nullptr).
  Microsoft::WRL::ComPtr<IDXGISwapChain1> chain1;
  DXGI_SWAP_CHAIN_DESC1 desc1{};
  if (SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&chain1))) && SUCCEEDED(chain1->GetDesc1(&desc1)) &&
      desc1.Width >= 128 && desc1.Height >= 128 && IsWindow(target_window)) {
    out = {target_window, desc1.Width, desc1.Height, true};
    return true;
  }
  return false;
}
class Renderer {
 public:
  HRESULT Draw(IDXGISwapChain* chain, Shared& shared);
  void Reset();
 private:
  HRESULT Initialize(IDXGISwapChain* chain);
  HRESULT UpdateCandidates(Shared& shared, const RECT& client, UINT dpi);
  void CaptureBackBuffer(ID3D11Resource* buffer, Shared& shared, LONG request_id);
  Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_;
  Microsoft::WRL::ComPtr<ID3D11Device1> device_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context_;
  Microsoft::WRL::ComPtr<ID3D11On12Device> on12_;
  Microsoft::WRL::ComPtr<ID3DDeviceContextState> state_;
  Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_;
  Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> cursor_textures_[kCursorCount];
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> cursor_views_[kCursorCount];
  Microsoft::WRL::ComPtr<ID3D11BlendState> blend_;
  Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
  Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view_;
  Microsoft::WRL::ComPtr<ID3D11Buffer> opacity_;
  int width_ = 0, height_ = 0;
  LONG frame_ = -1;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> candidate_texture_;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> candidate_view_;
  Candidates candidates_;
  LONG candidate_frame_ = -1;
  UINT candidate_dpi_ = 0;
  int candidate_width_ = 0, candidate_height_ = 0;
  bool candidate_light_ = false;
};
}
