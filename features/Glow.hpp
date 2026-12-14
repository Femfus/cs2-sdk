#pragma once
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"

// CS2 native glow: CGlowProperty embedded in C_BaseModelEntity at EO::m_Glow.
namespace Glow {

    // CGlowProperty field offsets (a2x/cs2-dumper)
    namespace GP {
        inline uintptr_t m_iGlowType         = 0x30;
        inline uintptr_t m_iGlowTeam         = 0x34;
        inline uintptr_t m_nGlowRange        = 0x38;
        inline uintptr_t m_nGlowRangeMin     = 0x3C;
        inline uintptr_t m_glowColorOverride = 0x40; // Color, bytes R G B A
        inline uintptr_t m_bFlashing         = 0x44;
        inline uintptr_t m_bGlowing          = 0x51;
    }

    inline uint32_t To8(float v) { return (uint32_t)((v < 0.f ? 0.f : v > 1.f ? 1.f : v) * 255.f + 0.5f); }
    inline uint32_t PackColor(const float c[4]) {
        uint32_t r = To8(c[0]), g = To8(c[1]), b = To8(c[2]), a = To8(c[3]);
        return r | (g << 8) | (b << 16) | (a << 24);
    }

    inline void SetGlow(uintptr_t pawn, bool enable, uint32_t color, int range) {
        uintptr_t g = pawn + EO::m_Glow;
        // SEH-guarded: a stale pawn pointer must not crash the game
        if (!Write<int32_t>(g + GP::m_iGlowType, enable ? 3 : 0)) return;
        Write<int32_t>(g + GP::m_nGlowRange,        range);
        Write<int32_t>(g + GP::m_nGlowRangeMin,     0);
        Write<uint32_t>(g + GP::m_glowColorOverride, color);
        Write<bool>(g + GP::m_bGlowing,             enable);
    }

    // Phase 0 check: does the game keep our values between frames? Before each rewrite we
    // look at what we wrote last frame. "kept" = still ours, "reset" = the game changed it
    // (then glow must be applied elsewhere, see ROADMAP R4). Read by the debug self-test.
    inline long g_kept  = 0;
    inline long g_reset = 0;
    namespace detail {
        inline uintptr_t g_lastPawn[65]  = {};
        inline uint32_t  g_lastColor[65] = {};
    }

    namespace detail {
        // Pawn we last switched glow ON for, per slot. A pawn that stops qualifying (team
        // switch, glow_team off, no local pawn) still carries our glow, because the game does
        // not reset it, so Run switches it off. Only while the slot still owns that pawn: a
        // pawn that is gone may be freed memory and must not be written.
        inline uintptr_t g_ours[65] = {};

        inline void Unglow(uintptr_t client_base, int s) {
            uintptr_t old = g_ours[s];
            g_ours[s] = 0;
            if (!old) return;
            if (GetPawnFromController(client_base, GetEntityByIndex(client_base, s)) == old)
                SetGlow(old, false, 0, 0);
        }
    }

    inline void Run(uintptr_t client_base, uintptr_t local_pawn) {
        if (!g_cfg.glow_enabled) return;
        if (!local_pawn) { // no team to compare against (main menu / loading / pure spectator)
            for (int s = 1; s <= 64; ++s) detail::Unglow(client_base, s);
            return;
        }

        bool seen[65] = {};
        bool glowed[65] = {};
        for (const CachedPlayer& pl : EntityCache::Alive()) {
            if (!pl.enemy && !g_cfg.glow_team) continue;
            const float* col = pl.enemy ? g_cfg.glow_col_enemy : g_cfg.glow_col_team;
            uint32_t color = PackColor(col);
            int s = pl.slot;
            if (s > 0 && s <= 64) {
                seen[s] = true;
                if (detail::g_lastPawn[s] == pl.pawn && detail::g_lastColor[s] == color) {
                    uintptr_t g = pl.pawn + EO::m_Glow;
                    bool still = Read<int32_t>(g + GP::m_iGlowType) == 3 &&
                                 Read<bool>(g + GP::m_bGlowing) &&
                                 Read<uint32_t>(g + GP::m_glowColorOverride) == color;
                    ++(still ? g_kept : g_reset);
                }
                detail::g_lastPawn[s] = pl.pawn;
                detail::g_lastColor[s] = color;
            }
            if (s > 0 && s <= 64) {
                if (detail::g_ours[s] && detail::g_ours[s] != pl.pawn) detail::Unglow(client_base, s);
                detail::g_ours[s] = pl.pawn;
                glowed[s] = true;
            }
            SetGlow(pl.pawn, true, color, g_cfg.glow_range);
        }
        for (int s = 1; s <= 64; ++s) {
            if (!seen[s]) detail::g_lastPawn[s] = 0;
            if (!glowed[s] && detail::g_ours[s]) detail::Unglow(client_base, s);
        }
    }

    // Walks the entity list itself (not the cache): it also runs during eject, after the
    // last frame, and must clear dead/dormant pawns too.
    inline void ClearAll(uintptr_t client_base) {
        for (int i = 1; i <= 64; ++i) {
            uintptr_t ent = GetPawnFromController(client_base, GetEntityByIndex(client_base, i));
            if (ent) SetGlow(ent, false, 0, 0);
            detail::g_ours[i] = 0;
        }
    }
}
