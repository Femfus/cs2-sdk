#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <imgui.h>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "../math/W2S.hpp"
#include "../render/Draw.hpp"
#include "../offsets/offsets.hpp"
#include "../interfaces/Schema.hpp"
#include "../engine/Trace.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/UserCmd.hpp"
#include "EntityList.hpp"
#include "Movement.hpp"
#include "Ragebot.hpp"
#include "GrenadeSim.hpp"
#include "SoundEsp.hpp"

// World tab: item ESP (dropped weapons, grenades on the ground and in flight, the bomb with
// its timers), the held grenade's predicted path and the paths of thrown grenades. The sound
// rings are features/SoundEsp.hpp; the flight model features/GrenadeSim.hpp.
//
// How entities are found: one walk of the entity list per game tick (the same chunked
// CEntityIdentity array as features/EntityList.hpp: list+0x10 -> 512 identities of 0x70
// bytes a chunk). Each identity carries the entity's designer name (CEntityIdentity::
// m_designerName, schema-resolved, else +0x20): "weapon_ak47", "weapon_c4", "planted_c4",
// "hegrenade_projectile", ... Names are interned strings, so the class of a name pointer is
// cached (cleared every 15 s). The offset is verified on the first tick in a map: the local
// controller's identity must read "cs_player_controller", else item ESP and grenade
// tracking stay off (one log line). A weapon is on the ground when C_BaseEntity::
// m_hOwnerEntity resolves to no entity; its name comes from the item definition index (the
// designer name is shared, e.g. the M4A1-S is "weapon_m4a1_silencer" but the USP-S is
// "weapon_hkp2000"), the ammo from m_iClip1 / m_pReserveAmmo. The planted bomb's timers are
// C_PlantedC4::m_flC4Blow / m_flDefuseCountDown minus the local controller's tick base / 64.
//
// Threads: Tick runs on the game thread (CreateMove, once per tick): the walk, the grenade
// prediction (engine traces must run there) and the trail history. It publishes one Snapshot
// under an SRW lock with a version; Draw (render thread, inside the ImGui frame) copies it
// only when the version changed and draws from its copy, reading no game memory.
namespace World {

    // ---- fields (Resolve; 0 = not in this build: that part fails closed) ----
    namespace F {
        inline uintptr_t designer      = 0x20;  // CEntityIdentity::m_designerName (const char*)
        inline uintptr_t owner         = 0;     // C_BaseEntity::m_hOwnerEntity (handle)
        inline uintptr_t reserve       = 0;     // C_BasePlayerWeapon::m_pReserveAmmo (int32[2])
        inline uintptr_t c4Blow        = 0;     // C_PlantedC4::m_flC4Blow (GameTime_t, seconds)
        inline uintptr_t c4Ticking     = 0;     // C_PlantedC4::m_bBombTicking
        inline uintptr_t c4Defusing    = 0;     // C_PlantedC4::m_bBeingDefused
        inline uintptr_t c4DefuseAt    = 0;     // C_PlantedC4::m_flDefuseCountDown
        inline uintptr_t c4Defused     = 0;     // C_PlantedC4::m_bBombDefused
        inline uintptr_t c4Length      = 0;     // C_PlantedC4::m_flTimerLength
        inline uintptr_t thrower       = 0;     // C_BaseGrenade::m_hThrower
        inline uintptr_t initPos       = 0;     // C_BaseCSGrenadeProjectile::m_vInitialPosition
        inline uintptr_t initVel       = 0;     // C_BaseCSGrenadeProjectile::m_vInitialVelocity
        inline uintptr_t explodeTick   = 0;     // C_BaseCSGrenadeProjectile::m_nExplodeEffectTickBegin
        inline uintptr_t explodeOrigin = 0;     // C_BaseCSGrenadeProjectile::m_vecExplodeEffectOrigin
        inline uintptr_t smokeDid      = 0;     // C_SmokeGrenadeProjectile::m_bDidSmokeEffect
        inline uintptr_t smokePos      = 0;     // C_SmokeGrenadeProjectile::m_vSmokeDetonationPos
        inline uintptr_t pinPulled     = 0;     // C_BaseCSGrenade::m_bPinPulled
        inline uintptr_t throwStrength = 0;     // C_BaseCSGrenade::m_flThrowStrength
    }

    enum Cat : uint8_t { CWeapon, CNade, CBomb, CProjectile, CatCount };
    enum Kind : uint8_t { KNone, KWeapon, KNadeItem, KC4, KPlanted, KProjectile };

    constexpr int kMaxItems = 128;
    constexpr int kTracks   = 16;
    constexpr int kTrail    = 128;    // points per thrown-grenade trail (halved in resolution when full)
    constexpr int kChunks   = 32;     // identity chunks walked: indices < 16384 (networked entities)
    constexpr uint32_t kIdentityStride = 0x70;   // as GetIdentity (features/EntityList.hpp)
    constexpr ULONGLONG kTrailFadeMs = 1500;     // a trail stays this long after its grenade is gone

    struct Item {
        Vector3  pos{};
        Vector3  mins{}, maxs{};      // entity-local bounds for the box (zero: a default cube)
        float    dist = 0.f;          // from the local eye
        uint32_t handle = 0;
        uint8_t  cat = 0;
        int8_t   type = -1;           // GrenadeSim::Type for grenades on the ground / in flight
        int16_t  clip = -1, reserve = -1;
        float    timer = -1.f;        // planted bomb: seconds left (-1 unknown)
        float    length = 0.f;        // planted bomb: the full timer (bar)
        float    defuse = -1.f;       // planted bomb: seconds of the defuse left (-1 not defusing)
        uint8_t  state = 0;           // planted bomb: 0 ticking, 1 defused, 2 not ticking (blown)
        char     key[24] = {};        // short name for tests: "deagle", "c4", "planted_c4", "hegrenade_projectile"
        char     label[24] = {};      // what is drawn: "Desert Eagle", "C4", "HE"
    };

    struct Track {
        uint32_t  handle = 0;         // 0 = free
        int       type = -1;
        int       n = 0, stride = 1, sub = 0;
        bool      alive = false;
        ULONGLONG deadMs = 0;
        Vector3   pts[kTrail];
    };

    struct Snapshot {
        uint32_t version = 0;
        int      nItems = 0;
        Item     items[kMaxItems];
        bool     predValid = false;
        GrenadeSim::Path pred;
        Track    tracks[kTracks];
    };

    // ---- test / debug counters (read by tests/Script.hpp on the game thread, drawn counts atomics) ----
    inline std::atomic<int>  g_scanOk{ 0 };       // 1 designer names verified, -1 failed (item ESP off), 0 not yet
    inline std::atomic<int>  g_drawnItems{ 0 };   // items drawn in the last frame
    inline std::atomic<long> g_predDrawn{ 0 };    // frames with the predicted path drawn
    inline std::atomic<long> g_trailsDrawn{ 0 };  // trail polylines drawn (one per trail per frame)
    inline long              g_predTicks = 0;     // ticks with a held-grenade prediction (game thread)
    inline long              g_scanUs = 0;        // last walk's cost in us (debug)

    // The last throw of the local player, matched to the prediction made while the pin was
    // pulled (tests: predicted landing vs the real projectile's rest / detonation point).
    struct ThrowRec {
        bool     active = false, done = false;
        uint32_t handle = 0;
        int      type = -1, samples = 0, still = 0, startTick = 0;
        GrenadeSim::Path pred;
        Vector3  last{}, final{}, first{};
        Vector3  initPos{}, initVel{};
        bool     haveInit = false;
        float    pathErrMax = 0.f;
        const char* how = "";         // what ended it: "rest", "explode", "smoke", "gone"
    };
    inline ThrowRec g_throw;          // game thread only
    inline long     g_throws = 0;     // throws matched since injection

    namespace detail {
        inline SRWLOCK  g_lock = SRWLOCK_INIT;
        inline Snapshot g_shared;     // written by Tick under g_lock
        inline Snapshot g_build;      // game thread's working copy
        inline Snapshot g_draw;       // render thread's copy
        inline uint32_t g_drawVersion = 0;
        inline bool     g_cleared = true;

        // ---- grenade prediction state (game thread) ----
        inline GrenadeSim::Path g_pred;
        inline bool     g_predValid = false;
        inline int      g_predTick = -1000;
        inline Vector3  g_predIn[3] = {};   // eye, view, velocity of the last simulation
        inline float    g_predStrength = -1.f;
        inline int      g_predType = -1;
        inline uintptr_t g_predPawn = 0;

        // ---- designer name -> kind cache ----
        struct NameSlot { uintptr_t ptr; uint8_t kind; int8_t type; char key[24]; };
        constexpr int kNameSlots = 512;
        inline NameSlot  g_names[kNameSlots] = {};
        inline ULONGLONG g_namesAt = 0;

        struct RawEnt { uintptr_t ent; uintptr_t name; uint32_t handle; };
        inline RawEnt g_raw[1024];

        // SEH: one chunk of identities -> the used ones (entity, name pointer, handle). POD only.
        inline int ScanChunk(uintptr_t chunk, uint32_t nameOff, RawEnt* out, int room) {
            int n = 0;
            __try {
                for (int i = 0; i < 512 && n < room; ++i) {
                    uintptr_t id = chunk + (uintptr_t)i * kIdentityStride;
                    uintptr_t ent = *reinterpret_cast<uintptr_t*>(id);
                    if (ent < 0x10000) continue;
                    out[n].ent = ent;
                    out[n].handle = *reinterpret_cast<uint32_t*>(id + 0x10);
                    out[n].name = *reinterpret_cast<uintptr_t*>(id + nameOff);
                    ++n;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
            return n;
        }

        // SEH: copy a C string (max n-1 chars). False if unreadable.
        inline bool SafeStr(uintptr_t p, char* out, int n) {
            out[0] = 0;
            if (p < 0x10000) return false;
            __try {
                const char* s = reinterpret_cast<const char*>(p);
                int i = 0;
                for (; i < n - 1 && s[i]; ++i) out[i] = s[i];
                out[i] = 0;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
        }

        inline bool Starts(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }

        // designer name -> kind (+ grenade type)
        inline uint8_t Classify(const char* s, int8_t& type) {
            type = -1;
            struct N { const char* name; int8_t type; };
            static const N kNadeItems[] = {
                { "weapon_hegrenade", GrenadeSim::HE }, { "weapon_flashbang", GrenadeSim::Flash },
                { "weapon_smokegrenade", GrenadeSim::Smoke }, { "weapon_molotov", GrenadeSim::Molotov },
                { "weapon_incgrenade", GrenadeSim::Molotov }, { "weapon_decoy", GrenadeSim::Decoy },
            };
            static const N kProj[] = {
                { "hegrenade_projectile", GrenadeSim::HE }, { "flashbang_projectile", GrenadeSim::Flash },
                { "smokegrenade_projectile", GrenadeSim::Smoke }, { "molotov_projectile", GrenadeSim::Molotov },
                { "decoy_projectile", GrenadeSim::Decoy },
            };
            if (!strcmp(s, "weapon_c4")) return KC4;
            if (!strcmp(s, "planted_c4")) return KPlanted;
            for (auto& k : kProj) if (!strcmp(s, k.name)) { type = k.type; return KProjectile; }
            for (auto& k : kNadeItems) if (!strcmp(s, k.name)) { type = k.type; return KNadeItem; }
            if (Starts(s, "weapon_")) return KWeapon;
            return KNone;
        }

        inline const NameSlot* Lookup(uintptr_t ptr) {
            if (ptr < 0x10000) return nullptr;
            uint32_t h = (uint32_t)((ptr >> 3) * 0x9E3779B1u) & (kNameSlots - 1);
            for (int k = 0; k < 16; ++k) {
                NameSlot& s = g_names[(h + k) & (kNameSlots - 1)];
                if (s.ptr == ptr) return &s;
                if (s.ptr == 0) {
                    char buf[48];
                    if (!SafeStr(ptr, buf, sizeof(buf))) return nullptr;
                    s.ptr = ptr;
                    s.kind = Classify(buf, s.type);
                    strncpy_s(s.key, buf, _TRUNCATE);
                    return &s;
                }
            }
            return nullptr;   // table crowded: cleared on the next refresh
        }

        // item definition index -> key / label
        struct WName { int def; const char* key; const char* label; };
        inline const WName kWeaponNames[] = {
            { 1, "deagle", "Desert Eagle" }, { 2, "elite", "Dual Berettas" }, { 3, "fiveseven", "Five-SeveN" },
            { 4, "glock", "Glock-18" }, { 7, "ak47", "AK-47" }, { 8, "aug", "AUG" }, { 9, "awp", "AWP" },
            { 10, "famas", "FAMAS" }, { 11, "g3sg1", "G3SG1" }, { 13, "galilar", "Galil AR" }, { 14, "m249", "M249" },
            { 16, "m4a1", "M4A4" }, { 17, "mac10", "MAC-10" }, { 19, "p90", "P90" }, { 23, "mp5sd", "MP5-SD" },
            { 24, "ump45", "UMP-45" }, { 25, "xm1014", "XM1014" }, { 26, "bizon", "PP-Bizon" }, { 27, "mag7", "MAG-7" },
            { 28, "negev", "Negev" }, { 29, "sawedoff", "Sawed-Off" }, { 30, "tec9", "Tec-9" }, { 31, "taser", "Zeus x27" },
            { 32, "hkp2000", "P2000" }, { 33, "mp7", "MP7" }, { 34, "mp9", "MP9" }, { 35, "nova", "Nova" },
            { 36, "p250", "P250" }, { 38, "scar20", "SCAR-20" }, { 39, "sg556", "SG 553" }, { 40, "ssg08", "SSG 08" },
            { 43, "flashbang", "Flashbang" }, { 44, "hegrenade", "HE Grenade" }, { 45, "smokegrenade", "Smoke" },
            { 46, "molotov", "Molotov" }, { 47, "decoy", "Decoy" }, { 48, "incgrenade", "Incendiary" },
            { 49, "c4", "C4" }, { 57, "healthshot", "Medi-Shot" }, { 60, "m4a1_silencer", "M4A1-S" },
            { 61, "usp_silencer", "USP-S" }, { 63, "cz75a", "CZ75-Auto" }, { 64, "revolver", "R8 Revolver" },
        };
        inline void NameItem(Item& it, int def, const char* designer) {
            for (auto& w : kWeaponNames) if (w.def == def) {
                strncpy_s(it.key, w.key, _TRUNCATE); strncpy_s(it.label, w.label, _TRUNCATE); return;
            }
            if (def == 42 || def == 59 || def >= 500) { strncpy_s(it.key, "knife", _TRUNCATE); strncpy_s(it.label, "Knife", _TRUNCATE); return; }
            const char* s = Starts(designer, "weapon_") ? designer + 7 : designer;   // unknown def: the designer name
            strncpy_s(it.key, s, _TRUNCATE); strncpy_s(it.label, s, _TRUNCATE);
        }

        inline bool OnGround(uintptr_t client, uintptr_t ent) {
            uint32_t h = Read<uint32_t>(ent + F::owner);
            return GetEntityFromHandle(client, h) == 0;
        }

        inline float Now(uintptr_t controller) {   // server time from the tick base (-1 unknown)
            if (!Ragebot::m_nTickBase || !controller) return -1.f;
            uint32_t tb = Read<uint32_t>(controller + Ragebot::m_nTickBase);
            return tb ? tb * GrenadeSim::kTick : -1.f;
        }

        // the world hull trace for grenades: geometry only (no players / hitboxes), like tests/Arena.hpp
        constexpr uint64_t kNadeMask = Trace::kMaskShot & ~(uint64_t)(0x2 | 0x40000 | 0x80000 | 0x100000);
        struct NadeTrace {
            uintptr_t skip;
            bool operator()(const Vector3& a, const Vector3& b, float& f, Vector3& n) const {
                Trace::Hit h;
                if (!Trace::RayNormal(skip, a, b, kNadeMask, 3, GrenadeSim::kHull, h)) return false;
                f = h.fraction; n = h.normal;
                return true;
            }
        };

        inline Track* FindTrack(Snapshot& s, uint32_t handle) {
            for (Track& t : s.tracks) if (t.handle == handle) return &t;
            return nullptr;
        }
        inline Track* NewTrack(Snapshot& s) {
            Track* best = nullptr;
            for (Track& t : s.tracks) {
                if (!t.handle) return &t;
                if (!t.alive && (!best || best->alive || t.deadMs < best->deadMs)) best = &t;
            }
            return best;   // the oldest finished trail, or none while 16 are in flight
        }
        inline void AddPoint(Track& t, const Vector3& p) {
            if (t.n > 0 && ++t.sub < t.stride) return;
            t.sub = 0;
            if (t.n > 0 && (t.pts[t.n - 1] - p).Length() < 0.25f) return;
            if (t.n == kTrail) {   // full: keep every second point, add half as often
                for (int i = 0; i < kTrail / 2; ++i) t.pts[i] = t.pts[i * 2];
                t.n = kTrail / 2;
                t.stride *= 2;
            }
            t.pts[t.n++] = p;
        }
    }

    // Call after Schema::Init (hooks/Hooks.hpp). One line per missing piece; nothing throws.
    inline void Resolve() {
        auto off = [](const char* cls, const char* field) -> uintptr_t {
            int32_t o = Schema::Offset(cls, field);
            return (o > 0 && o < 0x10000) ? (uintptr_t)o : 0;
        };
        if (uintptr_t d = off("CEntityIdentity", "m_designerName")) F::designer = d;
        F::owner         = off("C_BaseEntity", "m_hOwnerEntity");
        F::reserve       = off("C_BasePlayerWeapon", "m_pReserveAmmo");
        F::c4Blow        = off("C_PlantedC4", "m_flC4Blow");
        F::c4Ticking     = off("C_PlantedC4", "m_bBombTicking");
        F::c4Defusing    = off("C_PlantedC4", "m_bBeingDefused");
        F::c4DefuseAt    = off("C_PlantedC4", "m_flDefuseCountDown");
        F::c4Defused     = off("C_PlantedC4", "m_bBombDefused");
        F::c4Length      = off("C_PlantedC4", "m_flTimerLength");
        F::thrower       = off("C_BaseGrenade", "m_hThrower");
        F::initPos       = off("C_BaseCSGrenadeProjectile", "m_vInitialPosition");
        F::initVel       = off("C_BaseCSGrenadeProjectile", "m_vInitialVelocity");
        F::explodeTick   = off("C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin");
        F::explodeOrigin = off("C_BaseCSGrenadeProjectile", "m_vecExplodeEffectOrigin");
        F::smokeDid      = off("C_SmokeGrenadeProjectile", "m_bDidSmokeEffect");
        F::smokePos      = off("C_SmokeGrenadeProjectile", "m_vSmokeDetonationPos");
        F::pinPulled     = off("C_BaseCSGrenade", "m_bPinPulled");
        F::throwStrength = off("C_BaseCSGrenade", "m_flThrowStrength");
        if (!F::owner) Log::Warn("[world] C_BaseEntity::m_hOwnerEntity not in the schema: dropped weapon / bomb ESP off");
        if (!F::c4Blow || !Ragebot::m_nTickBase) Log::Warn("[world] planted bomb timer unavailable (m_flC4Blow / m_nTickBase): shown without it");
        Log::Ok("[world] designer name +0x%X (checked in the first map), owner 0x%X, thrower 0x%X, pin 0x%X, strength 0x%X, c4 blow 0x%X",
                (unsigned)F::designer, (unsigned)F::owner, (unsigned)F::thrower, (unsigned)F::pinPulled,
                (unsigned)F::throwStrength, (unsigned)F::c4Blow);
    }

    inline bool Unavailable() { return g_scanOk.load() < 0; }
    inline bool PredOk() { return Trace::NormalOk(); }

    // The held grenade's predicted path, recomputed when its inputs change. Game thread.
    inline void Predict(const TickContext& ctx) {
        using namespace detail;
        int type = ctx.alive ? GrenadeSim::TypeOfDef(ctx.weaponDef) : -1;
        bool primed = false;
        float strength = 1.f;
        if (type >= 0 && ctx.weapon) {
            uint64_t b = ctx.cmd.Buttons();
            bool a1 = (b & UserCmd::IN_ATTACK) != 0, a2 = (b & UserCmd::IN_ATTACK2) != 0;
            primed = F::pinPulled ? Read<bool>(ctx.weapon + F::pinPulled) : (a1 || a2);
            if (F::throwStrength) {
                strength = Read<float>(ctx.weapon + F::throwStrength);
                if (!(strength >= 0.f && strength <= 1.f)) strength = 1.f;
            } else strength = a1 && a2 ? 0.5f : a2 ? 0.f : 1.f;
        }
        if (!primed || !Trace::NormalOk()) { g_predValid = false; return; }

        Vector3 vel = Read<Vector3>(ctx.pawn + Movement::m_vecAbsVelocity);
        bool same = g_predValid && g_predPawn == ctx.pawn && g_predType == type && g_predStrength == strength &&
                    (g_predIn[0] - ctx.eye).Length() < 0.01f && (g_predIn[1] - ctx.view).Length() < 0.001f &&
                    (g_predIn[2] - vel).Length() < 0.01f;
        if (!same) {
            NadeTrace tr{ ctx.pawn };
            Vector3 src, v0;
            g_predValid = GrenadeSim::Throw(ctx.eye, ctx.view, vel, strength, tr, src, v0) &&
                          GrenadeSim::Simulate(type, src, v0, tr, g_pred);
            g_predIn[0] = ctx.eye; g_predIn[1] = ctx.view; g_predIn[2] = vel;
            g_predStrength = strength; g_predType = type; g_predPawn = ctx.pawn;
        }
        if (g_predValid) { g_predTick = ctx.tick; ++g_predTicks; }
    }

    // Test record of the local player's throw: real projectile vs the prediction. Game thread.
    inline void FollowThrow(const TickContext& ctx, uintptr_t proj, uint32_t handle, int type, bool fresh) {
        ThrowRec& t = g_throw;
        if (fresh && (!t.active || t.done) && ctx.tick - detail::g_predTick <= 32 && detail::g_pred.n > 1 &&
            detail::g_pred.type == type) {
            uintptr_t who = F::thrower ? GetEntityFromHandle(ctx.client, Read<uint32_t>(proj + F::thrower)) : 0;
            Vector3 p = GetAbsOrigin(proj);
            bool ours = F::thrower ? who == ctx.pawn : (p - ctx.eye).Length() < 128.f;
            if (ours) {
                t = ThrowRec{};
                t.active = true; t.handle = handle; t.type = type; t.pred = detail::g_pred;
                t.first = t.last = p; t.startTick = ctx.tick;
                if (F::initPos && F::initVel) {
                    t.initPos = Read<Vector3>(proj + F::initPos); t.initVel = Read<Vector3>(proj + F::initVel);
                    t.haveInit = !t.initVel.IsZero();
                }
                ++g_throws;
                Log::Info("[world] throw: %s, predicted end (%.0f %.0f %.0f) after %d ticks, %d bounces",
                          GrenadeSim::kTypeNames[type], t.pred.end.x, t.pred.end.y, t.pred.end.z, t.pred.ticks, t.pred.nb);
            }
        }
        if (!t.active || t.done || t.handle != handle) return;
        Vector3 p = GetAbsOrigin(proj);
        if (p.IsZero()) return;
        // ended by the game: an explosion effect (HE / flash), the smoke effect
        if (F::explodeTick && Read<int32_t>(proj + F::explodeTick) > 0) {
            Vector3 o = F::explodeOrigin ? Read<Vector3>(proj + F::explodeOrigin) : Vector3();
            t.final = o.IsZero() ? p : o; t.done = true; t.how = "explode";
        } else if (type == GrenadeSim::Smoke && F::smokeDid && Read<bool>(proj + F::smokeDid)) {
            Vector3 o = F::smokePos ? Read<Vector3>(proj + F::smokePos) : Vector3();
            t.final = o.IsZero() ? p : o; t.done = true; t.how = "smoke";
        }
        float e = GrenadeSim::DistToPath(t.pred, p);
        if (e > t.pathErrMax) t.pathErrMax = e;
        ++t.samples;
        t.still = (p - t.last).Length() < 0.25f ? t.still + 1 : 0;
        t.last = p;
        if (!t.done && t.still >= 32 && (type == GrenadeSim::Smoke || type == GrenadeSim::Decoy)) {   // 0.5 s at rest
            t.final = p; t.done = true; t.how = "rest";
        }
        if (t.done)
            Log::Info("[world] throw ended (%s) at (%.0f %.0f %.0f): %.1f u from the prediction, path error max %.1f u over %d ticks",
                      t.how, t.final.x, t.final.y, t.final.z, (t.final - t.pred.end).Length(), t.pathErrMax, t.samples);
    }

    // Once per game tick from hkCreateMove, after the features.
    inline void Tick(const TickContext& ctx) {
        using namespace detail;
        const bool items = g_cfg.world_weapons || g_cfg.world_nades || g_cfg.world_bomb;
        const bool any = items || g_cfg.world_traj || g_cfg.world_traj_live;
        SoundEsp::Tick(ctx);
        if (!ctx.newTick) return;
        if (!any || !ctx.client) {
            if (!g_cleared) {
                AcquireSRWLockExclusive(&g_lock);
                g_shared.nItems = 0; g_shared.predValid = false;
                for (Track& t : g_shared.tracks) t.handle = 0;
                ++g_shared.version;
                ReleaseSRWLockExclusive(&g_lock);
                for (Track& t : g_build.tracks) t.handle = 0;
                g_predValid = false; g_throw.active = false;
                g_cleared = true;
            }
            return;
        }
        g_cleared = false;

        if (g_cfg.world_traj) Predict(ctx); else g_predValid = false;

        LARGE_INTEGER q0, q1, qf;
        QueryPerformanceCounter(&q0);
        Snapshot& s = g_build;
        s.nItems = 0;
        ULONGLONG nowMs = GetTickCount64();
        if (nowMs - g_namesAt > 15000) { memset(g_names, 0, sizeof(g_names)); g_namesAt = nowMs; }

        uintptr_t list = Read<uintptr_t>(ctx.client + offsets::client::dwEntityList);
        const bool scan = list && g_scanOk.load() >= 0;
        int nRaw = 0;
        if (scan) {
            for (int c = 0; c < kChunks; ++c) {
                uintptr_t chunk = Read<uintptr_t>(list + 0x10 + 8 * c);
                if (chunk < 0x10000) continue;
                int got = ScanChunk(chunk, (uint32_t)F::designer, g_raw + nRaw, (int)(sizeof(g_raw) / sizeof(g_raw[0])) - nRaw);
                if (got < 0) break;
                nRaw += got;
            }
        }
        // the designer name offset, once: the local controller must read "cs_player_controller"
        if (scan && g_scanOk.load() == 0 && ctx.controller) {
            for (int i = 0; i < nRaw; ++i) {
                if (g_raw[i].ent != ctx.controller) continue;
                char buf[32];
                SafeStr(g_raw[i].name, buf, sizeof(buf));
                bool ok = !strcmp(buf, "cs_player_controller");
                g_scanOk = ok ? 1 : -1;
                if (ok) Log::Ok("[world] designer names verified (local controller = cs_player_controller)");
                else    Log::Warn("[world] designer name at +0x%X reads \"%s\" for the local controller: item ESP and grenade tracking off",
                                  (unsigned)F::designer, buf);
                break;
            }
        }

        bool seen[kTracks] = {};
        const float now = Now(ctx.controller);
        if (g_scanOk.load() > 0) {
            for (int i = 0; i < nRaw && s.nItems < kMaxItems; ++i) {
                const NameSlot* ns = Lookup(g_raw[i].name);
                if (!ns || ns->kind == KNone) continue;
                uintptr_t ent = g_raw[i].ent;
                Item& it = s.items[s.nItems];
                it = Item{};
                it.handle = g_raw[i].handle;
                it.type = ns->type;
                switch (ns->kind) {
                case KWeapon: case KNadeItem: case KC4: {
                    bool want = ns->kind == KWeapon ? g_cfg.world_weapons : ns->kind == KC4 ? g_cfg.world_bomb : g_cfg.world_nades;
                    if (!want || !F::owner || !OnGround(ctx.client, ent)) continue;
                    it.cat = ns->kind == KWeapon ? CWeapon : ns->kind == KC4 ? CBomb : CNade;
                    NameItem(it, GetWeaponDefIndex(ent), ns->key);
                    if (ns->kind == KWeapon) {
                        if (Ragebot::m_iClip1) { int c = Read<int32_t>(ent + Ragebot::m_iClip1); it.clip = (int16_t)(c >= 0 && c < 1000 ? c : -1); }
                        if (F::reserve)        { int r = Read<int32_t>(ent + F::reserve); it.reserve = (int16_t)(r >= 0 && r < 1000 ? r : -1); }
                    }
                    break;
                }
                case KPlanted: {
                    if (!g_cfg.world_bomb) continue;
                    it.cat = CBomb;
                    strncpy_s(it.key, "planted_c4", _TRUNCATE); strncpy_s(it.label, "C4", _TRUNCATE);
                    bool defused = F::c4Defused && Read<bool>(ent + F::c4Defused);
                    bool ticking = !F::c4Ticking || Read<bool>(ent + F::c4Ticking);
                    it.state = defused ? 1 : ticking ? 0 : 2;
                    if (F::c4Blow && now > 0.f) {
                        float left = Read<float>(ent + F::c4Blow) - now;
                        it.timer = left > 0.f && left < 600.f ? left : 0.f;
                    }
                    if (F::c4Length) { float l = Read<float>(ent + F::c4Length); it.length = l > 0.f && l < 600.f ? l : 0.f; }
                    if (F::c4Defusing && F::c4DefuseAt && now > 0.f && Read<bool>(ent + F::c4Defusing)) {
                        float d = Read<float>(ent + F::c4DefuseAt) - now;
                        it.defuse = d > 0.f && d < 60.f ? d : 0.f;
                    }
                    break;
                }
                case KProjectile: {
                    // trails + the test record run whatever the item toggles say
                    if (IsDormant(ent)) continue;
                    Vector3 p = GetAbsOrigin(ent);
                    if (p.IsZero()) continue;
                    Track* tr = FindTrack(s, it.handle);
                    bool fresh = tr == nullptr;
                    if (!tr && (tr = NewTrack(s)) != nullptr) {
                        *tr = Track{}; tr->handle = it.handle; tr->type = ns->type; tr->alive = true;
                    }
                    if (tr) { AddPoint(*tr, p); seen[tr - s.tracks] = true; }
                    FollowThrow(ctx, ent, it.handle, ns->type, fresh);
                    if (!g_cfg.world_nades) continue;
                    it.cat = CProjectile;
                    strncpy_s(it.key, ns->key, _TRUNCATE);
                    strncpy_s(it.label, ns->type >= 0 ? GrenadeSim::kTypeNames[ns->type] : "grenade", _TRUNCATE);
                    break;
                }
                default: continue;
                }
                if (IsDormant(ent)) continue;
                it.pos = GetAbsOrigin(ent);
                if (it.pos.IsZero()) continue;
                it.dist = ctx.pawn ? (it.pos - ctx.eye).Length() : 0.f;
                if (ns->kind != KPlanted && it.dist > g_cfg.world_max_dist) continue;
                uintptr_t col = Read<uintptr_t>(ent + EO::m_pCollision);
                if (col) {
                    Vector3 mn = Read<Vector3>(col + EO::m_vecMins), mx = Read<Vector3>(col + EO::m_vecMaxs);
                    float w = mx.x - mn.x, h = mx.z - mn.z;
                    if (w > 0.5f && w < 96.f && h > 0.1f && h < 96.f) { it.mins = mn; it.maxs = mx; }
                }
                ++s.nItems;
            }
        }
        // trails whose grenade is gone: finished (fade), then freed
        for (int k = 0; k < kTracks; ++k) {
            Track& t = s.tracks[k];
            if (!t.handle) continue;
            if (t.alive && !seen[k]) { t.alive = false; t.deadMs = nowMs; }
            if (!t.alive && nowMs - t.deadMs > kTrailFadeMs) t.handle = 0;
        }
        // the followed throw's grenade is gone: it ended at its last position
        if (g_throw.active && !g_throw.done) {
            bool alive = false;
            for (int k = 0; k < kTracks; ++k) if (s.tracks[k].handle == g_throw.handle && s.tracks[k].alive) alive = true;
            if (!alive) {
                g_throw.final = g_throw.last; g_throw.done = true; g_throw.how = "gone";
                Log::Info("[world] throw ended (gone) at (%.0f %.0f %.0f): %.1f u from the prediction, path error max %.1f u over %d ticks",
                          g_throw.final.x, g_throw.final.y, g_throw.final.z, (g_throw.final - g_throw.pred.end).Length(),
                          g_throw.pathErrMax, g_throw.samples);
            }
        }
        QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&qf);
        g_scanUs = (long)((q1.QuadPart - q0.QuadPart) * 1000000 / (qf.QuadPart ? qf.QuadPart : 1));

        // publish
        AcquireSRWLockExclusive(&g_lock);
        g_shared.nItems = s.nItems;
        memcpy(g_shared.items, s.items, sizeof(Item) * s.nItems);
        g_shared.predValid = g_predValid && g_cfg.world_traj;
        if (g_shared.predValid) g_shared.pred = g_pred;
        memcpy(g_shared.tracks, s.tracks, sizeof(s.tracks));
        ++g_shared.version;
        ReleaseSRWLockExclusive(&g_lock);
    }

    // ---- tests (game thread): the snapshot Tick built last ----
    // Distance from the nearest item named `key` to `ref`, -1 if there is none.
    inline float ItemDist(const char* key, const Vector3& ref, int* clip = nullptr) {
        const Snapshot& s = detail::g_build;
        float best = -1.f;
        for (int i = 0; i < s.nItems; ++i) {
            if (strcmp(s.items[i].key, key)) continue;
            float d = (s.items[i].pos - ref).Length();
            if (best < 0.f || d < best) { best = d; if (clip) *clip = s.items[i].clip; }
        }
        return best;
    }
    inline int CountCat(int cat) {
        int n = 0;
        for (int i = 0; i < detail::g_build.nItems; ++i) if (cat < 0 || detail::g_build.items[i].cat == cat) ++n;
        return n;
    }
    inline const Item* Planted() {
        for (int i = 0; i < detail::g_build.nItems; ++i) if (!strcmp(detail::g_build.items[i].key, "planted_c4")) return &detail::g_build.items[i];
        return nullptr;
    }
    inline int LiveTrails() {
        int n = 0;
        for (const Track& t : detail::g_build.tracks) if (t.handle && t.alive && t.n >= 2) ++n;
        return n;
    }
    inline bool PredNow() { return detail::g_predValid; }
    inline const GrenadeSim::Path& PredPath() { return detail::g_pred; }

    // ---------------------------------------------------------------- render thread
    namespace detail {
        inline void Label(ImDrawList* dl, float x, float y, ImU32 col, const char* s) {
            ImVec2 ts = ImGui::CalcTextSize(s);
            float tx = floorf(x - ts.x * 0.5f), ty = floorf(y);
            dl->AddText({ tx + 1.f, ty + 1.f }, IM_COL32(0, 0, 0, 200), s);
            dl->AddText({ tx, ty }, col, s);
        }
        inline void Polyline(ImDrawList* dl, const Vector3* pts, int n, const Matrix4x4& vm, int sw, int sh, ImU32 col, float th) {
            Vector2 prev; bool havePrev = false;
            for (int i = 0; i < n; ++i) {
                Vector2 cur;
                bool ok = W2S(pts[i], cur, vm, sw, sh);
                if (ok && havePrev) dl->AddLine({ prev.x, prev.y }, { cur.x, cur.y }, col, th);
                prev = cur; havePrev = ok;
            }
        }
        // a circle lying on the ground (world units)
        inline void GroundCircle(ImDrawList* dl, const Vector3& c, float r, const Matrix4x4& vm, int sw, int sh, ImU32 col, float th) {
            constexpr int kSeg = 32;
            Vector3 pts[kSeg + 1];
            for (int i = 0; i <= kSeg; ++i) {
                float a = i * 6.2831853f / kSeg;
                pts[i] = c + Vector3(cosf(a) * r, sinf(a) * r, 0.f);
            }
            Polyline(dl, pts, kSeg + 1, vm, sw, sh, col, th);
        }
        inline ImU32 Fade(const float c[4], float a) {
            a = a < 0.f ? 0.f : a > 1.f ? 1.f : a;
            return ImGui::ColorConvertFloat4ToU32({ c[0], c[1], c[2], c[3] * a });
        }
    }

    // Once per frame inside the ImGui frame (render thread).
    inline void Draw(const Matrix4x4& vm, int sw, int sh) {
        using namespace detail;
        SoundEsp::Draw(vm, sw, sh);
        const bool items = g_cfg.world_weapons || g_cfg.world_nades || g_cfg.world_bomb;
        if (!items && !g_cfg.world_traj && !g_cfg.world_traj_live) { g_drawnItems = 0; return; }

        AcquireSRWLockShared(&g_lock);
        if (g_shared.version != g_drawVersion) {
            g_drawVersion = g_shared.version;
            g_draw.nItems = g_shared.nItems;
            memcpy(g_draw.items, g_shared.items, sizeof(Item) * g_shared.nItems);
            g_draw.predValid = g_shared.predValid;
            if (g_draw.predValid) {
                const GrenadeSim::Path& sp = g_shared.pred;
                GrenadeSim::Path& dp = g_draw.pred;
                dp.type = sp.type; dp.n = sp.n; dp.nb = sp.nb; dp.end = sp.end; dp.src = sp.src;
                dp.ticks = sp.ticks; dp.detonated = sp.detonated;
                memcpy(dp.pts, sp.pts, sizeof(Vector3) * sp.n);
                memcpy(dp.bounce, sp.bounce, sizeof(Vector3) * sp.nb);
            }
            memcpy(g_draw.tracks, g_shared.tracks, sizeof(g_shared.tracks));
        }
        ReleaseSRWLockShared(&g_lock);

        ImDrawList* dl = Draw::DL();
        const ULONGLONG nowMs = GetTickCount64();

        // thrown grenades' paths
        if (g_cfg.world_traj_live) {
            for (const Track& t : g_draw.tracks) {
                if (!t.handle || t.n < 2) continue;
                float a = t.alive ? 1.f : 1.f - (float)(nowMs - t.deadMs) / (float)kTrailFadeMs;
                if (a <= 0.f) continue;
                Polyline(dl, t.pts, t.n, vm, sw, sh, Fade(g_cfg.world_col_traj, a * 0.85f), 1.5f);
                g_trailsDrawn.fetch_add(1);
            }
        }

        // the held grenade's path: arc, bounces, end marker
        if (g_cfg.world_traj && g_draw.predValid && g_draw.pred.n >= 2) {
            const GrenadeSim::Path& p = g_draw.pred;
            ImU32 col = Fade(g_cfg.world_col_traj, 1.f), sh0 = IM_COL32(0, 0, 0, 140);
            Polyline(dl, p.pts, p.n, vm, sw, sh, sh0, 3.5f);
            Polyline(dl, p.pts, p.n, vm, sw, sh, col, 2.f);
            for (int i = 0; i < p.nb; ++i) {
                Vector2 b;
                if (W2S(p.bounce[i], b, vm, sw, sh)) { dl->AddCircleFilled({ b.x, b.y }, 3.f, sh0); dl->AddCircleFilled({ b.x, b.y }, 2.f, col); }
            }
            GroundCircle(dl, p.end + Vector3(0.f, 0.f, 1.f), 16.f, vm, sw, sh, col, 2.f);
            Vector2 e;
            if (W2S(p.end, e, vm, sw, sh)) {
                char buf[32];
                snprintf(buf, sizeof(buf), "%.1fs", p.ticks * GrenadeSim::kTick);
                Label(dl, e.x, e.y - 22.f, col, buf);
            }
            g_predDrawn.fetch_add(1);
        }

        // items
        int drawn = 0;
        for (int i = 0; i < g_draw.nItems; ++i) {
            const Item& it = g_draw.items[i];
            const bool on = it.cat == CWeapon ? g_cfg.world_weapons : it.cat == CBomb ? g_cfg.world_bomb : g_cfg.world_nades;
            if (!on) continue;
            Vector2 s;
            if (!W2S(it.pos, s, vm, sw, sh)) continue;
            const float* c = it.cat == CWeapon ? g_cfg.world_col_weapon : it.cat == CBomb ? g_cfg.world_col_bomb : g_cfg.world_col_nade;
            ImU32 col = Fade(c, 1.f);
            float top = s.y - 6.f, bottom = s.y + 4.f;
            if (g_cfg.world_box) {
                Vector3 mn = it.mins, mx = it.maxs;
                if (mn.IsZero() && mx.IsZero()) { mn = Vector3(-6.f, -6.f, 0.f); mx = Vector3(6.f, 6.f, 6.f); }
                float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
                bool all = true;
                for (int k = 0; k < 8 && all; ++k) {
                    Vector3 corner = it.pos + Vector3((k & 1) ? mx.x : mn.x, (k & 2) ? mx.y : mn.y, (k & 4) ? mx.z : mn.z);
                    Vector2 p;
                    if (!W2S(corner, p, vm, sw, sh)) { all = false; break; }
                    x0 = fminf(x0, p.x); x1 = fmaxf(x1, p.x); y0 = fminf(y0, p.y); y1 = fmaxf(y1, p.y);
                }
                if (all && x1 - x0 < sw && y1 - y0 < sh) {
                    if (x1 - x0 < 4.f) { float m = (x0 + x1) * 0.5f; x0 = m - 2.f; x1 = m + 2.f; }
                    if (y1 - y0 < 4.f) { float m = (y0 + y1) * 0.5f; y0 = m - 2.f; y1 = m + 2.f; }
                    Draw::BoxFull(x0, y0, x1 - x0, y1 - y0, col, true, false);
                    top = y0 - 2.f; bottom = y1 + 2.f;
                }
            }
            char line[64];
            float lh = ImGui::GetTextLineHeight();
            if (it.cat == CBomb && !strcmp(it.key, "planted_c4")) {
                if (it.state == 1) snprintf(line, sizeof(line), "C4  defused");
                else if (it.state == 2) snprintf(line, sizeof(line), "C4");
                else if (it.timer >= 0.f) snprintf(line, sizeof(line), "C4  %.1fs", it.timer);
                else snprintf(line, sizeof(line), "C4  planted");
                Label(dl, s.x, top - lh, col, line);
                float y = bottom;
                if (it.state == 0 && it.timer >= 0.f && it.length > 0.f) {   // timer bar
                    float w = 60.f, f = it.timer / it.length;
                    f = f < 0.f ? 0.f : f > 1.f ? 1.f : f;
                    dl->AddRectFilled({ s.x - w * 0.5f - 1.f, y - 1.f }, { s.x + w * 0.5f + 1.f, y + 4.f }, IM_COL32(0, 0, 0, 180));
                    dl->AddRectFilled({ s.x - w * 0.5f, y }, { s.x - w * 0.5f + w * f, y + 3.f }, col);
                    y += 6.f;
                }
                if (it.defuse >= 0.f) {
                    snprintf(line, sizeof(line), "defuse %.1fs%s", it.defuse, it.defuse < it.timer ? "" : "  (too late)");
                    Label(dl, s.x, y, col, line);
                    y += lh;
                }
                if (g_cfg.world_dist) { snprintf(line, sizeof(line), "%.0f m", it.dist * 0.0254f); Label(dl, s.x, y, col, line); }
            } else {
                if (it.cat == CWeapon && g_cfg.world_ammo && it.clip >= 0) {
                    if (it.reserve >= 0) snprintf(line, sizeof(line), "%s  %d/%d", it.label, it.clip, it.reserve);
                    else snprintf(line, sizeof(line), "%s  %d", it.label, it.clip);
                } else snprintf(line, sizeof(line), "%s", it.label);
                Label(dl, s.x, top - lh, col, line);
                if (g_cfg.world_dist) { snprintf(line, sizeof(line), "%.0f m", it.dist * 0.0254f); Label(dl, s.x, bottom, col, line); }
            }
            ++drawn;
        }
        g_drawnItems = drawn;
    }
}
