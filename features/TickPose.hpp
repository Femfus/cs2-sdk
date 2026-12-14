#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstddef>
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../debug/Log.hpp"
#include "../interfaces/Schema.hpp"
#include "EntityList.hpp"
#include "Skeleton.hpp"

// Tick-exact hitbox poses from the game's own per-network-tick hitbox history (T76).
//
// The ragebot used to aim at the RENDERED bones (CModelState bone array, interpolated per
// frame) and shot them with the frame's interpolated timing. The server rewinds the target to
// a tick pose. The client keeps one itself: after each network update the pawn's bones are
// set up and the hitbox transforms of that sim tick are pushed into a 4-entry ring on the pawn.
//
// What was read in client.dll (build of 2026-12, static disassembly, pefile + capstone):
//   UpdateHitboxHistory(pawn, tick)   client+0xC96E50 (C_CSPlayerPawn vtable slot 277, through
//                                     a jmp thunk; also the reverie signature, unique)
//     mov eax,[pawn+0x30D4] ; ... lea rbx,[pawn+0x2000] ; mov edx,[rbx+0x10D0] ; ...
//     imul rcx,rax,0x430 ; cmp [rcx+rbx+0x10],r14d          (kSigHistory, unique)
//     -> history at pawn+0x2000: +0x10 records[4] of 0x430, +0x10D0 first, +0x10D4 count.
//        Record: +0x00 tick, +0x10 count, +0x20 CTransform* (0x20 each: pos, scale, quat).
//        Entries with a tick >= the new one are dropped first, so ticks rise along the ring.
//   Its only caller (client+0x37F03F) passes tick = (int)(pawn->m_flSimulationTime * 64 + 0.5)
//     movss xmm0,[rcx+0x3B4] ; ... cvttss2si edx,xmm0 ; call [rax+0x8A8]   (kSigCaller, unique)
//     -> the ring is keyed by SIM tick; 0x3B4 is checked against the schema m_flSimulationTime
//        and 0x8A8 / 8 against the pawn vtable (the slot must jmp to UpdateHitboxHistory).
//   The transforms come from GetHitboxTransforms(skeleton, list, out, hash) client+0xAA7940:
//   the hitbox list of the active set ([skel+0x3FC] = m_nHitboxSet, model at [skel+0x1E0]), one
//   transform per hitbox = the world transform of the hitbox's bone (forced-transform hitboxes:
//   node transform x forced transform). Unless
//     mov rdx,[skel+0x440] ; test rdx,rdx ; je ; mov eax,[rsi] ; cmp [rdx],eax ; jne ;
//     mov rcx,r14 ; call CopyTransforms                        (kSigOverride, unique)
//   -> skeleton+0x440 is a hitbox transform OVERRIDE: when set and its count equals the list's,
//      its transforms are copied out instead (CopyTransforms reads [src]=count, [src+0x10]=data:
//      kSigCopy "mov rdx,[r14+0x10] ; movsxd r8,[r14]", inside the called function). The same
//      check sits in a second hitbox routine (client+0xAA1501). So whatever asks the skeleton
//      for its hitbox transforms while it is set gets the override: our record pose.
//      Reverie's struct had the data pointer at +0x8; on this build it is +0x10 (verified here).
//
// NOT verified (measure with tests/scripts/bonediff.txt and the rage A/B cases):
//   - that the engine's bullet / visibility TRACE against a player reads these transforms (it
//     goes through physics; the override is honoured by both hitbox routines found, but the
//     trace path into them was not followed);
//   - that the history pose equals the server's pose of that tick (bonediff bd_tp_*);
//   - the order of the history's hitbox list equals our model set's (checked at run time:
//     each transform must sit on the bone of the hitbox at the same index, LayoutCheck).
// Everything fails closed: a pattern missing or a value off -> Ok() false, one log line, the
// ragebot keeps the rendered-bone path.
namespace TickPose {

    constexpr int kRing = 4;

    struct Layout {
        uintptr_t hist = 0x2000;      // pawn + : CHitboxTransformHistory
        uintptr_t recs = 0x10;        // history + : records[kRing]
        uintptr_t stride = 0x430;     // record size
        uintptr_t first = 0x10D0;     // history + : int first
        uintptr_t count = 0x10D4;     // history + : int count
        uintptr_t recTick = 0x00;     // record + : int tick
        uintptr_t recCount = 0x10;    // record + : int count
        uintptr_t recData = 0x20;     // record + : CTransform*
        uintptr_t ovr = 0x440;        // skeleton + : override*
        uintptr_t ovrData = 0x10;     // override + : CTransform* (count at +0)
        uintptr_t simTime = 0;        // the caller's m_flSimulationTime
        int       vslot = 277;        // pawn vtable slot of the updater
    };
    inline Layout g_lay;
    inline bool   g_ok = false;          // offsets verified (Init) and not switched off since
    inline bool   g_vtChecked = false;   // the vtable slot was checked on a live pawn
    inline uintptr_t g_updater = 0;
    inline char   g_why[160] = "not initialised";

    inline bool Fail(const char* fmt, ...) {
        va_list a; va_start(a, fmt); vsnprintf(g_why, sizeof(g_why), fmt, a); va_end(a);
        Log::Warn("[tickpose] off: %s (the ragebot keeps the rendered bones)", g_why);
        g_ok = false;
        return false;
    }

    inline uintptr_t FindUnique(const char* sig, const char* what) {
        int n = Pattern::Count("client.dll", sig, 2);
        if (n != 1) { Fail("%s: %d matches (want 1)", what, n); return 0; }
        return Pattern::Find("client.dll", sig);
    }

    // Injection (Hooks::Init, after Schema / SchemaTable). Reads every offset from the code.
    inline bool Init() {
        g_ok = false; g_vtChecked = false;
        static const char* kSigUpdater =
            "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 55 41 56 41 57 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 48 8B 01 44 8B F2 48 8B F9 FF 90";
        static const char* kSigHistory =
            "8B 87 ? ? ? ? 85 C0 7E ? 48 8D 9F ? ? ? ? 0F 1F 00 8B 93 ? ? ? ? FF C8 03 C2 25 03 00 00 80 7D ? FF C8 83 C8 FC FF C0 48 98 48 69 C8 ? ? ? ? 44 39 74 19 ?";
        static const char* kSigCaller =
            "F3 0F 10 81 ? ? ? ? 48 8B 01 F3 0F 59 C6 F3 0F 58 C7 F3 0F 2C D0 FF 90 ? ? ? ?";
        static const char* kSigOverride =
            "48 8B 97 ? ? ? ? 48 85 D2 74 ? 8B 06 39 02 75 ? 49 8B CE E8";
        static const char* kSigCopy =
            "49 8B 56 ? 4D 63 06 4C 8B 7C 24 ? 48 8B 7C 24";
        uintptr_t base = Offsets::ClientBase();
        uintptr_t up = FindUnique(kSigUpdater, "UpdateHitboxHistory");
        uintptr_t hs = up ? FindUnique(kSigHistory, "history ring code") : 0;
        if (!hs) return false;
        if (hs < up || hs - up > 0x100) return Fail("history code at +0x%llX of the updater (want inside its first 0x100 bytes)", (unsigned long long)(hs - up));
        Layout L;
        uint32_t cnt  = Read<uint32_t>(hs + 2);
        L.hist        = Read<uint32_t>(hs + 13);
        L.first       = Read<uint32_t>(hs + 22);
        L.stride      = Read<uint32_t>(hs + 49);
        L.count       = cnt - (uint32_t)L.hist;
        uint8_t tickDisp = Read<uint8_t>(hs + 57);        // cmp [rcx+rbx+X]: X = records + tick
        if (L.hist < 0x100 || L.hist > 0x8000 || L.count != L.first + 4 || L.stride < 0x30 || L.stride > 0x1000 ||
            L.first < L.recs + kRing * L.stride || tickDisp != L.recs + L.recTick)
            return Fail("history layout implausible: hist +0x%llX first +0x%llX count +0x%llX stride 0x%llX tick disp 0x%02X",
                        (unsigned long long)L.hist, (unsigned long long)L.first, (unsigned long long)L.count,
                        (unsigned long long)L.stride, tickDisp);
        // the pushed record: lea rbx,[hist+V] ; imul ; ... ; add rbx,rcx ; mov [rcx+hist+T],eax
        // (V = records + the transform vector, T = records + tick), then the vector's data is
        // read as [rbx+D] before the copy-in call
        uintptr_t pv = Pattern::FindIn(up, 0x300, "48 8D 5E ? 48 69 C8 ? ? ? ? 8B 85 ? ? ? ? 48 03 D9 89 44 31 ?");
        uintptr_t pd = Pattern::FindIn(up, 0x300, "48 8B 4B ? 4C 2B C2 E8");
        if (!pv || !pd) return Fail("record vector code not found in the updater (%p / %p)", (void*)pv, (void*)pd);
        uintptr_t vec = Read<uint8_t>(pv + 3) - L.recs;
        if (Read<uint32_t>(pv + 7) != L.stride || Read<uint8_t>(pv + 23) != L.recs + L.recTick || vec != L.recCount)
            return Fail("record layout: vector at +0x%llX (want +0x%llX), stride 0x%X, tick disp 0x%02X",
                        (unsigned long long)vec, (unsigned long long)L.recCount, Read<uint32_t>(pv + 7), Read<uint8_t>(pv + 23));
        if (vec + Read<uint8_t>(pd + 3) != L.recData)
            return Fail("record data at +0x%llX (want +0x%llX)", (unsigned long long)(vec + Read<uint8_t>(pd + 3)), (unsigned long long)L.recData);
        uintptr_t cs = FindUnique(kSigCaller, "UpdateHitboxHistory caller");
        if (!cs) return false;
        L.simTime = Read<uint32_t>(cs + 4);
        uint32_t vofs = Read<uint32_t>(cs + 25);
        if (vofs % 8 || vofs / 8 > 1024) return Fail("caller vtable offset 0x%X implausible", vofs);
        L.vslot = (int)(vofs / 8);
        int32_t schemaSim = Schema::Offset("C_BaseEntity", "m_flSimulationTime");
        if (schemaSim <= 0 || (uintptr_t)schemaSim != L.simTime)
            return Fail("the caller keys by [pawn+0x%llX], schema m_flSimulationTime is 0x%X", (unsigned long long)L.simTime, schemaSim);
        uintptr_t ov = FindUnique(kSigOverride, "hitbox transform override check");
        uintptr_t cp = ov ? FindUnique(kSigCopy, "override copy") : 0;
        if (!cp) return false;
        L.ovr = Read<uint32_t>(ov + 3);
        uintptr_t copyFn = ov + 0x15 + 5 + (intptr_t)Read<int32_t>(ov + 0x16);
        if (cp < copyFn || cp - copyFn > 0x200) return Fail("override copy read at +0x%llX of the copy called by the check", (unsigned long long)(cp - copyFn));
        L.ovrData = Read<uint8_t>(cp + 3);
        if (L.ovr < 0x100 || L.ovr > 0x2000 || L.ovrData != 0x10)
            return Fail("override at skeleton +0x%llX, data at +0x%llX (want +0x10)", (unsigned long long)L.ovr, (unsigned long long)L.ovrData);
        g_lay = L; g_updater = up; g_ok = true;
        snprintf(g_why, sizeof(g_why), "ok");
        Log::Ok("[tickpose] hitbox history: updater client+0x%llX, history pawn+0x%llX (%d x 0x%llX, first +0x%llX count +0x%llX), "
                "keyed by [pawn+0x%llX] = m_flSimulationTime x 64 (caller client+0x%llX, vtable slot %d); override skeleton+0x%llX "
                "(check client+0x%llX, copy client+0x%llX, data +0x%llX)",
                (unsigned long long)(up - base), (unsigned long long)L.hist, kRing, (unsigned long long)L.stride,
                (unsigned long long)L.first, (unsigned long long)L.count, (unsigned long long)L.simTime,
                (unsigned long long)(cs - base), L.vslot, (unsigned long long)L.ovr,
                (unsigned long long)(ov - base), (unsigned long long)(copyFn - base), (unsigned long long)L.ovrData);
        return true;
    }

    // Once, on the first enemy pawn: its vtable slot must be (a jmp to) the updater. Fails closed.
    inline bool CheckVtable(uintptr_t pawn) {
        if (g_vtChecked || !g_ok) return g_ok;
        uintptr_t vt = Read<uintptr_t>(pawn);
        uintptr_t fn = vt ? Read<uintptr_t>(vt + 8ull * g_lay.vslot) : 0;
        if (!fn) return false;   // not readable now: try again later
        g_vtChecked = true;
        uintptr_t to = fn;
        if (Read<uint8_t>(fn) == 0xE9) to = fn + 5 + (intptr_t)Read<int32_t>(fn + 1);
        if (to != g_updater)
            return Fail("pawn vtable slot %d is client+0x%llX, not the updater", g_lay.vslot,
                        (unsigned long long)(to - Offsets::ClientBase()));
        Log::Ok("[tickpose] pawn vtable slot %d -> the updater (checked on a live pawn)", g_lay.vslot);
        return true;
    }

    // ---- reading ----
    struct Entry { int tick = -1; int n = 0; Skeleton::Transform xf[Skeleton::kMaxBoxes]; };

    inline uintptr_t RecordAt(uintptr_t pawn, int i /* 0 = newest */) {
        uintptr_t h = pawn + g_lay.hist;
        int first = Read<int32_t>(h + g_lay.first), count = Read<int32_t>(h + g_lay.count);
        if (first < 0 || first >= kRing || count <= 0 || count > kRing || i < 0 || i >= count) return 0;
        return h + g_lay.recs + (uintptr_t)((first + count - 1 - i) % kRing) * g_lay.stride;
    }
    inline int Count(uintptr_t pawn) {
        int c = Read<int32_t>(pawn + g_lay.hist + g_lay.count);
        return c > 0 && c <= kRing ? c : 0;
    }

    // Entry i (0 = newest) of the pawn's ring. False: no entry, or its data not readable.
    inline bool ReadEntry(uintptr_t pawn, int i, Entry& e) {
        e.tick = -1; e.n = 0;
        if (!g_ok || !pawn) return false;
        uintptr_t r = RecordAt(pawn, i);
        if (!r) return false;
        int tick = Read<int32_t>(r + g_lay.recTick), n = Read<int32_t>(r + g_lay.recCount);
        uintptr_t data = Read<uintptr_t>(r + g_lay.recData);
        if (tick <= 0 || n <= 0 || n > Skeleton::kMaxBoxes || !data) return false;
        if (!Skeleton::SafeCopy(e.xf, data, sizeof(Skeleton::Transform) * (size_t)n)) return false;
        for (int k = 0; k < n; ++k)
            if (!std::isfinite(e.xf[k].px) || !std::isfinite(e.xf[k].py) || !std::isfinite(e.xf[k].pz) || !std::isfinite(e.xf[k].qw))
                return false;
        e.tick = tick; e.n = n;
        return true;
    }

    inline int SimTick(float t) { return (std::isfinite(t) && t > 0.f) ? (int)(t * 64.f + 0.5f) : -1; }

    // Capsules of a pose: the pawn's active hitbox set (as Skeleton::HitboxPoints), box i on
    // transform i. 0 when the set's box count is not the pose's (the lists differ: not used).
    inline int Capsules(uintptr_t pawn, const Skeleton::Transform* xf, int n, Skeleton::Capsule* out, int cap,
                        int16_t* bones = nullptr) {
        uintptr_t node = Skeleton::Node(pawn);
        if (!node) return 0;
        int setIdx = Read<uint8_t>(node + EO::m_nHitboxSet);
        Skeleton::HitboxSet set; set.count = 0;
        Skeleton::WithModel(Skeleton::ModelOf(node), [&](const Skeleton::Model& m) {
            if (!m.setCount) return;
            memcpy(&set, &m.sets[setIdx < m.setCount ? setIdx : 0], sizeof(set));
        });
        if (set.count != n || n > cap) return 0;
        for (int i = 0; i < n; ++i) {
            const Skeleton::Hitbox& h = set.box[i];
            const Skeleton::Transform& t = xf[i];
            float s = (std::isfinite(t.pw) && t.pw > 0.01f && t.pw < 100.f) ? t.pw : 1.f;
            Vector3 o(t.px, t.py, t.pz);
            Skeleton::Capsule& c = out[i];
            c.a = o + Skeleton::Rotate(t, h.mins * s);
            c.b = o + Skeleton::Rotate(t, h.maxs * s);
            c.radius = h.radius * s; c.shape = h.shape; c.group = h.group;
            memcpy(c.name, h.name, sizeof(c.name));
            if (bones) bones[i] = h.bone;
        }
        return n;
    }

    // Run-time check that history index i is our set's box i: each transform must sit on the
    // rendered bone of box i (the render pose is at most a tick or two away from the history's
    // newest). The first kChecks poses decide; more than half bad -> off (fail closed).
    constexpr int   kChecks = 16;
    constexpr float kOnBone = 24.f;
    inline int g_checks = 0, g_checkBad = 0;
    inline void LayoutCheck(uintptr_t pawn, const Skeleton::Transform* xf, int n, const int16_t* bones) {
        if (!g_ok || g_checks >= kChecks) return;
        uintptr_t arr = Skeleton::BoneArray(Skeleton::Node(pawn));
        if (!arr) return;
        int onBone = 0, tried = 0; float worst = 0.f;
        for (int i = 0; i < n; ++i) {
            if (bones[i] < 0) continue;
            Skeleton::Transform b;
            if (!Skeleton::SafeCopy(&b, arr + sizeof(Skeleton::Transform) * bones[i], sizeof(b))) continue;
            float d = (Vector3(b.px, b.py, b.pz) - Vector3(xf[i].px, xf[i].py, xf[i].pz)).Length();
            ++tried; if (d <= kOnBone) ++onBone; if (d > worst) worst = d;
        }
        if (!tried) return;
        ++g_checks;
        bool bad = onBone < tried - 1;
        if (bad) ++g_checkBad;
        if (g_checks == 1 || bad)
            Log::Info("[tickpose] layout check %d: %d/%d history transforms on their hitbox's rendered bone (worst %.1f u)%s",
                      g_checks, onBone, tried, worst, bad ? " BAD" : "");
        if (g_checkBad * 2 > kChecks) Fail("the history's hitbox order does not match the model set (%d/%d checks bad)", g_checkBad, g_checks);
    }

    // ---- the override (skeleton+0x440) ----
    // Points the pawn's skeleton at our transforms while a record is scanned / traced, so the
    // game's hitbox routines (and whatever traces through them) see the record. Game thread
    // only, always restored (Scope / RestoreAll).
    struct Override { int32_t count; int32_t pad[3]; const Skeleton::Transform* data; uint8_t tail[0x10]; };
    static_assert(offsetof(Override, data) == 0x10, "override data at +0x10 (verified in Init)");
    struct Applied { uintptr_t slot = 0; uintptr_t prev = 0; Override ov{}; };
    constexpr int kApplied = 64;
    inline Applied g_applied[kApplied];
    inline int     g_nApplied = 0;
    inline bool    g_overrideOn = true;     // tests: dbg.tp_nooverride 1 turns it off
    inline volatile LONG g_ovrSets = 0, g_ovrBusy = 0;

    inline bool SafeWritePtr(uintptr_t at, uintptr_t v) {
        __try { *reinterpret_cast<volatile uintptr_t*>(at) = v; return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Sets pawn's override to xf[0..n) (replacing one of ours on it). False: not set.
    inline bool Set(uintptr_t pawn, const Skeleton::Transform* xf, int n) {
        if (!g_ok || !g_overrideOn || !pawn || !xf || n <= 0) return false;
        uintptr_t node = Skeleton::Node(pawn);
        if (!node) return false;
        uintptr_t slot = node + g_lay.ovr;
        for (int i = 0; i < g_nApplied; ++i) {
            if (g_applied[i].slot != slot) continue;
            g_applied[i].ov.count = n; g_applied[i].ov.data = xf;
            return true;
        }
        if (g_nApplied >= kApplied) return false;
        uintptr_t prev = Read<uintptr_t>(slot);
        if (prev) { InterlockedIncrement(&g_ovrBusy); return false; }   // someone else's: leave it
        Applied& a = g_applied[g_nApplied];
        a.slot = slot; a.prev = prev; a.ov = {}; a.ov.count = n; a.ov.data = xf;
        if (!SafeWritePtr(slot, (uintptr_t)&a.ov)) return false;
        ++g_nApplied;
        InterlockedIncrement(&g_ovrSets);
        return true;
    }
    // Takes pawn's override of ours off (back to what was there).
    inline void Clear(uintptr_t pawn) {
        uintptr_t node = pawn ? Skeleton::Node(pawn) : 0;
        if (!node) return;
        uintptr_t slot = node + g_lay.ovr;
        for (int i = 0; i < g_nApplied; ++i) {
            if (g_applied[i].slot != slot) continue;
            if (Read<uintptr_t>(slot) == (uintptr_t)&g_applied[i].ov) SafeWritePtr(slot, g_applied[i].prev);
            g_applied[i] = g_applied[--g_nApplied];
            return;
        }
    }
    // Every override of ours off. End of every decision (Records::EndDecide), reset, eject.
    inline void RestoreAll() {
        for (int i = 0; i < g_nApplied; ++i)
            if (Read<uintptr_t>(g_applied[i].slot) == (uintptr_t)&g_applied[i].ov) SafeWritePtr(g_applied[i].slot, g_applied[i].prev);
        g_nApplied = 0;
    }
}
