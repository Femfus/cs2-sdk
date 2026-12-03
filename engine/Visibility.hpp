#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "../features/EntityList.hpp"
#include "../features/EntityCache.hpp"
#include "Trace.hpp"

// Per-player line-of-sight, computed on the game thread and read anywhere.
//
// Update() runs once per CreateMove tick. For each player the entity cache published, it
// traces from the local eye to the target's eye and to the middle of the body, using the
// game's own bullet-trace mask. A point counts as visible when nothing blocks the line
// more than kToleranceUnits before the point: if the mask also stops on player hulls,
// the trace ends on the target's own body just short of the point and still passes.
//
// Results carry the pawn and a timestamp; Get() returns Unknown for anything stale, so a
// slot reused by another player or a dead local player never shows old data.
namespace Visibility {

    enum class State : uint8_t { Unknown, Visible, Hidden };

    constexpr float     kToleranceUnits = 24.f;
    constexpr ULONGLONG kMaxAgeMs       = 250;

    struct Slot {
        std::atomic<uintptr_t> pawn{ 0 };
        std::atomic<uint8_t>   visible{ 0 };
        std::atomic<ULONGLONG> when{ 0 };
    };
    inline Slot g_slots[65];

    // debug counters (last tick): players with a fresh result, and how many are visible
    inline std::atomic<int>       g_checked{ 0 };
    inline std::atomic<int>       g_visible{ 0 };
    inline std::atomic<ULONGLONG> g_lastRun{ 0 };

    // Only trace when a feature uses the result.
    inline bool Wanted() {
        return (g_cfg.esp_enabled && g_cfg.esp_vis_check) ||
               (g_cfg.aimbot_enabled && g_cfg.aimbot_vis_only);
    }

    // Which players a consumer reads visibility for: ESP only colours enemies, and the
    // aimbot only targets teammates when its team check is off (ROADMAP O2).
    inline bool Needed(bool enemy) {
        if (enemy) return true;
        return g_cfg.aimbot_enabled && g_cfg.aimbot_vis_only && !g_cfg.aimbot_team_check;
    }

    inline bool PointVisible(uintptr_t local, const Vector3& eye, const Vector3& p) {
        float frac = Trace::Fraction(local, eye, p, Trace::kMaskShot, 3, 0.f);
        float dist = (p - eye).Length();
        return (1.f - frac) * dist <= kToleranceUnits;
    }

    // Game thread only (called from the CreateMove hook).
    inline void Update() {
        if (!Trace::Ok() || !Wanted()) return;
        uintptr_t cb    = Offsets::ClientBase();
        uintptr_t local = GetLocalPawn(cb);
        if (!local || !IsAlive(local)) return;   // results go stale -> Unknown

        Vector3 eye = GetAbsOrigin(local) + Read<Vector3>(local + EO::m_vecViewOffset);
        if (eye.IsZero()) return;

        // Each player is traced every other tick (alternating halves), so a tick costs half
        // the traces while every result stays far younger than kMaxAgeMs (ROADMAP O2).
        static unsigned s_parity = 0;
        s_parity ^= 1;
        uint8_t localTeam = Read<uint8_t>(local + EO::m_iTeamNum);

        int checked = 0, visible = 0;
        ULONGLONG now = GetTickCount64();
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn) continue;
            if (!Needed(Read<uint8_t>(pawn + EO::m_iTeamNum) != localTeam)) continue;

            Slot& s = g_slots[i];
            if ((unsigned)(i & 1) != s_parity && s.pawn.load(std::memory_order_relaxed) == pawn &&
                now - s.when.load(std::memory_order_relaxed) < kMaxAgeMs / 2) {
                // not this player's turn and the last result is still fresh: count it as is
                ++checked; visible += s.visible.load(std::memory_order_relaxed);
                continue;
            }

            Vector3 origin = GetAbsOrigin(pawn);
            if (origin.IsZero()) continue;
            Vector3 head = origin + Read<Vector3>(pawn + EO::m_vecViewOffset);
            Vector3 mid  = origin; mid.z += (head.z - origin.z) * 0.55f;

            bool vis = PointVisible(local, eye, head) || PointVisible(local, eye, mid);
            if (!Trace::Ok()) return;   // tracing faulted and switched itself off

            s.visible.store(vis ? 1 : 0, std::memory_order_relaxed);
            s.when.store(now, std::memory_order_relaxed);
            s.pawn.store(pawn, std::memory_order_release);
            ++checked; visible += vis;
        }
        g_checked = checked;
        g_visible = visible;
        g_lastRun = now;
    }

    inline State Get(int slot, uintptr_t pawn) {
        if (slot < 1 || slot > 64 || !Trace::Ok()) return State::Unknown;
        const Slot& s = g_slots[slot];
        if (s.pawn.load(std::memory_order_acquire) != pawn) return State::Unknown;
        if (GetTickCount64() - s.when.load(std::memory_order_relaxed) > kMaxAgeMs) return State::Unknown;
        return s.visible.load(std::memory_order_relaxed) ? State::Visible : State::Hidden;
    }
}
