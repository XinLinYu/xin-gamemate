#pragma once

#include <windows.h>
#include <cstdint>
#include <cstring>

namespace gamemate::overlay {
inline bool IsExecutableCode(const void* address, size_t size) {
  if (!address || !size) return false;
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(address, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
  constexpr DWORD kExec = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
  if ((mbi.Protect & kExec) == 0 || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
  const auto base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
  const auto start = reinterpret_cast<uintptr_t>(address);
  return start >= base && (start - base) + size <= mbi.RegionSize;
}

inline bool IsReadableMemory(const void* address, size_t size) {
  if (!address || !size) return false;
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(address, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
  if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
  const auto base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
  const auto start = reinterpret_cast<uintptr_t>(address);
  return start >= base && (start - base) + size <= mbi.RegionSize;
}

// Follows a single leading unconditional jump (Windows EB F9 hotpatch, E9 rel32
// detour, or x64 FF 25 [rip+disp32] indirect jump) when MinHook cannot patch a
// pre-hooked function prologue directly (e.g. Steam gameoverlayrenderer64.dll).
inline void* StepJumpTarget(void* target) {
  if (!IsExecutableCode(target, 2)) return nullptr;
  const auto* bytes = static_cast<const uint8_t*>(target);
  const auto addr = reinterpret_cast<uintptr_t>(target);
  if (bytes[0] == 0xEB) {
    const auto rel = static_cast<int8_t>(bytes[1]);
    return reinterpret_cast<void*>(addr + 2 + static_cast<intptr_t>(rel));
  }
  if (bytes[0] == 0xE9 && IsExecutableCode(target, 5)) {
    int32_t rel = 0;
    std::memcpy(&rel, bytes + 1, sizeof(rel));
    return reinterpret_cast<void*>(addr + 5 + static_cast<intptr_t>(rel));
  }
#if defined(_M_X64) || defined(__x86_64__)
  if (bytes[0] == 0xFF && bytes[1] == 0x25 && IsExecutableCode(target, 6)) {
    int32_t disp = 0;
    std::memcpy(&disp, bytes + 2, sizeof(disp));
    const auto* slot = reinterpret_cast<const void* const*>(addr + 6 + static_cast<intptr_t>(disp));
    if (IsReadableMemory(slot, sizeof(void*))) return const_cast<void*>(*slot);
  }
#elif defined(_M_IX86) || defined(__i386__)
  if (bytes[0] == 0xFF && bytes[1] == 0x25 && IsExecutableCode(target, 6)) {
    uint32_t abs_addr = 0;
    std::memcpy(&abs_addr, bytes + 2, sizeof(abs_addr));
    const auto* slot = reinterpret_cast<const void* const*>(static_cast<uintptr_t>(abs_addr));
    if (IsReadableMemory(slot, sizeof(void*))) return const_cast<void*>(*slot);
  }
#endif
  return nullptr;
}
}  // namespace gamemate::overlay
