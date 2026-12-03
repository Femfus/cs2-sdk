#pragma once
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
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

    inline void Run(uintptr_t /*client_base*/, uintptr_t local_pawn) {
        if (!g_cfg.glow_enabled) return;
        if (!local_pawn) return; // no team to compare against (main menu / loading)

        for (const CachedPlayer& pl : EntityCache::Alive()) {
            if (!pl.enemy && !g_cfg.glow_team) continue;
            const float* col = pl.enemy ? g_cfg.glow_col_enemy : g_cfg.glow_col_team;
            SetGlow(pl.pawn, true, PackColor(col), g_cfg.glow_range);
        }
    }

    // Walks the entity list itself (not the cache): it also runs during eject, after the
    // last frame, and must clear dead/dormant pawns too.
    inline void ClearAll(uintptr_t client_base) {
        for (int i = 1; i <= 64; ++i) {
            uintptr_t ent = GetPawnFromController(client_base, GetEntityByIndex(client_base, i));
            if (ent) SetGlow(ent, false, 0, 0);
        }
    }
}
