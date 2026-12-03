#pragma once
#include <Windows.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "EntityList.hpp"

// Bunny hop via the client.dll jump button (same method as Jesewe/cs2-bhop):
// while the bhop key is held, press jump when grounded and release it when airborne,
// so every landing gets a fresh jump. Writes are SEH-guarded; nothing is written
// unless the feature is on and the key is held (plus one release afterwards).
//
// This is per-frame, not true sub-tick: it re-presses on the first frame the
// on-ground flag is set. The CreateMove/CSubtickMoveStep version is on the roadmap.
namespace Movement {

    inline uintptr_t m_fFlags     = 0x3F4;  // C_BaseEntity, uint32 (schema-resolved)
    constexpr uint32_t  FL_ONGROUND = 1u << 0;

    constexpr int32_t JUMP_DOWN = 65537;
    constexpr int32_t JUMP_UP   = 256;

    inline bool g_holding = false;   // we currently own the jump button
    inline int  g_jumps   = 0;       // presses issued (debug)

    inline bool OnGround(uintptr_t pawn) {
        if (!pawn) return false;
        return (Read<uint32_t>(pawn + m_fFlags) & FL_ONGROUND) != 0;
    }

    inline bool WantJump(uintptr_t local_pawn) {
        if (!g_cfg.bhop_enabled || !local_pawn) return false;
        if (!(GetAsyncKeyState(g_cfg.bhop_key) & 0x8000)) return false;
        return OnGround(local_pawn);
    }

    inline void Release(uintptr_t client_base) {
        if (!g_holding || !client_base) return;
        Write<int32_t>(client_base + offsets::buttons::jump, JUMP_UP);
        g_holding = false;
    }

    // Set from Present each frame: game focused and menu closed.
    inline volatile bool g_active = false;
    inline volatile bool g_perTick = false;   // true once the CreateMove hook is live

    // One decision step: press jump on the ground, release in the air.
    inline void Step(uintptr_t client_base, uintptr_t local_pawn, bool active) {
        if (!client_base) return;
        bool keyHeld = (GetAsyncKeyState(g_cfg.bhop_key) & 0x8000) != 0;
        bool alive   = local_pawn && Read<uint8_t>(local_pawn + EO::m_lifeState) == 0;

        if (!g_cfg.bhop_enabled || !active || !keyHeld || !alive) {
            Release(client_base);   // hand the button back to the game exactly once
            return;
        }

        uintptr_t btn = client_base + offsets::buttons::jump;
        if (OnGround(local_pawn)) {
            if (Read<int32_t>(btn) != JUMP_DOWN) ++g_jumps;
            Write<int32_t>(btn, JUMP_DOWN);
        } else {
            Write<int32_t>(btn, JUMP_UP);
        }
        g_holding = true;
    }

    // Game thread, start of every CreateMove (before the original builds the command),
    // so the jump lands on the exact tick the pawn is grounded and the game generates
    // the matching subtick step, protobuf buttons and move CRC itself.
    inline void OnCreateMove() {
        g_perTick = true;
        uintptr_t client_base = GetModuleBase("client.dll");
        if (!client_base) return;
        uintptr_t local_pawn = GetLocalPawn(client_base);
        Step(client_base, local_pawn, g_active);
    }

    // Present thread. Only drives the bhop when the CreateMove hook isn't available.
    inline void Run(uintptr_t client_base, uintptr_t local_pawn, bool active) {
        g_active = active;
        if (g_perTick) {
            if (!active) Release(client_base);  // menu opened / alt-tab: let go immediately
            return;
        }
        Step(client_base, local_pawn, active);
    }
}
