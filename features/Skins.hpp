#pragma once
#include <Windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

#include "../Config.hpp"
#include "../config/ConfigIO.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/patterns.hpp"
#include "../interfaces/Schema.hpp"
#include "../hooks/InFlight.hpp"
#include "EntityList.hpp"
#include "SkinTable.hpp"

// ============================================================================
// Skin changer (client side only: what we see, nobody else).
//
// Runs in FrameStageNotify (client.dll, FRAMESTAGENOTIFY_PATTERN), after the original, at
// stage kStage (net update end: the frame's network data is in, the entities are not drawn
// yet). For the local pawn:
//   * guns: the C_EconItemView of every weapon in m_hMyWeapons gets paint kit / seed / wear
//     (attributes 6 / 7 / 8) set through the game's own C_EconItemView::SetOrAddAttributeValueByName
//     (ITEMVIEWSETATTRIBUTE_PATTERN -> SETORADDATTRIBUTEBYNAME_PATTERN): it updates an existing
//     attribute in place or appends one with the game's allocator, constructor and network notify,
//     so we never build or free the attribute vector ourselves (other attributes of the item
//     stay); m_iItemIDHigh = 0xFFFFFFFF (not an inventory item: the game uses the attributes
//     instead of the item's own), m_bInitialized, the C_EconEntity fallback fields
//     (paint kit / wear / seed, StatTrak -1), m_bAttributesInitialized and a zero original
//     owner. Then the scene node's mesh group mask (1 modern / 2 legacy model, from the paint
//     kit) and RegenerateWeaponSkin on the weapon and on its HUD (first person) copy, found
//     among the children of the pawn's m_hHudModelArms scene node.
//   * knife: item definition index, SetModel (world + HUD copy), m_nSubclassID (the game's
//     MurmurHash2 of the decimal def index, seed 0x31415926) + UpdateSubClass, then as a gun.
//   * gloves: C_CSPlayerPawn::m_EconGloves: definition index, quality, attributes, ID high,
//     initialized, then m_bNeedToReApplyGloves on the pawn.
// Each is re-applied for a few frames after anything changed (setting, new weapon entity,
// the game resetting the item on a network update), not every frame.
//
// Fail closed (one log line each, never a crash):
//   * every schema field below is looked up by class / name (interfaces/Schema.hpp); a
//     required one missing turns the whole feature off, the knife / glove ones only that part;
//   * every signature must match exactly once (GETECONITEMSYSTEM: each match is tried and only
//     one whose econ schema passes the checks is used); a missing function turns its part off;
//   * the attribute setter is the game's: its signature covers the lookup loop, so a match also
//     confirms the vector layout (count list+0x08, elements list+0x10, stride 0x48, def +0x30);
//     the schema must agree (CAttributeList::m_Attributes 0x08, CEconItemAttribute size 0x48 /
//     def 0x30) and the item-view wrapper must call that setter with C_EconItemView::m_AttributeList,
//     or the feature stays off. Every set is read back; a mismatch counts as a fault (g_faults,
//     g_attrFails) and is logged once;
//   * every game pointer is read with the SEH-guarded Read / Write, every game call is in its
//     own __try, entities only come from handles that still resolve (GetEntityFromHandle),
//     and an entity whose identity flags say it is being spawned / deleted is left alone.
// What is NOT verified against the build (see the report / tests/scripts/skins.txt):
//   kStage == 7, the econ schema paint-kit map at +0x2A0 (node 32 bytes, key +16, value +24),
//   CPaintKit +0x00 id / +0x08 name / +0xAE "uses legacy model", quality 3 for gloves.
// Verified offline in build 2000951 client.dll (not at runtime): the setter's in-place path writes
//   m_flValue at +0x34, and the attribute names "set item texture prefab / seed / wear" exist.
//
// Out of scope (v1): agents / player models, custom colours, StatTrak, name tags, stickers,
// kill-feed / HUD weapon icons (they may keep the original item's icon).
// ============================================================================
namespace Skins {

    constexpr int kStage = 7;           // FrameStageNotify stage we run after (net update end)
    constexpr int kReapplyFrames = 8;   // frames a change is applied again (the game may reset it once)
    constexpr int kGloveFrames = 4;
    constexpr uint16_t kAttrPaint = 6, kAttrSeed = 7, kAttrWear = 8;
    // CEconItemAttribute layout read from the game's setter / CUtlVector::AddToTail (build 2000951)
    constexpr uintptr_t kAttrStride = 0x48, kListVec = 0x08, kAttrDefOff = 0x30, kAttrValOff = 0x34;
    constexpr uint32_t kUnsafeIdentityFlags = 0x2 | 0x4 | 0x8 | 0x10 | 0x200 | 0x400;  // spawning / staging / post data update / deleting / marked / constructing

    // ---- counters (tests/ScriptSkins.hpp, debug log) ----
    inline std::atomic<long> g_runs{ 0 }, g_applies{ 0 }, g_knifeApplies{ 0 }, g_gloveApplies{ 0 }, g_faults{ 0 }, g_skippedUnsafe{ 0 };
    inline std::atomic<long> g_attrFails{ 0 };   // attribute sets whose read-back did not match
    inline std::atomic<int>  g_sigOk{ 0 }, g_sigTotal{ 0 }, g_kitCount{ 0 };
    inline std::atomic<bool> g_ready{ false }, g_knifeOk{ false }, g_glovesOk{ false }, g_maskOk{ false }, g_econOk{ false };

    namespace detail {
        // ---- schema offsets ----
        inline uintptr_t o_itemDef = 0, o_quality = 0, o_idHigh = 0, o_itemInit = 0, o_attrList = 0, o_attrVec = 0;
        inline uintptr_t o_attrDef = 0, o_attrVal = 0, o_attrInitVal = 0, g_attrSize = 0;
        inline uintptr_t o_fbKit = 0, o_fbSeed = 0, o_fbWear = 0, o_fbStat = 0, o_attrsInit = 0, o_xuidLo = 0, o_xuidHi = 0;
        inline uintptr_t o_ownerEnt = 0, o_subclass = 0, o_pEntity = 0, o_idFlags = 0;
        inline uintptr_t o_child = 0, o_sibling = 0, o_nodeOwner = 0;
        inline uintptr_t o_gloves = 0, o_reapplyGloves = 0, o_hudArms = 0, o_myWeapons = 0;

        struct Field { const char* cls; const char* field; uintptr_t* slot; int part; };   // part: 0 all, 1 knife, 2 gloves, 3 optional
        inline const Field kFields[] = {
            { "C_EconItemView",     "m_iItemDefinitionIndex",   &o_itemDef,   0 },
            { "C_EconItemView",     "m_iEntityQuality",         &o_quality,   0 },
            { "C_EconItemView",     "m_iItemIDHigh",            &o_idHigh,    0 },
            { "C_EconItemView",     "m_bInitialized",           &o_itemInit,  0 },
            { "C_EconItemView",     "m_AttributeList",          &o_attrList,  0 },
            { "CAttributeList",     "m_Attributes",             &o_attrVec,   0 },
            { "CEconItemAttribute", "m_iAttributeDefinitionIndex", &o_attrDef, 0 },
            { "CEconItemAttribute", "m_flValue",                &o_attrVal,   0 },
            { "CEconItemAttribute", "m_flInitialValue",         &o_attrInitVal, 0 },
            { "C_EconEntity",       "m_nFallbackPaintKit",      &o_fbKit,     0 },
            { "C_EconEntity",       "m_nFallbackSeed",          &o_fbSeed,    0 },
            { "C_EconEntity",       "m_flFallbackWear",         &o_fbWear,    0 },
            { "C_EconEntity",       "m_nFallbackStatTrak",      &o_fbStat,    0 },
            { "C_EconEntity",       "m_bAttributesInitialized", &o_attrsInit, 0 },
            { "C_EconEntity",       "m_OriginalOwnerXuidLow",   &o_xuidLo,    0 },
            { "C_EconEntity",       "m_OriginalOwnerXuidHigh",  &o_xuidHi,    0 },
            { "C_BaseEntity",       "m_hOwnerEntity",           &o_ownerEnt,  0 },
            { "CEntityInstance",    "m_pEntity",                &o_pEntity,   0 },
            { "CEntityIdentity",    "m_flags",                  &o_idFlags,   0 },
            { "CPlayer_WeaponServices", "m_hMyWeapons",         &o_myWeapons, 0 },
            { "CGameSceneNode",     "m_pChild",                 &o_child,     3 },
            { "CGameSceneNode",     "m_pNextSibling",           &o_sibling,   3 },
            { "CGameSceneNode",     "m_pOwner",                 &o_nodeOwner, 3 },
            { "C_CSPlayerPawn",     "m_hHudModelArms",          &o_hudArms,   3 },
            { "C_BaseEntity",       "m_nSubclassID",            &o_subclass,  1 },
            { "C_CSPlayerPawn",     "m_EconGloves",             &o_gloves,    2 },
            { "C_CSPlayerPawn",     "m_bNeedToReApplyGloves",   &o_reapplyGloves, 2 },
        };

        // ---- game functions ----
        using tFrameStage = void(__fastcall*)(void* self, int stage);
        using tRegen      = void(__fastcall*)(void* weapon, bool force);
        using tSetModel   = void(__fastcall*)(void* entity, const char* model);
        using tSubclass   = void(__fastcall*)(void* entity);
        using tMeshMask   = void(__fastcall*)(void* sceneNode, uint64_t mask);
        using tSetAttr    = void(__fastcall*)(void* itemView, const char* name, float value);

        inline tFrameStage oFrameStage = nullptr;
        inline tRegen      fRegen = nullptr;
        inline tSetModel   fSetModel = nullptr;
        inline tSubclass   fSubclass = nullptr;
        inline tMeshMask   fMeshMask = nullptr;
        inline tSetAttr    fSetAttr = nullptr;   // C_EconItemView::SetOrAddAttributeValueByName
        inline std::vector<uintptr_t> g_econGetters;   // GETECONITEMSYSTEM matches

        inline uintptr_t g_client = 0;
        inline Pattern::Range g_img{};
        inline bool InClient(uintptr_t p) { return p >= g_img.begin && p < g_img.end; }
        // a C++ object of client.dll: readable, its vtable inside client.dll
        inline bool IsClientObject(uintptr_t p) { return p >= 0x10000 && InClient(Read<uintptr_t>(p)); }

        // ---- econ schema: paint kits (id, name, legacy) ----
        struct Kit { int id; bool legacy; std::string name; };
        inline std::vector<Kit> g_kits;           // game thread only, sorted by id
        inline std::vector<Kit> g_kitsMenu;       // copy for the menu, under g_kitLock
        inline SRWLOCK g_kitLock = SRWLOCK_INIT;
        inline ULONGLONG g_econNextTry = 0;
        inline int g_econTries = 0;

        // ---- per-weapon apply state (game thread only) ----
        struct Slot { uintptr_t ent; int frames; int def; int kit; float wear; int seed; };
        inline Slot g_slots[64] = {};
        inline uintptr_t g_lastPawn = 0;
        inline int  g_gloveFrames = 0, g_gloveDef = 0, g_gloveKit = -1, g_gloveSeed = 0;
        inline float g_gloveWear = -1.f;
        inline char g_modelPath[160] = {};
        inline char g_lastText[sizeof(Config::skin_weapons)] = {};
        inline SkinTable::Table g_table{};

        // ---- SEH-guarded leaves (no C++ objects in these frames) ----
        inline bool SafeRegen(uintptr_t ent) {
            if (!fRegen || !ent) return false;
            __try { fRegen(reinterpret_cast<void*>(ent), true); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { g_faults.fetch_add(1); return false; }
        }
        inline bool SafeSetModel(uintptr_t ent, const char* model) {
            if (!fSetModel || !ent) return false;
            __try { fSetModel(reinterpret_cast<void*>(ent), model); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { g_faults.fetch_add(1); return false; }
        }
        inline bool SafeSubclass(uintptr_t ent) {
            if (!fSubclass || !ent) return false;
            __try { fSubclass(reinterpret_cast<void*>(ent)); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { g_faults.fetch_add(1); return false; }
        }
        inline bool SafeMeshMask(uintptr_t node, uint64_t mask) {
            if (!fMeshMask || node < 0x10000) return false;
            __try { fMeshMask(reinterpret_cast<void*>(node), mask); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { g_faults.fetch_add(1); return false; }
        }

        inline bool SafeSetAttr(uintptr_t item, const char* name, float value) {
            if (!fSetAttr || item < 0x10000) return false;
            __try { fSetAttr(reinterpret_cast<void*>(item), name, value); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { g_faults.fetch_add(1); return false; }
        }
        // Value of attribute `def` on an item view, or false.
        inline bool ReadAttr(uintptr_t item, uint16_t def, float& out) {
            if (!g_ready.load() || item < 0x10000) return false;
            uintptr_t vec = item + o_attrList + o_attrVec;
            int n = Read<int>(vec);
            uintptr_t p = Read<uintptr_t>(vec + 8);
            if (n <= 0 || n > 64 || p < 0x10000) return false;
            for (int i = 0; i < n; ++i) {
                uintptr_t a = p + g_attrSize * (uintptr_t)i;
                if (Read<uint16_t>(a + o_attrDef) == def) { out = Read<float>(a + o_attrVal); return true; }
            }
            return false;
        }

        // MurmurHash2 (what the game hashes the decimal def index with for m_nSubclassID)
        inline uint32_t Murmur2(const char* key, int len, uint32_t seed) {
            const uint32_t m = 0x5bd1e995u; const int r = 24;
            uint32_t h = seed ^ (uint32_t)len;
            const unsigned char* d = reinterpret_cast<const unsigned char*>(key);
            while (len >= 4) {
                uint32_t k; memcpy(&k, d, 4);
                k *= m; k ^= k >> r; k *= m;
                h *= m; h ^= k;
                d += 4; len -= 4;
            }
            switch (len) {
                case 3: h ^= (uint32_t)d[2] << 16; [[fallthrough]];
                case 2: h ^= (uint32_t)d[1] << 8;  [[fallthrough]];
                case 1: h ^= (uint32_t)d[0]; h *= m;
            }
            h ^= h >> 13; h *= m; h ^= h >> 15;
            return h;
        }

        // Paint kit / seed / wear on an item view through the game's setter, then read back.
        // kit <= 0: an existing paint kit attribute is set to 0 (vanilla), none is added.
        inline void SetPaintAttrs(uintptr_t item, int kit, float wear, int seed) {
            float cur = 0.f;
            if (kit <= 0) {
                if (ReadAttr(item, kAttrPaint, cur) && cur != 0.f) SafeSetAttr(item, "set item texture prefab", 0.f);
                return;
            }
            bool ok = SafeSetAttr(item, "set item texture prefab", (float)kit) &&
                      SafeSetAttr(item, "set item texture seed", (float)seed) &&
                      SafeSetAttr(item, "set item texture wear", wear);
            float got = -1.f;
            if (!ok || !ReadAttr(item, kAttrPaint, got) || got != (float)kit) {
                g_faults.fetch_add(1);   // skins_faults covers it (tests/scripts/skins.txt)
                if (g_attrFails.fetch_add(1) == 0)
                    Log::Warn("[skins] attribute setter did not take paint kit %d (read back %.0f)", kit, got);
            }
        }

        // ---- econ schema (game thread, until found) ----
        inline bool LooksLikeName(uintptr_t s) {
            if (s < 0x10000) return false;
            for (int i = 0; i < 96; ++i) {
                char c = Read<char>(s + i);
                if (!c) return i > 0;
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
            }
            return false;
        }
        // CEconItemSchema +0x2A0: paint kit map (+0 int count, +8 nodes of 32 bytes: +16 key, +24 CPaintKit*)
        constexpr uintptr_t kSchemaKits = 0x2A0, kKitNodeSize = 32, kKitNodeKey = 16, kKitNodeVal = 24;
        constexpr uintptr_t kKitId = 0x00, kKitName = 0x08, kKitLegacy = 0xAE;

        inline bool ReadKits(uintptr_t schema, std::vector<Kit>& out) {
            int n = Read<int>(schema + kSchemaKits);
            uintptr_t nodes = Read<uintptr_t>(schema + kSchemaKits + 8);
            if (n < 100 || n > 100000 || nodes < 0x10000) return false;
            int checked = 0;
            for (int i = 0; i < n; ++i) {
                uintptr_t node = nodes + kKitNodeSize * (uintptr_t)i;
                uintptr_t kit = Read<uintptr_t>(node + kKitNodeVal);
                int key = Read<int>(node + kKitNodeKey);
                if (kit < 0x10000) continue;
                int id = Read<int>(kit + kKitId);
                uintptr_t name = Read<uintptr_t>(kit + kKitName);
                bool ok = id == key && LooksLikeName(name);
                if (checked < 16) { ++checked; if (!ok && id != 0) return false; }   // the first entries must fit the layout
                if (!ok || id <= 0) continue;
                char buf[96] = {};
                for (int c = 0; c < 95; ++c) { buf[c] = Read<char>(name + c); if (!buf[c]) break; }
                out.push_back({ id, Read<uint8_t>(kit + kKitLegacy) != 0, buf });
            }
            return out.size() >= 100;
        }

        inline void TryEcon() {
            if (g_econOk.load() || g_econTries >= 30) return;
            ULONGLONG now = GetTickCount64();
            if (now < g_econNextTry) return;
            g_econNextTry = now + 2000;
            ++g_econTries;
            for (uintptr_t m : g_econGetters) {
                uintptr_t global = Pattern::Rel(m + 4, 3, 7);       // mov rax, [rip+X] at +4
                if (!InClient(global)) continue;
                uintptr_t sys = Read<uintptr_t>(global);
                if (!IsClientObject(sys)) continue;
                uintptr_t schema = Read<uintptr_t>(sys + 8);
                if (!IsClientObject(schema)) continue;
                std::vector<Kit> kits;
                if (!ReadKits(schema, kits)) continue;
                std::sort(kits.begin(), kits.end(), [](const Kit& a, const Kit& b) { return a.id < b.id; });
                g_kits = kits;
                AcquireSRWLockExclusive(&g_kitLock);
                g_kitsMenu = std::move(kits);
                ReleaseSRWLockExclusive(&g_kitLock);
                g_kitCount = (int)g_kits.size();
                g_econOk = true;
                Log::Ok("[skins] econ schema: %d paint kits (item system getter client+0x%llX)", (int)g_kits.size(),
                        (unsigned long long)(m - g_client));
                return;
            }
            if (g_econTries == 30)
                Log::Warn("[skins] econ schema paint kits not found: no paint kit list in the menu, legacy-model kits keep the default mesh");
        }
        inline const Kit* FindKit(int id) {
            auto it = std::lower_bound(g_kits.begin(), g_kits.end(), id, [](const Kit& k, int v) { return k.id < v; });
            return it != g_kits.end() && it->id == id ? &*it : nullptr;
        }

        // ---- entities ----
        inline bool SafeToModify(uintptr_t ent) {
            uintptr_t id = Read<uintptr_t>(ent + o_pEntity);
            if (id < 0x10000) return false;
            return (Read<uint32_t>(id + o_idFlags) & kUnsafeIdentityFlags) == 0;
        }

        // The weapon's first-person copy: a child of the HUD arms' scene node whose owner entity is the weapon.
        inline uintptr_t HudWeapon(uintptr_t pawn, uintptr_t weapon) {
            if (!o_hudArms || !o_child || !o_sibling || !o_nodeOwner) return 0;
            uintptr_t arms = GetEntityFromHandle(g_client, Read<uint32_t>(pawn + o_hudArms));
            if (!IsClientObject(arms)) return 0;
            uintptr_t node = Read<uintptr_t>(arms + EO::m_pGameSceneNode);
            if (node < 0x10000) return 0;
            uintptr_t c = Read<uintptr_t>(node + o_child);
            for (int i = 0; i < 32 && c >= 0x10000; ++i, c = Read<uintptr_t>(c + o_sibling)) {
                uintptr_t owner = Read<uintptr_t>(c + o_nodeOwner);
                if (!IsClientObject(owner) || owner == weapon) continue;
                if (GetEntityFromHandle(g_client, Read<uint32_t>(owner + o_ownerEnt)) == weapon) return owner;
            }
            return 0;
        }

        inline void MeshMask(uintptr_t ent, int kit) {
            if (!g_maskOk.load() || !g_econOk.load() || kit <= 0) return;
            const Kit* k = FindKit(kit);
            if (!k) return;
            SafeMeshMask(Read<uintptr_t>(ent + EO::m_pGameSceneNode), k->legacy ? 2 : 1);
        }

        // Everything a gun / knife needs: attributes, item fields, fallback fields, regenerate.
        inline void ApplyPaint(uintptr_t pawn, uintptr_t weapon, uintptr_t item, int kit, float wear, int seed) {
            SetPaintAttrs(item, kit, wear, seed);
            Write<uint32_t>(item + o_idHigh, 0xFFFFFFFFu);
            Write<bool>(item + o_itemInit, true);
            Write<int32_t>(weapon + o_fbKit, kit);
            Write<float>(weapon + o_fbWear, wear);
            Write<int32_t>(weapon + o_fbSeed, seed);
            Write<int32_t>(weapon + o_fbStat, -1);   // StatTrak off
            Write<bool>(weapon + o_attrsInit, true);
            Write<uint32_t>(weapon + o_xuidLo, 0);
            Write<uint32_t>(weapon + o_xuidHi, 0);
            MeshMask(weapon, kit);
            SafeRegen(weapon);
            if (uintptr_t hud = HudWeapon(pawn, weapon)) { MeshMask(hud, kit); SafeRegen(hud); }
        }

        inline void ApplyKnifeModel(uintptr_t pawn, uintptr_t weapon, uintptr_t item, const SkinTable::Knife& k) {
            Write<uint16_t>(item + o_itemDef, (uint16_t)k.def);
            Write<int32_t>(item + o_quality, 3);
            snprintf(g_modelPath, sizeof(g_modelPath), "weapons/models/knife/%s/weapon_%s.vmdl", k.dir, k.dir);
            SafeSetModel(weapon, g_modelPath);
            if (uintptr_t hud = HudWeapon(pawn, weapon)) SafeSetModel(hud, g_modelPath);
            char dec[16]; int len = snprintf(dec, sizeof(dec), "%d", k.def);
            Write<uint32_t>(weapon + o_subclass, Murmur2(dec, len, 0x31415926u));
            SafeSubclass(weapon);
        }

        inline Slot& SlotFor(uintptr_t ent) {
            Slot* freeSlot = nullptr;
            for (Slot& s : g_slots) {
                if (s.ent == ent) return s;
                if (!s.ent && !freeSlot) freeSlot = &s;
            }
            if (!freeSlot) { memset(g_slots, 0, sizeof(g_slots)); freeSlot = &g_slots[0]; }   // full: start over
            *freeSlot = Slot{ ent, 0, -1, -1, -1.f, -1 };
            return *freeSlot;
        }

        inline void ReadSettings() {
            // the menu writes the text on the render thread under g_cfgLock: only re-read it
            // when it changed and the lock is free right now (never wait in the game's frame)
            if (!memcmp(g_lastText, g_cfg.skin_weapons, sizeof(g_lastText))) return;
            if (!TryAcquireSRWLockShared(&ConfigIO::g_cfgLock)) return;
            memcpy(g_lastText, g_cfg.skin_weapons, sizeof(g_lastText));
            ReleaseSRWLockShared(&ConfigIO::g_cfgLock);
            g_lastText[sizeof(g_lastText) - 1] = 0;
            SkinTable::Parse(g_lastText, g_table);
        }

        inline void RunWeapons(uintptr_t pawn) {
            uintptr_t ws = Read<uintptr_t>(pawn + WO::m_pWeaponServices);
            if (ws < 0x10000) return;
            int n = Read<int>(ws + o_myWeapons);
            uintptr_t handles = Read<uintptr_t>(ws + o_myWeapons + 8);
            if (n <= 0 || n > 64 || handles < 0x10000) return;
            const SkinTable::Knife* knife = g_knifeOk.load() ? SkinTable::FindKnife(g_cfg.skin_knife) : nullptr;
            for (int i = 0; i < n; ++i) {
                uintptr_t w = GetEntityFromHandle(g_client, Read<uint32_t>(handles + 4 * (uintptr_t)i));
                if (!IsClientObject(w)) continue;
                if (!SafeToModify(w)) { g_skippedUnsafe.fetch_add(1); continue; }
                uintptr_t item = w + WO::m_AttributeManager + WO::m_Item;
                int def = Read<uint16_t>(item + o_itemDef);
                int kit = 0, seed = 0; float wear = 0.01f;
                bool isKnife = SkinTable::IsKnifeDef(def);
                if (isKnife) {
                    if (!knife) continue;
                    kit = g_cfg.skin_knife_kit; wear = g_cfg.skin_knife_wear; seed = g_cfg.skin_knife_seed;
                } else {
                    int slot = SkinTable::WeaponSlot(def);
                    if (slot < 0 || g_table.e[slot].kit <= 0) continue;
                    kit = g_table.e[slot].kit; wear = g_table.e[slot].wear; seed = g_table.e[slot].seed;
                }
                Slot& s = SlotFor(w);
                int wantDef = isKnife ? knife->def : def;
                bool changed = s.def != wantDef || s.kit != kit || s.wear != wear || s.seed != seed;
                bool reset = def != wantDef || Read<int32_t>(w + o_fbKit) != kit || Read<uint32_t>(item + o_idHigh) != 0xFFFFFFFFu;
                if (changed || reset) s.frames = kReapplyFrames;
                if (s.frames <= 0) continue;
                --s.frames;
                s.def = wantDef; s.kit = kit; s.wear = wear; s.seed = seed;
                if (isKnife) { ApplyKnifeModel(pawn, w, item, *knife); g_knifeApplies.fetch_add(1); }
                ApplyPaint(pawn, w, item, kit, wear, seed);
                g_applies.fetch_add(1);
            }
        }

        inline void RunGloves(uintptr_t pawn, bool pawnChanged) {
            const SkinTable::Glove* g = g_glovesOk.load() ? SkinTable::FindGlove(g_cfg.skin_glove) : nullptr;
            if (!g) return;
            uintptr_t item = pawn + o_gloves;
            int kit = g_cfg.skin_glove_kit, seed = g_cfg.skin_glove_seed; float wear = g_cfg.skin_glove_wear;
            bool changed = g_gloveDef != g->def || g_gloveKit != kit || g_gloveWear != wear || g_gloveSeed != seed;
            bool reset = Read<uint16_t>(item + o_itemDef) != g->def || !Read<bool>(item + o_itemInit);
            if (changed || reset || pawnChanged) g_gloveFrames = kGloveFrames;
            if (g_gloveFrames <= 0) return;
            --g_gloveFrames;
            g_gloveDef = g->def; g_gloveKit = kit; g_gloveWear = wear; g_gloveSeed = seed;
            Write<uint16_t>(item + o_itemDef, (uint16_t)g->def);
            Write<int32_t>(item + o_quality, 3);
            SetPaintAttrs(item, kit, wear, seed);
            Write<uint32_t>(item + o_idHigh, 0xFFFFFFFFu);
            Write<bool>(item + o_itemInit, true);
            Write<bool>(pawn + o_reapplyGloves, true);
            g_gloveApplies.fetch_add(1);
        }

        inline void Run() {
            g_runs.fetch_add(1);
            TryEcon();
            if (!g_cfg.skins_enabled) return;
            ReadSettings();
            uintptr_t pawn = GetLocalPawn(g_client);
            if (!IsClientObject(pawn) || !IsAlive(pawn) || !SafeToModify(pawn)) return;
            bool pawnChanged = pawn != g_lastPawn;
            if (pawnChanged) { g_lastPawn = pawn; memset(g_slots, 0, sizeof(g_slots)); }
            RunWeapons(pawn);
            RunGloves(pawn, pawnChanged);
        }

        inline void __fastcall hkFrameStageNotify(void* self, int stage) {
            InFlight::Guard inflight(InFlight::FrameStage);   // R7: unload waits for this hook to return
            oFrameStage(self, stage);
            if (stage == kStage && g_ready.load()) Run();
        }

        // Exactly one match, or 0 (logged).
        inline uintptr_t Unique(const char* name, const char* sig) {
            g_sigTotal.fetch_add(1);
            int c = Pattern::Count("client.dll", sig);
            if (c != 1) { Log::Warn("[skins] %s: %d matches (want 1)", name, c); return 0; }
            g_sigOk.fetch_add(1);
            return Pattern::Find("client.dll", sig);
        }
    }

    // Schema offsets, signatures, game attribute setter, MH_CreateHook(FrameStageNotify) (enabled by
    // Hooks::Init with the rest). Fails closed: false = feature off, logged.
    inline bool Install() {
        using namespace detail;
        g_client = GetModuleBase("client.dll");
        g_img = Pattern::Image("client.dll");
        if (!g_client) { Log::Error("[skins] client.dll not loaded: skins off"); return false; }

        bool all = true, knifeFields = true, gloveFields = true;
        for (const Field& f : kFields) {
            int32_t off = Schema::Offset(f.cls, f.field);
            if (off < 0 || off >= 0x10000) {
                Log::Warn("[skins] schema %s::%s not found", f.cls, f.field);
                if (f.part == 0) all = false; else if (f.part == 1) knifeFields = false; else if (f.part == 2) gloveFields = false;
                *f.slot = 0;
                continue;
            }
            *f.slot = (uintptr_t)off;
        }
        // m_iItemDefinitionIndex is in SchemaTable too: they must agree
        if (all && o_itemDef != WO::m_iItemDefinitionIndex)
            Log::Warn("[skins] C_EconItemView::m_iItemDefinitionIndex 0x%llX != WO 0x%llX", (unsigned long long)o_itemDef,
                      (unsigned long long)WO::m_iItemDefinitionIndex);
        if (uintptr_t ci = Schema::FindClass("CEconItemAttribute")) g_attrSize = (uintptr_t)Read<int32_t>(ci + 0x20);
        // the layout the game's setter was verified against (SETORADDATTRIBUTEBYNAME_PATTERN):
        // the schema of this build must agree, or we would read the list wrong
        if (all && (g_attrSize != kAttrStride || o_attrVec != kListVec || o_attrDef != kAttrDefOff ||
                    o_attrVal != kAttrValOff || o_attrInitVal + 4 > g_attrSize)) {
            Log::Error("[skins] attribute layout differs from the verified one (size 0x%llX vec 0x%llX def 0x%llX): skins off",
                       (unsigned long long)g_attrSize, (unsigned long long)o_attrVec, (unsigned long long)o_attrDef);
            all = false;
        }

        g_sigOk = 0; g_sigTotal = 0;
        uintptr_t fsn = Unique("FrameStageNotify", FRAMESTAGENOTIFY_PATTERN);
        fRegen    = reinterpret_cast<tRegen>(Unique("RegenerateWeaponSkin", REGENERATEWEAPONSKIN_PATTERN));
        fSetModel = reinterpret_cast<tSetModel>(Unique("SetModel", CHANGEMODEL_PATTERN));
        fSubclass = reinterpret_cast<tSubclass>(Unique("UpdateSubClass", UPDATESUBCLASS_PATTERN));
        fMeshMask = reinterpret_cast<tMeshMask>(Unique("SetMeshGroupMask", SETMESHGROUPMASKVALUE_PATTERN));
        uintptr_t listSet = Unique("CAttributeList::SetOrAddAttributeValueByName", SETORADDATTRIBUTEBYNAME_PATTERN);
        uintptr_t viewSet = Unique("C_EconItemView::SetOrAddAttributeValueByName", ITEMVIEWSETATTRIBUTE_PATTERN);
        fSetAttr = nullptr;
        if (listSet && viewSet) {
            // add rcx, imm32 at +12 must be m_AttributeList; call rel32 at +16 must reach the list setter
            uint32_t add = Read<uint32_t>(viewSet + 12);
            uintptr_t target = viewSet + 21 + (intptr_t)Read<int32_t>(viewSet + 17);
            if (add == (uint32_t)o_attrList && target == listSet) fSetAttr = reinterpret_cast<tSetAttr>(viewSet);
            else Log::Error("[skins] item view setter: adds 0x%X (m_AttributeList 0x%llX), calls client+0x%llX (setter client+0x%llX)",
                            add, (unsigned long long)o_attrList, (unsigned long long)(target - g_client),
                            (unsigned long long)(listSet - g_client));
        }
        if (!fSetAttr) { Log::Error("[skins] game attribute setter not confirmed: skins off"); all = false; }
        g_sigTotal.fetch_add(1);
        g_econGetters.clear();
        Pattern::ForEach("client.dll", GETECONITEMSYSTEM_PATTERN, [&](uintptr_t a) { g_econGetters.push_back(a); return g_econGetters.size() < 4; });
        if (!g_econGetters.empty()) g_sigOk.fetch_add(1);
        else Log::Warn("[skins] GetEconItemSystem not found: no paint kit list, no legacy mesh mask");
        Log::Info("[skins] signatures resolved %d/%d", g_sigOk.load(), g_sigTotal.load());

        if (!fsn || !fRegen) { Log::Error("[skins] FrameStageNotify / RegenerateWeaponSkin missing: skins off"); all = false; }
        if (!all) { g_ready = false; return false; }

        g_knifeOk  = knifeFields && fSetModel && fSubclass;
        g_glovesOk = gloveFields;
        g_maskOk   = fMeshMask != nullptr;
        if (!g_knifeOk)  Log::Warn("[skins] knife changer off (SetModel / UpdateSubClass / m_nSubclassID missing)");
        if (!g_glovesOk) Log::Warn("[skins] glove changer off (m_EconGloves / m_bNeedToReApplyGloves missing)");
        if (!o_hudArms || !o_child || !o_sibling || !o_nodeOwner) Log::Warn("[skins] HUD weapon lookup off: first-person model may keep the old skin");

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(fsn), reinterpret_cast<void*>(&hkFrameStageNotify),
                                     reinterpret_cast<void**>(&oFrameStage));
        if (st != MH_OK) { Log::Error("[skins] MH_CreateHook(FrameStageNotify): %s: skins off", MH_StatusToString(st)); return false; }
        g_ready = true;
        Log::Ok("[skins] ready: FrameStageNotify=client+0x%llX knife=%s gloves=%s meshmask=%s attr size=0x%llX",
                (unsigned long long)(fsn - g_client), g_knifeOk.load() ? "on" : "off", g_glovesOk.load() ? "on" : "off",
                g_maskOk.load() ? "on" : "off", (unsigned long long)g_attrSize);
        return true;
    }

    // ---- for the menu (render thread) ----
    struct MenuKit { int id; std::string name; };
    // Paint kits whose name contains `filter` (case-insensitive), at most `max`. False while the
    // econ schema isn't read yet (or the list is busy being written: try next frame).
    inline bool KitList(const char* filter, std::vector<MenuKit>& out, size_t max = 400) {
        out.clear();
        if (!g_econOk.load()) return false;
        if (!TryAcquireSRWLockShared(&detail::g_kitLock)) return false;
        std::string f = filter ? filter : "";
        std::transform(f.begin(), f.end(), f.begin(), [](unsigned char c) { return (char)tolower(c); });
        for (const auto& k : detail::g_kitsMenu) {
            if (out.size() >= max) break;
            if (!f.empty()) {
                std::string n = k.name;
                std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)tolower(c); });
                if (n.find(f) == std::string::npos && std::to_string(k.id).find(f) == std::string::npos) continue;
            }
            out.push_back({ k.id, k.name });
        }
        ReleaseSRWLockShared(&detail::g_kitLock);
        return true;
    }

    // ---- read-back (tests/ScriptSkins.hpp) ----
    // Paint kit attribute of a weapon / item view, -1 if none.
    inline int WeaponKitAttr(uintptr_t weapon) {
        float v = 0.f;
        if (!weapon || !detail::ReadAttr(weapon + WO::m_AttributeManager + WO::m_Item, kAttrPaint, v)) return -1;
        return (int)v;
    }
    inline int WeaponFallbackKit(uintptr_t weapon) {
        return weapon && g_ready.load() ? Read<int32_t>(weapon + detail::o_fbKit) : -1;
    }
    // Def index of the first knife the pawn carries, -1 if none.
    inline int KnifeDef(uintptr_t client, uintptr_t pawn) {
        if (!g_ready.load() || !pawn) return -1;
        uintptr_t ws = Read<uintptr_t>(pawn + WO::m_pWeaponServices);
        int n = Read<int>(ws + detail::o_myWeapons);
        uintptr_t h = Read<uintptr_t>(ws + detail::o_myWeapons + 8);
        if (ws < 0x10000 || n <= 0 || n > 64 || h < 0x10000) return -1;
        for (int i = 0; i < n; ++i) {
            int d = GetWeaponDefIndex(GetEntityFromHandle(client, Read<uint32_t>(h + 4 * (uintptr_t)i)));
            if (SkinTable::IsKnifeDef(d)) return d;
        }
        return -1;
    }
    inline uintptr_t KnifeEntity(uintptr_t client, uintptr_t pawn) {
        if (!g_ready.load() || !pawn) return 0;
        uintptr_t ws = Read<uintptr_t>(pawn + WO::m_pWeaponServices);
        int n = Read<int>(ws + detail::o_myWeapons);
        uintptr_t h = Read<uintptr_t>(ws + detail::o_myWeapons + 8);
        if (ws < 0x10000 || n <= 0 || n > 64 || h < 0x10000) return 0;
        for (int i = 0; i < n; ++i) {
            uintptr_t w = GetEntityFromHandle(client, Read<uint32_t>(h + 4 * (uintptr_t)i));
            if (SkinTable::IsKnifeDef(GetWeaponDefIndex(w))) return w;
        }
        return 0;
    }
    inline int GloveDef(uintptr_t pawn) {
        return g_glovesOk.load() && pawn ? Read<uint16_t>(pawn + detail::o_gloves + detail::o_itemDef) : -1;
    }
    inline int GloveKitAttr(uintptr_t pawn) {
        float v = 0.f;
        if (!g_glovesOk.load() || !pawn || !detail::ReadAttr(pawn + detail::o_gloves, kAttrPaint, v)) return -1;
        return (int)v;
    }
}
