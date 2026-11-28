#pragma once

#include <windows.h>
#include <imm.h>
#include <msctf.h>
#include <wrl/client.h>
#include "overlay_protocol.h"

namespace gamemate::overlay {
// Owned and called by the game's window thread. It observes the existing TSF
// manager; it never changes the game's COM apartment or filters installed TIPs.
class ImeCandidates final : public ITfUIElementSink {
 public:
  void Attach(Shared& shared, HIMC context);
  void Detach();
  void Notify(WPARAM notification, LPARAM lists);
  bool Select(unsigned row);
  bool UsesOverlay() const;
  bool NativeUiRequired() const { return native_ui_; }
  void ResetNativeUi() { native_ui_ = false; native_element_ = UINT_MAX; }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override;
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references_); }
  ULONG STDMETHODCALLTYPE Release() override { return InterlockedDecrement(&references_); }
  HRESULT STDMETHODCALLTYPE BeginUIElement(DWORD id, BOOL* show) override;
  HRESULT STDMETHODCALLTYPE UpdateUIElement(DWORD id) override;
  HRESULT STDMETHODCALLTYPE EndUIElement(DWORD id) override;
 private:
  bool ReadTsf(DWORD id);
  bool Publish(Candidates candidates);
  Shared* shared_ = nullptr;
  HIMC context_ = nullptr;
  HMODULE module_ = nullptr;
  DWORD cookie_ = TF_INVALID_COOKIE, element_ = UINT_MAX, first_ = 0, list_ = 0;
  volatile LONG references_ = 1;
  bool reading_ = false;
  UINT dpi_ = 0;
  bool native_ui_ = false;
  DWORD native_element_ = UINT_MAX;
  Candidates pending_;
  bool pending_update_ = false;
  Microsoft::WRL::ComPtr<ITfSource> source_;
  Microsoft::WRL::ComPtr<ITfUIElementMgr> manager_;
};
}
