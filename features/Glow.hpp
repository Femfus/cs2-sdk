#pragma once
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "EntityList.hpp"

// CS2 native glow: CGlowProperty embedded in C_BaseModelEntity at EO::m_Glow.
namespace Glow {

    // CGlowProperty field offsets (a2x/cs2-dumper)
    namespace GP {
        constexpr uintptr_t m_iGlowType         = 0x30;
        constexpr uintptr_t m_iGlowTeam         = 0x34;
        constexpr uintptr_t m_nGlowRange        = 0x38;
        constexpr uintptr_t m_nGlowRangeMin     = 0x3C;
        constexpr uintptr_t m_glowColorOverride = 0x40; // Color, bytes R G B A
        constexpr uintptr_t m_bFlashing         = 0x44;
        constexpr uintptr_t m_bGlowing          = 0x51;
    }

    inline uint32_t PackColor(const float c[4]) {
        uint32_t r = (uint32_t)(c[0] * 255.f), g = (uint32_t)(c[1] * 255.f);
        uint32_t b = (uint32_t)(c[2] * 255.f), a = (uint32_t)(c[3] * 255.f);
        return r | (g << 8) | (b << 16) | (a << 24);
    }

    inline void SetGlow(uintptr_t pawn, bool enable, uint32_t color, int range) {
        uintptr_t g = pawn + EO::m_Glow;
        *Ptr<int32_t>(g + GP::m_iGlowType)         = enable ? 3 : 0;
        *Ptr<int32_t>(g + GP::m_nGlowRange)        = range;
        *Ptr<int32_t>(g + GP::m_nGlowRangeMin)     = 0;
        *Ptr<uint32_t>(g + GP::m_glowColorOverride) = color;
        *Ptr<bool>(g + GP::m_bGlowing)             = enable;
    }

    inline void Run(uintptr_t client_base, uintptr_t local_pawn) {
        if (!g_cfg.glow_enabled) return;

        int local_team = local_pawn
            ? Read<uint8_t>(local_pawn + EO::m_iTeamNum) : -1;

        for (int i = 1; i <= 64; ++i) {
            uintptr_t ent = GetPawnFromController(client_base, GetEntityByIndex(client_base, i));
            if (!ent || ent == local_pawn) continue;
            if (!IsAlive(ent)) continue;

            int team = Read<uint8_t>(ent + EO::m_iTeamNum);
            bool enemy = (team != local_team);
            if (!enemy && !g_cfg.glow_team) continue;

            const float* col = enemy ? g_cfg.glow_col_enemy : g_cfg.glow_col_team;
            SetGlow(ent, true, PackColor(col), g_cfg.glow_range);
        }
    }

    inline void ClearAll(uintptr_t client_base) {
        for (int i = 1; i <= 64; ++i) {
            uintptr_t ent = GetPawnFromController(client_base, GetEntityByIndex(client_base, i));
            if (ent) SetGlow(ent, false, 0, 0);
        }
    }
}
