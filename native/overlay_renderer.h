#pragma once

#include <d3d11_1.h>
#include <d3d12.h>
#include <d3d11on12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include "overlay_protocol.h"

namespace gamemate::overlay {
inline constexpr GUID kPresentationQueue{0x67d3504a, 0x25df, 0x4e90, {0x9c, 0x4b, 0xc7, 0x26, 0x80, 0xac, 0x7b, 0x2f}};
class Renderer {
 public:
  HRESULT Draw(IDXGISwapChain* chain, Shared& shared);
  void Reset();
 private:
  HRESULT Initialize(IDXGISwapChain* chain);
  HRESULT UpdateCandidates(Shared& shared, const RECT& client, UINT dpi);
  Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_;
  Microsoft::WRL::ComPtr<ID3D11Device1> device_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context_;
  Microsoft::WRL::ComPtr<ID3D11On12Device> on12_;
  Microsoft::WRL::ComPtr<ID3DDeviceContextState> state_;
  Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_;
  Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_;
  Microsoft::WRL::ComPtr<ID3D11PixelShader> cursor_;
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
};
}
