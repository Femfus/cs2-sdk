#pragma once
// Included by tests/Scenarios.hpp (SDK_TESTS only), before its own scenarios. Robustness and
// coverage checks (T42); tests/README.md "Robustness / coverage checks (T42)":
//   sanity      every signature / schema field / interface the SDK resolved at injection: run it
//               first after a CS2 update (one line per item, FAIL on any missing one)
//   perf        our own CreateMove / Present time per call (average and worst), from the profiler
//               zones (debug/Profile.hpp), idle / visuals / ragebot
//   legit       the legit aimbot (features/Aimbot.hpp): acts inside its FOV only, never faster than
//               its smoothing allows, not when off / key up / the ragebot is on
//   life_probe  the hooks are live (CreateMove, Present, OverrideView, WndProc) and the process
//               memory; tests/lifecycle.py runs it after each map change / reconnect / reinject
// cfg_roundtrip gets two more steps from here: CfgMigrate (old / foreign / broken profiles) and
// CfgMenuRoundtrip (every field changed, saved, loaded back the same).
// Limits marked "provisional" were not measured in game yet (the first in-game run settles them).
#include <Windows.h>
#include <psapi.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <memory>
#include "../debug/Profile.hpp"
#include "../config/ConfigIO.hpp"
#include "../input/Input.hpp"
#include "../interfaces/Schema.hpp"
#include "../offsets/Runtime.hpp"
#include "../offsets/SchemaTable.hpp"
#include "../engine/Trace.hpp"
#include "../engine/StepAlloc.hpp"
#include "../engine/Autowall.hpp"
#include "../engine/Console.hpp"
#include "../engine/GameState.hpp"
#include "../features/AimPunch.hpp"
#include "../features/Ragebot.hpp"
#include "../features/ShotLog.hpp"
#include "../features/Skeleton.hpp"
#include "../features/ThirdPerson.hpp"
#include "../features/Chams.hpp"
#include "../features/Aimbot.hpp"

namespace Tests {

    // Defined further down in tests/Scenarios.hpp (same translation unit).
    inline void        TestConfig(const Run& r);
    inline int         EnemySlot(uintptr_t local, uintptr_t& pawn);
    inline float       FreeDist(uintptr_t local, const Vector3& from, float yaw, float max);
    inline Vector3     EyePos(uintptr_t pawn);
    inline Vector3     ViewAngles(uintptr_t client);
    inline float       Dist2D(const Vector3& a, const Vector3& b);
    inline std::string CfgDiff(const Config& a, const Config& b);

namespace Robust {

    // ---------------------------------------------------------------- shared helpers

    // A profiler zone (debug/Profile.hpp) followed across Profile::Report's once-a-second reset
    // (it exchanges calls / sum / max to 0). Sampled once per game tick: a reset shows as the
    // counters going down, the new values then count from 0. Calls between the last sample and
    // a reset are lost from both the sum and the count, so the average stays unbiased.
    // Worst: the zone's max only covers the current report second, so it is taken from the first
    // reset seen after Start on (before that it may hold a spike from before the case).
    struct ZoneTrack {
        Profile::Zone* z = nullptr;
        int32_t calls0 = 0; int64_t sum0 = 0;
        int64_t calls = 0, sum = 0, worst = 0, worstAny = 0;
        int     resets = 0;
        bool    clean = false;   // started right after a report reset (perf, B8): every max read is the case's
        void Start() {
            calls = sum = worst = worstAny = 0; resets = 0;
            if (!z) return;
            calls0 = z->calls.load(std::memory_order_relaxed);
            sum0 = z->sum.load(std::memory_order_relaxed);
        }
        void Sample() {
            if (!z) return;
            int32_t c = z->calls.load(std::memory_order_relaxed);
            int64_t s = z->sum.load(std::memory_order_relaxed);
            int64_t m = z->max.load(std::memory_order_relaxed);
            if (c < calls0 || s < sum0) { ++resets; calls += c; sum += s; }
            else                        { calls += c - calls0; sum += s - sum0; }
            calls0 = c; sum0 = s;
            if (m > worstAny) worstAny = m;
            if (resets && m > worst) worst = m;
        }
        double AvgUs() const   { return calls > 0 ? (double)sum * Profile::UsPerTick() / (double)calls : -1.0; }
        double WorstUs() const { return (double)(clean || !resets ? worstAny : worst) * Profile::UsPerTick(); }
    };

    inline Profile::Zone* FindZone(const char* name, const char* thread) {
        int n = Profile::g_count.load();
        if (n > Profile::kMaxZones) n = Profile::kMaxZones;
        for (int i = 0; i < n; ++i) {
            Profile::Zone& z = Profile::g_zones[i];
            if (z.name && z.thread && !strcmp(z.name, name) && !strcmp(z.thread, thread)) return &z;
        }
        return nullptr;
    }

    // This DLL's module (the WndProc check).
    inline HMODULE SelfModule() {
        HMODULE m = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&SelfModule), &m);
        return m;
    }
    inline HMODULE ModuleOf(const void* p) {
        HMODULE m = nullptr;
        if (!p) return nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(p), &m);
        return m;
    }

    struct MemInfo { double privMb = -1.0, wsMb = -1.0, peakWsMb = -1.0; };
    inline MemInfo ProcessMem() {
        MemInfo m;
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            m.privMb = pmc.PrivateUsage / (1024.0 * 1024.0);
            m.wsMb = pmc.WorkingSetSize / (1024.0 * 1024.0);
            m.peakWsMb = pmc.PeakWorkingSetSize / (1024.0 * 1024.0);
        }
        return m;
    }

    // ---------------------------------------------------------------- scenario "sanity"
    // Everything the SDK resolves at injection, one line per item; FAIL on any missing one.
    // Run it first after every CS2 update. It reads what the modules recorded at injection
    // (the [offsets] / [schema] / [ragebot] / [autowall] ... lines) and asks the schema again
    // for every field: a hooked function's signature can't be scanned again (its first bytes
    // are our jump now), and the record is what the features use.
    struct SchemaUse {
        const char* owner;          // the module that uses it
        const uintptr_t* stored;    // the value the module keeps (nullptr: it does not keep one)
        const char* cls[2];         // classes tried in order (as the module does)
        const char* field;
        int32_t maxOff;             // plausibility: 0 < offset < maxOff
    };

    inline void SanityModules(Run& r, int& n, int& bad) {
        auto item = [&](bool ok, const char* fmt, auto... a) {
            ++n; if (!ok) ++bad;
            r.AddCheck(ok, fmt, a...);
        };
        // ---- signatures: the resolved state each module recorded ----
        item(Trace::Ok(), "sig    engine trace (CAM_Think TraceShape + game trace manager): %s", Trace::Ok() ? "resolved" : "NOT resolved");
        item(AimPunch::Ok(), "sig    AimPunch pawn wrapper + service function (checked against the schema fields): %s",
             AimPunch::Ok() ? "resolved" : "NOT resolved: recoil compensation off");
        item(AimPunch::g_at != nullptr, "sig    AimPunch shot-time GetAimPunch (same decay function, same four fields): %s",
             AimPunch::g_at ? "resolved" : "NOT resolved: recoil compensation uses the tick start");
        if (!StepAlloc::g_tried) StepAlloc::Resolve();   // lazy in the SDK ("at the first need"); idempotent
        item(StepAlloc::Ok(), "sig    StepAlloc add site + CreateMaybeMessage / AddOutOfLineHelper prologues: %s (objects made so far %ld)",
             StepAlloc::Ok() ? "resolved" : "NOT resolved: commands only reuse spare step objects", (long)StepAlloc::g_made);
        bool spread = Ragebot::o_getSpread && Ragebot::o_getInaccuracy;
        item(spread, "sig    ragebot spread getter calls: GetSpread vtable+0x%X GetInaccuracy vtable+0x%X%s",
             Ragebot::o_getSpread, Ragebot::o_getInaccuracy, spread ? "" : ": NOT resolved, hit chance off");
        item(!Ragebot::g_stopFail, "sig    ragebot auto-stop (GetInaccuracy + vdata max speed): %s", Ragebot::g_stopFail ? "OFF" : "ok");
        item(!Ragebot::g_predFail, "sig    ragebot shot-tick accuracy prediction (vdata accuracy fields): %s", Ragebot::g_predFail ? "OFF" : "ok");
        item(Autowall::Ok(), "sig    autowall (FireBullet trace block, PenetrateAll, HBP, trace info, vdata getters): %s",
             Autowall::Ok() ? "resolved" : "NOT resolved: ragebot visible-only");
        item(Skeleton::g_ok, "sig    skeleton CModel bone-name offsets (checked against the game's accessors): %s",
             Skeleton::g_ok ? "verified" : "NOT verified: built-in bone indices");
        item(ThirdPerson::detail::g_ready, "sig    third person: thirdperson command operands + OverrideView hook: %s",
             ThirdPerson::detail::g_ready ? "installed" : "NOT installed");
        item(Chams::g_ok && Chams::g_installed, "sig    chams: scene draw (vtable slot + body) + material functions: %s",
             Chams::g_installed ? "installed" : "NOT installed");
        item(Console::Ok(), "sig    console: engine vtable ExecuteClientCmd reaches CCommandBuffer::AddText: %s", Console::Ok() ? "ok" : "NOT resolved");
        item(GameState::g_engineOk, "sig    game state: engine vtable IsInGame / IsConnected / level name: %s",
             GameState::g_engineOk ? "ok" : "NOT verified (state from ticks only)");
        Profile::Zone* tick = FindZone("tick", "game");
        item(tick != nullptr, "hook   CreateMove: %s", tick ? "hooked (this scenario runs inside it)" : "profiler zone missing (SDK_PROFILE 0?)");

        // ---- interfaces: asked again through each module's CreateInterface ----
        struct Iface { const char* mod; const char* name; };
        static const Iface kIfaces[] = {
            { "schemasystem.dll",    "SchemaSystem_001" },          // interfaces/Schema.hpp
            { "engine2.dll",         "Source2EngineToClient001" },  // engine/Console.hpp, engine/GameState.hpp
            { "materialsystem2.dll", "VMaterialSystem2_001" },      // features/Chams.hpp
        };
        for (const Iface& f : kIfaces) {
            HMODULE m = GetModuleHandleA(f.mod);
            auto ci = m ? reinterpret_cast<void*(__cdecl*)(const char*, int*)>(GetProcAddress(m, "CreateInterface")) : nullptr;
            void* p = ci ? ci(f.name, nullptr) : nullptr;
            item(p != nullptr, "iface  %s!%s = %p", f.mod, f.name, p);
        }
        item(Schema::Ready(), "iface  schema system client scope: %s", Schema::Ready() ? "ready" : "NOT ready (every field uses its built-in default)");
    }

    inline void SanityOffsets(Run& r, int& n, int& bad) {
        for (Offsets::Entry& e : Offsets::g_entries) {
            bool sig = e.src != Offsets::Source::Default;
            bool inData = Offsets::detail::IsDataRva(*e.slot);
            bool ok = sig && inData;
            ++n; if (!ok) ++bad;
            r.AddCheck(ok, "offset %-24s client+0x%llX via %s%s%s", e.name, (unsigned long long)*e.slot, e.how,
                       *e.slot == e.def ? " (= built-in default)" : " (CHANGED vs the built-in default)",
                       !sig ? ": signature FAILED, built-in default in use" : !inData ? ": NOT inside client.dll's data" : "");
        }
    }

    inline void SanitySchema(Run& r, int& n, int& bad) {
        // the table every entity read uses (offsets/SchemaTable.hpp)
        for (SchemaTable::Field& f : SchemaTable::g_fields) {
            int32_t now = Schema::Offset(f.cls, f.field);
            bool ok = f.resolved && now > 0 && now < 0x10000 && (uintptr_t)now == *f.slot;
            ++n; if (!ok) ++bad;
            r.AddCheck(ok, "schema %s::%s = 0x%llX%s", f.cls, f.field, (unsigned long long)*f.slot,
                       !f.resolved ? ": NOT resolved at injection (built-in default)" :
                       (uintptr_t)now != *f.slot ? ": the schema now says something else" : "");
        }
        // fields the modules ask for themselves
        static const SchemaUse kUses[] = {
            { "ragebot",  &Ragebot::m_nNextPrimaryAttackTick,       { "C_BasePlayerWeapon", nullptr }, "m_nNextPrimaryAttackTick", 0x10000 },
            { "ragebot",  &Ragebot::m_flNextPrimaryAttackTickRatio, { "C_BasePlayerWeapon", nullptr }, "m_flNextPrimaryAttackTickRatio", 0x10000 },
            { "ragebot",  &Ragebot::m_iClip1,                       { "C_BasePlayerWeapon", nullptr }, "m_iClip1", 0x10000 },
            { "ragebot",  &Ragebot::m_bInReload,                    { "C_CSWeaponBase", "C_CSWeaponBaseGun" }, "m_bInReload", 0x10000 },
            { "ragebot",  &Ragebot::m_nTickBase,                    { "CBasePlayerController", nullptr }, "m_nTickBase", 0x10000 },
            { "ragebot",  &Ragebot::m_bIsScoped,                    { "C_CSPlayerPawn", "C_CSPlayerPawnBase" }, "m_bIsScoped", 0x10000 },
            { "ragebot",  &Ragebot::m_bGunGameImmunity,             { "C_CSPlayerPawn", "C_CSPlayerPawnBase" }, "m_bGunGameImmunity", 0x10000 },
            { "ragebot",  &Ragebot::m_weaponMode,                   { "C_CSWeaponBase", "C_CSWeaponBaseGun" }, "m_weaponMode", 0x10000 },
            { "ragebot",  &Ragebot::m_flRecoilIndex,                { "C_CSWeaponBase", "C_CSWeaponBaseGun" }, "m_flRecoilIndex", 0x10000 },
            { "ragebot",  &Ragebot::m_flMaxSpeed,                   { "CCSWeaponBaseVData", nullptr }, "m_flMaxSpeed", 0x10000 },
            { "ragebot",  &Ragebot::m_fAccuracyPenalty,             { "C_CSWeaponBase", "C_CSWeaponBaseGun" }, "m_fAccuracyPenalty", 0x10000 },
            { "ragebot",  &Ragebot::m_bIsWalking,                   { "C_CSPlayerPawn", "C_CSPlayerPawnBase" }, "m_bIsWalking", 0x10000 },
            { "ragebot",  &Ragebot::m_pMovementServices,            { "C_BasePlayerPawn", nullptr }, "m_pMovementServices", 0x10000 },
            { "ragebot",  &Ragebot::m_flSurfaceFriction,            { "CPlayer_MovementServices_Humanoid", "CCSPlayer_MovementServices" }, "m_flSurfaceFriction", 0x10000 },
            { "ragebot",  &Ragebot::vd_spread,                      { "CCSWeaponBaseVData", nullptr }, "m_flSpread", 0x10000 },
            { "ragebot",  &Ragebot::vd_stand,                       { "CCSWeaponBaseVData", nullptr }, "m_flInaccuracyStand", 0x10000 },
            { "ragebot",  &Ragebot::vd_jump,                        { "CCSWeaponBaseVData", nullptr }, "m_flInaccuracyJump", 0x10000 },
            { "ragebot",  &Ragebot::vd_land,                        { "CCSWeaponBaseVData", nullptr }, "m_flInaccuracyLand", 0x10000 },
            { "ragebot",  &Ragebot::vd_move,                        { "CCSWeaponBaseVData", nullptr }, "m_flInaccuracyMove", 0x10000 },
            { "ragebot",  &Ragebot::vd_jumpInit,                    { "CCSWeaponBaseVData", nullptr }, "m_flInaccuracyJumpInitial", 0x10000 },
            { "ragebot",  &Ragebot::vd_jumpApex,                    { "CCSWeaponBaseVData", nullptr }, "m_flInaccuracyJumpApex", 0x10000 },
            { "autowall", &Autowall::detail::vd_damage,             { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" }, "m_nDamage", 0x10000 },
            { "autowall", &Autowall::detail::vd_hsMult,             { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" }, "m_flHeadshotMultiplier", 0x10000 },
            { "autowall", &Autowall::detail::vd_armorRatio,         { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" }, "m_flArmorRatio", 0x10000 },
            { "autowall", &Autowall::detail::vd_pen,                { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" }, "m_flPenetration", 0x10000 },
            { "autowall", &Autowall::detail::vd_range,              { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" }, "m_flRange", 0x10000 },
            { "autowall", &Autowall::detail::vd_rangeMod,           { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" }, "m_flRangeModifier", 0x10000 },
            { "autowall", &Autowall::detail::vd_bullets,            { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" }, "m_nNumBullets", 0x10000 },
            { "autowall", &Autowall::detail::m_pItemServices,       { "C_BasePlayerPawn", nullptr }, "m_pItemServices", 0x10000 },
            { "autowall", &Autowall::detail::m_bHasHelmet,          { "CCSPlayer_ItemServices", nullptr }, "m_bHasHelmet", 0x10000 },
            { "shotlog",  &ShotLog::m_pBulletServices,              { "C_CSPlayerPawn", nullptr }, "m_pBulletServices", 0x10000 },
            { "shotlog",  &ShotLog::m_totalHitsOnServer,            { "CCSPlayer_BulletServices", nullptr }, "m_totalHitsOnServer", 0x1000 },
            { "shotlog",  &ShotLog::m_nNextPrimaryAttackTick,       { "C_BasePlayerWeapon", nullptr }, "m_nNextPrimaryAttackTick", 0x10000 },
            { "aimpunch", &AimPunch::m_pAimPunchServices,           { "C_CSPlayerPawn", nullptr }, "m_pAimPunchServices", 0x10000 },
            // AimPunch reads these as disp8 off the service (Resolve checks <= 0x7F)
            { "aimpunch", nullptr, { "CCSPlayer_AimPunchServices", nullptr }, "m_predictableBaseTick", 0x80 },
            { "aimpunch", nullptr, { "CCSPlayer_AimPunchServices", nullptr }, "m_predictableBaseTickInterpAmount", 0x80 },
            { "aimpunch", nullptr, { "CCSPlayer_AimPunchServices", nullptr }, "m_predictableBaseAngle", 0x80 },
            { "aimpunch", nullptr, { "CCSPlayer_AimPunchServices", nullptr }, "m_predictableBaseAngleVel", 0x80 },
            // the test runner's freeze-time / warmup wait (tests/Tests.hpp StartBlocker)
            { "tests",    nullptr, { "C_CSGameRulesProxy", nullptr }, "m_pGameRules", 0x10000 },
            { "tests",    nullptr, { "C_CSGameRules", nullptr }, "m_bFreezePeriod", 0x10000 },
            { "tests",    nullptr, { "C_CSGameRules", nullptr }, "m_bWarmupPeriod", 0x10000 },
        };
        for (const SchemaUse& u : kUses) {
            int32_t now = 0; const char* from = nullptr;
            for (const char* c : u.cls) {
                if (!c) continue;
                int32_t o = Schema::Offset(c, u.field);
                if (o > 0 && o < u.maxOff) { now = o; from = c; break; }
            }
            bool same = !u.stored || (uintptr_t)now == *u.stored;
            bool ok = from && same;
            ++n; if (!ok) ++bad;
            r.AddCheck(ok, "schema %s::%s = 0x%X (%s%s)%s", from ? from : u.cls[0], u.field, now, u.owner,
                       u.stored ? (same ? ", the value in use" : "") : ", checked here only",
                       !from ? ": NOT found or out of range" :
                       !same ? ": the module holds something else (resolved at injection? see its log line)" : "");
        }
        // a value the tests hard-code (Scenarios.hpp ForOwnedWeapons: CUtlVector at +0x48)
        int32_t myw = Schema::Offset("CPlayer_WeaponServices", "m_hMyWeapons");
        ++n; if (myw != 0x48) ++bad;
        r.AddCheck(myw == 0x48, "schema CPlayer_WeaponServices::m_hMyWeapons = 0x%X (tests hard-code 0x48)", myw);
    }

    inline void BuildSanity(Run& r) {
        r.steps.push_back({ "sanity", [](Run& r) -> Res {
            uintptr_t client = Offsets::ClientBase();
            if (client) {
                auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(client);
                auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(client + dos->e_lfanew);
                r.Out("client.dll at %p: PE time stamp 0x%08X, image size 0x%X (compare after an update)",
                      (void*)client, (unsigned)nt->FileHeader.TimeDateStamp, (unsigned)nt->OptionalHeader.SizeOfImage);
            }
            int n = 0, bad = 0;
            SanityOffsets(r, n, bad);
            SanitySchema(r, n, bad);
            SanityModules(r, n, bad);
            r.Out("sanity: %d items, %d missing%s", n, bad, bad ? " (the FAIL lines above; the [offsets] / [schema] / module lines at injection say more)" : "");
            return Next;
        }, 5000 });
    }

    // ---------------------------------------------------------------- scenario "perf"
    // Our own time per CreateMove call ("tick" zone: the work around the game's original,
    // hooks/CreateMove.hpp) and per Present ("frame" zone, hooks/Hooks.hpp) over `secs` seconds
    // per case, after a `warm` second (materials made, caches filled). The panel of the test
    // overlay ("testoverlay" zone) is a test artifact: its average is taken off the frame average.
    // Budgets: ROADMAP Phase 5 / EXPECTATIONS.md ("frame under 300, tick under 100" us, averages).
    // Worst-call limits are provisional (not measured in game yet):
    //   tick worst 1000 us idle / visuals: a single call over 1/16 of a 15.6 ms tick is a stall
    //     no idle feature should cause; 4000 us with the ragebot (autowall scans, a quarter tick);
    //   frame worst 4000 us: over half of a 144 Hz frame (6.9 ms) is a visible hitch.
    //   rage tick average 150 us: the ragebot's decisions measured 24-32 us each (rage README
    //     `dec us`) on one call a tick, on top of the idle work; the 100 us budget is the idle one.
    struct PerfCase { const char* name; const char* what; float tickAvg, tickMax, frameAvg, frameMax; };
    inline const PerfCase kPerfCases[] = {
        { "idle",    "the SDK defaults, aim features off",                                          100.f, 1000.f, 300.f, 4000.f },
        { "visuals", "ESP (box, skeleton, health, armor, name), glow, chams, hit markers, pen crosshair, velocity graph", 100.f, 1000.f, 300.f, 4000.f },
        { "rage",    "the ragebot on (FOV 180, autowall, hit chance 50, no autofire)",             150.f, 4000.f, 300.f, 4000.f },
    };
    inline void PerfApply(const Run& r, int k) {
        TestConfig(r);
        if (k == 1) {
            g_cfg.esp_enabled = g_cfg.esp_boxes = g_cfg.esp_skeleton = g_cfg.esp_health_bar = g_cfg.esp_armor_bar = g_cfg.esp_name = true;
            g_cfg.glow_enabled = true;
            g_cfg.chams_enabled = true;
            g_cfg.hitfx_marker = true;
            g_cfg.pen_enabled = true;
            g_cfg.velgraph_enabled = true;
        } else if (k == 2) {
            g_cfg.rage_enabled = true;
            g_cfg.rage_autofire = false;
            g_cfg.rage_autowall = true;
            g_cfg.rage_fov = 180.f;
            g_cfg.rage_hitchance = 50.f;
        }
        ApplyCfgOverrides(r);   // cfg. / pin. from the request win
    }

    struct PerfState {
        std::vector<int> cases;
        size_t ci = 0;
        int phase = 0;            // 0 warm-up, 1 sampling
        ULONGLONG at = 0;
        std::vector<ZoneTrack> zones;
        int iTick = -1, iFrame = -1, iPanel = -1;
        ULONGLONG lastAdd = 0;
    };

    inline void BuildPerf(Run& r) {
        auto st = std::make_shared<PerfState>();
        {
            std::string want = r.Param("cases", "idle,visuals,rage");
            for (int k = 0; k < (int)(sizeof(kPerfCases) / sizeof(kPerfCases[0])); ++k)
                if (("," + want + ",").find(std::string(",") + kPerfCases[k].name + ",") != std::string::npos) st->cases.push_back(k);
        }
        float secs = r.ParamF("secs", 5.f), warm = r.ParamF("warm", 1.f);
        // the server state setup changes, back to the game's defaults at the end (T44 C1)
        r.cleanup.push_back("bot_kick; bot_stop 0; bot_dont_shoot 0; mp_respawn_on_death_t 0; mp_respawn_on_death_ct 0; mp_ignore_round_win_conditions 0");
        if (!(secs >= 1.f && secs <= 60.f)) secs = 5.f;
        if (!(warm >= 0.f && warm <= 10.f)) warm = 1.f;

        r.steps.push_back({ "setup", [st](Run& r) -> Res {
            if (st->cases.empty()) return r.Failf("no known case in cases=%s (idle, visuals, rage)", r.Param("cases", ""));
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first (offline with bots)");
            if (!FindZone("tick", "game") || !FindZone("frame", "render"))
                return r.Failf("profiler zones \"tick\" / \"frame\" missing: build with SDK_PROFILE 1 (the default with the debug console)");
            if (r.First()) {
                TestConfig(r);
                // bots that stand and don't shoot, so a case is not cut by a death
                r.Cmd("sv_cheats 1; bot_stop 1; bot_dont_shoot 1; mp_respawn_on_death_t 1; mp_respawn_on_death_ct 1; "
                      "mp_ignore_round_win_conditions 1");
                return Wait;
            }
            uintptr_t pawn = 0;
            if (EnemySlot(r.local, pawn)) return Next;
            if (GetTickCount64() - st->lastAdd > 2000) {
                st->lastAdd = GetTickCount64();
                r.Cmd(Read<uint8_t>(r.local + EO::m_iTeamNum) == 2 ? "bot_add_ct" : "bot_add_t");
            }
            return Wait;
        }, 10000 });

        size_t self = r.steps.size();
        DWORD tmo = (DWORD)((secs + warm + 8.f) * 1000.f);   // + up to 3 s for the profiler reset (B8)
        r.steps.push_back({ "case", [st, self, secs, warm](Run& r) -> Res {
            const PerfCase& c = kPerfCases[st->cases[st->ci]];
            if (r.First()) {
                PerfApply(r, st->cases[st->ci]);
                st->phase = 0; st->at = GetTickCount64();
                r.Out("perf %s: %s, %.1f s after %.1f s warm-up", c.name, c.what, secs, warm);
                return Wait;
            }
            if (st->phase == 0) {
                if (GetTickCount64() - st->at < (ULONGLONG)(warm * 1000.f)) return Wait;
                // every zone registered by now (a zone registers on its first call)
                st->zones.clear(); st->iTick = st->iFrame = st->iPanel = -1;
                int n = Profile::g_count.load();
                if (n > Profile::kMaxZones) n = Profile::kMaxZones;
                for (int i = 0; i < n; ++i) {
                    Profile::Zone* z = &Profile::g_zones[i];
                    if (!z->name || !z->thread) continue;
                    ZoneTrack t; t.z = z; t.Start();
                    if (!strcmp(z->name, "tick") && !strcmp(z->thread, "game"))          st->iTick = (int)st->zones.size();
                    if (!strcmp(z->name, "frame") && !strcmp(z->thread, "render"))       st->iFrame = (int)st->zones.size();
                    if (!strcmp(z->name, "testoverlay") && !strcmp(z->thread, "render")) st->iPanel = (int)st->zones.size();
                    st->zones.push_back(t);
                }
                st->phase = 2; st->at = GetTickCount64();
                return Wait;
            }
            // T44 B8: sampling starts right after a profiler report reset of both "tick" and
            // "frame", so the first, partial report second (and its worst values, which may be
            // from before the case) is never in the numbers; up to 3 s, then it starts anyway
            if (st->phase == 2) {
                for (ZoneTrack& t : st->zones) t.Sample();
                bool tickReset = st->iTick >= 0 && st->zones[st->iTick].resets > 0;
                bool frameReset = st->iFrame >= 0 && st->zones[st->iFrame].resets > 0;
                bool late = GetTickCount64() - st->at > 3000;
                if (!(tickReset && frameReset) && !late) return Wait;
                if (late) r.Out("perf %s: no profiler reset of tick / frame within 3 s: sampling starts anyway (worst values may include up to 1 s before the case)", c.name);
                for (ZoneTrack& t : st->zones) { t.Start(); t.clean = !late; }
                st->phase = 1; st->at = GetTickCount64();
                return Wait;
            }
            for (ZoneTrack& t : st->zones) t.Sample();
            if (GetTickCount64() - st->at < (ULONGLONG)(secs * 1000.f)) return Wait;

            ZoneTrack none;
            const ZoneTrack& tk = st->iTick >= 0 ? st->zones[st->iTick] : none;
            const ZoneTrack& fr = st->iFrame >= 0 ? st->zones[st->iFrame] : none;
            const ZoneTrack& pn = st->iPanel >= 0 ? st->zones[st->iPanel] : none;
            double panel = pn.calls > 0 && fr.calls > 0 ? (double)pn.sum * Profile::UsPerTick() / (double)fr.calls : 0.0;
            double frameAvg = fr.AvgUs() - panel;
            // the rest, for the log: every zone's average per own call, then its worst
            std::string detail;
            for (const ZoneTrack& t : st->zones) {
                if (&t == &tk || &t == &fr || t.calls <= 0) continue;
                char b[96]; snprintf(b, sizeof(b), " %s/%s %.0f (%.0f)", t.z->thread, t.z->name, t.AvgUs(), t.WorstUs());
                if (detail.size() < 700) detail += b;
            }
            r.Out("perf %s: tick %.1f us avg (worst %.0f, %lld calls) | frame %.1f us avg without the test panel (%.1f with it; worst %.0f, %lld frames) | profiler resets seen %d/%d |%s",
                  c.name, tk.AvgUs(), tk.WorstUs(), (long long)tk.calls, frameAvg, fr.AvgUs(), fr.WorstUs(), (long long)fr.calls,
                  tk.resets, fr.resets, detail.c_str());
            // (the worst values are from after the reset sampling waited for: in the case only)
            float tAvg = r.ParamF("tick_avg", c.tickAvg), tMax = r.ParamF("tick_max", c.tickMax);
            float fAvg = r.ParamF("frame_avg", c.frameAvg), fMax = r.ParamF("frame_max", c.frameMax);
            double ticksPerSec = tk.calls / (double)secs, framesPerSec = fr.calls / (double)secs;
            r.AddCheck(tk.calls >= (long long)(secs * 32.f), "perf %s: CreateMove sampled %lld calls in %.0f s (%.0f/s; >= 32/s: half the tick rate)",
                       c.name, (long long)tk.calls, secs, ticksPerSec);
            r.AddCheck(fr.calls >= (long long)(secs * 10.f), "perf %s: Present sampled %lld frames in %.0f s (%.0f/s; >= 10/s)",
                       c.name, (long long)fr.calls, secs, framesPerSec);
            r.AddCheck(tk.calls > 0 && tk.AvgUs() <= tAvg, "perf %s: CreateMove (our part) %.1f us avg per call <= %.0f (%s)",
                       c.name, tk.AvgUs(), tAvg, c.tickAvg > 100.f ? "provisional" : "ROADMAP budget");
            r.AddCheck(tk.calls > 0 && tk.WorstUs() <= tMax, "perf %s: CreateMove worst call %.0f us <= %.0f (provisional)", c.name, tk.WorstUs(), tMax);
            r.AddCheck(fr.calls > 0 && frameAvg <= fAvg, "perf %s: Present (our part, test panel %.1f us off) %.1f us avg per frame <= %.0f (ROADMAP budget)",
                       c.name, panel, frameAvg, fAvg);
            r.AddCheck(fr.calls > 0 && fr.WorstUs() <= fMax, "perf %s: Present worst frame %.0f us <= %.0f (provisional; test panel included)",
                       c.name, fr.WorstUs(), fMax);
            if (++st->ci < st->cases.size()) { r.Goto(self); return Wait; }
            return Next;
        }, tmo });
    }

    // ---------------------------------------------------------------- scenario "legit"
    // The legit aimbot (features/Aimbot.hpp, Config aimbot_*) against one still enemy bot
    // `dist` units in front (default 400). Per case the view is put `off` degrees (yaw) away
    // from the bot's aim point with setang, then the aimbot key is "held" for `ms` (default
    // 1500) through Aimbot::g_testKeyUntil (CS2 is unfocused during a run, the real key never
    // reads down). The bot's aim point is Aimbot::AimPoint (head, or the visible part).
    //
    // Smoothing: each CreateMove call moves the view by 1 - (1 - 1/smooth)^(64 dt) of what is
    // left (dt = real time since its last call; 1/64 on the first call of a hold), so after a
    // real time T the error left is at least e0 * (1 - 1/smooth)^(64 T + 1). Checked on every
    // tick from the hold's start (cumulative: the per-call dt windows do not line up with the
    // ticks), with 5 % on the exponent and 0.1 deg for the head bone's idle sway. Not faster =
    // "respects smoothing"; converged = it really aims.
    struct LegitCase { const char* name; const char* what; bool enabled, key, rage; float fov, smooth, off; bool acts; };
    inline const LegitCase kLegitCases[] = {
        { "off",      "aimbot off, key held, target 3 deg away",                    false, true,  false, 5.f,  8.f,  3.f, false },
        { "nokey",    "aimbot on, key not held, target 3 deg away",                 true,  false, false, 5.f,  8.f,  3.f, false },
        { "smooth1",  "smooth 1 (one step), target 3 deg away",                     true,  true,  false, 5.f,  1.f,  3.f, true },
        { "smooth8",  "smooth 8 (the default), target 4 deg away",                  true,  true,  false, 10.f, 8.f,  4.f, true },
        { "smooth20", "smooth 20 (the slowest), target 8 deg away",                 true,  true,  false, 10.f, 20.f, 8.f, true },
        { "outside",  "FOV 5, target 9 deg away (outside the FOV)",                 true,  true,  false, 5.f,  8.f,  9.f, false },
        { "rage_on",  "ragebot on too (no autofire): it replaces the legit aimbot", true,  true,  true,  10.f, 8.f,  4.f, false },
    };

    struct LegitState {
        std::vector<int> cases;
        size_t ci = 0;
        Vector3 spot{}; float yaw = 0.f;
        int botSlot = 0, idxMode = 0, placeTries = 0;
        Vector3 target{};
        ULONGLONG lastAdd = 0, lastPlace = 0, stillSince = 0;
        // per case
        int phase = 0;              // 0 settle the view, 1 hold
        ULONGLONG at = 0;
        Vector3 want{}, view0{};
        LONG aim0 = 0;
        int64_t qpc0 = 0;
        float e0 = 0.f, eLast = 0.f, eMin = 1e9f, viewMove = 0.f, worstExcess = 0.f, backMax = 0.f;
        int ticks = 0, tooFast = 0, back = 0, convergedAt = -1;
        double tooFastT = 0.0;
    };

    inline Vector3 LegitTargetAngle(Run& r, int slot, uintptr_t pawn) {
        Vector3 eye = r.ctx ? r.ctx->eye : EyePos(r.local);
        Vector3 p = Aimbot::AimPoint(pawn, slot);
        return Aimbot::CalcAngle(eye, p);
    }

    inline void LegitConfig(const LegitCase& c, const Run& r) {
        TestConfig(r);
        g_cfg.aimbot_enabled = c.enabled;
        g_cfg.aimbot_fov = c.fov;
        g_cfg.aimbot_smooth = c.smooth;
        g_cfg.aimbot_silent = false;
        g_cfg.aimbot_vis_only = true;
        g_cfg.aimbot_team_check = true;
        g_cfg.aimbot_no_nade = false;          // whatever is in hand
        g_cfg.rage_enabled = c.rage;
        g_cfg.rage_autofire = false;           // rage_on: no shots, the camera must still not move
        g_cfg.rage_fov = 180.f;
        ApplyCfgOverrides(r);
    }

    inline void BuildLegit(Run& r) {
        auto st = std::make_shared<LegitState>();
        {
            std::string want = r.Param("cases", "");
            for (int k = 0; k < (int)(sizeof(kLegitCases) / sizeof(kLegitCases[0])); ++k)
                if (want.empty() || ("," + want + ",").find(std::string(",") + kLegitCases[k].name + ",") != std::string::npos)
                    st->cases.push_back(k);
        }
        float dist = r.ParamF("dist", 400.f);
        if (!(dist >= 100.f && dist <= 2000.f)) dist = 400.f;
        // the server state setup changes, back to the game's defaults at the end (T44 C1;
        // mp_freezetime stays 0: the next run's own setup sets the round state it needs)
        r.cleanup.push_back("bot_kick; bot_stop 0; bot_dont_shoot 0; mp_respawn_on_death_t 0; mp_respawn_on_death_ct 0; "
                            "mp_ignore_round_win_conditions 0; mp_autoteambalance 1; mp_limitteams 2");
        int holdMs = r.ParamI("ms", 1500);
        if (holdMs < 300 || holdMs > 10000) holdMs = 1500;

        // 0 setup + a spot with `dist` + 64 units clear ahead (the view yaw first, then 45 deg steps)
        r.steps.push_back({ "setup", [st, dist](Run& r) -> Res {
            if (st->cases.empty()) return r.Failf("no known case in cases=%s", r.Param("cases", ""));
            if (!Console::Ok()) return r.Failf("console commands unavailable (see the [console] line at injection)");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first (offline with bots)");
            if (!Trace::Ok()) return r.Failf("engine trace unavailable (the spot check and the aimbot's visibility need it)");
            TestConfig(r);
            r.Cmd("bot_kick; bot_quota_mode normal; bot_quota 0");
            r.Cmd("sv_cheats 1; mp_ignore_round_win_conditions 1; mp_respawn_on_death_t 1; mp_respawn_on_death_ct 1; "
                  "mp_autoteambalance 0; mp_limitteams 0; bot_dont_shoot 1; bot_stop 1; mp_freezetime 0");
            Vector3 o = GetAbsOrigin(r.local), eye = EyePos(r.local), low = o;
            low.z += 40.f;
            float yaw0 = ViewAngles(r.client).y;
            for (int k = 0; k < 8; ++k) {
                float yaw = Aimbot::AngleDiff(yaw0 + 45.f * k, 0.f);
                float fe = FreeDist(r.local, eye, yaw, dist + 64.f), fl = FreeDist(r.local, low, yaw, dist + 64.f);
                if (fe >= dist + 32.f && fl >= dist + 32.f) {
                    st->spot = o; st->yaw = yaw;
                    r.Out("spot (%.0f %.0f %.0f) yaw %.1f: %.0f units clear", o.x, o.y, o.z, yaw, fe);
                    return Next;
                }
            }
            return r.Failf("no direction with %.0f units clear from here (stand in the open, e.g. de_nuke Outside)", dist + 32.f);
        }, 3000 });

        // 1 one enemy bot
        r.steps.push_back({ "bots", [st](Run& r) -> Res {
            if (r.StepMs() < 600) return Wait;   // the kick above
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            if (!slot) {
                if (GetTickCount64() - st->lastAdd > 2000) {
                    st->lastAdd = GetTickCount64();
                    r.Cmd(Read<uint8_t>(r.local + EO::m_iTeamNum) == 2 ? "bot_add_ct" : "bot_add_t");
                }
                return Wait;
            }
            st->botSlot = slot;
            r.Out("enemy bot in slot %d", slot);
            return Next;
        }, 10000 });

        // 2 place: the player on the spot, the bot `dist` in front, still for 600 ms
        r.steps.push_back({ "place", [st, dist](Run& r) -> Res {
            const float kDeg = 0.017453292f;
            auto placeBot = [&](int slot) {
                int idx = st->idxMode == 1 ? slot - 1 : slot;   // setpos_player's index: as tests/Scenarios.hpp PlaceBot
                r.Cmd("setpos_player %d %.1f %.1f %.1f 256", idx, st->target.x, st->target.y, st->spot.z + 16.f);
                st->lastPlace = GetTickCount64();
                ++st->placeTries;
            };
            if (r.First()) {
                st->target = Vector3(st->spot.x, st->spot.y, 0.f) + Vector3(cosf(st->yaw * kDeg), sinf(st->yaw * kDeg), 0.f) * dist;
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->spot.x, st->spot.y, st->spot.z, st->yaw);
                st->placeTries = 0; st->stillSince = 0;
                placeBot(st->botSlot);
                return Wait;
            }
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            if (!slot) { st->stillSince = 0; return Wait; }
            st->botSlot = slot;
            if (Dist2D(GetAbsOrigin(pawn), st->target) > 32.f) {
                st->stillSince = 0;
                if (GetTickCount64() - st->lastPlace > 700) {
                    if (st->placeTries >= 2 && st->placeTries % 2 == 0) st->idxMode ^= 1;
                    placeBot(slot);
                }
                return Wait;
            }
            if (!st->stillSince) st->stillSince = GetTickCount64();
            if (GetTickCount64() - st->stillSince < 600) return Wait;
            r.Out("bot at %.0f units, still", Dist2D(GetAbsOrigin(pawn), st->spot));
            return Next;
        }, 10000 });

        // 3 the cases (Goto itself per case)
        size_t self = r.steps.size();
        r.steps.push_back({ "case", [st, self, holdMs](Run& r) -> Res {
            const LegitCase& c = kLegitCases[st->cases[st->ci]];
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            if (!slot) return r.Failf("%s: the enemy bot is gone", c.name);
            Vector3 view = r.ctx ? r.ctx->view : ViewAngles(r.client);
            if (r.First()) {
                Aimbot::g_testKeyUntil = 0;
                LegitConfig(c, r);
                Vector3 t = LegitTargetAngle(r, slot, pawn);
                st->want = Vector3(t.x, Aimbot::AngleDiff(t.y + c.off, 0.f), 0.f);
                r.Cmd("setang %.3f %.3f 0", st->want.x, st->want.y);
                st->phase = 0; st->at = GetTickCount64();
                r.Out("legit %s: %s (enabled %d, key %d, FOV %.0f, smooth %.0f, rage %d)", c.name, c.what, c.enabled, c.key, c.fov, c.smooth, c.rage);
                return Wait;
            }
            if (st->phase == 0) {
                // the view on the requested angle (setang lands a tick or two later), the key still up
                if (GetTickCount64() - st->at < 300 || Aimbot::FOVDist(view, st->want) > 0.2f) {
                    if (GetTickCount64() - st->at > 3000)
                        return r.Failf("%s: setang did not take (view %.2f %.2f, wanted %.2f %.2f; sv_cheats?)", c.name, view.x, view.y, st->want.x, st->want.y);
                    return Wait;
                }
                Vector3 t = LegitTargetAngle(r, slot, pawn);
                st->phase = 1; st->at = GetTickCount64();
                st->view0 = view; st->aim0 = Aimbot::g_aimTicks; st->qpc0 = Profile::Now();
                st->e0 = st->eLast = Aimbot::FOVDist(view, t); st->eMin = st->e0;
                st->viewMove = st->worstExcess = st->backMax = 0.f;
                st->ticks = st->tooFast = st->back = 0; st->convergedAt = -1; st->tooFastT = 0.0;
                if (c.key) Aimbot::g_testKeyUntil = GetTickCount64() + 150;   // the aimbot runs right after this step, same call
                return Wait;
            }
            if (c.key) Aimbot::g_testKeyUntil = GetTickCount64() + 150;
            Vector3 t = LegitTargetAngle(r, slot, pawn);
            float e = Aimbot::FOVDist(view, t);
            double T = (Profile::Now() - st->qpc0) * Profile::UsPerTick() * 1e-6;
            ++st->ticks;
            st->viewMove = (std::max)(st->viewMove, Aimbot::FOVDist(view, st->view0));
            if (c.acts) {
                float f = c.smooth < 1.f ? 1.f : c.smooth;
                double keep = 1.0 - 1.0 / f;
                float floorE = (float)(st->e0 * pow(keep, 64.0 * T * 1.05 + 1.0)) - 0.1f;
                if (e < floorE) {
                    if (!st->tooFast) st->tooFastT = T;
                    ++st->tooFast;
                    st->worstExcess = (std::max)(st->worstExcess, floorE - e);
                }
                if (e > st->eLast + 0.1f) { ++st->back; st->backMax = (std::max)(st->backMax, e - st->eLast); }
                if (st->convergedAt < 0 && e <= 0.5f) st->convergedAt = st->ticks;
            }
            st->eLast = e;
            st->eMin = (std::min)(st->eMin, e);
            if (GetTickCount64() - st->at < (ULONGLONG)holdMs) return Wait;

            Aimbot::g_testKeyUntil = 0;
            LONG aimed = Aimbot::g_aimTicks - st->aim0;
            r.Out("legit %s: start %.2f deg off, end %.2f (min %.2f), view moved %.2f deg, aimed calls %ld, %d ticks in %.2f s%s",
                  c.name, st->e0, e, st->eMin, st->viewMove, (long)aimed, st->ticks, T,
                  st->convergedAt >= 0 ? (", within 0.5 deg after tick " + std::to_string(st->convergedAt)).c_str() : "");
            if (c.acts) {
                r.AddCheck(st->e0 > 0.5f && st->e0 < c.fov, "legit %s: the target starts inside the FOV (%.2f deg, FOV %.0f)", c.name, st->e0, c.fov);
                r.AddCheck(aimed > 0, "legit %s: the aimbot aimed (%ld calls)", c.name, (long)aimed);
                r.AddCheck(e <= 0.5f, "legit %s: the view reached the target (%.2f deg left <= 0.5)", c.name, e);
                r.AddCheck(st->tooFast == 0, "legit %s: never faster than smooth %.0f allows (%d ticks over the bound, worst %.2f deg past it, first at %.3f s)",
                           c.name, c.smooth, st->tooFast, st->worstExcess, st->tooFastT);
                r.AddCheck(st->back == 0, "legit %s: always toward the target (%d ticks moved away, worst +%.2f deg)", c.name, st->back, st->backMax);
            } else {
                r.AddCheck(aimed == 0, "legit %s: the aimbot did not act (%ld aimed calls)", c.name, (long)aimed);
                r.AddCheck(st->viewMove < 0.05f, "legit %s: the camera stayed (moved %.3f deg < 0.05)", c.name, st->viewMove);
            }
            if (++st->ci < st->cases.size()) { r.Goto(self); return Wait; }
            return Next;
        }, (DWORD)(holdMs + 5000) });

        r.steps.push_back({ "done", [](Run& r) -> Res {
            Aimbot::g_testKeyUntil = 0;
            (void)r;
            return Next;
        }, 1000 });
    }

    // ---------------------------------------------------------------- scenario "life_probe"
    // tests/lifecycle.py runs it after every map change / reconnect / reinject: the hooks are
    // live (their profiler zones count calls over `secs`, default 1.5 s; WndProc is ours), and a
    // "life:" line with the process memory and our own counters (lifecycle.py also reads the
    // memory from outside, which survives the eject).
    // Floors: CreateMove >= 32 calls/s (it runs at least once per 64 Hz tick: half of that);
    // Present >= 10 frames/s (the runner keeps unfocused CS2 at >= 25 with engine_no_focus_sleep
    // 0); OverrideView >= 10 calls/s (once per rendered view).
    inline void BuildLifeProbe(Run& r) {
        struct St { ZoneTrack tick, frame, view; ULONGLONG at = 0; };
        auto st = std::make_shared<St>();
        float secs = r.ParamF("secs", 1.5f);
        if (!(secs >= 0.5f && secs <= 10.f)) secs = 1.5f;
        r.steps.push_back({ "probe", [st, secs](Run& r) -> Res {
            if (r.First()) {
                st->tick.z = FindZone("tick", "game");
                st->frame.z = FindZone("frame", "render");
                st->view.z = FindZone("thirdperson", "view");
                st->tick.Start(); st->frame.Start(); st->view.Start();
                st->at = GetTickCount64();
                return Wait;
            }
            st->tick.Sample(); st->frame.Sample(); st->view.Sample();
            if (GetTickCount64() - st->at < (ULONGLONG)(secs * 1000.f)) return Wait;
            double s = (GetTickCount64() - st->at) / 1000.0;
            auto rate = [&](const ZoneTrack& t) { return t.calls / s; };
            r.AddCheck(st->tick.z && rate(st->tick) >= 32.0, "life: CreateMove hook live: %lld calls in %.1f s (%.0f/s >= 32)%s",
                       (long long)st->tick.calls, s, rate(st->tick), st->tick.z ? "" : " (no \"tick\" profiler zone: SDK_PROFILE 0?)");
            r.AddCheck(st->frame.z && rate(st->frame) >= 10.0, "life: Present hook live: %lld frames in %.1f s (%.0f/s >= 10)%s",
                       (long long)st->frame.calls, s, rate(st->frame), st->frame.z ? "" : " (no \"frame\" profiler zone)");
            r.AddCheck(ThirdPerson::detail::g_ready && st->view.z && rate(st->view) >= 10.0,
                       "life: OverrideView hook live: %lld calls in %.1f s (%.0f/s >= 10)%s", (long long)st->view.calls, s, rate(st->view),
                       !ThirdPerson::detail::g_ready ? " (third person not installed)" : st->view.z ? "" : " (never called)");
            WNDPROC wp = Input::g_hwnd ? reinterpret_cast<WNDPROC>(GetWindowLongPtrA(Input::g_hwnd, GWLP_WNDPROC)) : nullptr;
            HMODULE self = SelfModule(), owner = ModuleOf(reinterpret_cast<const void*>(wp));
            if (wp && owner == self) {
                r.AddCheck(true, "life: WndProc hook live: the window procedure %p is in our module (%p)", (void*)wp, (void*)self);
            } else if (wp && Input::g_hwnd && GetWindowThreadProcessId(Input::g_hwnd, nullptr) == GetCurrentThreadId()) {
                // T44 D5: another module (an overlay, the Steam / Discord hook) subclassed the
                // window after us. Ours is still in the chain if a message sent through the
                // window's procedure reaches it: a VK_F24 down/up (no game binding) sent
                // synchronously from this thread (the window's own) must count as one press in
                // Input (fed only by our hook).
                uint32_t p0 = Input::Presses(VK_F24);
                SendMessageA(Input::g_hwnd, WM_KEYDOWN, VK_F24, 0x00760001);
                SendMessageA(Input::g_hwnd, WM_KEYUP, VK_F24, (LPARAM)0xC0760001);
                bool reached = Input::Presses(VK_F24) != p0;
                r.Out("[INFO] life: the window procedure %p belongs to another module (%p, ours %p): subclassed after us", (void*)wp, (void*)owner, (void*)self);
                r.AddCheck(reached, "life: WndProc hook live: a message through the window's procedure chain reached our hook (%s)",
                           reached ? "F24 press counted" : "F24 press NOT counted: our hook is out of the chain");
            } else {
                r.Out("[INFO] life: the window procedure %p is not in our module (%p, owner %p) and this is not the window's thread: chain not checkable",
                      (void*)wp, (void*)self, (void*)owner);
                r.Env("life: WndProc chain not checkable from this thread (window procedure owned by %p)", (void*)owner);
            }
            r.AddCheck(Chams::g_installed, "life: chams scene draw hook %s", Chams::g_installed ? "installed" : "NOT installed");
            r.AddCheck(GameState::TickAgeMs() < GameState::kTickFreshMs, "life: game ticks running (last %llu ms ago)",
                       (unsigned long long)GameState::TickAgeMs());
            MemInfo m = ProcessMem();
            char map[64] = {};
            GameState::Summary(map, sizeof(map));
            r.Out("life: pid=%lu private_mb=%.1f ws_mb=%.1f peak_ws_mb=%.1f steps_made=%ld chams_pairs=%ld console_cmds=%ld state=%s",
                  GetCurrentProcessId(), m.privMb, m.wsMb, m.peakWsMb, (long)StepAlloc::g_made,
                  (long)Chams::g_pairsMade.load(), (long)Console::g_count, map);
            return Next;
        }, (DWORD)(secs * 1000.f + 3000.f) });
    }

    // ---------------------------------------------------------------- cfg_roundtrip, more steps
    // CfgMigrate: profiles an older / newer / broken build could leave behind (config/ConfigIO.hpp:
    // "loading starts from the defaults and applies every key it recognises with the right type";
    // "version" is written, never read). The expected configs are written out here, not taken
    // from Deserialize.
    inline bool CfgWriteProfile(const char* name, const std::string& text) {
        FILE* f = nullptr;
        if (fopen_s(&f, ConfigIO::PathFor(name).c_str(), "wb") || !f) return false;
        bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
        return (fclose(f) == 0) && ok;
    }

    inline Res CfgMigrate(Run& r) {
        const char* kName = "zz_test_migrate";
        Config base = g_cfg;
        std::string err;

        // 1) an old profile: version 0, only a few fields, fields of a removed build, wrong types
        std::string old =
            "{\n"
            "  \"version\": 0,\n"
            "  \"esp_enabled\": true,\n"
            "  \"aimbot_fov\": 7.5,\n"
            "  \"aimbot_smooth\": 4,\n"
            "  \"rage_hitchance\": 55,\n"
            "  \"glow_range\": \"500\",\n"            // a string for an int: ignored
            "  \"esp_boxes\": 0,\n"                   // a number for a bool: ignored
            "  \"esp_col_enemy\": [1, 0, 0],\n"       // RGB without alpha: ignored
            "  \"removed_feature\": 123,\n"
            "  \"old_list\": [1, 2, 3],\n"
            "  \"old_text\": \"abc\",\n"
            "  \"old_flag\": false,\n"
            "  \"old_null\": null\n"
            "}\n";
        Config want{};
        want.esp_enabled = true; want.aimbot_fov = 7.5f; want.aimbot_smooth = 4.f; want.rage_hitchance = 55.f;
        ConfigIO::Sanitize(want);
        bool wrote = CfgWriteProfile(kName, old);
        g_cfg = base;
        bool loaded = wrote && ConfigIO::Load(kName, err);
        std::string d = loaded ? CfgDiff(g_cfg, want) : "not loaded: " + err;
        int missing = 0;
#define CFG_COUNT_MISSING(f) if (old.find("\"" #f "\"") == std::string::npos) ++missing;
        CFG_FIELDS(CFG_COUNT_MISSING)
#undef CFG_COUNT_MISSING
        r.AddCheck(loaded && d.empty(), "migrate: a version 0 profile with 4 known fields, 5 unknown ones and 3 of the wrong type loads: "
                   "the 4 set, the %d missing at their defaults, the rest ignored%s%s", missing, d.empty() ? "" : "; differs:", d.c_str());

        // 2) a newer build's profile: a higher version, every field we know plus ones we don't
        Config next = Config{};
        next.aimbot_fov = 12.f; next.rage_mindmg = 33; next.chams_material = 3; next.clantag_speed = 2.5f;
        ConfigIO::Sanitize(next);
        std::string text = ConfigIO::Serialize(next);
        size_t v = text.find("\"version\": ");
        if (v != std::string::npos) { size_t e = text.find(',', v); text.replace(v, e - v, "\"version\": 99,\n  \"future_feature\": true,\n  \"future_list\": [0.5, 2]"); }
        g_cfg = base;
        loaded = CfgWriteProfile(kName, text) && ConfigIO::Load(kName, err);
        d = loaded ? CfgDiff(g_cfg, next) : "not loaded: " + err;
        r.AddCheck(loaded && d.empty(), "migrate: a version 99 profile with unknown keys loads every known field as written%s%s", d.empty() ? "" : "; differs:", d.c_str());

        // 3) no version at all
        g_cfg = base;
        loaded = CfgWriteProfile(kName, "{ \"rage_enabled\": true, \"rage_fov\": 30 }") && ConfigIO::Load(kName, err);
        Config want3{}; want3.rage_enabled = true; want3.rage_fov = 30.f; ConfigIO::Sanitize(want3);
        d = loaded ? CfgDiff(g_cfg, want3) : "not loaded: " + err;
        r.AddCheck(loaded && d.empty(), "migrate: a profile without \"version\" loads (2 fields set, the rest defaults)%s%s", d.empty() ? "" : "; differs:", d.c_str());

        // 4) files that must be refused whole, the current settings untouched (no half load)
        struct Bad { const char* what; const char* text; };
        static const Bad kBad[] = {
            { "truncated",                          "{\n  \"version\": 1,\n  \"esp_enabled\": true,\n  \"aimbot_fov\": 7" },
            { "empty",                              "" },
            { "not an object",                      "[1, 2, 3]" },
            { "a nested object (the parser is flat)", "{ \"esp_enabled\": true, \"future\": { \"a\": 1 } }" },
            { "an array of strings",                "{ \"esp_enabled\": true, \"future\": [\"a\"] }" },
            { "trailing garbage",                   "{ \"esp_enabled\": true } x" },
        };
        for (const Bad& b : kBad) {
            Config marker = base;
            marker.aimbot_fov = 13.f;              // something a load would overwrite
            ConfigIO::Sanitize(marker);
            g_cfg = marker;
            std::string e2;
            bool w = CfgWriteProfile(kName, b.text);
            bool l = w && ConfigIO::Load(kName, e2);
            std::string dd = CfgDiff(g_cfg, marker);
            r.AddCheck(w && !l && dd.empty(), "migrate: %s file refused (%s), settings untouched%s%s", b.what,
                       l ? "LOADED" : e2.c_str(), dd.empty() ? "" : "; changed:", dd.c_str());
        }
        g_cfg = base;
        std::string e3;
        bool removed = ConfigIO::Remove(kName, e3);
        r.AddCheck(removed, "migrate: throwaway profile \"%s\" deleted", kName);
        return Next;
    }

    // CfgMenuRoundtrip: every field changed as a menu control would (a new value, then the
    // menu's ranges: ConfigIO::Sanitize), saved, the config reset to the defaults, loaded back:
    // every field must come back exactly (CFG_FIELDS, so a new field is covered with no change).
    inline void CfgMutate(bool& v, int)   { v = !v; }
    inline void CfgMutate(int& v, int i)  { v += 1 + (i % 3); }
    inline void CfgMutate(float& v, int i) { v = v * 0.75f + 0.37f + 0.01f * (i % 7); }
    inline void CfgMutate(float (&v)[4], int i) { for (int k = 0; k < 4; ++k) v[k] = v[k] > 0.5f ? v[k] - 0.3f - 0.01f * (i % 5) : v[k] + 0.3f + 0.01f * k; }
    template<size_t N> inline void CfgMutate(char (&v)[N], int i) { snprintf(v, N, "t42 #%d", i); }

    inline Res CfgMenuRoundtrip(Run& r) {
        const char* kName = "zz_test_menu";
        Config base = g_cfg, def{}, m{};
        int i = 0, fields = 0, changed = 0;
#define CFG_MUT(f) CfgMutate(m.f, i++);
        CFG_FIELDS(CFG_MUT)
#undef CFG_MUT
        ConfigIO::Sanitize(m);
        // how many fields differ from the defaults after the ranges (a field already at a bound may not)
#define CFG_CHANGED(f) ++fields; if (memcmp(&def.f, &m.f, sizeof(m.f)) != 0) ++changed;
        CFG_FIELDS(CFG_CHANGED)
#undef CFG_CHANGED
        std::string err;
        g_cfg = m;
        bool saved = ConfigIO::Save(kName, err);
        g_cfg = Config{};
        bool loaded = saved && ConfigIO::Load(kName, err);
        std::string d = loaded ? CfgDiff(g_cfg, m) : "not loaded: " + err;
        bool same = loaded && ConfigIO::Serialize(g_cfg) == ConfigIO::Serialize(m);
        r.AddCheck(changed * 2 >= fields, "menu roundtrip: %d of %d fields changed from their defaults (>= half, else the check below says little)", changed, fields);
        r.AddCheck(saved && loaded && d.empty() && same, "menu roundtrip: change -> save -> defaults -> load gives every field back%s%s%s",
                   !saved ? ": save failed " : "", d.empty() ? "" : "; differs:", d.c_str());
        g_cfg = base;
        std::string e2;
        r.AddCheck(ConfigIO::Remove(kName, e2), "menu roundtrip: throwaway profile \"%s\" deleted", kName);
        return Next;
    }
}   // namespace Robust
}   // namespace Tests
