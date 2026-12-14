#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "../features/EntityList.hpp"
#include "../features/EntityCache.hpp"
#include "../features/Skeleton.hpp"
#include "Trace.hpp"
#include "../interfaces/Schema.hpp"
#include "TickContext.hpp"

// Per-player line-of-sight, computed on the game thread and read anywhere (ROADMAP R5).
//
// Update() runs from the CreateMove hook. For each player a feature needs, it traces from
// the local eye to the centre of one hitbox per body part (head, chest, stomach, legs,
// arms; from the model's hitbox set, see Skeleton::HitboxPoints) with the game's own
// bullet-trace mask. A point is visible when the trace stops on the target pawn itself
// (the hit entity in the trace result) or reaches the point without hitting anything.
// Anything else in the way, a wall or another player, makes it hidden.
//
// The parts are traced in priority order and the first visible one ends it: the result
// says "head visible", or "head hidden, chest visible", ... or "all hidden". So the mask
// has at most one bit set, and the parts after it were not traced. That is what the
// aimbot needs (the best visible part) and keeps the cost down: a player in the open
// costs 1 trace, one fully behind a wall 7 (a trace is about 10 us).
// CreateMove runs every frame plus every tick, far more often than needed, so a player
// is re-traced at most every kRefreshMs, and one call starts no new player once it has
// used kTraceBudget traces; the next call carries on from that player (round robin).
//
// If the hit entity offset was not found at injection (Trace::HasHitEntity), a point
// counts as visible when nothing is hit more than kToleranceUnits before it (the old rule).
//
// Results carry the pawn and a timestamp; Get()/Mask() return Unknown / -1 for anything
// stale, so a slot reused by another player or a dead local player never shows old data.
namespace Visibility {

    enum class State : uint8_t { Unknown, Visible, Hidden };

    // Body parts, in trace order. Hitbox group ids in the model: head 1, chest 2,
    // stomach 3, left arm 4, right arm 5, left leg 6, right leg 7 (neck 8 is not used).
    enum Part { Head, Chest, Stomach, LegL, LegR, ArmL, ArmR, PartCount };
    constexpr uint8_t Bit(int part) { return (uint8_t)(1u << part); }

    constexpr float     kToleranceUnits = 24.f;
    constexpr ULONGLONG kMaxAgeMs       = 250;
    constexpr ULONGLONG kRefreshMs      = 30;   // about two 64-tick intervals
    constexpr int       kTraceBudget    = 6;    // per call; the last player may run past it (up to 7 traces)

    struct Slot {
        std::atomic<uintptr_t> pawn{ 0 };
        std::atomic<uint8_t>   mask{ 0 };    // Bit(part) of the first visible part, 0 = hidden
        std::atomic<ULONGLONG> when{ 0 };
        std::atomic<int>       tick{ -1 };   // client_tick of the command the traces ran on
    };
    inline Slot g_slots[65];

    // debug counters (last tick): players with a fresh result, and how many are visible
    inline std::atomic<int>       g_checked{ 0 };
    inline std::atomic<int>       g_visible{ 0 };
    inline std::atomic<ULONGLONG> g_lastRun{ 0 };

    // Only trace when a feature uses the result.
    inline bool Wanted() {
        return (g_cfg.esp_enabled && g_cfg.esp_vis_check) ||
               (g_cfg.aimbot_enabled && g_cfg.aimbot_vis_only) ||
               g_cfg.rage_enabled;   // orders the ragebot's candidates (hidden ones last)
    }

    // Which players a consumer reads visibility for: ESP only colours enemies, and the
    // aimbot only targets teammates when its team check is off (ROADMAP O2).
    inline bool Needed(bool enemy) {
        if (enemy) return true;
        return (g_cfg.aimbot_enabled && g_cfg.aimbot_vis_only && !g_cfg.aimbot_team_check) ||
               (g_cfg.rage_enabled && !g_cfg.rage_team_check);
    }

    inline int PartOfGroup(int group) {
        switch (group) {
            case 1: return Head;  case 2: return Chest; case 3: return Stomach;
            case 4: return ArmL;  case 5: return ArmR;
            case 6: return LegL;  case 7: return LegR;
            default: return -1;
        }
    }

    // World-space point per body part: the centre of the part's thickest hitbox capsule
    // (head_0, spine_1, pelvis, leg_upper, arm_upper on the current agent models).
    // Returns a mask of the parts filled in. Without hitboxes: the eye and 55% of the
    // height, as head and chest.
    // tick: the command's client_tick, for the per-tick capsule cache (-1: none).
    inline uint8_t PartPoints(uintptr_t pawn, Vector3 out[PartCount], int tick = -1) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPointsAt(pawn, tick, caps, Skeleton::kMaxBoxes);
        float best[PartCount] = {};
        uint8_t have = 0;
        for (int i = 0; i < n; ++i) {
            int part = PartOfGroup(caps[i].group);
            if (part < 0 || ((have & Bit(part)) && caps[i].radius <= best[part])) continue;
            Vector3 c = (caps[i].a + caps[i].b) * 0.5f;
            if (c.IsZero() || !std::isfinite(c.x) || !std::isfinite(c.z)) continue;
            out[part] = c; best[part] = caps[i].radius; have |= Bit(part);
        }
        if (!(have & (Bit(Head) | Bit(Chest)))) {
            Vector3 origin = GetAbsOrigin(pawn);
            if (origin.IsZero()) return 0;
            Vector3 head = origin + Read<Vector3>(pawn + EO::m_vecViewOffset);
            Vector3 mid  = origin; mid.z += (head.z - origin.z) * 0.55f;
            out[Head] = head; out[Chest] = mid;
            have = Bit(Head) | Bit(Chest);
        }
        return have;
    }

    // ---- what the traces hit (debug, the 1 Hz status line) ----
    // Online (HvH server, log of 2026-12-05) every enemy read hidden on 208 of 211 status
    // lines with hit_entity resolved: these say what stopped the traces. Kinds: the target,
    // clear (nothing before the point), world (entity index 0), the local player, another
    // player, another entity (its class name kept), no hit entity (fraction < 1).
    enum HitKind { HkTarget, HkClear, HkWorld, HkLocal, HkPlayer, HkOther, HkNoEnt, HkCount };
    inline const char* kHitKindNames[HkCount] = { "target", "clear", "world", "local", "player", "other", "noent" };
    inline std::atomic<long> g_hitKinds[HkCount] = {};
    struct HitInfo { int kind; int index; float frac; float dist; float len; };
    inline HitInfo g_lastHidden{ -1, 0, 0.f, 0.f, 0.f };   // the last hidden point's trace (game thread writes)
    inline char    g_lastOther[32] = {};                   // class name of the last "other" entity hit
    // every kCmpEvery-th trace runs again without the bullet filter tweaks (Trace.hpp
    // g_shotPlain): how often they decide it (plain hidden by the world, with them seen)
    constexpr int kCmpEvery = 16;
    inline std::atomic<long> g_cmpN{ 0 }, g_cmpSaved{ 0 };
    // every kRevEvery-th world-hidden trace runs again in reverse (the point -> our eye, the
    // target skipped): reached (our pawn or clear) / world / something else. A line of sight
    // is the same both ways; many "reached" would mean the forward trace starts wrong.
    constexpr int kRevEvery = 8;
    inline std::atomic<long> g_revReached{ 0 }, g_revWorld{ 0 }, g_revOther{ 0 };
    // the last sampled world-hidden trace (game thread writes, debug reads; may tear)
    struct Sample { Vector3 eye, point, hit, origin; float revFrac; int slot; };
    inline Sample g_sample{};

    // The server's own line of sight, for comparison: C_CSPlayerPawn::m_entitySpottedState
    // (EntitySpottedState_t) m_bSpottedByMask = the players (bit index - 1) that see this pawn,
    // what the radar uses. -2 not resolved yet, -1 unavailable.
    inline int g_spotOff = -2;
    inline void ResolveSpotted() {
        if (g_spotOff != -2) return;
        int32_t a = Schema::Offset("C_CSPlayerPawn", "m_entitySpottedState");
        if (a <= 0) a = Schema::Offset("C_CSPlayerPawnBase", "m_entitySpottedState");
        int32_t b = Schema::Offset("EntitySpottedState_t", "m_bSpottedByMask");
        g_spotOff = (a > 0 && b >= 0 && b < 0x40) ? a + b : -1;
        Log::Info("[vis] server spotted-by mask %s (pawn+0x%X)", g_spotOff > 0 ? "found" : "not found", g_spotOff > 0 ? g_spotOff : 0);
    }
    // 1: the server says the player of controller index `idx` (1-64) sees `pawn`; 0 no; -1 unknown
    inline int SpottedBy(uintptr_t pawn, int idx) {
        if (g_spotOff <= 0 || !pawn || idx < 1 || idx > 64) return -1;
        uint32_t m = Read<uint32_t>(pawn + g_spotOff + 4 * ((idx - 1) >> 5));
        return (int)((m >> ((idx - 1) & 31)) & 1);
    }

    inline int EntIndex(uintptr_t ent) {
        uintptr_t id = ent ? Read<uintptr_t>(ent + 0x10) : 0;   // CEntityIdentity
        return id ? (int)(Read<uint32_t>(id + 0x10) & 0x7FFF) : -1;
    }
    inline void CopyClass(uintptr_t ent, char* out, int n) {
        out[0] = 0;
        uintptr_t id = ent ? Read<uintptr_t>(ent + 0x10) : 0;
        uintptr_t s = id ? Read<uintptr_t>(id + 0x20) : 0;   // m_designerName
        if (!s) return;
        int i = 0;
        for (; i < n - 1; ++i) {
            char c = Read<char>(s + i);
            if (!c || c < 32 || c > 126) break;
            out[i] = c;
        }
        out[i] = 0;
    }
    inline int ClassifyHit(uintptr_t local, uintptr_t pawn, uintptr_t hit, float frac) {
        if (hit == pawn && hit) return HkTarget;
        if (frac >= 0.999f) return HkClear;
        if (!hit) return HkNoEnt;
        if (hit == local) return HkLocal;
        int idx = EntIndex(hit);
        if (idx == 0) return HkWorld;
        for (int i = 1; i <= 64; ++i)
            if (EntityCache::g_slotPawn[i].load(std::memory_order_relaxed) == hit) return HkPlayer;
        return HkOther;
    }

    // Fails closed: no tracing, or a trace that did not run (not in a map, a bad point, a
    // fault: Ray then says 1 = clear with traced = false), is hidden.
    inline bool PointVisible(uintptr_t local, const Vector3& eye, const Vector3& p, uintptr_t pawn) {
        if (!Trace::Ok()) return false;
        uintptr_t hit = 0;
        bool traced = false;
        float frac = Trace::Ray(local, eye, p, Trace::kMaskShot, 3, 0.f, hit, traced);
        if (!traced) return false;
        if (Trace::HasHitEntity()) {
            int kind = ClassifyHit(local, pawn, hit, frac);
            g_hitKinds[kind].fetch_add(1, std::memory_order_relaxed);
            bool vis = kind == HkTarget || kind == HkClear;
            static int s_n = 0;
            if (Trace::HasShotFilter() && ++s_n >= kCmpEvery) {
                s_n = 0;
                uintptr_t h2 = 0; bool t2 = false;
                Trace::detail::g_shotPlain = true;
                float f2 = Trace::Ray(local, eye, p, Trace::kMaskShot, 3, 0.f, h2, t2);
                Trace::detail::g_shotPlain = false;
                if (t2) {
                    g_cmpN.fetch_add(1, std::memory_order_relaxed);
                    int k2 = ClassifyHit(local, pawn, h2, f2);
                    if (vis && k2 == HkWorld) g_cmpSaved.fetch_add(1, std::memory_order_relaxed);
                }
            }
            static int s_rv = 0;
            if (kind == HkWorld && ++s_rv >= kRevEvery) {
                s_rv = 0;
                uintptr_t h3 = 0; bool t3 = false;
                float f3 = Trace::Ray(pawn, p, eye, Trace::kMaskShot, 3, 0.f, h3, t3);
                if (t3) {
                    if (h3 == local || f3 >= 0.999f) g_revReached.fetch_add(1, std::memory_order_relaxed);
                    else if (h3 && EntIndex(h3) == 0) g_revWorld.fetch_add(1, std::memory_order_relaxed);
                    else g_revOther.fetch_add(1, std::memory_order_relaxed);
                    int slot = 0;
                    for (int i = 1; i <= 64; ++i)
                        if (EntityCache::g_slotPawn[i].load(std::memory_order_relaxed) == pawn) { slot = i; break; }
                    g_sample = { eye, p, eye + (p - eye) * frac, GetAbsOrigin(pawn), f3, slot };
                }
            }
            if (!vis) {
                float len = (p - eye).Length();
                g_lastHidden = { kind, hit ? EntIndex(hit) : -1, frac, frac * len, len };
                if (kind == HkOther) CopyClass(hit, g_lastOther, sizeof(g_lastOther));
            }
            return vis;
        }
        float dist = (p - eye).Length();
        return (1.f - frac) * dist <= kToleranceUnits;
    }

    // Visible parts of one player (traces as described at the top).
    inline uint8_t TracePlayer(uintptr_t local, const Vector3& eye, uintptr_t pawn, int& traces, int tick = -1) {
        Vector3 pts[PartCount];
        uint8_t have = PartPoints(pawn, pts, tick);
        uint8_t mask = 0;
        for (int k = 0; k < PartCount; ++k) {
            if (!(have & Bit(k))) continue;
            ++traces;
            if (PointVisible(local, eye, pts[k], pawn)) { mask = Bit(k); break; }
            if (!Trace::Ok()) return 0;
        }
        return mask;
    }

    // Game thread only (called from the CreateMove hook).
    inline void Update(const TickContext& ctx) {
        if (!Trace::Ok() || !Wanted()) return;
        ResolveSpotted();
        uintptr_t local = ctx.pawn;
        if (!local || !ctx.alive) return;   // results go stale -> Unknown

        const Vector3& eye = ctx.eye;
        if (eye.IsZero()) return;

        uint8_t localTeam = Read<uint8_t>(local + EO::m_iTeamNum);

        // a new map (or tracing back after a pause there): nothing from before counts
        static int s_epoch = -1;
        static long s_resumes = -1;
        if (s_epoch != GameState::MapEpoch() || s_resumes != Trace::Resumes()) {
            s_epoch = GameState::MapEpoch(); s_resumes = Trace::Resumes();
            for (Slot& s : g_slots) { s.pawn.store(0, std::memory_order_relaxed); s.when.store(0); s.tick.store(-1); s.mask.store(0); }
        }

        static int s_cursor = 1;   // first slot to look at this call
        int resume = 0;            // first player left over for the next call
        int checked = 0, visible = 0, traces = 0;
        ULONGLONG now = GetTickCount64();
        for (int n = 0; n < 64; ++n) {
            int i = 1 + (s_cursor - 1 + n) % 64;
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn || pawn == local) continue;
            if (IsDormant(pawn)) continue;   // stale position: no traces (its old result goes stale -> Unknown)
            if (!Needed(GameState::IsEnemyTeam(Read<uint8_t>(pawn + EO::m_iTeamNum), localTeam))) continue;

            Slot& s = g_slots[i];
            bool same = s.pawn.load(std::memory_order_relaxed) == pawn;
            ULONGLONG age = now - s.when.load(std::memory_order_relaxed);
            if (!same || age >= kRefreshMs) {
                if (traces < kTraceBudget) {
                    uint8_t mask = TracePlayer(local, eye, pawn, traces, ctx.tick);
                    if (!Trace::Ok()) return;   // tracing faulted and switched itself off
                    s.mask.store(mask, std::memory_order_relaxed);
                    s.when.store(now, std::memory_order_relaxed);
                    s.tick.store(ctx.tick, std::memory_order_relaxed);
                    s.pawn.store(pawn, std::memory_order_release);
                    same = true; age = 0;
                } else if (!resume) {
                    resume = i;
                }
            }
            // count what Get() would report now
            if (same && age <= kMaxAgeMs) { ++checked; visible += s.mask.load(std::memory_order_relaxed) != 0; }
        }
        if (resume) s_cursor = resume;
        g_checked = checked;
        g_visible = visible;
        g_lastRun = now;
    }

    // Like Mask, for a result at most maxAgeMs old (the ragebot reuses recent traces).
    // GetTickCount64 moves in ~16 ms steps, so ages are only that precise.
    inline int MaskAged(int slot, uintptr_t pawn, ULONGLONG maxAgeMs) {
        if (slot < 1 || slot > 64 || !Trace::Ok()) return -1;
        const Slot& s = g_slots[slot];
        if (s.pawn.load(std::memory_order_acquire) != pawn) return -1;
        if (GetTickCount64() - s.when.load(std::memory_order_relaxed) > maxAgeMs) return -1;
        return s.mask.load(std::memory_order_relaxed);
    }

    // Like MaskAged, by game ticks: a result traced on a command at most maxTicks before
    // `tick` (and not after it). The ragebot decides on a tick's first CreateMove call and
    // Update runs after it, so the newest result it can see is the previous tick's (age 1).
    // GetTickCount64 moves in ~16 ms steps, which let a 20 ms limit take ~32 ms old results.
    inline int MaskTicks(int slot, uintptr_t pawn, int tick, int maxTicks) {
        if (slot < 1 || slot > 64 || tick < 0 || !Trace::Ok()) return -1;
        const Slot& s = g_slots[slot];
        if (s.pawn.load(std::memory_order_acquire) != pawn) return -1;
        int t = s.tick.load(std::memory_order_relaxed);
        if (t < 0 || t > tick || tick - t > maxTicks) return -1;
        return s.mask.load(std::memory_order_relaxed);
    }

    // Bit(part) of the best visible part (0 = all hidden), or -1 when there is no fresh result.
    inline int Mask(int slot, uintptr_t pawn) { return MaskAged(slot, pawn, kMaxAgeMs); }

    // Visible = any part visible.
    inline State Get(int slot, uintptr_t pawn) {
        int m = Mask(slot, pawn);
        if (m < 0) return State::Unknown;
        return m ? State::Visible : State::Hidden;
    }
}
