#include <windows.h>
#include <array>
#include <cwchar>
#include "overlay_ime_candidates.h"
#include "overlay_candidate_layout.h"

namespace gamemate::overlay {
bool ImeCandidates::UsesOverlay() const {
  return shared_ && Read(shared_->ime_active) && Read(shared_->visible) && !Read(shared_->collapsed) && Read(shared_->interactive);
}
void ImeCandidates::Attach(Shared& shared, HIMC context) {
  shared_ = &shared; context_ = context;
  if (pending_update_ && WriteCandidates(shared, pending_)) pending_update_ = false;
  const UINT dpi = GetDpiForWindow(reinterpret_cast<HWND>(shared.target_window));
  if (dpi != dpi_) {
    dpi_ = dpi; Candidates candidates;
    if (ReadCandidates(shared, candidates) && candidates.count) Publish(candidates);
  }
  if (source_) return;
  if (!module_) module_ = LoadLibraryExW(L"msctf.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  using GetManager = HRESULT (WINAPI*)(ITfThreadMgr**);
  const auto get = module_ ? reinterpret_cast<GetManager>(GetProcAddress(module_, "TF_GetThreadMgr")) : nullptr;
  Microsoft::WRL::ComPtr<ITfThreadMgr> thread;
  if (!get || FAILED(get(&thread)) || !thread) return;
  InterlockedExchange(&shared.ime_tsf_state, 1);
  Microsoft::WRL::ComPtr<ITfSource> source;
  if (FAILED(thread.As(&manager_)) || FAILED(manager_.As(&source))) return;
  if (SUCCEEDED(source->AdviseSink(__uuidof(ITfUIElementSink), this, &cookie_))) { source_ = source; InterlockedExchange(&shared.ime_tsf_state, 2); }
}
void ImeCandidates::Detach() {
  if (shared_) { InterlockedExchange(&shared_->ime_active, 0); pending_ = {}; pending_update_ = !WriteCandidates(*shared_, pending_); }
  shared_ = nullptr; context_ = nullptr; element_ = UINT_MAX;
  native_ui_ = false;
  native_element_ = UINT_MAX;
  if (source_ && cookie_ != TF_INVALID_COOKIE) source_->UnadviseSink(cookie_);
  cookie_ = TF_INVALID_COOKIE; source_.Reset(); manager_.Reset();
  if (module_) { FreeLibrary(module_); module_ = nullptr; }
  dpi_ = 0;
}
bool ImeCandidates::Publish(Candidates candidates) {
  if (!shared_ || (candidates.count && !MeasureCandidates(candidates, dpi_))) return false;
  pending_ = candidates;
  pending_update_ = !WriteCandidates(*shared_, pending_);
  // A busy renderer is not an unsupported input method. Keep UI ownership
  // and retry this snapshot from the owning window's next message-pump call.
  return true;
}
HRESULT STDMETHODCALLTYPE ImeCandidates::QueryInterface(REFIID iid, void** result) {
  if (!result) return E_POINTER;
  *result = nullptr;
  if (iid != __uuidof(IUnknown) && iid != __uuidof(ITfUIElementSink)) return E_NOINTERFACE;
  *result = static_cast<ITfUIElementSink*>(this); AddRef(); return S_OK;
}
bool ImeCandidates::ReadTsf(DWORD id) {
  if (!UsesOverlay() || !manager_ || reading_) return false;
  struct Reading { bool& value; Reading(bool& value) : value(value) { value = true; } ~Reading() { value = false; } } reading(reading_);
  Microsoft::WRL::ComPtr<ITfUIElement> element;
  Microsoft::WRL::ComPtr<ITfCandidateListUIElement> list;
  if (FAILED(manager_->GetUIElement(id, &element)) || !element || FAILED(element.As(&list))) return false;
  UINT count = 0, page = 0, pages = 0, selected = UINT_MAX;
  if (FAILED(list->GetCount(&count))) return false;
  if (!count) { element_ = id; native_ui_ = false; return Publish({}); }
  if (FAILED(list->GetCurrentPage(&page))) return false;
  // Page boundaries belong to the input method. A bounded page-index array
  // avoids allocating provider-controlled sizes inside game callbacks.
  std::array<UINT, 256> starts{};
  if (FAILED(list->GetPageIndex(starts.data(), static_cast<UINT>(starts.size()), &pages)) || pages > starts.size() || page >= pages) return false;
  const UINT first = starts[page], last = page + 1 < pages ? starts[page + 1] : count;
  if (first >= last || last > count || last - first > kCandidateCapacity) return false;
  list->GetSelection(&selected);
  Candidates snapshot; snapshot.count = last - first;
  snapshot.selected = selected >= first && selected < last ? selected - first : UINT_MAX;
  for (UINT row = 0; row < snapshot.count; ++row) {
    BSTR text = nullptr;
    if (FAILED(list->GetString(first + row, &text)) || !text) return false;
    const UINT length = SysStringLen(text);
    const bool fits = length < std::size(snapshot.text[row]);
    if (fits) std::copy_n(text, length, snapshot.text[row]);
    SysFreeString(text);
    if (!fits) return false;
  }
  if (!Publish(snapshot)) return false;
  element_ = id; first_ = first; native_ui_ = false; native_element_ = UINT_MAX; return true;
}
HRESULT STDMETHODCALLTYPE ImeCandidates::BeginUIElement(DWORD id, BOOL* show) {
  if (shared_) InterlockedIncrement(&shared_->ime_candidate_events);
  if (!show) return E_POINTER;
  if (UsesOverlay() && manager_) {
    Microsoft::WRL::ComPtr<ITfUIElement> element;
    Microsoft::WRL::ComPtr<ITfCandidateListUIElement> list;
    if (SUCCEEDED(manager_->GetUIElement(id, &element)) && element && SUCCEEDED(element.As(&list))) {
      // Begin establishes ownership; candidate content is only guaranteed by
      // UpdateUIElement after returning FALSE, per the TSF contract.
      element_ = id; *show = FALSE;
      native_ui_ = false; native_element_ = UINT_MAX;
    }
  }
  return S_OK;
}
HRESULT STDMETHODCALLTYPE ImeCandidates::UpdateUIElement(DWORD id) {
  if (reading_) return S_OK;
  if (!ReadTsf(id) && id == element_ && manager_) {
    element_ = UINT_MAX;
    native_ui_ = true; native_element_ = id;
    Microsoft::WRL::ComPtr<ITfUIElement> element;
    if (SUCCEEDED(manager_->GetUIElement(id, &element)) && element) element->Show(TRUE);
    Publish({});
  }
  return S_OK;
}
HRESULT STDMETHODCALLTYPE ImeCandidates::EndUIElement(DWORD id) {
  if (id == element_) { Publish({}); element_ = UINT_MAX; native_ui_ = false; }
  if (id == native_element_) { native_ui_ = false; native_element_ = UINT_MAX; }
  return S_OK;
}
void ImeCandidates::Notify(WPARAM notification, LPARAM lists) {
  if (!shared_ || element_ != UINT_MAX || reading_) return;
  if (notification == IMN_CLOSECANDIDATE) { Publish({}); native_ui_ = false; return; }
  if (!UsesOverlay() || (notification != IMN_OPENCANDIDATE && notification != IMN_CHANGECANDIDATE)) return;
  struct Reading { bool& value; Reading(bool& value) : value(value) { value = true; } ~Reading() { value = false; } } reading(reading_);
  InterlockedIncrement(&shared_->ime_candidate_events);
  for (DWORD index = 0; index < 4; ++index) if (lists & (1 << index)) {
    const DWORD size = ImmGetCandidateListW(context_, index, nullptr, 0);
    InterlockedExchange(&shared_->ime_candidate_bytes, size);
    if (size < sizeof(CANDIDATELIST) || size > 65536) continue;
    std::array<DWORD, 65536 / sizeof(DWORD)> data{};
    if (ImmGetCandidateListW(context_, index, reinterpret_cast<CANDIDATELIST*>(data.data()), size) != size) continue;
    const auto* list = reinterpret_cast<const CANDIDATELIST*>(data.data());
    const size_t offsets_end = offsetof(CANDIDATELIST, dwOffset) + static_cast<size_t>(list->dwCount) * sizeof(DWORD);
    if (offsets_end > size || list->dwPageStart >= list->dwCount) continue;
    Candidates snapshot;
    snapshot.count = std::min(list->dwPageSize ? list->dwPageSize : kCandidateCapacity, list->dwCount - list->dwPageStart);
    if (!snapshot.count || snapshot.count > kCandidateCapacity) continue;
    snapshot.selected = list->dwSelection >= list->dwPageStart ? list->dwSelection - list->dwPageStart : UINT_MAX;
    bool valid = true;
    for (UINT row = 0; row < snapshot.count; ++row) {
      const DWORD offset = list->dwOffset[list->dwPageStart + row];
      if (offset < offsets_end || offset % sizeof(wchar_t) || offset >= size) { valid = false; break; }
      const auto* text = reinterpret_cast<const wchar_t*>(reinterpret_cast<const BYTE*>(data.data()) + offset);
      const size_t available = (size - offset) / sizeof(wchar_t), length = wcsnlen_s(text, available);
      if (length >= available || length >= std::size(snapshot.text[row])) { valid = false; break; }
      std::copy_n(text, length, snapshot.text[row]);
    }
    if (valid && Publish(snapshot)) { list_ = index; first_ = list->dwPageStart; native_ui_ = false; return; }
  }
  native_ui_ = true;
}
bool ImeCandidates::Select(unsigned row) {
  Candidates snapshot;
  if (!UsesOverlay() || !ReadCandidates(*shared_, snapshot) || row >= snapshot.count) return false;
  if (element_ != UINT_MAX && manager_) {
    Microsoft::WRL::ComPtr<ITfUIElement> element;
    Microsoft::WRL::ComPtr<ITfCandidateListUIElementBehavior> behavior;
    return SUCCEEDED(manager_->GetUIElement(element_, &element)) && element && SUCCEEDED(element.As(&behavior)) &&
        SUCCEEDED(behavior->SetSelection(first_ + row)) && SUCCEEDED(behavior->Finalize());
  }
  return ImmNotifyIME(context_, NI_SELECTCANDIDATESTR, list_, first_ + row) != FALSE;
}
}
