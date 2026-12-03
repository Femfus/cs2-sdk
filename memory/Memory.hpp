#pragma once
#include <Windows.h>
#include <TlHelp32.h>
#include <cstdint>

// Thin helpers for reading game memory from an internal (injected) context.
// For internal cheats you typically just cast directly — these are here for
// clarity and to handle edge cases.

// SEH-guarded so a stale entity pointer returns zero instead of crashing the game.
template<typename T>
inline T Read(uintptr_t address) {
    T value{};
    if (address < 0x10000) return value;
    __try { value = *reinterpret_cast<T*>(address); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    return value;
}

// SEH-guarded write; returns false instead of crashing on a bad address.
template<typename T>
inline bool Write(uintptr_t address, const T& value) {
    if (address < 0x10000) return false;
    __try { *reinterpret_cast<T*>(address) = value; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

template<typename T>
inline T* Ptr(uintptr_t address) {
    return reinterpret_cast<T*>(address);
}

// Resolve a pointer chain: base + offsets[0] + offsets[1] + ...
// Returns 0 if any link in the chain is null/unreadable.
template<typename... Offsets>
inline uintptr_t ResolvePtr(uintptr_t base, Offsets... offsets) {
    uintptr_t addr = base;
    for (uintptr_t off : { static_cast<uintptr_t>(offsets)... }) {
        uintptr_t next = Read<uintptr_t>(addr);
        if (!next) return 0;
        addr = next + off;
    }
    return addr;
}

// Get the base address of a loaded module by name (internal — no ReadProcessMemory needed).
inline uintptr_t GetModuleBase(const char* name) {
    return reinterpret_cast<uintptr_t>(GetModuleHandleA(name));
}
