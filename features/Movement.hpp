#pragma once
#include <Windows.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "EntityList.hpp"

// Bunny-hop scaffold. The on-ground read is verified; the actual jump injection
// is intentionally not wired yet — CS2's sub-tick jump needs a CreateMove/usercmd
// hook, which is being implemented separately (see ROADMAP.md). Guessing the write
// here risks crashing the game, so this only exposes state for now.
namespace Movement {

    constexpr uintptr_t m_fFlags  = 0x3F4;  // C_BaseEntity
    constexpr uint32_t  FL_ONGROUND = 1u << 0;

    inline bool OnGround(uintptr_t pawn) {
        if (!pawn) return false;
        return (Read<uint32_t>(pawn + m_fFlags) & FL_ONGROUND) != 0;
    }

    // Returns true when we WOULD jump this frame (key held + grounded). No write yet.
    inline bool WantJump(uintptr_t local_pawn) {
        if (!g_cfg.bhop_enabled || !local_pawn) return false;
        if (!(GetAsyncKeyState(g_cfg.bhop_key) & 0x8000)) return false;
        return OnGround(local_pawn);
    }
}
