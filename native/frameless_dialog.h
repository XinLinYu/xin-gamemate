#pragma once

#include <windows.h>
#include <stdexcept>

namespace gamemate {
// Restrict the hook to this modal call and thread; keep the native dialog's
// controls, validation and cancellation rather than replacing its workflow.
class FramelessDialog {
 public:
  FramelessDialog() : hook_(SetWindowsHookExW(WH_CBT, Hook, nullptr, GetCurrentThreadId())) {
    if (!hook_) throw std::runtime_error("无法准备无标题栏对话框，请重试。");
  }
  ~FramelessDialog() { UnhookWindowsHookEx(hook_); }
  FramelessDialog(const FramelessDialog&) = delete;
  FramelessDialog& operator=(const FramelessDialog&) = delete;
 private:
  static LRESULT CALLBACK Hook(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HCBT_CREATEWND || code == HCBT_ACTIVATE) {
      const auto window = reinterpret_cast<HWND>(wparam);
      const auto style = GetWindowLongPtrW(window, GWL_STYLE);
      if (!(style & WS_CHILD) && (style & WS_CAPTION)) {
        SetWindowLongPtrW(window, GWL_STYLE, style & ~WS_CAPTION);
        if (code == HCBT_ACTIVATE) SetWindowPos(window, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
      }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
  }
  HHOOK hook_;
};

inline int FramelessMessageBox(HWND owner, const wchar_t* text, const wchar_t* title, UINT type) {
  const FramelessDialog dialog;
  return MessageBoxW(owner, text, title, type);
}
}
