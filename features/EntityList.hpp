#pragma once
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../math/Vector.hpp"

// ---- bone indices for CS2 default player model ----
// Adjust if skeleton looks wrong on a specific model variant.
namespace Bones {
    constexpr int HEAD       = 5;
    constexpr int NECK       = 4;
    constexpr int SPINE_2    = 3;
    constexpr int SPINE_1    = 2;
    constexpr int SPINE_0    = 1;
    constexpr int PELVIS     = 0;

    constexpr int CLAV_L     = 7;
    constexpr int ARM_UP_L   = 8;
    constexpr int ARM_LO_L   = 9;
    constexpr int HAND_L     = 10;

    constexpr int CLAV_R     = 12;
    constexpr int ARM_UP_R   = 13;
    constexpr int ARM_LO_R   = 14;
    constexpr int HAND_R     = 15;

    constexpr int LEG_UP_L   = 23;
    constexpr int LEG_LO_L   = 24;
    constexpr int ANKLE_L    = 25;

    constexpr int LEG_UP_R   = 26;
    constexpr int LEG_LO_R   = 27;
    constexpr int ANKLE_R    = 28;

    // connection pairs drawn for skeleton ESP
    inline const int PAIRS[][2] = {
        { HEAD, NECK }, { NECK, SPINE_2 }, { SPINE_2, SPINE_1 }, { SPINE_1, SPINE_0 }, { SPINE_0, PELVIS },
        { SPINE_2, CLAV_L }, { CLAV_L, ARM_UP_L }, { ARM_UP_L, ARM_LO_L }, { ARM_LO_L, HAND_L },
        { SPINE_2, CLAV_R }, { CLAV_R, ARM_UP_R }, { ARM_UP_R, ARM_LO_R }, { ARM_LO_R, HAND_R },
        { PELVIS, LEG_UP_L }, { LEG_UP_L, LEG_LO_L }, { LEG_LO_L, ANKLE_L },
        { PELVIS, LEG_UP_R }, { LEG_UP_R, LEG_LO_R }, { LEG_LO_R, ANKLE_R },
    };
    inline constexpr int PAIR_COUNT = 19;
}

// ---- field offsets (from a2x/cs2-dumper) ----
namespace EO { // entity offsets (a2x/cs2-dumper client_dll.hpp, 2026-12-03)
    // C_BaseEntity
    constexpr uintptr_t m_iHealth        = 0x34C;
    constexpr uintptr_t m_iTeamNum       = 0x3E7;
    constexpr uintptr_t m_lifeState      = 0x354;  // 0 = alive
    constexpr uintptr_t m_pGameSceneNode = 0x330;  // CGameSceneNode*
    // C_BaseModelEntity
    constexpr uintptr_t m_vecViewOffset  = 0xF60;
    constexpr uintptr_t m_Glow           = 0xDE8;  // CGlowProperty
    // C_CSPlayerPawn
    constexpr uintptr_t m_angEyeAngles   = 0x3630;
    // CCSPlayerController
    constexpr uintptr_t m_hPlayerPawn    = 0x92C;  // CHandle<C_CSPlayerPawn>
    constexpr uintptr_t m_iszPlayerName  = 0x6FC;  // char[128] (CBasePlayerController)

    // CGameSceneNode
    constexpr uintptr_t m_vecAbsOrigin   = 0xC8;
    // CSkeletonInstance (scene node of a player)
    constexpr uintptr_t m_modelState     = 0x140;
    // Bone array pointer inside CModelState; not in the schema, from community reversing
    constexpr uintptr_t m_pBoneData      = 0x80;   // -> CTransform[]
}

// ---- entity list traversal (CS2 entity system) ----
// list + 0x10 holds the chunk pointer array; each chunk is 512 identities of 0x78 bytes
inline uintptr_t GetEntityByIndex(uintptr_t client_base, int index) {
    index &= 0x7FFF;
    uintptr_t list = Read<uintptr_t>(client_base + offsets::client::dwEntityList);
    if (!list) return 0;
    uintptr_t chunk = Read<uintptr_t>(list + 0x10 + 8 * (index >> 9));
    if (!chunk) return 0;
    return Read<uintptr_t>(chunk + (index & 0x1FF) * 0x78);
}

// Resolve a player controller's pawn through its handle
inline uintptr_t GetPawnFromController(uintptr_t client_base, uintptr_t controller) {
    if (!controller) return 0;
    uint32_t handle = Read<uint32_t>(controller + EO::m_hPlayerPawn);
    if (handle == 0xFFFFFFFF) return 0;
    return GetEntityByIndex(client_base, (int)(handle & 0x7FFF));
}

// ---- per-entity helpers ----
inline bool IsAlive(uintptr_t ent) {
    return Read<uint8_t>(ent + EO::m_lifeState) == 0 && Read<int32_t>(ent + EO::m_iHealth) > 0;
}

inline Vector3 GetAbsOrigin(uintptr_t ent) {
    uintptr_t node = Read<uintptr_t>(ent + EO::m_pGameSceneNode);
    if (!node) return {};
    return Read<Vector3>(node + EO::m_vecAbsOrigin);
}

// CTransform is 32 bytes: 16-byte position (vec4) + 16-byte quaternion
inline bool GetBonePos(uintptr_t ent, int bone, Vector3& out) {
    uintptr_t node = Read<uintptr_t>(ent + EO::m_pGameSceneNode);
    if (!node) return false;
    uintptr_t bone_data = Read<uintptr_t>(node + EO::m_modelState + EO::m_pBoneData);
    if (!bone_data) return false;
    uintptr_t b = bone_data + bone * 0x20;
    out = { Read<float>(b), Read<float>(b + 4), Read<float>(b + 8) };
    return true;
}
