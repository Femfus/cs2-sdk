#pragma once
#include <Windows.h>
#include <cstdint>
#include <vector>

// Runtime IDA-style pattern scanner over a loaded module's image.
// Usage: uintptr_t p = Pattern::Find("client.dll", "48 8B C4 ? ? 55");
namespace Pattern {

    inline std::vector<int> Parse(const char* sig) {
        std::vector<int> out;
        for (const char* c = sig; *c; ) {
            if (*c == ' ') { ++c; continue; }
            if (*c == '?') { out.push_back(-1); ++c; if (*c == '?') ++c; continue; }
            out.push_back((int)strtoul(c, const_cast<char**>(&c), 16));
        }
        return out;
    }

    inline uintptr_t Find(const char* module, const char* sig) {
        HMODULE mod = GetModuleHandleA(module);
        if (!mod) return 0;
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(mod);
        auto* nt  = reinterpret_cast<IMAGE_NT_HEADERS*>((uint8_t*)mod + dos->e_lfanew);
        size_t size = nt->OptionalHeader.SizeOfImage;
        auto* base  = reinterpret_cast<uint8_t*>(mod);
        std::vector<int> bytes = Parse(sig);
        size_t n = bytes.size();
        if (!n || n > size) return 0;
        for (size_t i = 0; i + n <= size; ++i) {
            bool ok = true;
            for (size_t j = 0; j < n; ++j) {
                if (bytes[j] != -1 && base[i + j] != (uint8_t)bytes[j]) { ok = false; break; }
            }
            if (ok) return reinterpret_cast<uintptr_t>(base + i);
        }
        return 0;
    }

    // Resolve a RIP-relative operand: instruction at addr, rel32 at addr+offset, length len.
    inline uintptr_t Rel(uintptr_t addr, int offset = 3, int len = 7) {
        if (!addr) return 0;
        int32_t rel = *reinterpret_cast<int32_t*>(addr + offset);
        return addr + len + rel;
    }
}
