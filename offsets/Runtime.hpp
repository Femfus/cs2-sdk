#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include "offsets.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../debug/Log.hpp"

// Runtime resolution of the client.dll globals in offsets.hpp.
//
// Every signature below was checked against client.dll build 2000951 (1.42.0.1, files
// dated 2026-11-24): each matches exactly once and resolves to the same RVA as the
// cs2-dumper default. Each global has two independent signatures where the binary
// allowed it; the second is only tried when the first fails.
//
// dwLocalPlayerPawn has no code reference to sign (the game reaches the local pawn
// through the local controller's pawn handle), so GetLocalPawn() in EntityList.hpp does
// the same and only falls back to the default when the build matches the defaults.
namespace Offsets {

    struct Sig { const char* pattern; int rel_at; int insn_len; };

    enum class Source : uint8_t { Default, Signature, Derived };

    struct Entry {
        const char* name;
        uintptr_t*  slot;
        uintptr_t   def;      // built-in default (dumper)
        Source      src;
        const char* how;      // which signature / derivation won
    };

    inline Entry g_entries[] = {
        { "dwEntityList",            &offsets::client::dwEntityList,            0, Source::Default, "" },
        { "dwLocalPlayerController", &offsets::client::dwLocalPlayerController, 0, Source::Default, "" },
        { "dwViewMatrix",            &offsets::client::dwViewMatrix,            0, Source::Default, "" },
        { "dwCSGOInput",             &offsets::client::dwCSGOInput,             0, Source::Default, "" },
        { "dwViewAngles",            &offsets::client::dwViewAngles,            0, Source::Default, "" },
        { "buttons::jump",           &offsets::buttons::jump,                   0, Source::Default, "" },
    };
    inline constexpr int kEntryCount = sizeof(g_entries) / sizeof(g_entries[0]);

    inline bool g_resolved             = false;
    inline int  g_scanned              = 0;     // resolved by signature or derivation
    inline int  g_changed              = 0;     // differ from the built-in default
    inline bool g_buildMatchesDefaults = false; // every scanned value equals its default

    namespace detail {
        inline uintptr_t g_base = 0;
        inline Pattern::Range g_img{};

        // A global must live inside client.dll and outside its code.
        inline bool IsDataRva(uintptr_t rva) {
            if (!rva || g_base + rva >= g_img.end) return false;
            return !Pattern::InCode("client.dll", g_base + rva);
        }

        inline uintptr_t FromSigs(const Sig* sigs, int n, int& which) {
            for (int i = 0; i < n; ++i) {
                uintptr_t m = Pattern::Find("client.dll", sigs[i].pattern);
                if (!m) continue;
                uintptr_t rva = Pattern::Rel(m, sigs[i].rel_at, sigs[i].insn_len) - g_base;
                if (IsDataRva(rva)) { which = i; return rva; }
            }
            which = -1;
            return 0;
        }

        inline Entry& E(const char* name) {
            for (Entry& e : g_entries) if (!strcmp(e.name, name)) return e;
            return g_entries[0];
        }

        inline void Set(const char* name, uintptr_t rva, Source src, const char* how) {
            Entry& e = E(name);
            *e.slot = rva; e.src = src; e.how = how;
        }

        // ---- signatures (build 2000951) ----

        // mov [rip+X], rcx ; jmp ... ; int3          (stores the CGameEntitySystem*)
        // mov rax, [rip+X] ; mov r15d, 0x7FFF         (entity handle mask follows)
        inline const Sig kEntityList[] = {
            { "48 89 0D ? ? ? ? E9 ? ? ? ? CC", 3, 7 },
            { "48 8B 05 ? ? ? ? 41 BF FF 7F 00 00", 3, 7 },
        };
        // mov rax, [rip+X] ; mov [r14+...], edi
        // lea rdx, [rip+X] ; mov rdx, [rdx+r8*8]      (per-split-screen-slot array, slot 0)
        inline const Sig kLocalController[] = {
            { "48 8B 05 ? ? ? ? 41 89 BE", 3, 7 },
            { "48 8D 15 ? ? ? ? 4A 8B 14 C2", 3, 7 },
        };
        // lea rcx/rax, [rip+X] ; shl rax/rcx, 6       (64-byte matrix array)
        inline const Sig kViewMatrix[] = {
            { "48 8D 0D ? ? ? ? 48 C1 E0 06", 3, 7 },
            { "48 8D 05 ? ? ? ? 48 C1 E1 06", 3, 7 },
        };
        // Body of the `thirdperson` / `firstperson` concommands:
        //   +0x00 mov r8, [rip+P]      P = global holding CCSGOInput*
        //   +0x33 lea rax, [r8+A]      A = per-slot view angles inside CCSGOInput
        inline const char* kTpCmd =
            "4C 8B 05 ? ? ? ? 41 8B 80 ? ? ? ? 85 C0 74 ? FF C8 48 63 C8 49 8B 80 ? ? ? ? "
            "48 69 D1 ? ? ? ? 48 05 ? ? ? ? 48 03 C2 EB ? 49 8D 80 ? ? ? ?";
        constexpr int kTpViewAngDisp = 0x33;
        // mov [rip+X], rax ; xorps xmm0,xmm0 ; movups [rip+..], xmm0   (CCSGOInput ctor)
        inline const Sig kCSGOInput[] = {
            { "48 89 05 ? ? ? ? 0F 57 C0 0F 11 05", 3, 7 },
        };
        // Button registration: xor r8d,r8d ; lea rdx,"name" ; lea rcx,button ; call ctor.
        // All ~250 buttons use it; we pick the one whose name string is "jump".
        inline const char* kButtonReg = "45 33 C0 48 8D 15 ? ? ? ? 48 8D 0D ? ? ? ? E8";
        constexpr uintptr_t kButtonStateOffset = 0x28;   // int32 state inside the button object

        inline bool NameIs(uintptr_t p, const char* want) {
            if (p < g_img.begin || p + 32 >= g_img.end) return false;
            return !strcmp(reinterpret_cast<const char*>(p), want);
        }

        inline uintptr_t FindButton(const char* name) {
            uintptr_t obj = 0;
            Pattern::ForEach("client.dll", kButtonReg, [&](uintptr_t a) {
                if (!NameIs(Pattern::Rel(a + 3, 3, 7), name)) return true;
                obj = Pattern::Rel(a + 10, 3, 7);
                return false;
            });
            return obj ? obj - g_base : 0;
        }
    }

    // client.dll's base address. It never moves while the game runs, so per-frame and
    // per-tick code uses this instead of calling GetModuleHandleA each time (ROADMAP O4).
    inline uintptr_t ClientBase() {
        if (!detail::g_base) detail::g_base = reinterpret_cast<uintptr_t>(GetModuleHandleA("client.dll"));
        return detail::g_base;
    }

    // Call once after client.dll is loaded, before any feature reads an offset.
    inline void Resolve() {
        using namespace detail;
        g_base = reinterpret_cast<uintptr_t>(GetModuleHandleA("client.dll"));
        g_img  = Pattern::Image("client.dll");
        if (!g_base) { Log::Error("[offsets] client.dll not loaded"); return; }
        for (Entry& e : g_entries) { e.def = *e.slot; e.src = Source::Default; e.how = "built-in default"; }

        int w = -1;
        if (uintptr_t r = FromSigs(kEntityList, 2, w))
            Set("dwEntityList", r, Source::Signature, w == 0 ? "sig A (entity system store)" : "sig B (0x7FFF mask)");
        if (uintptr_t r = FromSigs(kLocalController, 2, w))
            Set("dwLocalPlayerController", r, Source::Signature, w == 0 ? "sig A" : "sig B (slot array)");
        if (uintptr_t r = FromSigs(kViewMatrix, 2, w))
            Set("dwViewMatrix", r, Source::Signature, w == 0 ? "sig A" : "sig B");

        // CCSGOInput + view angles from the thirdperson command
        uintptr_t inputRva = 0, viewAngDisp = 0;
        if (uintptr_t m = Pattern::Find("client.dll", kTpCmd)) {
            uintptr_t ptrGlobal = Pattern::Rel(m, 3, 7);
            if (IsDataRva(ptrGlobal - g_base)) {
                uintptr_t obj = Read<uintptr_t>(ptrGlobal);
                if (obj > g_base && IsDataRva(obj - g_base)) inputRva = obj - g_base;
            }
            uint32_t d = (uint32_t)Read<int32_t>(m + kTpViewAngDisp);
            if (d && d < 0x2000) viewAngDisp = d;
        }
        if (inputRva) Set("dwCSGOInput", inputRva, Source::Signature, "thirdperson cmd (input pointer)");
        else if (uintptr_t r = FromSigs(kCSGOInput, 1, w)) { inputRva = r; Set("dwCSGOInput", r, Source::Signature, "sig B (ctor store)"); }

        if (inputRva) {
            uintptr_t disp = viewAngDisp ? viewAngDisp
                                         : E("dwViewAngles").def - E("dwCSGOInput").def; // default layout
            Set("dwViewAngles", inputRva + disp, Source::Derived,
                viewAngDisp ? "dwCSGOInput + disp from thirdperson cmd" : "dwCSGOInput + default 0x688");
        }

        if (uintptr_t b = FindButton("jump"))
            Set("buttons::jump", b + kButtonStateOffset, Source::Signature, "button \"jump\" + 0x28");

        g_scanned = g_changed = 0;
        for (Entry& e : g_entries) {
            if (e.src != Source::Default) ++g_scanned;
            if (*e.slot != e.def) ++g_changed;
        }
        g_buildMatchesDefaults = (g_scanned == kEntryCount && g_changed == 0);
        g_resolved = true;

        for (Entry& e : g_entries) {
            const char* tag = e.src == Source::Default ? "DEFAULT" : (*e.slot == e.def ? "same" : "CHANGED");
            if (e.src == Source::Default)
                Log::Warn("[offsets] %-24s client+0x%llX  %s (signature failed)", e.name, (unsigned long long)*e.slot, tag);
            else
                Log::Info("[offsets] %-24s client+0x%llX  %-7s via %s", e.name, (unsigned long long)*e.slot, tag, e.how);
        }
        if (g_buildMatchesDefaults) Log::Ok("[offsets] %d/%d resolved, all equal the built-in defaults", g_scanned, kEntryCount);
        else Log::Warn("[offsets] %d/%d resolved, %d differ from the built-in defaults (game updated?)",
                       g_scanned, kEntryCount, g_changed);
    }
}
