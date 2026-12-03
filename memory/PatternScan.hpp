#pragma once
#include <Windows.h>
#include <cstdint>
#include <string_view>
#include "Memory.hpp"

// Scan a module's .text section for a byte pattern.
// Pattern format: "AA BB ? DD ??" — space-separated hex bytes, '?' is wildcard.
// Returns the address of the first match, or 0 if not found.
inline uintptr_t PatternScan(const char* module_name, std::string_view pattern)
{
    HMODULE mod = GetModuleHandleA(module_name);
    if (!mod) return 0;

    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(mod);
    auto* nt  = reinterpret_cast<IMAGE_NT_HEADERS*>(
                    reinterpret_cast<uintptr_t>(mod) + dos->e_lfanew);

    uintptr_t base = reinterpret_cast<uintptr_t>(mod);
    uintptr_t size = nt->OptionalHeader.SizeOfImage;

    // Parse pattern string into bytes + mask
    uint8_t  bytes[512];
    bool     mask[512];
    size_t   len = 0;

    size_t i = 0;
    while (i < pattern.size() && len < 512) {
        while (i < pattern.size() && pattern[i] == ' ') ++i;
        if (i >= pattern.size()) break;

        if (pattern[i] == '?') {
            mask[len]  = false; // wildcard
            bytes[len] = 0;
            ++len;
            ++i;
            if (i < pattern.size() && pattern[i] == '?') ++i; // skip second '?'
        } else {
            auto hex = [](char c) -> uint8_t {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return 0;
            };
            // a lone trailing digit ("AB C") is read as a single nibble, never past the end
            bool two = (i + 1 < pattern.size()) && pattern[i+1] != ' ';
            bytes[len] = two ? (uint8_t)((hex(pattern[i]) << 4) | hex(pattern[i+1])) : hex(pattern[i]);
            mask[len]  = true;
            ++len;
            i += two ? 2 : 1;
        }
    }

    if (len == 0) return 0;
    if (i < pattern.size()) return 0; // pattern longer than 512 bytes: refuse instead of truncating

    const uint8_t* data = reinterpret_cast<const uint8_t*>(base);
    for (uintptr_t off = 0; off + len <= size; ++off) {
        bool found = true;
        for (size_t j = 0; j < len; ++j) {
            if (mask[j] && data[off + j] != bytes[j]) { found = false; break; }
        }
        if (found) return base + off;
    }
    return 0;
}

// Resolve a relative CALL/JMP: reads the 4-byte offset at (addr+offset) and adds the
// instruction end (addr + offset + 4) to get the absolute target.
inline uintptr_t RelativeToAbsolute(uintptr_t addr, int offset = 1) {
    if (!addr) return 0;
    return addr + offset + 4 + Read<int32_t>(addr + offset);
}
