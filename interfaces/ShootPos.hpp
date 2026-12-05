#pragma once
#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "../debug/Log.hpp"
#include "../math/Vector.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../features/EntityList.hpp"   // WO::m_pWeaponServices
#include "CUserCMD.hpp"
#include "Schema.hpp"

// Where the server fires a shot from: the weapon services' shoot-position history at the
// shot's player time minus the player's interpolation amount, NOT the pawn's origin + view
// offset at CreateMove (TickContext::eye). The difference is ~one tick of movement: a few
// units running, more in the air.
//
// Build 2000951 (client.dll / server.dll of 2026-11-24, static, scratchpad re3/):
//   Ring (CCSPlayer_WeaponServices, same offsets in client and server):
//     ws+0xE0  vtable of the ring object (CUtlCircularBuffer-like)
//     ws+0xE8  32 entries of 0x14 bytes { int32 tick; float frac; Vector3 pos }
//     ws+0x368 index of the oldest entry      ws+0x36C entries in use (0..32)
//   Writer client 0x913F20 (server equivalent, one per movement subtick step): time = the
//     player's current tick + fraction, pos = ws vtable+0x100 (the current eye); a newest entry
//     with the same time is overwritten, a full ring drops the oldest (head + 1).
//   Lookup client 0x904320 / server 0xB05540 (byte-identical): walks the pairs from the oldest,
//     fails when the oldest is later than the query ("didn't find a shoot position history
//     entry" line + the current eye, client 0x903E70 / server 0xB05090), else the first pair
//     a <= q <= b gives pos = a.pos + (b.pos - a.pos) * (q - a) / (b - a).
//   Query (server 0x9FF910 called from the gun fire code 0x9FFE70; client mirror 0x80CF60 from
//     0x80D450): q = clamp(history[attack1_start_history_index].{player_tick_count,
//     player_tick_fraction}) - Interp(controller) * 64 ticks. (The render tick + fraction of the
//     same entry is the lag-compensation time, not the shoot time.)
//   Interp(controller) client 0x93FAA0 / server 0xB4FF00: (g->vt[0xC0]() / 100 + 1) / 64 s, or
//     1/64 s when g->vt[0xB8]() is false or the controller has FL_FAKECLIENT (bit 8).
// Load-time checks (fail closed: Ready() false, one log line, every caller keeps ctx.eye):
//   kSigRing must match once; the offsets come out of the code and must satisfy
//   head = count - 4 and entries + 32 * 0x14 = head (capacity 32, stride 0x14), mask 0x1F.
//   kSigInterp must match once and its constants must be 100, 1, 1/64 and 1/64.
// Per call (Compute): ring header in range, the query inside [oldest, newest], the result within
// kMaxDist of the eye; anything else -> false (caller uses the eye), counted by Reason.
namespace ShootPos {

    constexpr int      kCap     = 32;
    constexpr uint32_t kStride  = 0x14;
    constexpr float    kMaxDist = 64.f;   // farther from the eye than this: not trusted

    inline constexpr const char* kSigRing =
        "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 54 41 56 41 57 48 83 EC ? 8B B9 ? ? ? ? 45 33 D2 FF CF "
        "4D 8B F1 4D 8B F8 48 8B F2 48 8B E9 85 FF 0F 8E ? ? ? ? 44 8B 81 ? ? ? ? 41 BC 01 00 00 00 "
        "44 8B 1A 41 8D 50 01 0F 1F 80 00 00 00 00 41 8B C0 25 1F 00 00 80 7D ? FF C8 83 C8 E0 FF C0 "
        "48 98 48 8D 9D ? ? ? ? 48 8D 0C 80 44 39 1C 8B";
    constexpr int kRingCountAt = 24, kRingHeadAt = 56, kRingEntriesAt = 102;

    inline constexpr const char* kSigInterp =
        "40 53 48 83 EC 20 48 8B D9 48 8B 0D ? ? ? ? 48 83 C1 08 48 8B 01 FF 90 ? ? ? ? 84 C0 74 ? "
        "8B 83 ? ? ? ? C1 E8 08 A8 01 75 ? 48 8B 0D ? ? ? ? 48 83 C1 08 48 8B 01 FF 90 ? ? ? ? "
        "F3 0F 5E 05 ? ? ? ? F3 0F 58 05 ? ? ? ? F3 0F 59 05 ? ? ? ? 48 83 C4 20 5B C3 F3 0F 10 05";
    constexpr int kInterpDivAt = 70, kInterpAddAt = 78, kInterpMulAt = 86, kInterpDefAt = 100;

    using tInterp = float(__fastcall*)(void* controller);

    inline uint32_t  o_entries = 0, o_head = 0, o_count = 0;
    inline tInterp   g_interp  = nullptr;
    inline uintptr_t m_nTickBase = 0;     // CBasePlayerController (the query's fallback time)
    inline bool      g_ready   = false;

    inline bool Ready() { return g_ready; }

    enum Reason : int { ROk = 0, ROff, RNoRing, RHeader, RInterp, RTime, RBefore, RAfter, RFar, RCount };
    inline const char* kReasonNames[RCount] = { "ok", "off", "noring", "header", "interp", "time", "before", "after", "far" };

    // The last Compute (debug / tests). Game thread.
    struct Info {
        int     reason   = ROff;
        int     tick     = 0;       // query time before the interpolation amount
        float   frac     = 0.f;
        bool    fromEntry = false;  // tick / frac from the input history entry (else tick base + 0)
        int     tickBase = 0;
        float   interp   = 0.f;     // ticks
        int     qTick    = 0;  float qFrac = 0.f;      // query
        int     oldTick  = 0;  float oldFrac = 0.f;    // oldest entry
        int     newTick  = 0;  float newFrac = 0.f;    // newest entry
        int     count    = 0;
        Vector3 pos{};              // interpolated position (valid when reason == ROk)
        float   newestErr = -1.f;   // |newest entry - eye| (the ring's newest is the current eye)
        float   diff = 0.f;         // |pos - eye|
    };
    inline Info          g_last{};
    inline volatile LONG g_n[RCount] = {};

    namespace detail {
        struct Entry { int32_t tick; float frac; float x, y, z; };
        static_assert(sizeof(Entry) == kStride, "shoot position entry");

        inline float RipFloat(uintptr_t at) {   // the float a disp32 at `at` points to (insn ends at + 4)
            int32_t d = Read<int32_t>(at);
            return Read<float>(at + 4 + (intptr_t)d);
        }
        // (tick, frac) - (tick, frac) in ticks
        inline double Sub(int t0, float f0, int t1, float f1) { return (double)(t0 - t1) + ((double)f0 - (double)f1); }
        inline int Cmp(int t0, float f0, int t1, float f1) {
            if (t0 != t1) return t0 < t1 ? -1 : 1;
            return f0 < f1 ? -1 : (f0 > f1 ? 1 : 0);
        }

        inline bool CallInterp(void* ctrl, float& out) {
            __try { out = g_interp(ctrl); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        inline bool CopyRing(uintptr_t ws, int& head, int& count, Entry* e) {
            __try {
                head  = *reinterpret_cast<const int32_t*>(ws + o_head);
                count = *reinterpret_cast<const int32_t*>(ws + o_count);
                memcpy(e, reinterpret_cast<const void*>(ws + o_entries), sizeof(Entry) * kCap);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // The shot's player time: input history[attack1_start_history_index, else 0].
        inline bool EntryTime(uintptr_t usercmd, int& tick, float& frac) {
            __try {
                auto* pb = reinterpret_cast<CSGOUserCmdPB*>(usercmd + 0x10);
                int n = pb->input_history.current_size;
                if (!pb->input_history.rep || n <= 0 || n > 64) return false;
                int idx = pb->attack1_start_history_index;
                if (idx < 0 || idx >= n) idx = 0;
                CSGOInputHistoryEntryPB* e = pb->input_history.rep->elements[idx];
                if (!e) return false;
                tick = e->player_tick_count;
                frac = e->player_tick_fraction;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
    }

    // After Schema::Init (called from Ragebot::Resolve). One line either way.
    inline void Resolve() {
        g_ready = false;
        o_entries = o_head = o_count = 0;
        g_interp = nullptr;
        int32_t tb = Schema::Offset("CBasePlayerController", "m_nTickBase");
        m_nTickBase = (tb > 0 && tb < 0x10000) ? (uintptr_t)tb : 0;

        int nr = Pattern::Count("client.dll", kSigRing, 2);
        uintptr_t ring = nr == 1 ? Pattern::Find("client.dll", kSigRing) : 0;
        if (!ring) { Log::Warn("[shootpos] history lookup: %d matches: off (shots use the eye)", nr); return; }
        uint32_t c = Read<uint32_t>(ring + kRingCountAt), h = Read<uint32_t>(ring + kRingHeadAt),
                 e = Read<uint32_t>(ring + kRingEntriesAt);
        if (h + 4 != c || e + kCap * kStride != h || e < 0x10 || c > 0x4000) {
            Log::Warn("[shootpos] history layout entries 0x%X head 0x%X count 0x%X unexpected: off", e, h, c);
            return;
        }
        int ni = Pattern::Count("client.dll", kSigInterp, 2);
        uintptr_t ip = ni == 1 ? Pattern::Find("client.dll", kSigInterp) : 0;
        if (!ip) { Log::Warn("[shootpos] interp amount: %d matches: off", ni); return; }
        float kd = detail::RipFloat(ip + kInterpDivAt), ka = detail::RipFloat(ip + kInterpAddAt),
              km = detail::RipFloat(ip + kInterpMulAt), kf = detail::RipFloat(ip + kInterpDefAt);
        if (kd != 100.f || ka != 1.f || km != 1.f / 64.f || kf != 1.f / 64.f) {
            Log::Warn("[shootpos] interp amount constants %g %g %g %g unexpected: off", kd, ka, km, kf);
            return;
        }
        o_entries = e; o_head = h; o_count = c;
        g_interp = reinterpret_cast<tInterp>(ip);
        g_ready = true;
        Log::Ok("[shootpos] history ws+0x%X (head +0x%X count +0x%X, 32 x 0x14), interp client+0x%llX",
                e, h, c, (unsigned long long)(ip - (uintptr_t)GetModuleHandleA("client.dll")));
    }

    // The server's shoot position for the command being built. pawn / controller: local;
    // usercmd: the CUserCmd (after the original CreateMove); eye: origin + view offset.
    // False (out = eye) when anything is off; g_last says why.
    inline bool Compute(uintptr_t pawn, uintptr_t controller, void* usercmd, const Vector3& eye, Vector3& out) {
        Info in{};
        out = eye;
        auto done = [&](int why) { in.reason = why; g_last = in; InterlockedIncrement(&g_n[why]); return why == ROk; };
        if (!g_ready || !pawn || !controller) return done(ROff);
        uintptr_t ws = Read<uintptr_t>(pawn + WO::m_pWeaponServices);
        if (ws < 0x10000) return done(RNoRing);
        detail::Entry ent[kCap];
        int head = 0, count = 0;
        if (!detail::CopyRing(ws, head, count, ent) || head < 0 || head >= kCap || count < 0 || count > kCap)
            return done(RHeader);
        in.count = count;
        if (count < 2) return done(RHeader);
        const detail::Entry& o = ent[head];
        const detail::Entry& nw = ent[(head + count - 1) & (kCap - 1)];
        in.oldTick = o.tick; in.oldFrac = o.frac; in.newTick = nw.tick; in.newFrac = nw.frac;
        in.newestErr = (Vector3{ nw.x, nw.y, nw.z } - eye).Length();

        // the shot's player time
        in.tickBase = m_nTickBase ? (int)Read<uint32_t>(controller + m_nTickBase) : 0;
        int t = 0; float f = 0.f;
        bool fromEntry = usercmd && detail::EntryTime(reinterpret_cast<uintptr_t>(usercmd), t, f) &&
                         std::isfinite(f) && f >= 0.f && f < 1.f && (!m_nTickBase || abs(t - in.tickBase) <= 8);
        if (!fromEntry) {
            if (!m_nTickBase) return done(RTime);
            t = in.tickBase; f = 0.f;
        }
        in.fromEntry = fromEntry; in.tick = t; in.frac = f;

        float sec = 0.f;
        if (!detail::CallInterp(reinterpret_cast<void*>(controller), sec) || !std::isfinite(sec)) return done(RInterp);
        float ticks = sec * 64.f;
        if (ticks < 0.5f || ticks > 16.f) return done(RInterp);
        in.interp = ticks;
        // q = (t, f) - ticks, frac kept in [0, 1)
        double qa = (double)f - (double)ticks;
        int qt = t + (int)floor(qa);
        float qf = (float)(qa - floor(qa));
        if (qf >= 1.f) { qf = 0.f; ++qt; }
        in.qTick = qt; in.qFrac = qf;

        // the game's walk (client 0x904320)
        for (int i = 0; i + 1 < count; ++i) {
            const detail::Entry& a = ent[(head + i) & (kCap - 1)];
            const detail::Entry& b = ent[(head + i + 1) & (kCap - 1)];
            if (detail::Cmp(a.tick, a.frac, qt, qf) > 0) return done(RBefore);
            if (detail::Cmp(b.tick, b.frac, qt, qf) < 0) continue;
            double span = detail::Sub(b.tick, b.frac, a.tick, a.frac);
            double k = span > 1e-6 ? detail::Sub(qt, qf, a.tick, a.frac) / span : 0.0;
            float u = (float)k;
            Vector3 p{ a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u, a.z + (b.z - a.z) * u };
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return done(RHeader);
            in.pos = p;
            in.diff = (p - eye).Length();
            if (in.diff > kMaxDist) return done(RFar);
            out = p;
            return done(ROk);
        }
        return done(RAfter);
    }
}
