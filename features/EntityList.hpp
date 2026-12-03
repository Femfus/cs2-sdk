#pragma once
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../offsets/Runtime.hpp"
#include "../math/Vector.hpp"

// ---- bone indices for CS2 player models ----
// Read from the m_modelSkeleton bone list of every agent model in pak01 (build 2000951):
// all 78 player agents share these first 23 bones, in this order:
//   0 root_motion  1 pelvis  2 spine_0  3 spine_1  4 spine_2  5 spine_3  6 neck_0  7 head_0
//   8 clavicle_L  9 arm_upper_L  10 arm_lower_L  11 hand_L
//  12 clavicle_R 13 arm_upper_R  14 arm_lower_R  15 hand_R  16 jiggle_primary
//  17 leg_upper_L 18 leg_lower_L 19 ankle_L  20 leg_upper_R 21 leg_lower_R 22 ankle_R
//  23 wpnPivot  24 wpn ...
// The parent links agree (spine_0 -> pelvis, head_0 -> neck_0, clavicles -> spine_3,
// legs -> pelvis). R2 replaces these constants with a lookup by name.
namespace Bones {
    constexpr int PELVIS     = 1;
    constexpr int SPINE_1    = 3;
    constexpr int SPINE_2    = 4;
    constexpr int CHEST      = 5;   // spine_3 (was 23 = wpnPivot, the weapon pivot)
    constexpr int NECK       = 6;
    constexpr int HEAD       = 7;

    constexpr int SHLDR_L    = 9;
    constexpr int ELBOW_L    = 10;
    constexpr int HAND_L     = 11;
    constexpr int SHLDR_R    = 13;
    constexpr int ELBOW_R    = 14;
    constexpr int HAND_R     = 15;

    constexpr int HIP_L      = 17;
    constexpr int KNEE_L     = 18;
    constexpr int FOOT_L     = 19;
    constexpr int HIP_R      = 20;
    constexpr int KNEE_R     = 21;
    constexpr int FOOT_R     = 22;

    // connection pairs drawn for skeleton ESP
    inline const int PAIRS[][2] = {
        { HEAD, NECK }, { NECK, CHEST }, { CHEST, SPINE_2 }, { SPINE_2, SPINE_1 }, { SPINE_1, PELVIS },
        { CHEST, SHLDR_L }, { SHLDR_L, ELBOW_L }, { ELBOW_L, HAND_L },
        { CHEST, SHLDR_R }, { SHLDR_R, ELBOW_R }, { ELBOW_R, HAND_R },
        { PELVIS, HIP_L }, { HIP_L, KNEE_L }, { KNEE_L, FOOT_L },
        { PELVIS, HIP_R }, { HIP_R, KNEE_R }, { KNEE_R, FOOT_R },
    };
    inline constexpr int PAIR_COUNT = 17;

    // Known-good bones only — never iterate raw slots, garbage slots wreck box bounds
    inline const int USED[] = {
        PELVIS, SPINE_1, SPINE_2, CHEST, NECK, HEAD,
        SHLDR_L, ELBOW_L, HAND_L, SHLDR_R, ELBOW_R, HAND_R,
        HIP_L, KNEE_L, FOOT_L, HIP_R, KNEE_R, FOOT_R,
    };
    inline constexpr int USED_COUNT = 18;
}

// ---- field offsets ----
// Defaults are from a2x/cs2-dumper client_dll.hpp (2026-12-03) and were re-checked against
// the schema data in client.dll build 2000951. They are variables, not constants: the
// schema walker (offsets/SchemaTable.hpp) overwrites each one it can resolve at injection.
// m_pBoneData is not a schema field and always uses the default.
namespace EO { // entity offsets
    // C_BaseEntity
    inline uintptr_t m_iHealth        = 0x34C;
    inline uintptr_t m_iTeamNum       = 0x3E7;
    inline uintptr_t m_lifeState      = 0x354;  // 0 = alive
    inline uintptr_t m_ArmorValue     = 0x1F00; // int32 — C_CSPlayerPawn
    inline uintptr_t m_pGameSceneNode = 0x330;  // CGameSceneNode*
    inline uintptr_t m_pCollision     = 0x340;  // CCollisionProperty*
    // C_BaseModelEntity
    inline uintptr_t m_vecViewOffset  = 0xF60;
    inline uintptr_t m_Glow           = 0xDE8;  // CGlowProperty
    // C_CSPlayerPawn
    inline uintptr_t m_angEyeAngles   = 0x3630;
    // CCSPlayerController
    inline uintptr_t m_hPlayerPawn    = 0x92C;  // CHandle<C_CSPlayerPawn>
    inline uintptr_t m_iszPlayerName  = 0x6FC;  // char[128] (CBasePlayerController)

    // CGameSceneNode
    inline uintptr_t m_vecAbsOrigin   = 0xC8;
    inline uintptr_t m_bDormant       = 0x103;  // bool: server stopped sending updates
    // CCollisionProperty (entity-local AABB; shrinks when crouching)
    inline uintptr_t m_vecMins        = 0x40;
    inline uintptr_t m_vecMaxs        = 0x4C;
    // CSkeletonInstance (scene node of a player)
    inline uintptr_t m_modelState     = 0x140;
    // Bone array pointer inside CModelState; not in the schema, from community reversing
    inline uintptr_t m_pBoneData      = 0x80;   // -> CTransform[]
}

// ---- entity list traversal (CS2 entity system) ----
// list + 0x10 holds the chunk pointer array; each chunk is 512 CEntityIdentity of 0x70 bytes
// CEntityIdentity of an entity index (0x70 bytes each): +0x00 entity pointer,
// +0x10 the entity's full handle (index | serial << 15).
inline uintptr_t GetIdentity(uintptr_t client_base, int index) {
    index &= 0x7FFF;
    uintptr_t list = Read<uintptr_t>(client_base + offsets::client::dwEntityList);
    if (!list) return 0;
    uintptr_t chunk = Read<uintptr_t>(list + 0x10 + 8 * (index >> 9));
    if (!chunk) return 0;
    return chunk + (index & 0x1FF) * 0x70; // CEntityIdentity size (was 0x78 on older builds)
}

inline uintptr_t GetEntityByIndex(uintptr_t client_base, int index) {
    uintptr_t id = GetIdentity(client_base, index);
    return id ? Read<uintptr_t>(id) : 0;
}

// Resolve an entity handle the way the game does (client.dll compares identity+0x10 with
// the full handle in ~2000 places, build 2000951): the handle is only valid if that slot
// still holds the same handle, i.e. same index AND same serial. This rejects empty (0),
// invalid (0xFFFFFFFF), stale (entity freed and slot reused) and garbage handles. Index 0
// is the world entity, never a player or a weapon.
inline uintptr_t GetEntityFromHandle(uintptr_t client_base, uint32_t handle) {
    if (handle == 0xFFFFFFFF) return 0;
    int index = (int)(handle & 0x7FFF);
    if (index == 0) return 0;
    uintptr_t id = GetIdentity(client_base, index);
    if (!id || Read<uint32_t>(id + 0x10) != handle) return 0;
    return Read<uintptr_t>(id);
}

// Resolve a player controller's pawn through its handle
inline uintptr_t GetPawnFromController(uintptr_t client_base, uintptr_t controller) {
    if (!controller) return 0;
    return GetEntityFromHandle(client_base, Read<uint32_t>(controller + EO::m_hPlayerPawn));
}

// ---- local player ----
inline uintptr_t GetLocalController(uintptr_t client_base) {
    return client_base ? Read<uintptr_t>(client_base + offsets::client::dwLocalPlayerController) : 0;
}

// The game itself reaches the local pawn through the local controller's pawn handle
// (client+0x96AC20 on build 2000951), and dwLocalPlayerPawn has no code reference to
// sign, so this does the same. The dumper default is only trusted as a fallback when
// every scanned offset matched its default (i.e. the build hasn't changed).
inline uintptr_t GetLocalPawn(uintptr_t client_base) {
    if (!client_base) return 0;
    if (uintptr_t pawn = GetPawnFromController(client_base, GetLocalController(client_base)))
        return pawn;
    if (Offsets::g_buildMatchesDefaults)
        return Read<uintptr_t>(client_base + offsets::client::dwLocalPlayerPawn);
    return 0;
}

// ---- weapon helpers (a2x/cs2-dumper) ----
namespace WO {
    inline uintptr_t m_pWeaponServices      = 0x12F0; // C_BasePlayerPawn
    inline uintptr_t m_hActiveWeapon        = 0x60;   // CPlayer_WeaponServices
    inline uintptr_t m_AttributeManager     = 0x1290; // C_EconEntity
    inline uintptr_t m_Item                 = 0x50;   // C_AttributeContainer
    inline uintptr_t m_iItemDefinitionIndex = 0x1BA;  // C_EconItemView (uint16)
}

inline uintptr_t GetActiveWeapon(uintptr_t client_base, uintptr_t pawn) {
    uintptr_t ws = Read<uintptr_t>(pawn + WO::m_pWeaponServices);
    if (!ws) return 0;
    return GetEntityFromHandle(client_base, Read<uint32_t>(ws + WO::m_hActiveWeapon));
}

inline int GetWeaponDefIndex(uintptr_t weapon) {
    if (!weapon) return -1;
    return Read<uint16_t>(weapon + WO::m_AttributeManager + WO::m_Item + WO::m_iItemDefinitionIndex);
}

// def indices 43..48 = flash, he, smoke, molotov, decoy, incendiary
inline bool IsGrenadeDef(int def) { return def >= 43 && def <= 48; }

// ---- per-entity helpers ----
inline bool IsAlive(uintptr_t ent) {
    return Read<uint8_t>(ent + EO::m_lifeState) == 0 && Read<int32_t>(ent + EO::m_iHealth) > 0;
}

// Dormant entities keep their last pose/position: never draw or target them.
inline bool IsDormant(uintptr_t ent) {
    uintptr_t node = Read<uintptr_t>(ent + EO::m_pGameSceneNode);
    if (!node) return true;
    return Read<bool>(node + EO::m_bDormant);
}

// Collision bounds relative to the origin. False if missing or implausible.
inline bool GetCollisionBounds(uintptr_t ent, Vector3& mins, Vector3& maxs) {
    uintptr_t col = Read<uintptr_t>(ent + EO::m_pCollision);
    if (!col) return false;
    mins = Read<Vector3>(col + EO::m_vecMins);
    maxs = Read<Vector3>(col + EO::m_vecMaxs);
    float h = maxs.z - mins.z, w = maxs.x - mins.x;
    return h > 10.f && h < 120.f && w > 4.f && w < 80.f; // player hull is ~32 x 72 (54 crouched)
}

inline Vector3 GetAbsOrigin(uintptr_t ent) {
    uintptr_t node = Read<uintptr_t>(ent + EO::m_pGameSceneNode);
    if (!node) return {};
    return Read<Vector3>(node + EO::m_vecAbsOrigin);
}

// CTransform is 32 bytes: 16-byte position (vec4) + 16-byte quaternion.
// Layout checked against the game's own bone lookup (client+0xAAA035, build 2000951): it
// reads [node + 0x1C0] (= m_modelState 0x140 + 0x80) and indexes it with bone << 5, after
// asking the game to compute world-space bones for that node.
inline bool GetBonePos(uintptr_t ent, int bone, Vector3& out) {
    uintptr_t node = Read<uintptr_t>(ent + EO::m_pGameSceneNode);
    if (!node) return false;
    uintptr_t bone_data = Read<uintptr_t>(node + EO::m_modelState + EO::m_pBoneData);
    if (!bone_data) return false;
    uintptr_t b = bone_data + bone * 0x20;
    out = { Read<float>(b), Read<float>(b + 4), Read<float>(b + 8) };
    return true;
}
