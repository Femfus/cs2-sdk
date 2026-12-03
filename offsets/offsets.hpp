#pragma once
#include <cstdint>

// CS2 offsets — sourced from a2x/cs2-dumper (updated 2026-12-03).
// Regenerate with: https://github.com/a2x/cs2-dumper
namespace offsets {

    // client.dll
    namespace client {
        constexpr uintptr_t dwViewMatrix             = 0x25643D0; // Matrix4x4 (view-projection, 16 floats)
        constexpr uintptr_t dwViewAngles             = 0x2574BE8;
        constexpr uintptr_t dwViewRender             = 0x2564D98;
        constexpr uintptr_t dwLocalPlayerPawn        = 0x255EAB8;
        constexpr uintptr_t dwLocalPlayerController  = 0x2536300;
        constexpr uintptr_t dwEntityList             = 0x27145B0;
        constexpr uintptr_t dwGlowManager            = 0x255B110;
        constexpr uintptr_t dwCSGOInput              = 0x2574560;
    }

    // client.dll input buttons (cs2-dumper buttons.hpp, build 14201)
    namespace buttons {
        constexpr uintptr_t jump = 0x222EE90; // int32 button state: 65537 = down, 256 = up
    }

    // Per-entity field offsets (from client_dll class schema)
    namespace entity {
        constexpr uintptr_t m_iHealth         = 0x344;  // int32  — C_BaseEntity
        constexpr uintptr_t m_iTeamNum        = 0x3CB;  // uint8  — C_BaseEntity
        constexpr uintptr_t m_vecOrigin       = 0x127;  // Vector3 (networked abs origin)
        constexpr uintptr_t m_vecViewOffset   = 0xF60;  // Vector3 — C_BaseModelEntity
        constexpr uintptr_t m_angEyeAngles    = 0x3642; // QAngle  — C_CSPlayerPawn
        constexpr uintptr_t m_bDormant        = 0xED;   // bool
        constexpr uintptr_t m_lifeState       = 0x348;  // uint8 (0 = alive)
        constexpr uintptr_t m_ArmorValue      = 0x1F00; // int32 — C_CSPlayerPawn
    }

} // namespace offsets
