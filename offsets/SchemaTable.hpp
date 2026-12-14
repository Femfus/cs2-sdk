#pragma once
#include <cstdint>
#include "../interfaces/Schema.hpp"
#include "../debug/Log.hpp"
#include "../features/EntityList.hpp"
#include "../features/Glow.hpp"
#include "../features/Movement.hpp"
#include "../features/AntiAim.hpp"

// Every networked field offset the SDK uses, with the class that DECLARES it (checked
// against client.dll build 2000951). Apply() asks the schema system for each one and
// overwrites the default variable it points at. A field the schema can't resolve keeps
// its built-in default and is listed in the console.
namespace SchemaTable {

    struct Field {
        const char* cls;
        const char* field;
        uintptr_t*  slot;
        uintptr_t   def = 0;
        bool        resolved = false;
    };

    inline Field g_fields[] = {
        // C_BaseEntity
        { "C_BaseEntity",          "m_iHealth",              &EO::m_iHealth },
        { "C_BaseEntity",          "m_iTeamNum",             &EO::m_iTeamNum },
        { "C_BaseEntity",          "m_lifeState",            &EO::m_lifeState },
        { "C_BaseEntity",          "m_pGameSceneNode",       &EO::m_pGameSceneNode },
        { "C_BaseEntity",          "m_pCollision",           &EO::m_pCollision },
        { "C_BaseEntity",          "m_fFlags",               &Movement::m_fFlags },
        { "C_BaseEntity",          "m_MoveType",             &AntiAim::m_MoveType },
        { "C_BaseEntity",          "m_vecAbsVelocity",       &Movement::m_vecAbsVelocity },
        // C_BaseModelEntity
        { "C_BaseModelEntity",     "m_vecViewOffset",        &EO::m_vecViewOffset },
        { "C_BaseModelEntity",     "m_Glow",                 &EO::m_Glow },
        // C_CSPlayerPawn / C_BasePlayerPawn
        { "C_CSPlayerPawn",        "m_ArmorValue",           &EO::m_ArmorValue },
        { "C_CSPlayerPawn",        "m_angEyeAngles",         &EO::m_angEyeAngles },
        { "C_BasePlayerPawn",      "m_pWeaponServices",      &WO::m_pWeaponServices },
        // controllers
        { "CCSPlayerController",   "m_hPlayerPawn",          &EO::m_hPlayerPawn },
        { "CBasePlayerController", "m_iszPlayerName",        &EO::m_iszPlayerName },
        // scene node / collision / skeleton
        { "CGameSceneNode",        "m_vecAbsOrigin",         &EO::m_vecAbsOrigin },
        { "CGameSceneNode",        "m_bDormant",             &EO::m_bDormant },
        { "CCollisionProperty",    "m_vecMins",              &EO::m_vecMins },
        { "CCollisionProperty",    "m_vecMaxs",              &EO::m_vecMaxs },
        { "CSkeletonInstance",     "m_modelState",           &EO::m_modelState },
        { "CSkeletonInstance",     "m_nHitboxSet",           &EO::m_nHitboxSet },
        { "CModelState",           "m_hModel",               &EO::m_hModel },
        // weapons
        { "CPlayer_WeaponServices","m_hActiveWeapon",        &WO::m_hActiveWeapon },
        { "C_EconEntity",          "m_AttributeManager",     &WO::m_AttributeManager },
        { "C_AttributeContainer",  "m_Item",                 &WO::m_Item },
        { "C_EconItemView",        "m_iItemDefinitionIndex", &WO::m_iItemDefinitionIndex },
        // glow
        { "CGlowProperty",         "m_iGlowType",            &Glow::GP::m_iGlowType },
        { "CGlowProperty",         "m_iGlowTeam",            &Glow::GP::m_iGlowTeam },
        { "CGlowProperty",         "m_nGlowRange",           &Glow::GP::m_nGlowRange },
        { "CGlowProperty",         "m_nGlowRangeMin",        &Glow::GP::m_nGlowRangeMin },
        { "CGlowProperty",         "m_glowColorOverride",    &Glow::GP::m_glowColorOverride },
        { "CGlowProperty",         "m_bFlashing",            &Glow::GP::m_bFlashing },
        { "CGlowProperty",         "m_bGlowing",             &Glow::GP::m_bGlowing },
    };
    inline constexpr int kCount = sizeof(g_fields) / sizeof(g_fields[0]);

    inline int g_resolved = 0;
    inline int g_changed  = 0;

    // May the SDK WRITE at this field offset? Resolved by the schema, or the client.dll
    // globals all still equal their defaults (same build, so the default is right too).
    inline bool Trusted(const uintptr_t* slot) {
        for (const Field& f : g_fields)
            if (f.slot == slot) return f.resolved || Offsets::g_buildMatchesDefaults;
        return Offsets::g_buildMatchesDefaults;
    }
    // Every field Glow writes (the glow property and its members).
    inline bool GlowTrusted() {
        const uintptr_t* slots[] = { &EO::m_Glow, &Glow::GP::m_iGlowType, &Glow::GP::m_nGlowRange,
                                     &Glow::GP::m_nGlowRangeMin, &Glow::GP::m_glowColorOverride, &Glow::GP::m_bGlowing };
        for (const uintptr_t* s : slots) if (!Trusted(s)) return false;
        return true;
    }

    // Call after Schema::Init(). Safe to call when the schema is unavailable: every
    // field then keeps its default and the console says so.
    inline void Apply() {
        g_resolved = g_changed = 0;
        for (Field& f : g_fields) {
            f.def = *f.slot;
            f.resolved = false;
            int32_t off = Schema::Offset(f.cls, f.field);
            // plausibility: every field we use is well inside its object
            if (off <= 0 || off >= 0x10000) {
                if (Schema::Ready())
                    Log::Warn("[schema] %s::%s not found: using built-in 0x%llX",
                              f.cls, f.field, (unsigned long long)f.def);
                continue;
            }
            f.resolved = true;
            ++g_resolved;
            if ((uintptr_t)off != f.def) {
                ++g_changed;
                Log::Warn("[schema] %s::%s moved 0x%llX -> 0x%X", f.cls, f.field, (unsigned long long)f.def, off);
            }
            *f.slot = (uintptr_t)off;
        }
        if (!Schema::Ready())
            Log::Warn("[schema] unavailable: all %d field offsets use built-in defaults", kCount);
        else if (g_resolved == kCount && g_changed == 0)
            Log::Ok("[schema] %d/%d field offsets resolved, all equal the built-in defaults", g_resolved, kCount);
        else
            Log::Warn("[schema] %d/%d field offsets resolved, %d moved since the built-in defaults",
                      g_resolved, kCount, g_changed);
    }
}
