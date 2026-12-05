#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <vector>
#include <cstdlib>
#include "Memory.hpp"

// Runtime IDA-style pattern scanner over a loaded module's image.
// Usage: uintptr_t p = Pattern::Find("client.dll", "48 8B C4 ? ? 55");
//
// Only executable sections are scanned: every signature in this project matches code,
// and skipping data sections makes a scan of client.dll several times faster.
namespace Pattern {

    inline std::vector<int> Parse(const char* sig) {
        std::vector<int> out;
        for (const char* c = sig; *c; ) {
            if (*c == ' ') { ++c; continue; }
            if (*c == '?') { out.push_back(-1); ++c; if (*c == '?') ++c; continue; }
            char* end = nullptr;
            unsigned long v = strtoul(c, &end, 16);
            if (end == c) return {};          // not hex: reject the signature instead of looping forever
            out.push_back((int)(v & 0xFF));
            c = end;
        }
        return out;
    }

    struct Range { uintptr_t begin = 0, end = 0; };

    inline IMAGE_NT_HEADERS* Nt(uintptr_t base) {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        return reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    }

    // Whole mapped image.
    inline Range Image(const char* module) {
        uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(module));
        if (!base) return {};
        return { base, base + Nt(base)->OptionalHeader.SizeOfImage };
    }

    // Executable sections of a module (normally just .text).
    inline std::vector<Range> CodeRanges(const char* module) {
        std::vector<Range> out;
        uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(module));
        if (!base) return out;
        auto* nt  = Nt(base);
        auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec)
            if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)
                out.push_back({ base + sec->VirtualAddress, base + sec->VirtualAddress + sec->Misc.VirtualSize });
        return out;
    }

    inline bool InCode(const char* module, uintptr_t p) {
        for (const Range& r : CodeRanges(module)) if (p >= r.begin && p < r.end) return true;
        return false;
    }

    // Calls fn(address) for every match; stop early by returning false from fn.
    template<typename Fn>
    inline void ForEach(const char* module, const char* sig, Fn&& fn) {
        std::vector<int> bytes = Parse(sig);
        size_t n = bytes.size();
        if (!n) return;
        // first non-wildcard byte, used to skip ahead with memchr
        size_t anchor = 0;
        while (anchor < n && bytes[anchor] == -1) ++anchor;
        if (anchor == n) return;                          // all wildcards: refuse
        for (const Range& r : CodeRanges(module)) {
            auto* p   = reinterpret_cast<const uint8_t*>(r.begin);
            size_t sz = r.end - r.begin;
            if (sz < n) continue;
            size_t i = 0;
            while (i + n <= sz) {
                const void* hit = memchr(p + i + anchor, bytes[anchor], sz - n - i + 1);
                if (!hit) break;
                i = (size_t)(reinterpret_cast<const uint8_t*>(hit) - p) - anchor;
                bool ok = true;
                for (size_t j = 0; j < n; ++j)
                    if (bytes[j] != -1 && p[i + j] != (uint8_t)bytes[j]) { ok = false; break; }
                if (ok && !fn(r.begin + i)) return;
                ++i;
            }
        }
    }

    // First match, or 0.
    inline uintptr_t Find(const char* module, const char* sig) {
        uintptr_t found = 0;
        ForEach(module, sig, [&](uintptr_t a) { found = a; return false; });
        return found;
    }

    // Number of matches (capped), for uniqueness checks in the debug log.
    inline int Count(const char* module, const char* sig, int cap = 8) {
        int c = 0;
        ForEach(module, sig, [&](uintptr_t) { return ++c < cap; });
        return c;
    }

    // First match inside [start, start+len) (unguarded: the range must be readable), or 0.
    inline uintptr_t FindIn(uintptr_t start, size_t len, const char* sig) {
        std::vector<int> b = Parse(sig);
        if (b.empty() || b.size() > len) return 0;
        auto* p = reinterpret_cast<const uint8_t*>(start);
        for (size_t i = 0; i + b.size() <= len; ++i) {
            bool ok = true;
            for (size_t j = 0; j < b.size(); ++j)
                if (b[j] != -1 && p[i + j] != (uint8_t)b[j]) { ok = false; break; }
            if (ok) return start + i;
        }
        return 0;
    }

    // Resolve a RIP-relative operand: instruction at addr, rel32 at addr+offset, length len.
    inline uintptr_t Rel(uintptr_t addr, int offset = 3, int len = 7) {
        if (!addr) return 0;
        int32_t rel = Read<int32_t>(addr + offset);
        return addr + len + rel;
    }
}
