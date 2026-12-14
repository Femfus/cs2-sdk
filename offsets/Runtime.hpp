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
// allowed it. At injection each must still match exactly once, and two that both resolve
// must agree; a global no checked signature found keeps its default and is not
// Trusted() for writes unless every other global still equals its default.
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
        bool        verified; // found by a signature (or derived from one) that was checked
    };

    inline Entry g_entries[] = {
        { "dwEntityList",            &offsets::client::dwEntityList,            0, Source::Default, "", false },
        { "dwLocalPlayerController", &offsets::client::dwLocalPlayerController, 0, Source::Default, "", false },
        { "dwViewMatrix",            &offsets::client::dwViewMatrix,            0, Source::Default, "", false },
        { "dwCSGOInput",             &offsets::client::dwCSGOInput,             0, Source::Default, "", false },
        { "dwViewAngles",            &offsets::client::dwViewAngles,            0, Source::Default, "", false },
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
            // rva is (address - g_base) unsigned: an address below client.dll wraps to a huge
            // rva, so check the full address against both ends of the image
            if (!rva || g_base + rva < g_img.begin || g_base + rva >= g_img.end) return false;
            return !Pattern::InCode("client.dll", g_base + rva);
        }

        // The match of a signature, or 0 unless it matches exactly once: a generic signature
        // that starts matching twice after an update must not pick whichever comes first.
        inline uintptr_t FindUnique(const char* sig) {
            uintptr_t first = 0; int n = 0;
            Pattern::ForEach("client.dll", sig, [&](uintptr_t a) { if (!n) first = a; return ++n < 2; });
            return n == 1 ? first : 0;
        }

        // Every signature is tried; each must match once and point at data, and the ones
        // that resolve must agree, otherwise the global keeps its (untrusted) default.
        inline uintptr_t FromSigs(const char* name, const Sig* sigs, int n, int& which) {
            uintptr_t rva = 0; which = -1;
            for (int i = 0; i < n; ++i) {
                uintptr_t m = FindUnique(sigs[i].pattern);
                if (!m) continue;
                uintptr_t r = Pattern::Rel(m, sigs[i].rel_at, sigs[i].insn_len) - g_base;
                if (!IsDataRva(r)) continue;
                if (!rva) { rva = r; which = i; continue; }
                if (r != rva) {
                    Log::Error("[offsets] %s: signatures disagree (client+0x%llX vs client+0x%llX)", name,
                               (unsigned long long)rva, (unsigned long long)r);
                    which = -1;
                    return 0;
                }
            }
            return rva;
        }

        inline Entry* E(const char* name) {
            for (Entry& e : g_entries) if (!strcmp(e.name, name)) return &e;
            Log::Error("[offsets] unknown global \"%s\"", name);
            return nullptr;
        }

        inline void Set(const char* name, uintptr_t rva, Source src, const char* how, bool verified = true) {
            Entry* e = E(name);
            if (!e) return;
            *e->slot = rva; e->src = src; e->how = how; e->verified = verified;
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
        // On build 2000951 rax is the vtable (lea rax, [rip+..] just before), so X is the
        // static object itself, the same value the thirdperson path reads from its global.
        inline const Sig kCSGOInput[] = {
            { "48 89 05 ? ? ? ? 0F 57 C0 0F 11 05", 3, 7 },
        };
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
        for (Entry& e : g_entries) { e.def = *e.slot; e.src = Source::Default; e.how = "built-in default"; e.verified = false; }

        int w = -1;
        if (uintptr_t r = FromSigs("dwEntityList", kEntityList, 2, w))
            Set("dwEntityList", r, Source::Signature, w == 0 ? "sig A (entity system store)" : "sig B (0x7FFF mask)");
        if (uintptr_t r = FromSigs("dwLocalPlayerController", kLocalController, 2, w))
            Set("dwLocalPlayerController", r, Source::Signature, w == 0 ? "sig A" : "sig B (slot array)");
        if (uintptr_t r = FromSigs("dwViewMatrix", kViewMatrix, 2, w))
            Set("dwViewMatrix", r, Source::Signature, w == 0 ? "sig A" : "sig B");

        // CCSGOInput + view angles from the thirdperson command. It matches twice (the
        // thirdperson and firstperson commands share the body): every match must agree.
        uintptr_t inputRva = 0, viewAngDisp = 0;
        {
            uintptr_t ptrGlobal = 0; uint32_t disp = 0; int n = 0; bool agree = true;
            Pattern::ForEach("client.dll", kTpCmd, [&](uintptr_t m) {
                uintptr_t g = Pattern::Rel(m, 3, 7);
                uint32_t  d = (uint32_t)Read<int32_t>(m + kTpViewAngDisp);
                if (n++ == 0) { ptrGlobal = g; disp = d; }
                else if (g != ptrGlobal || d != disp) agree = false;
                return n < 4;
            });
            if (n && !agree) Log::Error("[offsets] thirdperson command matches disagree: dwCSGOInput not taken from it");
            else if (n) {
                if (IsDataRva(ptrGlobal - g_base)) {
                    uintptr_t obj = Read<uintptr_t>(ptrGlobal);
                    if (obj > g_base && IsDataRva(obj - g_base)) inputRva = obj - g_base;
                }
                if (disp && disp < 0x2000) viewAngDisp = disp;
            }
        }
        if (inputRva) Set("dwCSGOInput", inputRva, Source::Signature, "thirdperson cmd (input pointer)");
        else if (uintptr_t r = FromSigs("dwCSGOInput", kCSGOInput, 1, w)) {
            // X must hold a vtable (whose first entry is code), i.e. X is the object and not a
            // pointer to it; otherwise dwViewAngles = X + disp would point at the wrong thing
            uintptr_t vt = Read<uintptr_t>(g_base + r);
            if (vt > g_base && IsDataRva(vt - g_base) && Pattern::InCode("client.dll", Read<uintptr_t>(vt))) {
                inputRva = r;
                Set("dwCSGOInput", r, Source::Signature, "sig B (ctor store)");
            } else {
                Log::Error("[offsets] dwCSGOInput: ctor store at client+0x%llX does not hold a vtable", (unsigned long long)r);
            }
        }

        if (inputRva) {
            Entry* va = E("dwViewAngles"); Entry* in = E("dwCSGOInput");
            uintptr_t disp = viewAngDisp ? viewAngDisp : va->def - in->def; // default layout
            // with the default displacement it is only trusted while the build matches the defaults
            Set("dwViewAngles", inputRva + disp, Source::Derived,
                viewAngDisp ? "dwCSGOInput + disp from thirdperson cmd" : "dwCSGOInput + default 0x688",
                viewAngDisp != 0);
        }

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
        for (Entry& e : g_entries)
            if (!e.verified && !g_buildMatchesDefaults)
                Log::Warn("[offsets] %s is not verified on this build: features that write through it stay off", e.name);
    }

    // May the SDK WRITE through this global? Only if a checked signature found it, or the
    // build still matches every default. Reads of a wrong global return garbage; writes
    // corrupt some other game variable, so writers fail closed on this.
    inline bool Trusted(const char* name) {
        const Entry* e = detail::E(name);
        return e && g_resolved && (e->verified || g_buildMatchesDefaults);
    }
}
