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
//     kit) on the weapon and its HUD (first person) copy, and the paint is rebuilt the way the
//     game's own "regenerate all weapon skins" does it (WEAPONSKINREFRESH_PATTERN):
//     RegenerateWeaponSkin(weapon + CCompositeMaterialOwner base, true) drops the weapon's
//     composite materials, then BuildWeaponComposite(weapon, &m_Item, false, flag, nullptr)
//     builds the new ones from the item view. Only on the first and last frame of a re-apply
//     window (a knife's new model may still be loading on the first one: the builder skips an
//     entity without a model). The HUD copy (C_CS2HudModelWeapon) is NOT an econ entity and is
//     never regenerated or built: the game copies the weapon's composite materials onto it in
//     its HUD model update (client+0x10D7622: compare, then CCompositeMaterialOwner copy).
//   * knife: item definition index, SetModel (world + HUD copy), m_nSubclassID (the game's
//     MurmurHash2 of the decimal def index, seed 0x31415926) + UpdateSubClass, then as a gun.
//   * gloves: C_CSPlayerPawn::m_EconGloves: definition index, quality, attributes, ID high,
//     m_bRestoreCustomMaterialAfterPrecache, initialized, then m_bNeedToReApplyGloves on the
//     pawn, once per re-apply window. The pawn's client think (glove manager, GLOVEMANAGER_PATTERN)
//     takes the flag, removes the old C_WorldModelGloves and spawns a new one from the item: it
//     needs m_bInitialized, an item definition whose +0x26B flag is clear, the definition's model
//     and a paint kit (attribute 6 read from m_AttributeList first) whose name is not "default":
//     composite "gloves/paints/<kit name>.vcompmat". It never reads item ID / account ID /
//     quality. C_CS2HudModelArms bonemerges a first-person copy once the world gloves' pending
//     composite count (+0xAC8) is <= 0. The catch (round 2 "gloves never visible"): on every think
//     where the pawn model's "first_or_third_person" bodygroup is on a *_default choice and no
//     re-apply is pending, the manager REMOVES the world gloves, and nothing on the client hides
//     the default gloves for a player whose real gloves are default. So the default-glove hide is
//     done here (the game's own SetGloveBodygroup(pawn, false), DEFAULTGLOVESSHOWN /
//     GLOVEBODYGROUP_PATTERN) when the request is made and every frame while our gloves are on;
//     world gloves that are still gone afterwards get a new request (a few, spaced out).
//     No kit: the gloves are left alone.
// Each is re-applied for a few frames after anything changed (setting, new weapon entity,
// the game resetting the item on a network update), not every frame. A settings change opens a
// window at once; "the item no longer reads what we set" opens one at most every kResetCool frames.
//
// Object types: every game call checks the object's MSVC RTTI (client.dll's own type info)
// first: RegenerateWeaponSkin / BuildWeaponComposite only on a C_EconEntity whose
// CCompositeMaterialOwner base sits where the game's code says (0x610), SetModel /
// UpdateSubClass only on a C_BaseModelEntity, SetMeshGroupMask only on a CSkeletonInstance
// scene node. A refused call counts in g_typeSkips (skins_type_skips), never in the faults.
// Every wrapper has its own fault record (FaultRec: count, first exception code, first faulting
// address as a client.dll offset, which object), logged once and exposed as metrics.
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
//   m_flValue at +0x34, and the attribute names "set item texture prefab / seed / wear" exist;
//   RegenerateWeaponSkin (client+0x14E90E0) works on CCompositeMaterialOwner (this+0x4A0 / +0x4B8
//   material lists, every game caller passes entity+0x610); C_CSWeaponBase, C_EconWearable,
//   C_CS2HudModelWeapon / Arms and C_WorldModelGloves all have that base at +0x610 (RTTI);
//   C_CS2HudModelWeapon derives C_BaseModelEntity but not C_EconEntity; SetMeshGroupMask
//   (client+0xABDBF0) writes CSkeletonInstance::m_modelState(+0x140).m_MeshGroupMask(+0x208);
//   UpdateSubClass is called by the game right after it writes m_nSubclassID, like here.
//   Gloves (client+0xC608A0 glove manager, +0x10D5A10 HUD arms, +0x789210 / +0x795F60 bodygroup
//   pair, +0x118EDE0 C_EconItemView::GetCustomPaintKitIndex, +0x113A5A0 composite path): what the
//   gloves bullet above says; bodygroup token 0x3C74EB85 = MurmurHash2("first_or_third_person");
//   C_CSPlayerPawn vfunc +0xAC8 (the manager's "hide after spawn" condition) returns false.
// Not verified: what writes the bodygroup back to *_default later (server / network update are
//   assumed: the every-frame hide covers it), C_CS2HudModelAddon as the first-person glove copy's
//   class (metric skins_glove_hud only), m_bRestoreCustomMaterialAfterPrecache's effect on gloves.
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
    inline std::atomic<long> g_builds{ 0 };      // paint rebuilds (regenerate + build) that ran without a fault
    inline std::atomic<long> g_typeSkips{ 0 };   // game calls refused because the object's RTTI type is wrong
    inline std::atomic<int>  g_sigOk{ 0 }, g_sigTotal{ 0 }, g_kitCount{ 0 };
    inline std::atomic<bool> g_ready{ false }, g_knifeOk{ false }, g_glovesOk{ false }, g_maskOk{ false }, g_econOk{ false };
    inline std::atomic<bool> g_buildOk{ false };  // WEAPONSKINREFRESH_PATTERN resolved and agreed with RegenerateWeaponSkin
    // settings text: re-parses, and frames it was skipped because it changed while being copied
    inline std::atomic<long> g_parses{ 0 }, g_parseWaits{ 0 };
    // gloves: bodygroup hides, re-requests because the world gloves were gone, requests the game took
    inline std::atomic<long> g_bodyHides{ 0 }, g_gloveRespawns{ 0 }, g_gloveConsumed{ 0 };
    inline std::atomic<bool> g_bodyOk{ false };   // DEFAULTGLOVESSHOWN / GLOVEBODYGROUP resolved, both called by the glove manager
    inline std::atomic<int>  g_defaultShown{ -1 };   // last DefaultGlovesShown(pawn) we read (1 / 0, -1 not read)
    inline std::atomic<int>  g_builtKit{ -1 };       // paint kit of the glove manager's last composite path (-1 none / unknown)

    // ---- per-wrapper fault records (tests/ScriptSkins.hpp: skins_fault_<site>[_code|_addr|_obj]) ----
    enum FaultSite { F_Regen, F_Build, F_Flag, F_SetModel, F_Subclass, F_Mask, F_Attr, F_Shown, F_Body, F_Count };
    enum FaultObj { O_None = 0, O_Weapon = 1, O_Hud = 2, O_Gloves = 3, O_Pawn = 4 };   // which object the faulting call got
    inline const char* const kFaultSite[F_Count] = { "regen", "build", "flag", "setmodel", "subclass", "mask", "attr", "shown", "body" };
    inline const char* const kFaultObj[5] = { "none", "world weapon", "HUD copy", "glove item", "pawn" };
    struct FaultRec {
        std::atomic<long> count{ 0 };
        std::atomic<uint32_t> code{ 0 };            // first exception code
        std::atomic<long long> addr{ -1 };          // first faulting address as a client.dll offset (-1: outside client.dll)
        std::atomic<unsigned long long> absAddr{ 0 };
        std::atomic<int> obj{ O_None };             // FaultObj of the first fault
        std::atomic<bool> logged{ false };
    };
    inline FaultRec g_fault[F_Count];

    namespace detail {
        // ---- schema offsets ----
        inline uintptr_t o_itemDef = 0, o_quality = 0, o_idHigh = 0, o_itemInit = 0, o_attrList = 0, o_attrVec = 0;
        inline uintptr_t o_attrDef = 0, o_attrVal = 0, o_attrInitVal = 0, g_attrSize = 0;
        inline uintptr_t o_fbKit = 0, o_fbSeed = 0, o_fbWear = 0, o_fbStat = 0, o_attrsInit = 0, o_xuidLo = 0, o_xuidHi = 0;
        inline uintptr_t o_ownerEnt = 0, o_subclass = 0, o_pEntity = 0, o_idFlags = 0;
        inline uintptr_t o_child = 0, o_sibling = 0, o_nodeOwner = 0;
        inline uintptr_t o_gloves = 0, o_reapplyGloves = 0, o_hudArms = 0, o_myWeapons = 0, o_restoreMat = 0;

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
            { "C_EconItemView",     "m_bRestoreCustomMaterialAfterPrecache", &o_restoreMat, 3 },
            { "C_BaseEntity",       "m_nSubclassID",            &o_subclass,  1 },
            { "C_CSPlayerPawn",     "m_EconGloves",             &o_gloves,    2 },
            { "C_CSPlayerPawn",     "m_bNeedToReApplyGloves",   &o_reapplyGloves, 2 },
        };

        // ---- game functions ----
        using tFrameStage = void(__fastcall*)(void* self, int stage);
        using tRegen      = void(__fastcall*)(void* compositeOwner, bool force);   // this = entity + o_compOwner
        using tBuild      = void(__fastcall*)(void* weapon, void* itemView, bool, bool, void*);
        using tItemFlag   = bool(__fastcall*)(void* itemView);
        using tSetModel   = void(__fastcall*)(void* entity, const char* model);
        using tSubclass   = void(__fastcall*)(void* entity);
        using tMeshMask   = void(__fastcall*)(void* sceneNode, uint64_t mask);
        using tSetAttr    = void(__fastcall*)(void* itemView, const char* name, float value);
        using tShown      = bool(__fastcall*)(void* pawn);                      // DefaultGlovesShown
        using tBodygroup  = void(__fastcall*)(void* pawn, bool showDefault);    // SetGloveBodygroup

        inline tFrameStage oFrameStage = nullptr;
        inline void*       g_target = nullptr;   // FrameStageNotify (Hooks::NoteHook: checked before unhooking)
        inline tRegen      fRegen = nullptr;
        inline tBuild      fBuild = nullptr;     // weapon composite (paint) builder
        inline tItemFlag   fItemFlag = nullptr;  // the bool the game passes as the builder's 4th argument
        inline uintptr_t   o_compOwner = 0;      // CCompositeMaterialOwner base in the entity (0x610), from the game's code
        inline uintptr_t   o_gloveMgr = 0;       // pawn offset of the glove manager (world gloves handle at +0)
        inline tShown      fShown = nullptr;
        inline tBodygroup  fBody = nullptr;
        // Glove manager layout (build 2000951 client+0xC608A0, offline): +0x00 world gloves handle,
        // +0x20 CUtlString composite path (CUtlString::Set right after the spawn), +0xB0 the pawn.
        // C_WorldModelGloves +0xAC8 (CCompositeMaterialOwner +0x4B8): the count the HUD arms wait to be
        // <= 0 before they spawn the first-person copy (C_CS2HudModelArms client+0x10D5CA3).
        constexpr uintptr_t kMgrPath = 0x20, kOwnerPending = 0x4B8;
        constexpr const char* kPawn = ".?AVC_CSPlayerPawn@@";
        constexpr const char* kHudAddon = ".?AVC_CS2HudModelAddon@@";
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
        // cool: frames before a "the game reset it" check may open another window (a setting change
        // always opens one at once)
        struct Slot { uintptr_t ent; int frames; int def; int kit; float wear; int seed; int cool; };
        constexpr int kResetCool = 32, kRespawnCool = 64, kMaxRespawns = 5;
        inline Slot g_slots[64] = {};
        inline uintptr_t g_lastPawn = 0;
        inline int  g_gloveFrames = 0, g_gloveDef = 0, g_gloveKit = -1, g_gloveSeed = 0, g_gloveCool = 0;
        inline int  g_respawnCool = 0, g_respawnsInRow = 0;
        inline bool g_flagPending = false;   // we set m_bNeedToReApplyGloves and the game has not taken it yet
        inline float g_gloveWear = -1.f;
        inline bool g_gloveNoKitLogged = false;
        inline char g_builtPath[160] = {};
        inline char g_modelPath[160] = {};
        inline char g_lastText[sizeof(Config::skin_weapons)] = {};
        inline SkinTable::Table g_table{};

        // ---- RTTI (client.dll's MSVC type info, read with the guarded Read) ----
        inline bool RttiNameIs(uintptr_t td, const char* name) {
            for (int i = 0; i < 96; ++i) {
                char c = Read<char>(td + 0x10 + i);
                if (c != name[i]) return false;
                if (!c) return true;
            }
            return false;
        }
        // Offset of base class `name` (a decorated type name, ".?AVC_EconEntity@@") inside the
        // complete object `obj`, or -1: not a client.dll class with RTTI, or not derived from it.
        inline intptr_t RttiBase(uintptr_t obj, const char* name) {
            if (obj < 0x10000) return -1;
            uintptr_t vt = Read<uintptr_t>(obj);
            if (!InClient(vt)) return -1;
            uintptr_t col = Read<uintptr_t>(vt - 8);
            if (!InClient(col) || Read<uint32_t>(col) != 1 || Read<uint32_t>(col + 4) != 0) return -1;   // x64 locator, complete object
            uintptr_t base = col - Read<uint32_t>(col + 0x14);
            if (base != g_client) return -1;
            uintptr_t chd = base + Read<uint32_t>(col + 0x10);
            uint32_t n = Read<uint32_t>(chd + 8);
            uintptr_t arr = base + Read<uint32_t>(chd + 0xC);
            if (!InClient(chd) || !InClient(arr) || n == 0 || n > 64) return -1;
            for (uint32_t i = 0; i < n; ++i) {
                uintptr_t bcd = base + Read<uint32_t>(arr + 4 * (uintptr_t)i);
                if (!InClient(bcd)) return -1;
                uintptr_t td = base + Read<uint32_t>(bcd);
                if (InClient(td) && RttiNameIs(td, name)) return (intptr_t)Read<int32_t>(bcd + 8);
            }
            return -1;
        }
        inline bool IsA(uintptr_t obj, const char* name) { return RttiBase(obj, name) >= 0; }
        constexpr const char* kEconEntity = ".?AVC_EconEntity@@";
        constexpr const char* kModelEntity = ".?AVC_BaseModelEntity@@";
        constexpr const char* kSkeleton = ".?AVCSkeletonInstance@@";
        constexpr const char* kCompOwner = ".?AVCCompositeMaterialOwner@@";
        constexpr const char* kWorldGloves = ".?AVC_WorldModelGloves@@";
        constexpr const char* kItemView = ".?AVC_EconItemView@@";
        inline bool TypeSkip() { g_typeSkips.fetch_add(1); return false; }

        // ---- SEH-guarded leaves (no C++ objects in these frames) ----
        // The filter records the first exception of each wrapper (code, address, object), then
        // the handler runs; NoteFault logs that first one once (outside the __try frame).
        inline int FaultFilter(EXCEPTION_POINTERS* ep, int site, int obj) {
            FaultRec& f = g_fault[site];
            g_faults.fetch_add(1);
            if (f.count.fetch_add(1) == 0) {
                uintptr_t a = ep && ep->ExceptionRecord ? reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress) : 0;
                f.code = ep && ep->ExceptionRecord ? (uint32_t)ep->ExceptionRecord->ExceptionCode : 0;
                f.absAddr = (unsigned long long)a;
                f.addr = InClient(a) ? (long long)(a - g_client) : -1;
                f.obj = obj;
            }
            return EXCEPTION_EXECUTE_HANDLER;
        }
        inline void NoteFault(int site) {
            FaultRec& f = g_fault[site];
            if (f.count.load() == 0 || f.logged.exchange(true)) return;
            int obj = f.obj.load();
            Log::Warn("[skins] %s faulted: exception 0x%08X at %s0x%llX on the %s (further faults only counted)",
                      kFaultSite[site], f.code.load(), f.addr.load() >= 0 ? "client+" : "",
                      f.addr.load() >= 0 ? (unsigned long long)f.addr.load() : f.absAddr.load(),
                      kFaultObj[obj >= 0 && obj < 5 ? obj : 0]);
        }

        inline bool CallRegen(uintptr_t owner, int obj) {
            __try { fRegen(reinterpret_cast<void*>(owner), true); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Regen, obj)) { return false; }
        }
        inline bool CallItemFlag(uintptr_t item, int obj, bool& out) {
            __try { out = fItemFlag(reinterpret_cast<void*>(item)); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Flag, obj)) { return false; }
        }
        inline bool CallBuild(uintptr_t ent, uintptr_t item, bool flag, int obj) {
            __try { fBuild(reinterpret_cast<void*>(ent), reinterpret_cast<void*>(item), false, flag, nullptr); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Build, obj)) { return false; }
        }
        inline bool CallSetModel(uintptr_t ent, const char* model, int obj) {
            __try { fSetModel(reinterpret_cast<void*>(ent), model); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_SetModel, obj)) { return false; }
        }
        inline bool CallSubclass(uintptr_t ent, int obj) {
            __try { fSubclass(reinterpret_cast<void*>(ent)); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Subclass, obj)) { return false; }
        }
        inline bool CallMeshMask(uintptr_t node, uint64_t mask, int obj) {
            __try { fMeshMask(reinterpret_cast<void*>(node), mask); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Mask, obj)) { return false; }
        }
        inline bool CallSetAttr(uintptr_t item, const char* name, float value, int obj) {
            __try { fSetAttr(reinterpret_cast<void*>(item), name, value); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Attr, obj)) { return false; }
        }
        inline bool CallShown(uintptr_t pawn, bool& out) {
            __try { out = fShown(reinterpret_cast<void*>(pawn)); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Shown, O_Pawn)) { return false; }
        }
        inline bool CallBody(uintptr_t pawn, bool showDefault) {
            __try { fBody(reinterpret_cast<void*>(pawn), showDefault); return true; }
            __except (FaultFilter(GetExceptionInformation(), F_Body, O_Pawn)) { return false; }
        }

        // ---- typed wrappers: check the object first, call, log the first fault ----
        // Drop the econ entity's composite materials and build them again from `item` (the
        // game's sequence, WEAPONSKINREFRESH_PATTERN). Only on a C_EconEntity whose
        // CCompositeMaterialOwner base is where the game's code puts it.
        inline bool SafeRebuildPaint(uintptr_t ent, uintptr_t item, int obj) {
            if (!g_buildOk.load() || !fRegen || !fBuild || !fItemFlag || ent < 0x10000) return false;
            if (!IsA(ent, kEconEntity) || RttiBase(ent, kCompOwner) != (intptr_t)o_compOwner || RttiBase(item, kItemView) != 0)
                return TypeSkip();
            if (!CallRegen(ent + o_compOwner, obj)) { NoteFault(F_Regen); return false; }
            bool flag = false;
            if (!CallItemFlag(item, obj, flag)) { NoteFault(F_Flag); return false; }
            if (!CallBuild(ent, item, flag, obj)) { NoteFault(F_Build); return false; }
            g_builds.fetch_add(1);
            return true;
        }
        inline bool SafeSetModel(uintptr_t ent, const char* model, int obj) {
            if (!fSetModel || ent < 0x10000) return false;
            if (!IsA(ent, kModelEntity)) return TypeSkip();
            if (!CallSetModel(ent, model, obj)) { NoteFault(F_SetModel); return false; }
            return true;
        }
        inline bool SafeSubclass(uintptr_t ent, int obj) {
            if (!fSubclass || ent < 0x10000) return false;
            if (!IsA(ent, kModelEntity)) return TypeSkip();
            if (!CallSubclass(ent, obj)) { NoteFault(F_Subclass); return false; }
            return true;
        }
        inline bool SafeMeshMask(uintptr_t node, uint64_t mask, int obj) {
            if (!fMeshMask || node < 0x10000) return false;
            if (RttiBase(node, kSkeleton) != 0) return TypeSkip();   // the function writes CSkeletonInstance::m_modelState
            if (!CallMeshMask(node, mask, obj)) { NoteFault(F_Mask); return false; }
            return true;
        }
        inline bool SafeSetAttr(uintptr_t item, const char* name, float value, int obj) {
            if (!fSetAttr || item < 0x10000) return false;
            if (RttiBase(item, kItemView) != 0) return TypeSkip();
            if (!CallSetAttr(item, name, value, obj)) { NoteFault(F_Attr); return false; }
            return true;
        }
        // Keep the pawn model's own (default) gloves hidden while ours are on: the glove manager
        // removes its C_WorldModelGloves on every think where they show and no re-apply is pending,
        // and nothing on the client hides them for a player whose real gloves are default (the
        // server keeps the *_default choice). Only switches when a *_default choice is on (the game's
        // own check), so calling it every frame changes nothing once hidden.
        inline void HideDefaultGloves(uintptr_t pawn) {
            if (!g_bodyOk.load() || pawn < 0x10000) return;
            if (RttiBase(pawn, kPawn) != 0) { TypeSkip(); return; }
            bool shown = false;
            if (!CallShown(pawn, shown)) { NoteFault(F_Shown); return; }
            g_defaultShown = shown ? 1 : 0;
            if (!shown) return;
            if (!CallBody(pawn, false)) { NoteFault(F_Body); return; }
            g_bodyHides.fetch_add(1);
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
        inline void SetPaintAttrs(uintptr_t item, int kit, float wear, int seed, int obj) {
            float cur = 0.f;
            if (kit <= 0) {
                if (ReadAttr(item, kAttrPaint, cur) && cur != 0.f) SafeSetAttr(item, "set item texture prefab", 0.f, obj);
                return;
            }
            bool ok = SafeSetAttr(item, "set item texture prefab", (float)kit, obj) &&
                      SafeSetAttr(item, "set item texture seed", (float)seed, obj) &&
                      SafeSetAttr(item, "set item texture wear", wear, obj);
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

        inline void MeshMask(uintptr_t ent, int kit, int obj) {
            if (!g_maskOk.load() || !g_econOk.load() || kit <= 0) return;
            const Kit* k = FindKit(kit);
            if (!k) return;
            SafeMeshMask(Read<uintptr_t>(ent + EO::m_pGameSceneNode), k->legacy ? 2 : 1, obj);
        }

        // Everything a gun / knife needs: attributes, item fields, fallback fields, and (rebuild:
        // first / last frame of the re-apply window) the paint rebuilt on the weapon. The HUD copy
        // only gets the mesh mask: the game copies the weapon's composite materials onto it.
        inline void ApplyPaint(uintptr_t pawn, uintptr_t weapon, uintptr_t item, int kit, float wear, int seed, bool rebuild) {
            SetPaintAttrs(item, kit, wear, seed, O_Weapon);
            Write<uint32_t>(item + o_idHigh, 0xFFFFFFFFu);
            Write<bool>(item + o_itemInit, true);
            Write<int32_t>(weapon + o_fbKit, kit);
            Write<float>(weapon + o_fbWear, wear);
            Write<int32_t>(weapon + o_fbSeed, seed);
            Write<int32_t>(weapon + o_fbStat, -1);   // StatTrak off
            Write<bool>(weapon + o_attrsInit, true);
            Write<uint32_t>(weapon + o_xuidLo, 0);
            Write<uint32_t>(weapon + o_xuidHi, 0);
            MeshMask(weapon, kit, O_Weapon);
            if (uintptr_t hud = HudWeapon(pawn, weapon)) MeshMask(hud, kit, O_Hud);
            if (rebuild) SafeRebuildPaint(weapon, item, O_Weapon);
        }

        inline void ApplyKnifeModel(uintptr_t pawn, uintptr_t weapon, uintptr_t item, const SkinTable::Knife& k) {
            Write<uint16_t>(item + o_itemDef, (uint16_t)k.def);
            Write<int32_t>(item + o_quality, 3);
            snprintf(g_modelPath, sizeof(g_modelPath), "weapons/models/knife/%s/weapon_%s.vmdl", k.dir, k.dir);
            SafeSetModel(weapon, g_modelPath, O_Weapon);
            if (uintptr_t hud = HudWeapon(pawn, weapon)) SafeSetModel(hud, g_modelPath, O_Hud);
            char dec[16]; int len = snprintf(dec, sizeof(dec), "%d", k.def);
            Write<uint32_t>(weapon + o_subclass, Murmur2(dec, len, 0x31415926u));
            SafeSubclass(weapon, O_Weapon);
        }

        inline Slot& SlotFor(uintptr_t ent) {
            Slot* freeSlot = nullptr;
            for (Slot& s : g_slots) {
                if (s.ent == ent) return s;
                if (!s.ent && !freeSlot) freeSlot = &s;
            }
            if (!freeSlot) { memset(g_slots, 0, sizeof(g_slots)); freeSlot = &g_slots[0]; }   // full: start over
            *freeSlot = Slot{ ent, 0, -1, -1, -1.f, -1, 0 };
            return *freeSlot;
        }

        // Re-parse the per-gun text when it changed. No lock: the menu holds ConfigIO::g_cfgLock
        // exclusively for its whole draw, so a TryAcquire here could miss every frame while the menu
        // is open (the round-2 "kit change while alive never applies" bug; assumed cause, not
        // measured). A copy taken while a write is in progress differs from the text right after it,
        // so it is not used: the next frame tries again. Every slot's "what we applied" is
        // forgotten, so each gun gets a new re-apply window at once.
        inline void ReadSettings() {
            constexpr size_t n = sizeof(g_lastText);
            if (!memcmp(g_lastText, g_cfg.skin_weapons, n)) return;
            char copy[n];
            memcpy(copy, g_cfg.skin_weapons, n);
            if (memcmp(copy, g_cfg.skin_weapons, n)) { g_parseWaits.fetch_add(1); return; }
            memcpy(g_lastText, copy, n);
            char text[n];
            memcpy(text, copy, n);
            text[n - 1] = 0;
            SkinTable::Parse(text, g_table);
            for (Slot& s : g_slots) s.kit = -1;
            g_parses.fetch_add(1);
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
                // changed: the settings differ from what this slot last applied (a new window at once);
                // reset: the item no longer reads what we set (the game reset it): a new window, at
                // most every kResetCool frames so an item that won't take it is not rebuilt every frame
                bool changed = s.def != wantDef || s.kit != kit || s.wear != wear || s.seed != seed;
                float got = -1.f;
                bool reset = def != wantDef || Read<int32_t>(w + o_fbKit) != kit || Read<uint32_t>(item + o_idHigh) != 0xFFFFFFFFu ||
                             !ReadAttr(item, kAttrPaint, got) || got != (float)kit;
                if (s.cool > 0) --s.cool;
                if (changed) s.frames = kReapplyFrames;
                else if (reset && s.frames <= 0 && s.cool <= 0) { s.frames = kReapplyFrames; s.cool = kResetCool; }
                if (s.frames <= 0) continue;
                bool first = s.frames == kReapplyFrames;
                --s.frames;
                bool rebuild = first || s.frames == 0;   // a knife's new model may still be loading on the first frame
                s.def = wantDef; s.kit = kit; s.wear = wear; s.seed = seed;
                if (isKnife) { ApplyKnifeModel(pawn, w, item, *knife); g_knifeApplies.fetch_add(1); }
                ApplyPaint(pawn, w, item, kit, wear, seed, rebuild);
                g_applies.fetch_add(1);
            }
        }

        // The world gloves entity of the pawn's glove manager, 0 if none (or the manager offset is unknown).
        inline uintptr_t WorldGlovesEnt(uintptr_t pawn) {
            if (!o_gloveMgr || pawn < 0x10000) return 0;
            uintptr_t e = GetEntityFromHandle(g_client, Read<uint32_t>(pawn + o_gloveMgr));
            return IsA(e, kWorldGloves) ? e : 0;
        }
        // Paint kit of the manager's last composite path ("gloves/paints/<kit name>.vcompmat", or a
        // kit's own path), -1 if none / no kit of that name. Logged once per new path.
        inline void TrackBuiltPath(uintptr_t pawn) {
            if (!o_gloveMgr) return;
            uintptr_t s = Read<uintptr_t>(pawn + o_gloveMgr + kMgrPath);
            char buf[sizeof(g_builtPath)] = {};
            if (s >= 0x10000)
                for (size_t i = 0; i + 1 < sizeof(buf); ++i) { buf[i] = Read<char>(s + i); if (!buf[i]) break; }
            if (!strcmp(buf, g_builtPath)) return;
            memcpy(g_builtPath, buf, sizeof(buf));
            int id = -1;
            const char* slash = strrchr(buf, '/');
            const char* name = slash ? slash + 1 : buf;
            const char* dot = strstr(name, ".vcompmat");
            size_t len = dot ? (size_t)(dot - name) : strlen(name);
            if (len) for (const Kit& k : g_kits) if (k.name.size() == len && !k.name.compare(0, len, name)) { id = k.id; break; }
            g_builtKit = id;
            Log::Info("[skins] world gloves composite: \"%s\" (paint kit %d)", buf, id);
        }

        // Asks the pawn's think to rebuild its world gloves from m_EconGloves (it consumes the flag).
        inline void RequestGloves(uintptr_t pawn) {
            HideDefaultGloves(pawn);   // before the think that spawns them: it removes them while defaults show
            Write<bool>(pawn + o_reapplyGloves, true);
            g_flagPending = true;
            g_respawnCool = kRespawnCool;
        }

        inline void RunGloves(uintptr_t pawn, bool pawnChanged) {
            const SkinTable::Glove* g = g_glovesOk.load() ? SkinTable::FindGlove(g_cfg.skin_glove) : nullptr;
            if (!g) return;
            uintptr_t item = pawn + o_gloves;
            // the game took our request (its think clears the flag before it rebuilds the gloves)
            if (g_flagPending && !Read<bool>(pawn + o_reapplyGloves)) { g_flagPending = false; g_gloveConsumed.fetch_add(1); }
            TrackBuiltPath(pawn);
            int kit = g_cfg.skin_glove_kit, seed = g_cfg.skin_glove_seed; float wear = g_cfg.skin_glove_wear;
            bool changed = g_gloveDef != g->def || g_gloveKit != kit || g_gloveWear != wear || g_gloveSeed != seed;
            float got = -1.f;
            bool reset = Read<uint16_t>(item + o_itemDef) != g->def || !Read<bool>(item + o_itemInit) ||
                         (kit > 0 && (!ReadAttr(item, kAttrPaint, got) || got != (float)kit));
            if (g_gloveCool > 0) --g_gloveCool;
            if (changed || pawnChanged) { g_gloveFrames = kGloveFrames; g_respawnsInRow = 0; }
            else if (reset && g_gloveFrames <= 0 && g_gloveCool <= 0) { g_gloveFrames = kGloveFrames; g_gloveCool = kResetCool; }
            if (kit <= 0) {
                // the game only builds gloves with a paint kit ("gloves/paints/<kit>.vcompmat"):
                // without one it shows the default gloves, so leave the item alone
                if (g_gloveFrames > 0 && !g_gloveNoKitLogged) { g_gloveNoKitLogged = true; Log::Warn("[skins] gloves need a glove paint kit: default gloves kept"); }
                g_gloveFrames = 0;
                g_gloveDef = g->def; g_gloveKit = kit; g_gloveWear = wear; g_gloveSeed = seed;
                return;
            }
            if (g_gloveFrames > 0) {
                bool first = g_gloveFrames == kGloveFrames;
                --g_gloveFrames;
                g_gloveDef = g->def; g_gloveKit = kit; g_gloveWear = wear; g_gloveSeed = seed;
                Write<uint16_t>(item + o_itemDef, (uint16_t)g->def);
                Write<int32_t>(item + o_quality, 3);
                SetPaintAttrs(item, kit, wear, seed, O_Gloves);
                Write<uint32_t>(item + o_idHigh, 0xFFFFFFFFu);
                if (o_restoreMat) Write<bool>(item + o_restoreMat, true);
                Write<bool>(item + o_itemInit, true);
                // once per window: every set makes the pawn's think destroy and respawn its
                // C_WorldModelGloves (composite "gloves/paints/<kit>.vcompmat" from the item's paint
                // kit attribute), and the HUD arms wait for the new one's composite material
                if (first) RequestGloves(pawn);
                g_gloveApplies.fetch_add(1);
            }
            HideDefaultGloves(pawn);
            // The world gloves are gone while ours are wanted and no request is pending (a think
            // removed them before the hide took, or the game dropped them): ask again, a few times.
            if (g_respawnCool > 0) --g_respawnCool;
            if (!o_gloveMgr || g_gloveFrames > 0 || g_flagPending) return;
            if (WorldGlovesEnt(pawn)) { g_respawnsInRow = 0; return; }
            if (g_respawnCool <= 0 && g_respawnsInRow < kMaxRespawns) {
                ++g_respawnsInRow;
                g_gloveRespawns.fetch_add(1);
                RequestGloves(pawn);
            }
        }

        inline void Run() {
            g_runs.fetch_add(1);
            TryEcon();
            if (!g_cfg.skins_enabled) return;
            ReadSettings();
            uintptr_t pawn = GetLocalPawn(g_client);
            if (!IsClientObject(pawn) || !IsAlive(pawn) || !SafeToModify(pawn)) return;
            bool pawnChanged = pawn != g_lastPawn;
            if (pawnChanged) { g_lastPawn = pawn; memset(g_slots, 0, sizeof(g_slots)); g_flagPending = false; g_respawnCool = 0; }
            RunWeapons(pawn);
            RunGloves(pawn, pawnChanged);
        }

        inline void __fastcall hkFrameStageNotify(void* self, int stage) {
            InFlight::Guard inflight(InFlight::FrameStage);   // R7: unload waits for this hook to return
            oFrameStage(self, stage);
            if (InFlight::g_unloading.load()) return;   // ejecting: pass straight through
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
        // the game's skin refresh: CCompositeMaterialOwner offset, RegenerateWeaponSkin (must be
        // the one matched above), the item-view flag and the composite builder (patterns.hpp)
        fBuild = nullptr; fItemFlag = nullptr; o_compOwner = 0; g_buildOk = false;
        if (uintptr_t r = Unique("weapon skin refresh", WEAPONSKINREFRESH_PATTERN)) {
            uint32_t owner = Read<uint32_t>(r + 16);
            uintptr_t regen = r + 30 + (intptr_t)Read<int32_t>(r + 26);
            uintptr_t flag  = r + 39 + (intptr_t)Read<int32_t>(r + 35);
            uintptr_t build = r + 63 + (intptr_t)Read<int32_t>(r + 59);
            uint8_t itemA = Read<uint8_t>(r + 33), itemB = Read<uint8_t>(r + 54);
            if (owner >= 0x100 && owner < 0x2000 && regen == reinterpret_cast<uintptr_t>(fRegen) && InClient(flag) &&
                InClient(build) && itemA == itemB && itemA == (uint8_t)WO::m_Item) {
                o_compOwner = owner;
                fItemFlag = reinterpret_cast<tItemFlag>(flag);
                fBuild = reinterpret_cast<tBuild>(build);
                g_buildOk = true;
            } else {
                Log::Error("[skins] weapon skin refresh: owner 0x%X, calls client+0x%llX (RegenerateWeaponSkin client+0x%llX), item +0x%X/+0x%X (m_Item 0x%llX)",
                           owner, (unsigned long long)(regen - g_client),
                           (unsigned long long)(reinterpret_cast<uintptr_t>(fRegen) - g_client), itemA, itemB,
                           (unsigned long long)WO::m_Item);
            }
        }
        o_gloveMgr = 0;
        uintptr_t mgrFn = 0;
        if (uintptr_t r = Unique("glove manager", GLOVEMANAGER_PATTERN)) {
            uint32_t off = Read<uint32_t>(r + 3);
            if (off > 0x100 && off < 0x8000) o_gloveMgr = off;
            mgrFn = r + 12 + (intptr_t)Read<int32_t>(r + 8);
            if (!InClient(mgrFn)) mgrFn = 0;
        }
        // the pawn glove bodygroup pair: each must be a direct call target inside the glove manager
        fShown = nullptr; fBody = nullptr; g_bodyOk = false;
        uintptr_t shown = Unique("DefaultGlovesShown", DEFAULTGLOVESSHOWN_PATTERN);
        uintptr_t body = Unique("SetGloveBodygroup", GLOVEBODYGROUP_PATTERN);
        if (shown && body && mgrFn) {
            bool callsShown = false, callsBody = false;
            for (uintptr_t p = mgrFn; p < mgrFn + 0x1000 && !(callsShown && callsBody); ++p) {
                if (Read<uint8_t>(p) != 0xE8) continue;
                uintptr_t t = p + 5 + (intptr_t)Read<int32_t>(p + 1);
                callsShown |= t == shown;
                callsBody |= t == body;
            }
            if (callsShown && callsBody) {
                fShown = reinterpret_cast<tShown>(shown);
                fBody = reinterpret_cast<tBodygroup>(body);
                g_bodyOk = true;
            } else Log::Warn("[skins] glove manager client+0x%llX does not call the bodygroup pair (%d/%d): default-glove hide off",
                             (unsigned long long)(mgrFn - g_client), callsShown ? 1 : 0, callsBody ? 1 : 0);
        }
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

        if (!fsn || !fRegen || !g_buildOk.load()) {
            Log::Error("[skins] FrameStageNotify / RegenerateWeaponSkin / weapon skin refresh missing: skins off");
            all = false;
        }
        if (!all) { g_ready = false; return false; }

        g_knifeOk  = knifeFields && fSetModel && fSubclass;
        g_glovesOk = gloveFields;
        g_maskOk   = fMeshMask != nullptr;
        if (!g_knifeOk)  Log::Warn("[skins] knife changer off (SetModel / UpdateSubClass / m_nSubclassID missing)");
        if (!g_glovesOk) Log::Warn("[skins] glove changer off (m_EconGloves / m_bNeedToReApplyGloves missing)");
        else if (!g_bodyOk) Log::Warn("[skins] default-glove hide off: the game removes custom gloves while the default ones show");
        if (!o_hudArms || !o_child || !o_sibling || !o_nodeOwner) Log::Warn("[skins] HUD weapon lookup off: first-person model may keep the old skin");

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(fsn), reinterpret_cast<void*>(&hkFrameStageNotify),
                                     reinterpret_cast<void**>(&oFrameStage));
        if (st != MH_OK) { Log::Error("[skins] MH_CreateHook(FrameStageNotify): %s: skins off", MH_StatusToString(st)); return false; }
        g_target = reinterpret_cast<void*>(fsn);
        g_ready = true;
        Log::Ok("[skins] ready: FrameStageNotify=client+0x%llX knife=%s gloves=%s meshmask=%s attr size=0x%llX composite owner +0x%llX build client+0x%llX",
                (unsigned long long)(fsn - g_client), g_knifeOk.load() ? "on" : "off", g_glovesOk.load() ? "on" : "off",
                g_maskOk.load() ? "on" : "off", (unsigned long long)g_attrSize, (unsigned long long)o_compOwner,
                (unsigned long long)(reinterpret_cast<uintptr_t>(fBuild) - g_client));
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
    // m_bNeedToReApplyGloves right now (1 = set, not yet taken by the game), -1 unknown
    inline int GloveReapplyPending(uintptr_t pawn) {
        return g_glovesOk.load() && pawn ? (Read<bool>(pawn + detail::o_reapplyGloves) ? 1 : 0) : -1;
    }
    // 1 = the pawn's world gloves entity (C_WorldModelGloves, what the HUD arms copy) exists,
    // 0 = none, -1 = unknown (glove manager offset not found)
    inline int WorldGloves(uintptr_t client, uintptr_t pawn) {
        (void)client;
        if (!g_ready.load() || !pawn || !detail::o_gloveMgr) return -1;
        return detail::WorldGlovesEnt(pawn) ? 1 : 0;
    }
    inline int GloveKitAttr(uintptr_t pawn) {
        float v = 0.f;
        if (!g_glovesOk.load() || !pawn || !detail::ReadAttr(pawn + detail::o_gloves, kAttrPaint, v)) return -1;
        return (int)v;
    }
    // The count the HUD arms wait to reach <= 0 (pending composite materials) on the world gloves,
    // -1 no world gloves / unknown
    inline int WorldGlovesPending(uintptr_t pawn) {
        if (!g_ready.load() || !detail::o_compOwner) return -1;
        uintptr_t e = detail::WorldGlovesEnt(pawn);
        return e ? Read<int32_t>(e + detail::o_compOwner + detail::kOwnerPending) : -1;
    }
    // HUD arms scene-node children: all of them (all = true) or only C_CS2HudModelAddon ones (the
    // first-person glove copy is assumed to be one: not verified), -1 no arms / lookup off
    inline int HudArmsChildren(uintptr_t client, uintptr_t pawn, bool all) {
        using namespace detail;
        if (!g_ready.load() || !pawn || !o_hudArms || !o_child || !o_sibling || !o_nodeOwner) return -1;
        uintptr_t arms = GetEntityFromHandle(client, Read<uint32_t>(pawn + o_hudArms));
        if (!IsClientObject(arms)) return -1;
        uintptr_t node = Read<uintptr_t>(arms + EO::m_pGameSceneNode);
        if (node < 0x10000) return -1;
        int n = 0;
        uintptr_t c = Read<uintptr_t>(node + o_child);
        for (int i = 0; i < 32 && c >= 0x10000; ++i, c = Read<uintptr_t>(c + o_sibling)) {
            uintptr_t owner = Read<uintptr_t>(c + o_nodeOwner);
            if (!IsClientObject(owner)) continue;
            if (all || IsA(owner, kHudAddon)) ++n;
        }
        return n;
    }
    // Paint kit the settings text wants for gun `def` (-1 none): what the last parse produced
    inline int WantKit(int def) {
        int slot = SkinTable::WeaponSlot(def);
        return slot >= 0 && detail::g_table.e[slot].kit > 0 ? detail::g_table.e[slot].kit : -1;
    }
}
