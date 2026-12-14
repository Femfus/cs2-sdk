#pragma once
#include "../debug/Log.hpp"

// In-game test harness (tests/README.md). Compiled in only with SDK_TESTS, which
// follows the debug console by default: a release build (SDK_DEBUG_CONSOLE 0) carries
// none of it, and the hooks call empty stubs.
#ifndef SDK_TESTS
#define SDK_TESTS SDK_DEBUG_CONSOLE
#endif

#if SDK_TESTS
#include <Windows.h>
#include <cstdio>
#include <cstdarg>
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <cmath>
#include "../Config.hpp"
#include "../config/ConfigIO.hpp"
#include "../input/Input.hpp"
#include "../features/ShotLog.hpp"
#include "../features/Movement.hpp"
#include "../features/Aimbot.hpp"
#include "../engine/StepAlloc.hpp"
#include "../engine/Console.hpp"
#include "../engine/GameState.hpp"
#include "../engine/TickContext.hpp"
#include "../interfaces/Schema.hpp"

// tests/Overlay.hpp (included at the end): the in-game panel and shot markers, fed from here
namespace Tests { struct Run; }
// tests/Diag.hpp (included at the end): why a press did not fire / a shot missed / a tick lost speed
namespace Diag {
    inline void Tick(TickContext& ctx);
    inline void Stop();
}
namespace TestOverlay {
    inline void Publish(const Tests::Run& r);
    inline void OnFinish(const Tests::Run& r, int pass, int fail, double secs, const char* failLine, bool gameThread);
    inline void SetCase(int idx, int count, const char* name, const char* desc, const char* params, int want, int logStart);
    inline void OnShotLogReset();   // ShotLog::Reset mid-run (script "setup"): the case counts from 0
    // A request waiting for a map (Tests::OnFrame, render thread): the panel shows it.
    inline void PublishWait(const std::string& line, const char* status, ULONGLONG start, bool done, const char* failLine);
    // Panel frames drawn for the current run, its last rect (x, y, w, h), the screen (w, h)
    // and whether F8 hides it; buf gets the "N panel frames at x,y wxh" text.
    inline int Stats(char* buf, size_t n, float* rect4, float* screen2, bool* hidden);
}

// Runner. A scenario is a named list of steps; each step is a function called once per
// game tick (from hkCreateMove, after the ragebot) until it returns Next (go on), Fail
// (stop the run) or keeps returning Wait past its timeout (= Fail). Nothing ever blocks
// a hook: waiting is "return Wait and look again next tick". Steps run on the game
// thread, so they may send console commands and call the engine trace.
//
// Triggers (all end up in Request(), picked up by the next game tick in a map; outside a map
// OnFrame loads one first: MapWaitFrame below, tests/README.md "Not in a map"):
//   F6  run the default scenario ("rage"), once run.txt / run.py was used this session (T44
//       #17); F7 abort the running one (F8 hides the overlay)
//   %APPDATA%\MollySDK\tests\run.txt: one line "<scenario> [key=value ...]", or "abort",
//       or "eject" (unload the SDK like INSERT), or "set <field> <value>" / "get [field]"
//       (any setting, at once, run or not). Polled from Present every 250 ms and
//       deleted once read, so an agent can drive tests from a shell (tests/run.py).
//   A scenario is a C++ one (tests/Scenarios.hpp) or a script: "<name>.txt", or a name no
//   C++ scenario has, read from %APPDATA%\MollySDK\tests\scripts (tests/Script.hpp; run.py
//   copies tests/scripts there). "cfg.<field>=<value>" in the request sets any setting on
//   top of the scenario's TestConfig; "pin.<field>=<value>" holds it every tick.
// Output: every line goes to the debug console and log.txt; each run also writes
// %APPDATA%\MollySDK\tests\results\<scenario>-<yyyymmdd-hhmmss>.txt, and the last log
// line of a run is always "DONE <scenario> pass=N fail=M env=K result=<path>" (env: cases
// given up for environment reasons, tests/Script.hpp EnvHandle: neither failures nor passes).
// While a run is active the SDK config is the run's own: the SDK defaults (Config{}) plus
// what the scenario and the request's cfg./pin. keys set, never the player's settings.
// The player's own config is put back whole at the end, however the run ends (in memory
// only: autoload.json on disk is never touched). The game's per-tick features run even
// when CS2 is not focused.
namespace Tests {

    enum Res { Next, Wait, Fail };

    struct Run;
    struct Step {
        const char* name;
        std::function<Res(Run&)> fn;
        DWORD timeoutMs;          // 0 = no timeout
    };
    struct Check { bool pass; std::string text; };

    struct Run {
        std::string scenario;
        std::vector<std::pair<std::string, std::string>> params;
        std::vector<Step> steps;
        std::vector<std::string> cleanup;    // console lines sent at the end (pass or fail)
        size_t      i = 0;
        ULONGLONG   runStart = 0, stepStart = 0;
        bool        stepEntered = false;     // false on the first call of a step
        std::vector<Check> checks;
        std::string out;                     // result file text
        std::string failMsg;
        int         env = 0;                 // cases given up for environment reasons (tests/Script.hpp EnvHandle): ENV, not FAIL
        bool        envFail = false;         // failMsg is an environment problem (counted in env, not fail)
        bool        focusSleepOff = false;   // "engine_no_focus_sleep 0" sent at Start (the overlay frame check)
        // Harness-owned restore lines (HarnessCleanup, sent by Finish after `cleanup`). Kept out of
        // `cleanup` on purpose: scenarios assign that list (r.cleanup = {...}), which once dropped
        // the focus-sleep restore (T44 A1). Nothing a scenario does can remove these.
        bool        warm = false;            // the overlay warm-up is over, the first step may run (RunTick)
        // per-tick context (set before every step call)
        int         tick = -1;
        uintptr_t   client = 0, local = 0;
        TickContext* ctx = nullptr;          // this call's context (only valid inside a step)

        ULONGLONG StepMs() const { return GetTickCount64() - stepStart; }
        bool First() const { return !stepEntered; }

        void Out(const char* fmt, ...) {
            char buf[1024];
            va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
            Log::Info("[test] %s", buf);
            out += buf; out += "\r\n";
        }
        void AddCheck(bool pass, const char* fmt, ...) {
            char buf[512];
            va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
            checks.push_back({ pass, buf });
            if (pass) Log::Ok("[test] \x1b[32m[PASS]\x1b[0m %s", buf);
            else      Log::Error("[test] \x1b[31m[FAIL]\x1b[0m %s", buf);
            out += pass ? "[PASS] " : "[FAIL] "; out += buf; out += "\r\n";
        }
        // A check that could not be made for an environment reason (no hidden spot, a dormant
        // bot...): counted as ENV (env, the DONE line's env=), never a silent pass (T44 B2).
        void Env(const char* fmt, ...) {
            char buf[512];
            va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
            ++env;
            Log::Warn("[test] [ENV] %s", buf);
            out += "[ENV] "; out += buf; out += "\r\n";
        }
        Res Failf(const char* fmt, ...) {
            char buf[512];
            va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
            failMsg = buf;
            return Fail;
        }
        bool Cmd(const char* fmt, ...);      // below (notes net_fakelag / net_fakeloss: g_usedFakeLag)
        // The last key=value with this key wins (run.py puts the global ones before a run's
        // own; cfg./pin. ones are applied in order, so the last wins there too).
        const char* Param(const char* key, const char* def) const {
            for (size_t k = params.size(); k-- > 0;) if (params[k].first == key) return params[k].second.c_str();
            return def;
        }
        int   ParamI(const char* key, int def) const   { const char* v = Param(key, nullptr); return v ? atoi(v) : def; }
        float ParamF(const char* key, float def) const { const char* v = Param(key, nullptr); return v ? (float)atof(v) : def; }
        bool        jumped = false;          // the step called Goto this tick
        void Goto(size_t step) { i = step; stepStart = GetTickCount64(); stepEntered = false; jumped = true; }
    };

    // Fills r.steps for a scenario name; false if unknown (tests/Scenarios.hpp).
    inline bool BuildScenario(Run& r);
    inline const char* ScenarioList();
    // A script scenario (tests/Script.hpp): 1 built, 0 no such script, -1 error (r.failMsg).
    inline int BuildScript(Run& r);

    // ---- any setting by name (config/ConfigIO.hpp CFG_FIELDS) ----
    // Text <-> value per field type; every set goes through ConfigIO::Sanitize (the menu's ranges).
    namespace CfgText {
        inline bool Num(const char* s, double& v) {
            char* e = nullptr;
            v = strtod(s, &e);
            if (e == s) return false;
            while (*e == ' ') ++e;
            return !*e && std::isfinite(v);
        }
        inline bool Parse(bool& v, const char* s) {
            if (!_stricmp(s, "1") || !_stricmp(s, "true") || !_stricmp(s, "on"))  { v = true;  return true; }
            if (!_stricmp(s, "0") || !_stricmp(s, "false") || !_stricmp(s, "off")) { v = false; return true; }
            return false;
        }
        inline bool Parse(int& v, const char* s) {
            bool hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
            char* e = nullptr;
            long long x = strtoll(hex ? s + 2 : s, &e, hex ? 16 : 10);
            if (e == (hex ? s + 2 : s) || *e || x < INT_MIN || x > INT_MAX) return false;
            v = (int)x;
            return true;
        }
        inline bool Parse(float& v, const char* s) {
            double d;
            if (!Num(s, d) || d < -3.4e38 || d > 3.4e38) return false;
            v = (float)d;
            return true;
        }
        inline bool Parse(float (&v)[4], const char* s) {   // "r,g,b,a" (0..1)
            float t[4];
            const char* p = s;
            for (int i = 0; i < 4; ++i) {
                char* e = nullptr;
                double d = strtod(p, &e);
                if (e == p || !std::isfinite(d)) return false;
                t[i] = (float)d;
                p = e;
                while (*p == ' ') ++p;
                if (i < 3) { if (*p != ',') return false; ++p; }
            }
            if (*p) return false;
            for (int i = 0; i < 4; ++i) v[i] = t[i];
            return true;
        }
        template<size_t N> inline bool Parse(char (&v)[N], const char* s) { strncpy_s(v, N, s, _TRUNCATE); return true; }

        inline std::string Fmt(bool v)  { return v ? "1" : "0"; }
        inline std::string Fmt(int v)   { return std::to_string(v); }
        inline std::string Fmt(float v) { char b[32]; snprintf(b, sizeof(b), "%g", v); return b; }
        inline std::string Fmt(const float (&v)[4]) { char b[96]; snprintf(b, sizeof(b), "%g,%g,%g,%g", v[0], v[1], v[2], v[3]); return b; }
        template<size_t N> inline std::string Fmt(const char (&v)[N]) { return v; }

        inline const char* Type(bool)  { return "bool: 0/1/on/off"; }
        inline const char* Type(int)   { return "int"; }
        inline const char* Type(float) { return "float"; }
        inline const char* Type(const float (&)[4]) { return "colour r,g,b,a"; }
        template<size_t N> inline const char* Type(const char (&)[N]) { return "text"; }
    }

    // c.<name> = value (then Sanitize). False with err on an unknown name or a bad value
    // (c unchanged then).
    // Test-only switches that are not config fields, as "dbg.<name>" (set / cfg.dbg.<name>=):
    //   dbg.hc_verify 0|1    Ragebot::g_hcVerify: the 2D hit chance against the 3D one on every call
    //   dbg.press_ratio 0|1  Ragebot::g_pressAtRatio: the press step at the ready ratio (1) or at 0
    //   dbg.no_spares 0|1    UserCmd::g_dbgNoSpares: none of the game's spare step objects count
    //                        (only the ones the SDK makes, engine/StepAlloc.hpp)
    //   dbg.no_alloc 0|1     UserCmd::g_dbgNoAlloc: no new step objects (with no_spares: a key
    //                        change gets no step, the state before the allocator)
    //   dbg.rage_anygroup 0|1  Ragebot::g_dbgAnyGroup: the ragebot's old rule, a head / neck point counts
    //                        visible / hit when its line meets any capsule first (T53 baseline)
    //   dbg.bt_force 0|1     Records::g_dbgForce: the ragebot shoots an older record whenever one has a
    //                        visible point (oldest first), even with the live head visible (backtrack tests)
    //   dbg.bt_peek 0|1      Records::g_dbgPeek: the ragebot's live result is dropped, as if the target had
    //                        just stepped behind cover: only older records can be shot (backtrack tests)
    //   dbg.bhop_phase / bhop_model / bhop_lift / bhop_mask / bhop_spam_own / bhop_landlog 0|1:
    //                        the bhop's landing switches (features/Movement.hpp, tests/scripts/bhop_land.txt)
    // Only g_cfg itself sets them (a validating copy doesn't), and only while a run is active
    // (refused otherwise); Start and Finish put them back.
    inline bool DbgSet(bool apply, const char* name, const char* value, std::string& err) {
        bool* knob = !strcmp(name, "dbg.hc_verify") ? &Ragebot::g_hcVerify
                   : !strcmp(name, "dbg.press_ratio") ? &Ragebot::g_pressAtRatio
                   : !strcmp(name, "dbg.no_spares") ? &UserCmd::g_dbgNoSpares
                   : !strcmp(name, "dbg.no_alloc") ? &UserCmd::g_dbgNoAlloc
                   : !strcmp(name, "dbg.rage_anygroup") ? &Ragebot::g_dbgAnyGroup
                   : !strcmp(name, "dbg.bt_force") ? &Records::g_dbgForce
                   : !strcmp(name, "dbg.bt_peek") ? &Records::g_dbgPeek
                   : !strcmp(name, "dbg.rage_mouse1") ? &Ragebot::g_dbgMouse1
                   : !strcmp(name, "dbg.bhop_phase") ? &Movement::g_dbgLandPhase
                   : !strcmp(name, "dbg.bhop_model") ? &Movement::g_dbgLandModel
                   : !strcmp(name, "dbg.bhop_lift") ? &Movement::g_dbgLandLift
                   : !strcmp(name, "dbg.bhop_mask") ? &Movement::g_dbgLandMask
                   : !strcmp(name, "dbg.bhop_spam_own") ? &Movement::g_dbgSpamOwn
                   : !strcmp(name, "dbg.bhop_landlog") ? &Movement::g_dbgLandLog : nullptr;
        if (!knob) { err = std::string("unknown switch \"") + name + "\" (dbg.hc_verify, dbg.press_ratio, dbg.no_spares, dbg.no_alloc, dbg.rage_anygroup, dbg.bt_force, dbg.bt_peek, dbg.rage_mouse1, dbg.bhop_phase, dbg.bhop_model, dbg.bhop_lift, dbg.bhop_mask, dbg.bhop_spam_own, dbg.bhop_landlog)"; return false; }
        if (strcmp(value, "0") && strcmp(value, "1")) { err = std::string("bad value \"") + value + "\" for " + name + " (0 / 1)"; return false; }
        if (apply) {
            *knob = value[0] == '1';
            if (knob == &Ragebot::g_hcVerify) { Ragebot::g_hcEqMax = 0.f; }
        }
        return true;
    }
    // The diag scenario's gate case (tests/Scenarios.hpp BuildDiag): dbg.no_spares without the
    // mouse step DbgMouseStep makes, so a press has no step object at all (T44 R1-1).
    inline bool g_dbgSkipMouseStep = false;
    inline void DbgReset() { Ragebot::g_hcVerify = false; Ragebot::g_pressAtRatio = true; Ragebot::g_dbgAnyGroup = false; Records::g_dbgForce = false; Records::g_dbgPeek = false; UserCmd::g_dbgNoSpares = false; UserCmd::g_dbgNoAlloc = false; g_dbgSkipMouseStep = false; StepAlloc::g_dbgNoRef = false; Ragebot::g_dbgMouse1 = false; Movement::g_dbgLandPhase = false; Movement::g_dbgLandModel = false; Movement::g_dbgLandLift = false; Movement::g_dbgLandMask = false; Movement::g_dbgSpamOwn = false; Movement::g_dbgLandLog = false; }

    inline bool Active();
    inline bool CfgSet(Config& c, const char* name, const char* value, std::string& err) {
        if (!strncmp(name, "dbg.", 4)) {
            // Outside a run a switch would stay on into real play (DbgMouseStep edits every
            // real command under dbg.no_spares): refused then (T44 #6). Start resets them all.
            if (&c == &g_cfg && !Active()) { err = std::string(name) + ": dbg.* switches only during a run (put cfg." + name + "= in the request)"; return false; }
            return DbgSet(&c == &g_cfg, name, value, err);
        }
        Config t = c;
#define CFG_SET(f) if (!strcmp(name, #f)) {                                                              \
            if (!CfgText::Parse(t.f, value)) {                                                        \
                err = std::string("bad value \"") + value + "\" for " #f " (" + CfgText::Type(t.f) + ")"; \
                return false;                                                                         \
            }                                                                                         \
            ConfigIO::Sanitize(t); c = t; return true;                                                \
        }
        CFG_FIELDS(CFG_SET)
#undef CFG_SET
        err = std::string("unknown setting \"") + name + "\" (python tests/run.py list)";
        return false;
    }
    inline bool CfgGet(const Config& c, const char* name, std::string& out) {
#define CFG_GETTXT(f) if (!strcmp(name, #f)) { out = CfgText::Fmt(c.f); return true; }
        CFG_FIELDS(CFG_GETTXT)
#undef CFG_GETTXT
        return false;
    }
    inline std::vector<const char*> CfgNames() {
        std::vector<const char*> v;
#define CFG_NAME(f) v.push_back(#f);
        CFG_FIELDS(CFG_NAME)
#undef CFG_NAME
        return v;
    }

    // "cfg.<field>=<value>" (prefix "cfg.") or "pin.<field>=<value>" (prefix "pin.") params of
    // the request onto g_cfg. False with err on the first bad one.
    inline bool ApplyCfgParams(const Run& r, const char* prefix, std::string& err) {
        size_t n = strlen(prefix);
        for (auto& p : r.params) {
            if (p.first.compare(0, n, prefix) != 0) continue;
            if (!CfgSet(g_cfg, p.first.c_str() + n, p.second.c_str(), err)) { err = p.first + ": " + err; return false; }
        }
        return true;
    }
    // TestConfig (tests/Scenarios.hpp) ends with this: the request's settings win over the
    // scenario's starting config (validated at Start, so errors are ignored here).
    inline void ApplyCfgOverrides(const Run& r) { std::string e; ApplyCfgParams(r, "cfg.", e); ApplyCfgParams(r, "pin.", e); }

    // ---- movement conditions (script verbs crouch / walk / bhop / jump / move / strafe /
    // circle, tests/Script.hpp): applied to every command by ApplyMove, before Movement and
    // the ragebot, so they see them as the player's input, and they keep going while other
    // steps (fire) run. Reset at the end of a run.
    constexpr uint64_t kInDuck  = 1ull << 2;     // CS2 InputBitMask_t IN_DUCK
    constexpr uint64_t kInSpeed = 1ull << 16;    // IN_SPEED (walk)
    inline uint64_t g_condKeys = 0;              // "move <keys>": held buttons
    inline float    g_condFwd = 0.f, g_condLeft = 0.f;   // their analog values
    inline bool     g_condCrouch = false, g_condWalk = false, g_condBhop = false, g_condCircle = false;
    inline int      g_condStrafe = 0, g_condStrafeT0 = -1;     // A / D alternating, ticks per side
    inline int      g_condJumpEvery = 0, g_condJumpT0 = -1;    // a fresh jump press every N ticks
    inline bool     g_condJumpReq = false;                     // one jump (2 ticks held)
    inline int      g_condJumpTill = -1;
    inline uint64_t g_condPrev = 0, g_condRel = 0;             // held last tick / let go (released a few ticks)
    inline int      g_condRelTick = -1;
    inline float    g_condTurn = 0.f;                          // "turn": view yaw degrees per tick (setang)
    inline bool     g_condTurnInit = false;
    inline float    g_condTurnYaw = 0.f, g_condTurnPitch = 0.f;

    inline void CondReset() {
        g_condKeys = 0; g_condFwd = g_condLeft = 0.f;
        g_condCrouch = g_condWalk = g_condBhop = g_condCircle = false;
        g_condStrafe = 0; g_condStrafeT0 = -1; g_condJumpEvery = 0; g_condJumpT0 = -1;
        g_condJumpReq = false; g_condJumpTill = -1; g_condPrev = g_condRel = 0; g_condRelTick = -1;
        g_condTurn = 0.f; g_condTurnInit = false;
    }

    // A held / let-go key the way the game writes it (SetHeld: bits + a subtick step), but
    // only for the step buttons the server takes (single bits in 0xE1F: attack, jump, duck,
    // w, s, a, d, attack2). Any other (IN_SPEED walk, IN_USE): the button bits only, like
    // Ragebot::SetWalk; a command carrying a step of such a button loses all its steps.
    constexpr uint64_t kStepButtons = 0xE1F;
    inline void HoldKey(UserCmd::Cmd& cmd, uint64_t bit, bool held) {
        if (bit & kStepButtons) { cmd.SetHeld(bit, held); return; }
        uint64_t b = cmd.Buttons(), c = cmd.ChangedMask();
        bool was = ((b ^ c) & bit) != 0;   // held by the last command
        cmd.RemoveSteps(bit);
        cmd.SetButtonBits(bit, held, was != held);
    }

    inline void ApplyCond(TickContext& ctx) {
        if (!(g_condKeys || g_condCrouch || g_condWalk || g_condBhop || g_condCircle || g_condStrafe ||
              g_condJumpEvery || g_condJumpReq || g_condJumpTill >= 0 || g_condPrev || g_condRel)) return;
        const uint64_t L = UserCmd::IN_MOVELEFT, R = UserCmd::IN_MOVERIGHT;
        int t = ctx.tick;
        uint64_t want = g_condKeys;
        float f = g_condFwd, l = g_condLeft;
        bool analog = (g_condKeys & UserCmd::kMoveKeys) != 0;
        if (g_condCrouch) want |= kInDuck;
        if (g_condWalk)   want |= kInSpeed;
        if (g_condBhop)   want |= UserCmd::IN_JUMP;
        if (g_condCircle) { want = (want & ~(L | R)) | L; l = 1.f; analog = true; }
        else if (g_condStrafe > 0) {
            if (g_condStrafeT0 < 0 || t < g_condStrafeT0) g_condStrafeT0 = t;
            bool left = ((t - g_condStrafeT0) / g_condStrafe) % 2 == 0;
            want = (want & ~(L | R)) | (left ? L : R);
            l = left ? 1.f : -1.f; analog = true;
        }
        if (g_condJumpEvery > 0) {
            if (g_condJumpT0 < 0 || t < g_condJumpT0) g_condJumpT0 = t;
            if ((t - g_condJumpT0) % g_condJumpEvery < 2) want |= UserCmd::IN_JUMP;
        }
        if (g_condJumpReq) { g_condJumpReq = false; g_condJumpTill = t + 2; }
        if (g_condJumpTill >= 0) {
            if (t < g_condJumpTill && t >= g_condJumpTill - 2) want |= UserCmd::IN_JUMP;
            else g_condJumpTill = -1;
        }
        uint64_t gone = g_condPrev & ~want;
        if (gone) { g_condRel |= gone; g_condRelTick = t; }
        g_condRel &= ~want;
        if (g_condRel && (t - g_condRelTick > 16 || t < g_condRelTick)) g_condRel = 0;
        g_condPrev = want;
        for (int b = 0; b < 64; ++b) {
            uint64_t bit = 1ull << b;
            if (want & bit)            HoldKey(ctx.cmd, bit, true);
            else if (g_condRel & bit)  HoldKey(ctx.cmd, bit, false);
        }
        if (analog) ctx.cmd.SetMove(f, l);
    }

    // ---- state ----
    inline SRWLOCK      g_reqLock = SRWLOCK_INIT;
    inline std::string  g_request;           // pending "<scenario> k=v ..." / "abort"
    // g_run is used by the game thread (OnCreateMove, PreCmd) and freed by Finish, which may
    // also run on the render thread (a stalled run, OnFrame) or the unload thread (Shutdown).
    // Everything that touches g_run holds g_runLock (never held while waiting on another
    // thread; the render thread only ever tries it).
    inline SRWLOCK      g_runLock = SRWLOCK_INIT;
    inline std::unique_ptr<Run> g_run;       // under g_runLock
    inline volatile bool g_active = false;   // a run is going (read by the hooks)
    inline volatile bool g_waiting = false;  // a request waits for a map load (MapWaitFrame, render thread)
    constexpr ULONGLONG kSpawnWaitMs = 20000; // after that load: in the map this long without a live pawn, start anyway
    inline volatile bool g_eject  = false;   // "eject" requested through run.txt
    inline volatile bool g_shutdown = false; // unloading: no new runs (Shutdown)
    inline const char* volatile g_abortWhy = nullptr;   // abort the run at the next game tick (Shutdown)
    inline volatile ULONGLONG g_lastTickMs = 0;
    // Run time the overlay floor does not count (OnFrame, render thread; reset at Start):
    // frame gaps > 250 ms, and frames while not InMap or with no game tick for 500 ms.
    inline volatile ULONGLONG g_ovIdleMs = 0;
    inline volatile LONG g_runsStarted = 0;  // Start calls (OnFrame: was the waiting request taken?)
    inline Config       g_savedCfg;
    // ragebot cost while a run is active (hkCreateMove)
    inline int64_t      g_rageQpc = 0, g_rageMaxQpc = 0;
    inline int          g_rageCalls = 0;
    // weapon to select through the command (entity index): "slot1" / "use" go through the
    // game's input and do nothing while CS2 is not focused. ApplyCmd puts it in
    // base.weaponselect (has bit 0x400) of each command until the step clears it.
    inline int          g_weaponSelect = 0;
    // Keys the run "holds" (tests/README.md: the game runs unfocused, so its own commands
    // carry no keys): PreCmd writes them into every command before the features run, the
    // way the game writes a held key (UserCmd::Cmd::SetHeld). Keys let go are released
    // with a step for a few ticks (until the server has seen it). g_holdMove: forward /
    // left analog values too (what W / A set).
    inline uint64_t     g_holdButtons = 0, g_releaseButtons = 0;
    inline int          g_releaseTick = -1;
    inline bool         g_holdMove = false;
    inline float        g_holdForward = 0.f, g_holdLeft = 0.f;
    // Held keys that got no step for want of the command's first step object (the field had
    // none and the class can't be checked: engine/StepAlloc.hpp, no RTTI vtable) on more than
    // kNoStepTicks ticks in a row: the run can't move the player, an environment problem until
    // someone presses a key in CS2 (the game then makes step objects). Logged once; Finish
    // reports the run's failures as ENV then. Reset at Start.
    constexpr int kNoStepTicks = 32;
    inline int  g_noStepTicks = 0;
    inline bool g_noStepEnv = false;
    inline void NoStepObjectsTick(bool dropped) {
        g_noStepTicks = dropped ? g_noStepTicks + 1 : 0;
        if (g_noStepTicks <= kNoStepTicks || g_noStepEnv) return;
        g_noStepEnv = true;
        Log::Warn("[test] [ENV] no subtick step objects yet: focus CS2 and press a key once (held keys got no step on %d ticks in a row)", g_noStepTicks);
    }

    inline bool Active() { return g_active; }

    // net_fakelag / net_fakeloss went out during this session (Run::Cmd sees every console
    // line of a run, scripts' "cmd" included): Finish and Shutdown put both back to 0, so
    // a lagged run never leaves lag for the player's next online match (T44 A2).
    inline volatile bool g_usedFakeLag = false;
    // The run.txt / run.py tooling was used this session (a request, set or get read from
    // run.txt): only then does F6 start a run (T44 #17; the F6 key alone must not start a
    // test on whatever server the player is on).
    inline volatile bool g_toolingUsed = false;

    inline bool Run::Cmd(const char* fmt, ...) {
        char buf[512];
        va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
        if (strstr(buf, "net_fakelag") || strstr(buf, "net_fakeloss")) g_usedFakeLag = true;
        Log::Info("[test] > %s", buf);
        bool ok = Console::Exec(buf);
        // a scenario's own "engine_no_focus_sleep 0" (setup, PushRageSetup, ...) is restored by
        // HarnessCleanup too, even if Start's could not be sent (T44 A1)
        if (ok && strstr(buf, "engine_no_focus_sleep 0")) focusSleepOff = true;
        return ok;
    }

    // ---- where a run may start (T44 A4) ----
    // Every run (F6, run.txt, run.py) only in an -insecure game on its own local listen
    // server. Client-side signals, all required:
    //   1. GetCommandLineA() has "-insecure" (an insecure client cannot join VAC-secured
    //      servers at all: no Valve matchmaking / official / VAC community server).
    //   2. server.dll is loaded in this process (a listen server runs the server in cs2.exe).
    //   3. C_CSGameRules::m_bIsValveDS and m_bIsQueuedMatchmaking are both false.
    //   4. The local player controller is entity index 1: the listen server's host is always
    //      player slot 0 (the server reserves it for the local client before any bot or
    //      remote player joins).
    // Limit (documented in tests/README.md "Safety"): an -insecure community server where the
    // player happens to hold slot 0 and server.dll stayed loaded from an earlier local game
    // passes 2-4; signal 1 already keeps every VAC server out. The net channel's loopback flag
    // would be exact but its engine slot is not verified on this build.
    inline bool InsecureCmdLine() {
        const char* c = GetCommandLineA();
        return c && strstr(c, "-insecure") != nullptr;
    }
    struct ServerKind { bool rulesOk = false, valveDS = false, queuedMM = false; };
    inline ServerKind ReadServerKind(uintptr_t client);   // below ReadRound (same proxy entity)
    inline int ControllerIndex(uintptr_t ctrl) {
        uintptr_t id = ctrl ? Read<uintptr_t>(ctrl + 0x10) : 0;   // CEntityInstance::m_pEntity -> CEntityIdentity (+0x10: handle)
        uint32_t h = id ? Read<uint32_t>(id + 0x10) : 0xFFFFFFFF;
        return h == 0xFFFFFFFF ? -1 : (int)(h & 0x7FFF);
    }
    // nullptr: allowed; else why not (also logged by the caller).
    inline const char* LocalServerBlocker(uintptr_t client, uintptr_t controller, char* buf, size_t n) {
        if (!InsecureCmdLine()) return "CS2 was not started with -insecure";
        if (!GetModuleHandleA("server.dll")) return "no server.dll in this process: not a local listen server";
        ServerKind k = ReadServerKind(client);
        if (!k.rulesOk) return "game rules not readable (cannot tell a local server from a remote one)";
        if (k.valveDS || k.queuedMM) return "a Valve dedicated / matchmaking server";
        int idx = ControllerIndex(controller);
        if (idx != 1) { snprintf(buf, n, "the local player is entity %d, not 1 (the listen server's host): not your own local server", idx); return buf; }
        return nullptr;
    }

    // Hold `buttons` (and the analog move, if move) from the next command on; 0 lets go.
    inline void Hold(uint64_t buttons, bool move = false, float forward = 0.f, float left = 0.f) {
        uint64_t released = g_holdButtons & ~buttons;
        if (released) { g_releaseButtons |= released; g_releaseTick = -1; }
        g_releaseButtons &= ~buttons;
        g_holdButtons = buttons;
        g_holdMove = move; g_holdForward = forward; g_holdLeft = left;
    }
    // simulated movement (ApplyMove, below)
    inline int      g_strafe = 0, g_strafeT0 = -1;
    inline int      g_forceStop = 0;
    inline int      g_fsTick = -1;               // last tick decided
    inline bool     g_fsNow = false;
    inline int      g_fsLeft = 0, g_fsRun = 0, g_fsState = 0;
    inline float    g_fsWx = 0.f, g_fsWy = 0.f;
    inline int      g_fsStates[64] = {};         // stop state per forced tick (Ragebot::StopState)
    inline int      g_fsN = 0;

    inline void ForceStopReset() {
        if (g_fsNow) Log::Info("[test] forced auto-stop end after %d ticks", g_fsRun);
        g_forceStop = 0; g_fsTick = -1; g_fsNow = false; g_fsLeft = g_fsRun = g_fsState = 0; g_fsN = 0;
    }

    inline bool EjectRequested() { return g_eject; }

    inline void Request(const std::string& line) {
        AcquireSRWLockExclusive(&g_reqLock);
        g_request = line;
        ReleaseSRWLockExclusive(&g_reqLock);
    }

    inline std::string Dir(const char* sub = nullptr) {
        char base[MAX_PATH];
        DWORD n = GetEnvironmentVariableA("APPDATA", base, MAX_PATH);
        if (!n || n >= MAX_PATH - 64) return {};
        std::string d = std::string(base) + "\\MollySDK\\tests";
        CreateDirectoryA((std::string(base) + "\\MollySDK").c_str(), nullptr);
        CreateDirectoryA(d.c_str(), nullptr);
        if (sub) { d += "\\"; d += sub; CreateDirectoryA(d.c_str(), nullptr); }
        return d;
    }

    // loaded.txt tells tests/run.py that this build is injected (and which one).
    inline void Init() {
        std::string d = Dir();
        if (d.empty()) return;
        if (FILE* f = fopen((d + "\\loaded.txt").c_str(), "w")) {
            // unload=marker: this build writes unloaded.txt when it is gone (MarkUnloaded)
            fprintf(f, "pid=%lu\nbuild=%s %s\nunload=marker\n", GetCurrentProcessId(), __DATE__, __TIME__);
            fclose(f);
        }
        DeleteFileA((d + "\\run.txt").c_str());   // a stale request from before injection
        DeleteFileA((d + "\\unloaded.txt").c_str());   // the last copy's (MarkUnloaded)
        Log::Info("[test] tests: F6 = run \"rage\", F7 = abort, F8 = hide the overlay, or write \"<scenario> [k=v ...]\" to %s\\run.txt (scenarios: %s; scripts: %s\\scripts\\*.txt)",
                  d.c_str(), ScenarioList(), d.c_str());
    }
    // ---- run lifecycle (game thread, except Finish from the render thread on a stall or
    // from the unload thread; always with g_runLock held) ----
    // canSendCmds: on the game thread (the cleanup lines are sent now); otherwise they go
    // through the window thread (Console::Queue).
    // Lines Finish sends after the run's own cleanup, whatever the scenario did to r.cleanup
    // (T44 A1/A2): the focus-sleep default back, and the network simulation off if any
    // net_fakelag / net_fakeloss went out.
    // ---- the pinned environment (T52) ----
    // Every run (Start) sends these before its scenario's own setup, so a result does not depend
    // on what an earlier run, the lifecycle loop or the main menu left on the server (2026-12-07:
    // bots stopped walking / joining for the rest of a session after main-menu map loads).
    // Scenarios override what they need after it (their setup steps run later). Names and
    // defaults from the CS2 convar list (s2docs, build data); "suite" = not the game's default
    // but the value the suite was written for. pin=0 in the request skips it.
    //   game_type 0 / game_mode 1        classic competitive (the convars' own defaults); applies
    //                                    at the next map load, so every "map" we send has it in
    //                                    front too (MapCmd)
    //   host_timescale 1, physics / movement at the game's defaults
    //   mp_free_armor 0                  default (an armored bot takes less per hit: 2026-12-05)
    //   mp_respawn_immunitytime -1       suite: negative = off (0 is NOT off, tests/Script.hpp setup)
    //   sv_infinite_ammo 1, mp_freezetime 0   suite (every setup sets them)
    //   mp_teammates_are_enemies 0, damage scales 1, weapon_accuracy_nospread 0: defaults
    //   bot_stop 1 / bot_dont_shoot 1    suite: bot_quota is left alone (scenarios kick / add their
    //                                    own bots), so bots an earlier run left can be there; with
    //                                    0 / 0 they walked up and shot the player, and the damage
    //                                    slowed the movement tests (stop_phys, antiaim, 2026-12-08).
    //                                    Scenarios that need a walking bot set bot_stop 0 themselves
    //                                    (rage_moving, botmove on, env bot_move, the mimic target).
    //   other bot behaviour cvars at their defaults; bot_all_weapons undoes bot_knives_only (a
    //   command with no convar to reset).
    //   bot_quota_mode normal            default; a competitive map load (game_mode 1) leaves it
    //                                    "competitive", where one bot_add_ct gave 2 enemy bots
    //                                    (2026-12-08, T64: rage_settings / rage_safe / aw_acc failed,
    //                                    the second unposed bot got shot). Every bot setup that kicks
    //                                    sends it again ("bot_kick; bot_quota_mode normal; bot_quota 0"):
    //                                    a map load inside a run (spot -> de_nuke) sets it back.
    inline constexpr const char* kPinMode = "game_type 0; game_mode 1";
    inline const char* const kPinned[] = {
        kPinMode,
        "sv_cheats 1; host_timescale 1",
        "sv_gravity 800; sv_jump_impulse 301.99338; sv_accelerate 5.5; sv_airaccelerate 12; sv_air_max_wishspeed 30; "
        "sv_friction 5.2; sv_stopspeed 80; sv_maxspeed 320; sv_maxvelocity 3500; sv_wateraccelerate 10; sv_waterfriction 1; "
        "sv_staminamax 80; sv_autobunnyhopping 0; sv_enablebunnyhopping 0",
        "mp_free_armor 0; mp_respawn_immunitytime -1; sv_infinite_ammo 1; mp_freezetime 0; mp_teammates_are_enemies 0; "
        "weapon_accuracy_nospread 0; mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1",
        "bot_stop 1; bot_freeze 0; bot_zombie 0; bot_dont_shoot 1; bot_ignore_players 0; bot_ignore_enemies 0; bot_crouch 0; "
        "bot_strafe 0; bot_walk 0; bot_flipout 0; bot_mimic 0; bot_mimic_yaw_offset 180; bot_join_after_player 1; bot_join_team any; bot_quota_mode normal; bot_all_weapons",
    };
    // A "map" console line with the pinned game type / mode in front (they apply at the load).
    inline std::string MapCmd(const std::string& map) { return std::string(kPinMode) + "; map " + map; }
    inline void ApplyPinned(Run& r) {
        if (!r.ParamI("pin", 1)) { r.Out("pinned environment: skipped (pin=0)"); return; }
        int sent = 0;
        for (const char* l : kPinned) sent += r.Cmd("%s", l) ? 1 : 0;
        r.Out("pinned environment: %d/%zu line(s) sent (game_type 0, game_mode 1, defaults; tests/README.md \"Pinned environment\")",
              sent, sizeof(kPinned) / sizeof(kPinned[0]));
    }

    inline std::vector<std::string> HarnessCleanup(const Run& r) {
        std::vector<std::string> v;
        if (r.focusSleepOff) v.push_back("engine_no_focus_sleep 50");
        if (g_usedFakeLag) v.push_back("net_fakelag 0; net_fakeloss 0");
        return v;
    }
    inline void Finish(bool aborted, const char* why, bool canSendCmds) {
        Run& r = *g_run;
        AcquireSRWLockExclusive(&ConfigIO::g_cfgLock);   // not torn by a menu edit (menu/Menu.hpp Render)
        g_cfg = g_savedCfg;                      // the player's config back
        ConfigIO::g_testRunActive = false;       // the menu's profile Save / Load back on
        ReleaseSRWLockExclusive(&ConfigIO::g_cfgLock);
        Aimbot::g_testKeyUntil = 0;              // the test aimbot key ends with the run (T44 A3)
        DbgReset();                              // test-only switches (DbgSet) back
        g_weaponSelect = 0;
        Hold(0);
        g_strafe = 0; g_strafeT0 = -1;
        CondReset();
        ForceStopReset();
        Movement::g_testHold = false;
        Movement::g_testYawRef = 0;
        Movement::g_testClassic = 0;
        ShotLog::g_enabled = false;
        ShotLog::g_noSpread = false;
        Diag::Stop();                            // the diag scenario's probe press, if one was armed
        ServerLog::Disable();                    // server truth ("truth on") ends with the run
        // Off the game thread (a stall, the unload thread) the lines go through the window
        // thread (Console::Queue, like MapWait's "map"): it pumps at the main menu too, where no
        // game tick would ever send them (T44 A2).
        std::vector<std::string> lines = r.cleanup, harness = HarnessCleanup(r);
        lines.insert(lines.end(), harness.begin(), harness.end());
        if (!harness.empty()) r.Out("harness cleanup: %zu line(s) after the run's own (%s%s)", harness.size(),
                                    r.focusSleepOff ? "focus sleep" : "", g_usedFakeLag ? (r.focusSleepOff ? ", net_fakelag/loss 0" : "net_fakelag/loss 0") : "");
        if (canSendCmds) for (auto& c : lines) r.Cmd("%s", c.c_str());
        else for (auto& c : lines) { Log::Info("[test] > %s (cleanup, through the window thread)", c.c_str()); Console::Queue(c.c_str()); }
        g_usedFakeLag = false;                   // after the sends (Run::Cmd sets it on the "0" line too)
        // the overlay really drew (tests/Overlay.hpp): frames of this run's panel, its rect
        if (r.tick >= 0) {
            char ov[160]; float rc[4] = {}, scr[2] = {}; bool hidden = false;
            int frames = TestOverlay::Stats(ov, sizeof(ov), rc, scr, &hidden);
            double sAll = (GetTickCount64() - r.runStart) / 1000.0;
            // the floor counts only time the game was in a map, ticking and presenting frames
            // (T44 R1-13): a map load / loading screen / no-tick stretch inside a run draws no
            // panel frames and made the floor fail on a fine overlay
            double idle = g_ovIdleMs / 1000.0;
            double s = sAll - idle > 0.0 ? sAll - idle : 0.0;
            bool on = r.ParamI("overlay", 1) != 0 && !hidden;
            r.Out("overlay: %s (overlay=%d%s, %.1f s, %.1f s of it without ticks / frames / map)", ov, r.ParamI("overlay", 1), hidden ? ", hidden by F8" : "", sAll, idle);
            if (on) {
                // ~30 fps x run time, a little under (unfocused frame rate), less 2 frames for
                // the first panel frame's lag (it only matters on short runs). Only when Start
                // could send "engine_no_focus_sleep 0": without it an unfocused game draws ~20 fps.
                // A run is never shorter than the warm-up (RunTick: kWarmFrames frames or
                // kWarmMs first), so a run whose steps take 0 s still has frames to count.
                int rate = (int)(25.0 * s) - 2;
                int want = r.focusSleepOff && rate > 1 ? rate : 1;
                bool inside = frames > 0 && rc[2] > 0.f && rc[3] > 0.f && rc[0] >= 0.f && rc[1] >= 0.f &&
                              rc[0] + rc[2] <= scr[0] + 0.5f && rc[1] + rc[3] <= scr[1] + 0.5f;
                r.AddCheck(frames > 0 && frames >= want, "overlay: panel drawn in %d frames (> 0, >= %d%s)", frames, want,
                           r.focusSleepOff ? " = 25/s less 2" : ": engine_no_focus_sleep not sent, no frame rate floor");
                r.AddCheck(inside, "overlay: panel rect %.0f,%.0f %.0fx%.0f inside the screen %.0fx%.0f", rc[0], rc[1], rc[2], rc[3], scr[0], scr[1]);
            } else r.AddCheck(frames == 0, "overlay: hidden, panel drawn in %d frames (== 0)", frames);
        }
        int pass = 0, fail = 0;
        for (auto& c : r.checks) (c.pass ? pass : fail)++;
        if (g_noStepEnv) {                       // held keys moved nothing (NoStepObjectsTick): not the project's failures
            r.Env("no subtick step objects yet: focus CS2 and press a key once (%d failed check(s) of this run counted as ENV)", fail);
            r.env += fail; fail = 0;
        }
        char buf[600] = "";
        if (aborted || !r.failMsg.empty()) {
            bool env = !aborted && (r.envFail || g_noStepEnv);   // an environment problem: visible, but not a project failure
            if (env) ++r.env; else ++fail;
            snprintf(buf, sizeof(buf), "%s at step %zu/%zu \"%s\": %s", aborted ? "ABORTED" : env ? "ENV" : "FAILED",
                     r.i + 1, r.steps.size(), r.i < r.steps.size() ? r.steps[r.i].name : "-",
                     why ? why : r.failMsg.c_str());
            if (env) Log::Warn("[test] [ENV] %s", buf);
            else Log::Error("[test] \x1b[31m[FAIL]\x1b[0m %s", buf);
            r.out += env ? "[ENV] " : "[FAIL] "; r.out += buf; r.out += "\r\n";
        }
        double secs = (GetTickCount64() - r.runStart) / 1000.0;
        char tail[256];
        if (r.env) snprintf(tail, sizeof(tail), "%s: %d passed, %d failed, %d ENV (environment, not counted as failures) in %.1f s",
                            r.scenario.c_str(), pass, fail, r.env, secs);
        else snprintf(tail, sizeof(tail), "%s: %d passed, %d failed in %.1f s", r.scenario.c_str(), pass, fail, secs);
        r.out += tail; r.out += "\r\n";

        // result file
        std::string path;
        std::string d = Dir("results");
        if (!d.empty()) {
            SYSTEMTIME t; GetLocalTime(&t);
            // a script's name without ".txt", anything but [A-Za-z0-9_-] as '_'
            std::string base = r.scenario.substr(0, 64);
            if (base.size() > 4 && !_stricmp(base.c_str() + base.size() - 4, ".txt")) base.resize(base.size() - 4);
            for (char& ch : base) if (!isalnum((unsigned char)ch) && ch != '_' && ch != '-') ch = '_';
            char name[128];
            snprintf(name, sizeof(name), "\\%s-%04d%02d%02d-%02d%02d%02d.txt", base.c_str(),
                     t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            path = d + name;
            if (FILE* f = fopen(path.c_str(), "wb")) { fwrite(r.out.data(), 1, r.out.size(), f); fclose(f); }
            else path.clear();
        }
        (fail ? Log::Error : Log::Ok)("[test] %s", tail);
        Log::Info("DONE %s pass=%d fail=%d env=%d result=%s", r.scenario.c_str(), pass, fail, r.env, path.empty() ? "-" : path.c_str());
        TestOverlay::OnFinish(r, pass, fail, secs, buf, canSendCmds);   // the panel's result (tests/Overlay.hpp)
        g_active = false;
        g_run.reset();
    }

    inline void Start(const std::string& line, uintptr_t client, uintptr_t local, uintptr_t controller) {
        auto r = std::make_unique<Run>();
        // "<scenario> k=v k=v"
        size_t p = 0;
        auto next = [&](std::string& tok) {
            while (p < line.size() && isspace((unsigned char)line[p])) ++p;
            size_t s = p;
            while (p < line.size() && !isspace((unsigned char)line[p])) ++p;
            tok = line.substr(s, p - s);
            return !tok.empty();
        };
        std::string tok;
        if (!next(r->scenario)) return;
        while (next(tok)) {
            size_t eq = tok.find('=');
            if (eq == std::string::npos) r->params.push_back({ tok, "1" });
            else r->params.push_back({ tok.substr(0, eq), tok.substr(eq + 1) });
        }
        InterlockedIncrement(&g_runsStarted);
        // Only on the local listen server of an -insecure game (T44 A4, LocalServerBlocker):
        // F6, run.txt and run.py all come through here. Refused before anything is touched.
        char whyBuf[160];
        if (const char* why = LocalServerBlocker(client, controller, whyBuf, sizeof(whyBuf))) {
            Log::Error("[test] \x1b[31m[FAIL]\x1b[0m %s: refused: %s (tests run only on your own local server of an -insecure game)", r->scenario.c_str(), why);
            Log::Info("DONE %s pass=0 fail=1 env=0 result=refused", r->scenario.c_str());
            return;
        }
        r->runStart = r->stepStart = GetTickCount64();
        r->client = client; r->local = local;
        DbgReset();                              // no dbg.* switch from an earlier session carries in (T44 #6)
        StepAlloc::ClearOurs();                  // dbg.no_spares: only objects made from here on (T44 #12)
        g_noStepTicks = 0; g_noStepEnv = false;  // NoStepObjectsTick: this run's own
        Diag::Stop();                            // a probe press of an earlier run, if one was left (T44 #11)
        // The player's config is saved whole and the run starts from the SDK defaults
        // (Config{}), never from what the player set in the menu / with "set" / a profile:
        // the scenario (TestConfig, its steps, a script's "set") and the request's cfg./pin.
        // keys go on top. Finish puts the saved copy back on every ending (pass, fail, abort,
        // stall, eject). Whole-struct copies: new Config fields are covered without a list here.
        // Under ConfigIO::g_cfgLock: the menu draws (and edits) under it, so the copy is never
        // torn by a menu write on the render thread (T44 #8).
        AcquireSRWLockExclusive(&ConfigIO::g_cfgLock);
        g_savedCfg = g_cfg;
        g_cfg = Config{};
        ConfigIO::g_testRunActive = true;        // the menu's profile Save / Load off (T44 #7)
        ReleaseSRWLockExclusive(&ConfigIO::g_cfgLock);
        g_run = std::move(r);
        g_active = true;
        g_rageQpc = g_rageMaxQpc = 0; g_rageCalls = 0;
        g_ovIdleMs = 0;
        Run& run = *g_run;
        run.Out("==== test \"%s\" (%s) ====", run.scenario.c_str(), line.c_str());
        // settings from the request: checked here (a typo fails the run at once), applied now
        // and again at the end of TestConfig, "pin." ones every tick (PreCmd)
        std::string err;
        if (!ApplyCfgParams(run, "cfg.", err) || !ApplyCfgParams(run, "pin.", err)) {
            run.failMsg = err;
            Finish(false, nullptr, false);
            return;
        }
        // every run: the frame rate up while CS2 is unfocused (the overlay frame check in
        // Finish needs >= 25 frames/s), back to the game's default (50 ms) at the end
        // (the restore is HarnessCleanup's, not a `cleanup` line: scenarios assign that list)
        run.focusSleepOff = run.Cmd("engine_no_focus_sleep 0");
        ApplyPinned(run);                        // T52: the same server every run, before the scenario's own setup
        bool isScript = run.scenario.size() > 4 && !_stricmp(run.scenario.c_str() + run.scenario.size() - 4, ".txt");
        if (isScript || !BuildScenario(run)) {
            run.steps.clear();
            int s = BuildScript(run);
            if (s == 0) run.failMsg = std::string("unknown scenario and no script ") + run.scenario + (isScript ? "" : ".txt") +
                                      " in " + Dir("scripts") + "; scenarios: " + ScenarioList();
            if (s <= 0) Finish(false, nullptr, false);
        }
    }

    // run.txt "set <field> <value>" / "get [field]": answered at once (render thread, like
    // the menu's own edits), with or without a run. Without a run it changes the player's
    // config (it stays, but the next run starts from the defaults, not from it); while a run
    // is active it changes the run's config only (the player's comes back at the end, and a
    // menu edit or profile load made during a run is lost the same way). Answer lines: "CFG <field> = <value>"
    // or "CFG error: ...", then "CFG END".
    inline void CfgCommand(const std::string& line) {
        char verb[8] = {}, field[64] = {};
        int used = 0;
        sscanf_s(line.c_str(), "%7s %63s %n", verb, (unsigned)sizeof(verb), field, (unsigned)sizeof(field), &used);
        std::string v, err;
        if (!strcmp(verb, "set")) {
            std::string value = used > 0 && used <= (int)line.size() ? line.substr(used) : "";
            while (!value.empty() && isspace((unsigned char)value.back())) value.pop_back();
            if (!field[0] || value.empty()) Log::Warn("CFG error: usage: set <field> <value>");
            else {
                AcquireSRWLockExclusive(&ConfigIO::g_cfgLock);   // a whole-struct write (CfgSet): not torn by Start / Finish
                bool ok = CfgSet(g_cfg, field, value.c_str(), err);
                if (ok) CfgGet(g_cfg, field, v);
                ReleaseSRWLockExclusive(&ConfigIO::g_cfgLock);
                if (!ok) Log::Warn("CFG error: %s", err.c_str());
                else Log::Info("CFG %s = %s%s", field, v.c_str(), g_active ? " (this run only)" : "");
            }
        } else if (!field[0]) {
            for (const char* n : CfgNames()) { CfgGet(g_cfg, n, v); Log::Info("CFG %s = %s", n, v.c_str()); }
        } else if (CfgGet(g_cfg, field, v)) Log::Info("CFG %s = %s", field, v.c_str());
        else Log::Warn("CFG error: unknown setting \"%s\"", field);
        Log::Info("CFG END");
    }

    // ---- command checks for the bug-fix scripts (tests/scripts/fixes.txt) ----
    // Spare step objects: every object of the command's subtick step list behind current_size
    // must be empty (protobuf's Clear() empties the ones the game had; ours are emptied by
    // UserCmd::Raw::ClearStep). Read at PreCmd: after the game built the command, before any
    // feature, so what is behind current_size is what the last call on this command object
    // (ours, all features done) left there.
    inline volatile LONG g_spareCalls = 0;    // calls with at least one spare object
    inline volatile LONG g_spareObjs = 0;     // spare objects checked
    inline volatile LONG g_spareStale = 0;    // spare objects not empty
    inline volatile LONG g_spareStaleCalls = 0;
    // Buttons the server holds (simulated from each tick's sent command: the changed bits
    // take the value's state, the others stay): IN_ATTACK / IN_SPEED per tick, with the local
    // player's life state of that tick.
    inline uint64_t g_simHeld = 0;
    inline uintptr_t g_simCmd = 0;            // the last tick's command (read at the next tick: its final state)
    inline int       g_simTick = -1;
    inline bool      g_simAlive = false;
    inline volatile LONG g_simTicks = 0, g_simDeadTicks = 0, g_simDeadAttack = 0, g_simDeadSpeed = 0;
    inline volatile LONG g_simDeaths = 0, g_simDeathsHeld = 0;   // alive -> dead; with attack / walk held on the last alive tick
    inline volatile LONG g_simAfterRespawnAttack = 0;           // ticks after a respawn (first 64) with attack held, no press of ours
    inline int       g_simRespawnTick = -1;
    inline bool      g_simPrevHeldAlive = false;
    // T52 (move_env "aa_water"): the last finished tick's sent angles against that tick's camera,
    // with the pawn's water level read before the features ran (what AntiAim::LocalCanAA reads)
    // and whether anti-aim was on in the config then. Filled by FixChecks at the next tick.
    // The level is kept per call too (last / min / max): at the waterline re-prediction flips
    // it within one tick (0.008 on the first call, 0.000 on the last), and the sent command is
    // the last call's.
    inline Vector3   g_simView{};
    inline float     g_simWater = -1.f;           // -1: unknown (no pawn / m_flWaterLevel unresolved)
    inline bool      g_simAaOn = false;
    inline float     g_simWaterLast = -1.f, g_simWaterMin = -1.f, g_simWaterMax = -1.f;   // over the tick's calls
    inline int       g_simCalls = 0;
    struct SentTick { int tick = -1; bool ok = false, aaOn = false; float water = -1.f, waterLast = -1.f, waterMin = -1.f, waterMax = -1.f; int calls = 0; Vector3 sent{}, view{}; };
    inline SentTick  g_lastSent;                  // game thread only

    inline bool SpareStepEmpty(const CSubtickMoveStep* st) {
        return !st || (st->has_bits == 0 && st->button == 0 && !st->pressed && st->when == 0.f &&
                       st->analog_forward_delta == 0.f && st->analog_left_delta == 0.f &&
                       st->pitch_delta == 0.f && st->yaw_delta == 0.f);
    }
    // n spare objects, s of them not empty; false on a fault / bad list
    inline bool CountSpares(uintptr_t c, int& n, int& s) {
        n = s = 0;
        __try {
            CBaseUserCmdPB* base = UserCmd::Raw::Base(c);
            if (!base) return false;
            auto& f = base->subtick_moves;
            if (!f.rep) return true;
            int cur = f.current_size, alloc = f.rep->allocated_size;
            if (cur < 0 || cur > UserCmd::kMaxSteps || alloc < 0 || alloc > UserCmd::kMaxSteps) return false;
            for (int i = cur; i < alloc; ++i) { ++n; if (!SpareStepEmpty(f.rep->elements[i])) ++s; }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    inline bool ReadButtons(uintptr_t c, uint64_t& value, uint64_t& changed) {
        __try { value = *UserCmd::Raw::Value(c); changed = *UserCmd::Raw::Changed(c); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // Step objects of each tick's final command (read at the next tick, FixChecks), for the
    // movement scenarios: when held keys do not move the player, whether the commands had an
    // object for the key steps. Game thread only; KsReset / KsLine around a walk.
    struct KeyStepStats {
        int ticks = 0, keyStep = 0, noSpare = 0, mouse = 0, valueKeys = 0, liveMax = 0, objsMin = 1 << 30;
    };
    inline KeyStepStats g_ks;
    inline void KsReset() { g_ks = KeyStepStats{}; }
    inline void KsLine(char* out, size_t sz) {
        const KeyStepStats& k = g_ks;
        snprintf(out, sz, "cmd steps over %d ticks: movement key step %d, button state with movement keys %d, no spare object %d, live mouse step %d, live <= %d, objects >= %d; step objects made %ld (allocator %s), steps dropped %ld",
                 k.ticks, k.keyStep, k.valueKeys, k.noSpare, k.mouse, k.liveMax, k.ticks ? k.objsMin : 0,
                 (long)StepAlloc::g_made, StepAlloc::Ok() ? "on" : (StepAlloc::g_tried ? "off" : "unused"), (long)UserCmd::g_stepsDropped);
    }
    inline void KsCount(uintptr_t c) {
        __try {
            CBaseUserCmdPB* base = UserCmd::Raw::Base(c);
            if (!base) return;
            auto& f = base->subtick_moves;
            int n = f.current_size, alloc = f.rep ? f.rep->allocated_size : 0;
            if (n < 0 || n > UserCmd::kMaxSteps || alloc < 0 || alloc > UserCmd::kMaxSteps || (n > 0 && !f.rep)) return;
            bool key = false, mouse = false;
            for (int i = 0; i < n; ++i) {
                const CSubtickMoveStep* st = f.rep->elements[i];
                if (!st) continue;
                if (UserCmd::Raw::IsKeyStep(st)) key = true;
                if (st->has_bits & (CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA)) mouse = true;
            }
            ++g_ks.ticks;
            if (key) ++g_ks.keyStep;
            if (mouse) ++g_ks.mouse;
            if (alloc <= n) ++g_ks.noSpare;
            if (*UserCmd::Raw::Value(c) & UserCmd::kMoveKeys) ++g_ks.valueKeys;
            if (n > g_ks.liveMax) g_ks.liveMax = n;
            if ((alloc > n ? alloc : n) < g_ks.objsMin) g_ks.objsMin = alloc > n ? alloc : n;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    inline void FixChecks(TickContext& ctx) {
        if (!ctx.cmd.Ok()) return;
        uintptr_t c = ctx.cmd.C();
        int n = 0, s = 0;
        if (CountSpares(c, n, s) && n > 0) {
            InterlockedIncrement(&g_spareCalls);
            InterlockedAdd(&g_spareObjs, n);
            if (s) { InterlockedAdd(&g_spareStale, s); InterlockedIncrement(&g_spareStaleCalls); }
        }
        auto waterNow = [&]() { return ctx.pawn && AntiAim::m_flWaterLevel ? Read<float>(ctx.pawn + AntiAim::m_flWaterLevel) : -1.f; };
        if (ctx.tick >= 0 && ctx.tick == g_simTick) {   // a later call of the same tick
            float w = waterNow();
            g_simWaterLast = w; g_simWaterMin = fminf(g_simWaterMin, w); g_simWaterMax = fmaxf(g_simWaterMax, w); ++g_simCalls;
            return;
        }
        if (ctx.tick < 0) return;
        // a new tick: the last tick's command is final now
        uint64_t v = 0, ch = 0;
        if (g_simCmd && g_simTick >= 0) KsCount(g_simCmd);
        if (g_simCmd && g_simTick >= 0) {
            UserCmd::Cmd prev; prev.cmd = reinterpret_cast<void*>(g_simCmd);
            g_lastSent.tick = g_simTick;
            g_lastSent.ok = prev.ViewAngles(g_lastSent.sent);
            g_lastSent.view = g_simView; g_lastSent.water = g_simWater; g_lastSent.aaOn = g_simAaOn;
            g_lastSent.waterLast = g_simWaterLast; g_lastSent.waterMin = g_simWaterMin; g_lastSent.waterMax = g_simWaterMax; g_lastSent.calls = g_simCalls;
        }
        if (g_simCmd && g_simTick >= 0 && ReadButtons(g_simCmd, v, ch)) {
            constexpr uint64_t kMask = UserCmd::IN_ATTACK | (1ull << 16);   // IN_SPEED
            g_simHeld = (g_simHeld & ~ch) | (v & ch);
            // a value bit the server sees set counts as held too (some paths send it without the changed bit)
            uint64_t held = (g_simHeld | v) & kMask;
            InterlockedIncrement(&g_simTicks);
            if (!g_simAlive) {
                InterlockedIncrement(&g_simDeadTicks);
                if (held & UserCmd::IN_ATTACK) InterlockedIncrement(&g_simDeadAttack);
                if (held & (1ull << 16)) InterlockedIncrement(&g_simDeadSpeed);
            } else if (g_simRespawnTick >= 0 && g_simTick - g_simRespawnTick < 64 && (held & UserCmd::IN_ATTACK) &&
                       !(g_cfg.rage_enabled)) {
                InterlockedIncrement(&g_simAfterRespawnAttack);
            }
            if (g_simAlive) g_simPrevHeldAlive = held != 0;
        }
        bool alive = ctx.pawn && ctx.alive;
        if (g_simTick >= 0 && g_simAlive && !alive) { InterlockedIncrement(&g_simDeaths); if (g_simPrevHeldAlive) InterlockedIncrement(&g_simDeathsHeld); }
        if (g_simTick >= 0 && !g_simAlive && alive) g_simRespawnTick = ctx.tick;
        g_simCmd = c; g_simTick = ctx.tick; g_simAlive = alive;
        g_simView = ctx.view;
        g_simWater = waterNow();
        g_simWaterLast = g_simWaterMin = g_simWaterMax = g_simWater; g_simCalls = 1;
        g_simAaOn = g_cfg.aa_enabled;
    }

    // dbg.no_spares: the command's first spare object becomes a live mouse step (angle deltas
    // 0 at when 0.5, as the game writes one for mouse input), and UserCmd::g_dbgNoSpares hides
    // the others: the state the tests met after a long session (antiaim "off" walked 0.0
    // units, stop_phys never got up to speed), where a key step only fits onto that step.
    inline void DbgMouseStep(uintptr_t c) {
        __try {
            CBaseUserCmdPB* base = UserCmd::Raw::Base(c);
            if (!base) return;
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (!f.rep || n < 0 || n >= f.rep->allocated_size || n >= f.total_size || n >= UserCmd::kMaxSteps) return;
            for (int i = 0; i < n; ++i)
                if (f.rep->elements[i] && UserCmd::Raw::AngleOnly(f.rep->elements[i])) return;   // has one
            CSubtickMoveStep* st = f.rep->elements[n];
            if (!st) return;
            UserCmd::Raw::SetAngleStep(st, 0.5f);
            f.current_size = n + 1;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // hkCreateMove, right after the context is built, before any feature: the held keys.
    inline void PreCmd(TickContext& ctx) {
        FixChecks(ctx);
        if (UserCmd::g_dbgNoSpares && !g_dbgSkipMouseStep && ctx.cmd.Ok()) { ctx.cmd.Touch(); DbgMouseStep(ctx.cmd.C()); }
        if (g_active) {                                   // "pin.<field>=" held every tick
            AcquireSRWLockExclusive(&g_runLock);
            if (g_run) { std::string e; ApplyCfgParams(*g_run, "pin.", e); }
            ReleaseSRWLockExclusive(&g_runLock);
        }
        if (!(g_holdButtons | g_releaseButtons) && !g_holdMove) return;
        if (!ctx.cmd.Ok()) return;
        LONG nc0 = StepAlloc::g_noClass;
        for (int b = 0; b < 64; ++b) {
            uint64_t bit = 1ull << b;
            if (g_holdButtons & bit)         HoldKey(ctx.cmd, bit, true);
            else if (g_releaseButtons & bit) HoldKey(ctx.cmd, bit, false);
        }
        NoStepObjectsTick(StepAlloc::g_noClass != nc0 && !StepAlloc::g_dbgNoRef);   // not the "steps" fresh case's forced state
        if (g_holdMove) ctx.cmd.SetMove(g_holdForward, g_holdLeft);
        if (g_releaseButtons) {
            if (g_releaseTick < 0) g_releaseTick = ctx.tick;
            else if (ctx.tick - g_releaseTick > 16 || ctx.tick < g_releaseTick) g_releaseButtons = 0;
        }
    }

    // hkCreateMove, after PreCmd and before Movement / Ragebot: movement a test run
    // simulates (the features then see it as the player's).
    //   g_strafe > 0: A / D held alternately, g_strafe ticks each (left first), with the
    //     analog value, the way the game writes a held key (SetHeld + SetMove).
    //   g_forceStop 1 (Quick) / 2 (Full): the ragebot's auto-stop path runs as if a target
    //     held the shot back (Ragebot::StopPre / StopDecide / StopApply, the real code), with
    //     no bot needed (scenario stop_phys). The ragebot must be off then: its own state is
    //     kept here between ticks and given back to it only around the calls, so its "off"
    //     path (Reset -> StopEnd) does not end the stop every call. 0 ends it (one end line).
    inline void ApplyMove(TickContext& ctx) {
        if (!g_active || !ctx.cmd.Ok() || !ctx.pawn) return;
        ApplyCond(ctx);                          // script movement conditions (above)
        if (g_strafe > 0) {
            if (g_strafeT0 < 0 || ctx.tick < g_strafeT0) g_strafeT0 = ctx.tick;
            bool left = ((ctx.tick - g_strafeT0) / g_strafe) % 2 == 0;
            ctx.cmd.SetHeld(UserCmd::IN_MOVELEFT, left);
            ctx.cmd.SetHeld(UserCmd::IN_MOVERIGHT, !left);
            ctx.cmd.SetMove(0.f, left ? 1.f : -1.f);
        }
        if (g_forceStop <= 0) { if (g_fsNow) ForceStopReset(); return; }
        // hand the stop state to the ragebot's functions, take it back after
        int cfgSave = g_cfg.rage_autostop;
        g_cfg.rage_autostop = g_forceStop;
        Ragebot::g_stopNow = g_fsNow; Ragebot::g_stopLeft = g_fsLeft; Ragebot::g_stopRun = g_fsRun;
        Ragebot::g_stopState = g_fsState; Ragebot::g_stopWx = g_fsWx; Ragebot::g_stopWy = g_fsWy;
        if (ctx.tick != g_fsTick) {
            g_fsTick = ctx.tick;
            Ragebot::StopPre(ctx);
            Ragebot::StopDecide(ctx, true, true, false);
            if (g_fsN < 64) g_fsStates[g_fsN++] = Ragebot::g_stopNow ? Ragebot::g_stopState : -1;
        }
        if (Ragebot::g_stopNow) Ragebot::StopApply(ctx);
        g_fsNow = Ragebot::g_stopNow; g_fsLeft = Ragebot::g_stopLeft; g_fsRun = Ragebot::g_stopRun;
        g_fsState = Ragebot::g_stopState; g_fsWx = Ragebot::g_stopWx; g_fsWy = Ragebot::g_stopWy;
        Ragebot::g_stopNow = false; Ragebot::g_stopRun = 0; Ragebot::g_stopLeft = 0;
        g_cfg.rage_autostop = cfgSave;
    }

    // Overlay warm-up: the first step runs once the panel of this run has drawn kWarmFrames
    // frames, or kWarmMs after the start (whichever comes first; at once with overlay=0 or
    // F8). Without it a run whose steps all finish on the first tick (probe, cmd,
    // cfg_roundtrip: 0.0 s) ends before the render thread drew a single frame, and the
    // overlay check in Finish failed although the overlay was fine. A real overlay problem
    // still fails: a released-by-time warm-up leaves too few frames for the floor there.
    constexpr int       kWarmFrames = 3;
    constexpr ULONGLONG kWarmMs = 500;
    inline bool OverlayWarm(const Run& r) {
        char ov[160]; float rc[4] = {}, scr[2] = {}; bool hidden = false;
        int frames = TestOverlay::Stats(ov, sizeof(ov), rc, scr, &hidden);
        if (r.ParamI("overlay", 1) == 0 || hidden || frames >= kWarmFrames) return true;
        if (GetTickCount64() - r.runStart < kWarmMs) return false;
        Log::Warn("[test] overlay warm-up: %d/%d panel frames after %llu ms, the run starts anyway",
                  frames, kWarmFrames, (unsigned long long)kWarmMs);
        return true;
    }

    // ---- round state (game rules) ----
    // The server moves nobody during the freeze time at a round start (C_CSGameRules::
    // m_bFreezePeriod): held keys reach it (button state, steps) and are dropped. After a map
    // load that is the first ~40 s on this setup (measured: right after "map de_nuke" antiaim
    // walked 0.0 units in every case with freeze 1; 20 s later, freeze 0, 135 units), so a run
    // started then failed every movement check. Read through the "cs_gamerules" proxy entity
    // (CEntityIdentity + 0x20: designer name) -> C_CSGameRulesProxy::m_pGameRules.
    struct RoundState { bool ok = false, freeze = false, warmup = false, valveDS = false, queuedMM = false; };
    inline RoundState ReadRound(uintptr_t client) {
        static int s_idx = -1;
        static int32_t oRules = -2, oFreeze = 0, oWarm = 0, oValve = 0, oQueued = 0;
        RoundState rs;
        if (!client) return rs;
        if (oRules == -2) {
            oRules  = Schema::Offset("C_CSGameRulesProxy", "m_pGameRules");
            oFreeze = Schema::Offset("C_CSGameRules", "m_bFreezePeriod");
            oWarm   = Schema::Offset("C_CSGameRules", "m_bWarmupPeriod");
            oValve  = Schema::Offset("C_CSGameRules", "m_bIsValveDS");
            oQueued = Schema::Offset("C_CSGameRules", "m_bIsQueuedMatchmaking");
        }
        if (oRules <= 0 || oFreeze <= 0) return rs;
        auto isRules = [client](int i) {
            uintptr_t id = GetIdentity(client, i);
            uintptr_t n = id ? Read<uintptr_t>(id + 0x20) : 0;
            if (!n || !Read<uintptr_t>(id)) return false;
            char buf[16] = {};
            for (int k = 0; k < 15; ++k) { buf[k] = Read<char>(n + k); if (!buf[k]) break; }
            return strcmp(buf, "cs_gamerules") == 0;
        };
        if (s_idx < 0 || !isRules(s_idx)) {
            s_idx = -1;
            for (int i = 1; i < 4096 && s_idx < 0; ++i) if (isRules(i)) s_idx = i;
            if (s_idx < 0) return rs;
        }
        uintptr_t rules = Read<uintptr_t>(GetEntityByIndex(client, s_idx) + oRules);
        if (!rules) return rs;
        rs.ok = true;
        rs.freeze = Read<bool>(rules + oFreeze);
        rs.warmup = oWarm > 0 && Read<bool>(rules + oWarm);
        // unknown offsets count as "Valve" (fail closed: LocalServerBlocker refuses)
        rs.valveDS  = oValve <= 0 || Read<bool>(rules + oValve);
        rs.queuedMM = oQueued <= 0 || Read<bool>(rules + oQueued);
        return rs;
    }
    inline ServerKind ReadServerKind(uintptr_t client) {
        RoundState rs = ReadRound(client);
        ServerKind k; k.rulesOk = rs.ok; k.valveDS = rs.valveDS; k.queuedMM = rs.queuedMM;
        return k;
    }

    // Before a run starts (RunTick): what it still waits for, or nullptr (start). "cmd" never
    // waits (it is how the server gets set up). Right after a map load (the request waited
    // for it, or the map is < kFreshMapMs old) the local player may still sit in team select:
    // wait for a live pawn (jointeam 2 every 3 s while unassigned / spectating, the way the
    // scripts' "map" line does), up to kSpawnWaitMs in the map. Any run: wait out the freeze
    // time (up to kFreezeWaitMs; freezewait=0 in the request: no wait). After either limit
    // the run starts anyway and the scenario says what is missing.
    constexpr ULONGLONG kFreshMapMs = 60000, kFreezeWaitMs = 90000;
    // When the freeze wait began; 0 = not waiting. Cleared when the wait ends either way
    // (freeze over, or kFreezeWaitMs passed) and at every Start (T44 R1-10), so the next
    // request's wait never counts from an old one's.
    inline ULONGLONG g_freezeSince = 0;
    inline const char* StartBlocker(const std::string& req, TickContext& ctx, ULONGLONG now, ULONGLONG inMapSince) {
        static ULONGLONG s_joinAt = 0;
        ULONGLONG& s_freezeSince = g_freezeSince;
        if (req == "cmd" || req.compare(0, 4, "cmd ") == 0) return nullptr;
        bool spawned = ctx.pawn && ctx.alive;
        bool fresh = g_waiting || now - inMapSince < kFreshMapMs;
        if (fresh && !spawned && now - inMapSince <= kSpawnWaitMs) {
            int team = ctx.controller ? Read<uint8_t>(ctx.controller + EO::m_iTeamNum) : 0;
            if (team < 2 && now - inMapSince > 3000 && now - s_joinAt > 3000 && Console::Ok()) {
                s_joinAt = now;
                Log::Info("[test] > jointeam 2 1 (local player in team %d, not spawned)", team);
                Console::Exec("jointeam 2 1");
            }
            return "the local player to spawn";
        }
        RoundState rs = ReadRound(ctx.client);
        if (!rs.ok || !rs.freeze || !spawned || req.find("freezewait=0") != std::string::npos) { s_freezeSince = 0; return nullptr; }
        if (!s_freezeSince) s_freezeSince = now;
        if (now - s_freezeSince > kFreezeWaitMs) { s_freezeSince = 0; return nullptr; }
        return "the freeze time to end (the server moves nobody until then)";
    }

    // OnCreateMove with g_runLock held.
    inline void RunTick(TickContext& ctx) {
        int tick = ctx.tick;
        uintptr_t client = ctx.client;
        uintptr_t local  = ctx.pawn;

        if (const char* why = g_abortWhy) {
            g_abortWhy = nullptr;
            if (g_run) Finish(true, why, true);
        }

        // A new run starts only in a map (GameState InMap: in game, local controller, ticking);
        // until then it stays in g_request and OnFrame loads a map for it. "abort", and any
        // request while a run is going (ignored below), are taken at once.
        // After a map load the state turns InMap while the local player is still joining /
        // spawning (measured: "rage" from the main menu failed with "no live local player" 3.8 s
        // after de_nuke loaded), and the round's freeze time follows: StartBlocker holds the
        // request until the player is alive and can move (each with a limit).
        static ULONGLONG s_inMapSince = 0;
        bool inMap = GameState::IsInMap();
        ULONGLONG nowMs = GetTickCount64();
        if (!inMap) s_inMapSince = 0;
        else if (!s_inMapSince) { s_inMapSince = nowMs; StepAlloc::ClearOurs(); }   // a map (re)load: T44 #12
        std::string peek;
        AcquireSRWLockShared(&g_reqLock);
        peek = g_request;
        ReleaseSRWLockShared(&g_reqLock);
        bool ready = inMap;
        static ULONGLONG s_blockSince = 0, s_blockLog = 0;
        if (inMap && !peek.empty() && peek != "abort" && !g_run && !g_shutdown) {
            if (const char* why = StartBlocker(peek, ctx, nowMs, s_inMapSince)) {
                ready = false;
                bool first = !s_blockSince;
                if (first) s_blockSince = nowMs;
                if (first || nowMs - s_blockLog >= 5000) {
                    s_blockLog = nowMs;
                    Log::Info("[test] \"%s\" waits for %s (%.0f s)", peek.c_str(), why, (nowMs - s_blockSince) / 1000.0);
                }
            } else if (s_blockSince) {
                Log::Info("[test] \"%s\" starts after waiting %.1f s", peek.c_str(), (nowMs - s_blockSince) / 1000.0);
                s_blockSince = 0;
            }
        } else if (peek.empty() || peek == "abort") s_blockSince = 0;
        std::string req;
        AcquireSRWLockExclusive(&g_reqLock);
        if (g_request == "abort" || g_run || (ready && g_request == peek)) req.swap(g_request);
        ReleaseSRWLockExclusive(&g_reqLock);
        if (!req.empty()) {
            if (req == "abort") { if (g_run) Finish(true, "abort requested", true); }
            else if (g_shutdown) Log::Warn("[test] \"%s\" ignored: the SDK is unloading", req.c_str());
            else if (g_run) Log::Warn("[test] \"%s\" ignored: \"%s\" is still running (F7 / \"abort\" stops it)", req.c_str(), g_run->scenario.c_str());
            else { g_freezeSince = 0; Start(req, client, local, ctx.controller); }
        }
        if (!g_run) return;
        Run& r = *g_run;
        if (tick == r.tick) return;              // once per tick (CreateMove also runs per frame)
        r.tick = tick; r.client = client; r.local = local;
        TestOverlay::Publish(r);                 // the overlay's snapshot (tests/Overlay.hpp)
        if (!r.warm) {
            if (!OverlayWarm(r)) return;
            r.warm = true;
            r.stepStart = GetTickCount64();      // the first step's timeout counts from here
        }
        if (r.i >= r.steps.size()) { Finish(false, nullptr, true); return; }
        Step& s = r.steps[r.i];
        r.jumped = false;
        r.ctx = &ctx;
        Res res = s.fn(r);
        if (g_run) g_run->ctx = nullptr;
        if (!r.jumped) r.stepEntered = true;
        if (res == Fail) { Finish(false, nullptr, true); return; }
        if (res == Wait) {
            if (!r.jumped && s.timeoutMs && r.StepMs() > s.timeoutMs) {
                char why[160]; snprintf(why, sizeof(why), "timed out after %lu ms", (unsigned long)s.timeoutMs);
                r.failMsg = r.failMsg.empty() ? why : r.failMsg + " (" + why + ")";
                Finish(false, nullptr, true);
            }
            return;
        }
        if (!r.jumped) r.Goto(r.i + 1);          // Next (a step may also have jumped with Goto)
        if (r.i >= r.steps.size()) Finish(false, nullptr, true);
    }

    // hkCreateMove, after the ragebot.
    inline void OnCreateMove(TickContext& ctx) {
        g_lastTickMs = GetTickCount64();
        ShotLog::Tick(ctx);
        Diag::Tick(ctx);                         // failure diagnostics: read-only, before the step samples
        AcquireSRWLockExclusive(&g_runLock);
        RunTick(ctx);
        ReleaseSRWLockExclusive(&g_runLock);
    }

    // No game tick for this long ends a run off the game thread (map load failed, main menu).
    // Never shorter than the current step's own timeout + 5 s: "map" / "spot" wait up to 90 s
    // for a map load, during which CreateMove does not run. g_runLock held.
    inline ULONGLONG StallLimitMs() {
        ULONGLONG lim = 30000;
        if (g_run && g_run->i < g_run->steps.size()) {
            ULONGLONG t = g_run->steps[g_run->i].timeoutMs;
            if (t && t + 5000 > lim) lim = t + 5000;
        }
        return lim;
    }

    // ---- a run requested outside a map (render thread) ----
    // The request stays in g_request (RunTick takes it once the state is InMap); meanwhile this
    // loads the map (console "map <name>" through the window thread: Console::Queue), says
    // what is going on every 5 s and ends the request with a DONE line (result=abort) when the
    // map does not come within kMapWaitMs, the request is aborted or replaced, or the SDK unloads.
    // Map: "map=<name>" in the request, else the script's first "map <name>" line, else de_nuke.
    struct MapWait {
        std::string line, scenario, map;
        ULONGLONG   start = 0, lastLog = 0, lastPub = 0, sentAt = 0;
        int         sends = 0;
        int         signon = -2;                  // Loading watch: the signon last seen, and since when
        ULONGLONG   signonSince = 0;
        LONG        runsAt = 0;                   // g_runsStarted when the wait began
        bool        readyLogged = false;
    };
    inline MapWait g_wait;                        // render thread only
    constexpr ULONGLONG kMapWaitMs = 120000;
    // "Loading" without CreateMove ticks and the signon unchanged this long counts as stuck:
    // "map" is sent anyway. Fully signed on (6) but not in game: 15 s; still signing on (a
    // real load can sit at one signon for a while): 60 s. A real load reaches IsInGame + ticks.
    constexpr ULONGLONG kStuckSignedOnMs = 15000, kStuckLoadingMs = 60000;

    inline std::string FirstTok(const std::string& line, size_t* end = nullptr) {
        size_t a = 0;
        while (a < line.size() && isspace((unsigned char)line[a])) ++a;
        size_t b = a;
        while (b < line.size() && !isspace((unsigned char)line[b])) ++b;
        if (end) *end = b;
        return line.substr(a, b - a);
    }
    inline std::string MapFor(const std::string& line) {
        size_t p = 0;
        std::string scen = FirstTok(line, &p), tok;
        while (p < line.size()) {
            size_t e = 0;
            tok = FirstTok(line.substr(p), &e);
            p += e ? e : line.size();
            if (tok.compare(0, 4, "map=") == 0 && tok.size() > 4) return tok.substr(4);
        }
        std::string d = Dir("scripts");
        for (const std::string& f : { scen, scen + ".txt" }) {
            if (d.empty() || f.find_first_of("\\/:") != std::string::npos) break;
            FILE* fp = fopen((d + "\\" + f).c_str(), "rb");
            if (!fp) continue;
            char l[512];
            std::string found;
            while (found.empty() && fgets(l, sizeof(l), fp)) {
                char verb[16] = {}, arg[64] = {};
                if (sscanf_s(l, " %15s %63s", verb, (unsigned)sizeof(verb), arg, (unsigned)sizeof(arg)) == 2 &&
                    !strcmp(verb, "map") && arg[0] != '$')
                    found = arg;
            }
            fclose(fp);
            return found.empty() ? "de_nuke" : found;
        }
        return "de_nuke";
    }
    inline void ClearRequestIf(const std::string& line) {
        AcquireSRWLockExclusive(&g_reqLock);
        if (g_request == line) g_request.clear();
        ReleaseSRWLockExclusive(&g_reqLock);
    }
    // The wait is over. fail: no run came of it, the request gets its DONE line here.
    inline void WaitEnd(bool fail, const char* why) {
        if (fail) {
            Log::Error("[test] \x1b[31m[FAIL]\x1b[0m %s: %s", g_wait.scenario.c_str(), why);
            Log::Info("DONE %s pass=0 fail=1 env=0 result=abort", g_wait.scenario.c_str());
            TestOverlay::PublishWait(g_wait.line, "map load failed", g_wait.start, true, why);
        }
        g_wait = MapWait{};
        g_waiting = false;
    }
    inline void SendMap(ULONGLONG now) {
        ++g_wait.sends;
        g_wait.sentAt = now;
        std::string c = MapCmd(g_wait.map);      // T52: the pinned game type / mode, not the main menu's last
        Log::Info("[test] > %s (main menu: sent through the window thread)", c.c_str());
        Console::Queue(c.c_str());
    }
    inline void MapWaitFrame(ULONGLONG now) {
        std::string pending;
        AcquireSRWLockShared(&g_reqLock);
        pending = g_request;
        ReleaseSRWLockShared(&g_reqLock);
        GameState::State st = GameState::Get();
        char gs[96]; GameState::Summary(gs, sizeof(gs));
        if (!g_wait.start) {
            if (pending.empty() || pending == "abort" || g_active || g_shutdown || st == GameState::InMap) return;
            g_wait.line = pending;
            g_wait.scenario = FirstTok(pending);
            g_wait.map = MapFor(pending);
            g_wait.start = g_wait.lastLog = g_wait.sentAt = now;
            g_wait.runsAt = g_runsStarted;
            g_waiting = true;
            Log::Info("[test] waiting for map: not in a map (state %s), loading %s for \"%s\" (up to %llu s)",
                      gs, g_wait.map.c_str(), pending.c_str(), (unsigned long long)(kMapWaitMs / 1000));
            if (!InsecureCmdLine()) {             // T44 A4: not even a map load without -insecure
                ClearRequestIf(pending);
                WaitEnd(true, "refused: CS2 was not started with -insecure (tests run only on your own local server of an -insecure game)");
                return;
            }
            if (!Console::Ok()) {
                ClearRequestIf(pending);
                WaitEnd(true, "map load failed: console commands unavailable (see the [console] line at injection); load a map yourself");
                return;
            }
            if (st == GameState::MainMenu) SendMap(now);
            else Log::Info("[test] waiting for map: the game is %s, waiting before sending \"map\"", gs);
            g_wait.lastPub = 0;                  // the panel: next frame (below)
            return;
        }
        if (pending != g_wait.line) {
            if (pending.empty() && g_runsStarted != g_wait.runsAt) {
                Log::Info("[test] map ready after %.1f s (%s): run started", (now - g_wait.start) / 1000.0, gs);
                WaitEnd(false, nullptr);
            } else if (pending.empty() || pending == "abort") {
                ClearRequestIf("abort");
                WaitEnd(true, "ABORTED while waiting for the map: abort requested");
            } else {
                WaitEnd(true, "ABORTED while waiting for the map: replaced by a new request");   // the new one waits next frame
            }
            return;
        }
        ULONGLONG el = now - g_wait.start;
        if (g_shutdown) { ClearRequestIf(g_wait.line); WaitEnd(true, "ABORTED while waiting for the map: SDK ejected"); return; }
        if (st == GameState::InMap) {
            if (!g_wait.readyLogged) {
                g_wait.readyLogged = true;
                Log::Info("[test] waiting for map: %s after %.1f s, starting \"%s\" once the local player is alive (up to %llu s) and the freeze time is over", gs, el / 1000.0, g_wait.line.c_str(), (unsigned long long)(kSpawnWaitMs / 1000));
            }
            return;
        }
        if (el > kMapWaitMs) {
            ClearRequestIf(g_wait.line);
            char why[200];
            snprintf(why, sizeof(why), "map load failed: not in a map %llu s after the request (state %s)", (unsigned long long)(el / 1000), gs);
            WaitEnd(true, why);
            return;
        }
        // Loading that does not move (no ticks, same signon): see kStuckSignedOnMs
        int so = GameState::Signon();
        if (so != g_wait.signon) { g_wait.signon = so; g_wait.signonSince = now; }
        ULONGLONG stuckMs = so == 6 ? kStuckSignedOnMs : kStuckLoadingMs;
        bool stuck = st == GameState::Loading && GameState::TickAgeMs() > stuckMs && now - g_wait.signonSince > stuckMs &&
                     now - g_wait.sentAt > stuckMs;
        if (stuck && now - g_wait.lastLog >= 5000)
            Log::Warn("[test] waiting for map: %s for %.0f s without ticks: treating it as stuck", gs, (now - g_wait.signonSince) / 1000.0);
        // at the main menu (or in game without ticks) 10 s after the request / 30 s after "map", or
        // stuck loading (above): "map" (again)
        if ((((st == GameState::MainMenu || st == GameState::NoTicks) && now - g_wait.sentAt > (g_wait.sends ? 30000ull : 10000ull)) ||
             stuck)) {
            if (g_wait.sends >= 2) {
                ClearRequestIf(g_wait.line);
                char why[200];
                snprintf(why, sizeof(why), "map load failed: still %s 30 s after \"map %s\" (sent twice)", gs, g_wait.map.c_str());
                WaitEnd(true, why);
                return;
            }
            if (g_wait.sends) Log::Warn("[test] waiting for map: still %s 30 s after \"map %s\": sending it again", gs, g_wait.map.c_str());
            SendMap(now);
        }
        if (now - g_wait.lastLog >= 5000) {
            g_wait.lastLog = now;
            Log::Info("[test] waiting for map %s: %s, %.0f s", g_wait.map.c_str(), gs, el / 1000.0);
        }
        if (now - g_wait.lastPub >= 250) {
            g_wait.lastPub = now;
            char t[64]; snprintf(t, sizeof(t), "loading %s", g_wait.map.c_str());
            TestOverlay::PublishWait(g_wait.line, t, g_wait.start, false, nullptr);
        }
    }

    // tests\state.txt for tests/run.py (--status, and before every run): rewritten when it changes.
    inline void WriteState() {
        static std::string s_last;
        char m[64]; GameState::Map(m, sizeof(m));
        char gs[96]; GameState::Summary(gs, sizeof(gs));
        char buf[768];
        snprintf(buf, sizeof(buf), "pid=%lu\nstate=%s\nmap=%s\nsignon=%d\nengine=%d\nmenu_ui_open=%d\nsummary=%s\nwaiting=%s\nrunning=%s\n",
                 GetCurrentProcessId(), GameState::Name(GameState::Get()), m, GameState::Signon(), (int)GameState::EngineOk(),
                 (int)GameState::MenuUiOpen(), gs, g_wait.start ? g_wait.line.c_str() : "", g_active ? "1" : "0");
        if (s_last == buf) return;
        std::string d = Dir();
        if (d.empty()) return;
        std::string tmp = d + "\\state.tmp", dst = d + "\\state.txt";
        if (FILE* f = fopen(tmp.c_str(), "wb")) {
            fputs(buf, f);
            fclose(f);
            if (MoveFileExA(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) s_last = buf;
        }
    }

    // Present: keys, the request file, a request waiting for a map, and a run whose game ticks stopped.
    inline void OnFrame() {
        static Input::Edge f6, f7;
        // F6 starts "rage" only once the run.txt / run.py tooling was used this session (T44
        // #17): a stray F6 in a normal game never starts a test (and A4 refuses any run off a
        // local -insecure server anyway).
        if (f6.Pressed(VK_F6)) {
            if (g_toolingUsed) Request("rage");
            else Log::Warn("[test] F6 ignored: use tests/run.py (or run.txt) once this session first");
        }
        if (f7.Pressed(VK_F7)) Request("abort");
        static ULONGLONG lastPoll = 0;
        ULONGLONG now = GetTickCount64();
        if (now - lastPoll >= 250) {
            lastPoll = now;
            static std::string path;
            if (path.empty()) { std::string d = Dir(); if (!d.empty()) path = d + "\\run.txt"; }
            if (!path.empty() && GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
                char line[512] = {};
                if (FILE* f = fopen(path.c_str(), "rb")) {
                    size_t n = fread(line, 1, sizeof(line) - 1, f);
                    fclose(f);
                    line[n] = 0;
                    for (char* c = line; *c; ++c) if (*c == '\r' || *c == '\n') { *c = 0; break; }
                    DeleteFileA(path.c_str());
                    if (line[0]) g_toolingUsed = true;
                    if (!strcmp(line, "eject")) { Log::Info("[test] eject requested through run.txt"); g_eject = true; }
                    else if (!strncmp(line, "set ", 4) || !strcmp(line, "get") || !strncmp(line, "get ", 4)) CfgCommand(line);
                    else if (line[0]) { Log::Info("[test] request from run.txt: %s", line); Request(line); }
                }
            }
        }
        {   // overlay floor: time without ticks / frames / map in this run (Finish)
            static ULONGLONG s_prev = 0;
            if (g_active && s_prev) {
                ULONGLONG dt = now - s_prev;
                bool idle = dt > 250 || GameState::Get() != GameState::InMap || (g_lastTickMs && now - g_lastTickMs > 500);
                if (idle) g_ovIdleMs = g_ovIdleMs + dt;
            }
            s_prev = now;
        }
        MapWaitFrame(now);                       // a request outside a map: load one first
        WriteState();
        // a run but no game tick for 30 s (or the step's timeout: StallLimitMs): stop it here.
        // Only if the game thread is not inside OnCreateMove right now (it holds the lock while
        // it uses the run); the cleanup lines go out through the window thread (Console::Queue).
        if (g_active && g_lastTickMs && now - g_lastTickMs > 30000 && TryAcquireSRWLockExclusive(&g_runLock)) {
            ULONGLONG lim = StallLimitMs(), quiet = GetTickCount64() - g_lastTickMs;
            if (g_run && quiet > lim) {
                char why[192], gs[96];
                GameState::Summary(gs, sizeof(gs));
                snprintf(why, sizeof(why), "no game ticks for %llu s (game state %s)", (unsigned long long)(lim / 1000), gs);
                Finish(true, why, false);
            }
            ReleaseSRWLockExclusive(&g_runLock);
        }
    }

    // The unload thread (dllmain), before the hooks come off: the active run is aborted the
    // normal way by the game thread (cleanup lines sent, player config back, DONE line). If
    // the game does not tick within 3 s (main menu, paused) it is finished here instead; its
    // cleanup lines then go through the window thread (Console::Queue: the WndProc hook pumps
    // it, and that hook is still installed here). "net_fakelag 0; net_fakeloss 0" is always
    // queued on unload (T44 A2): a lagged run must never leave lag for the next online match.
    // Lines still queued after 2 s are logged as not sent (the queue dies with the DLL).
    inline void Shutdown() {
        g_shutdown = true;                       // no new runs from here on
        for (int k = 0; k < 25 && g_waiting; ++k) Sleep(20);   // a request waiting for a map ends (OnFrame)
        if (g_active) {
            g_abortWhy = "SDK ejected";
            for (int k = 0; k < 150 && g_active; ++k) Sleep(20);
            AcquireSRWLockExclusive(&g_runLock);
            if (g_run) Finish(true, "SDK ejected (no game ticks for 3 s: cleanup sent through the window thread)", false);
            ReleaseSRWLockExclusive(&g_runLock);
        }
        if (Console::Ok()) {
            Log::Info("[test] > net_fakelag 0; net_fakeloss 0 (unload, through the window thread)");
            Console::Queue("net_fakelag 0; net_fakeloss 0");
        }
        for (int k = 0; k < 100 && Console::g_queued.load() > 0; ++k) Sleep(20);
        if (Console::g_queued.load() > 0) {
            AcquireSRWLockExclusive(&Console::g_qLock);
            for (auto& c : Console::g_queue) Log::Warn("[test] not sent (the window thread did not pump within 2 s of unload): %s", c.c_str());
            ReleaseSRWLockExclusive(&Console::g_qLock);
        }
        std::string d = Dir();
        if (!d.empty()) { DeleteFileA((d + "\\loaded.txt").c_str()); DeleteFileA((d + "\\state.txt").c_str()); }
    }

    // dllmain, the very last thing before FreeLibraryAndExitThread (instance mutex released):
    // tests/run.py waits for this before it injects a new copy. ok = false: the unload gave up
    // (something still runs our code), this copy stays loaded.
    inline void MarkUnloaded(bool ok) {
        std::string d = Dir();
        if (d.empty()) return;
        std::string tmp = d + "\\unloaded.tmp", dst = d + "\\unloaded.txt";
        if (FILE* f = fopen(tmp.c_str(), "w")) {
            fprintf(f, "pid=%lu\nresult=%s\n", GetCurrentProcessId(), ok ? "ok" : "stuck");
            fclose(f);
            MoveFileExA(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }

    inline void AddRageCost(int64_t qpc) {
        g_rageQpc += qpc; ++g_rageCalls;
        if (qpc > g_rageMaxQpc) g_rageMaxQpc = qpc;
    }

    // Weapon switch through the command (g_weaponSelect), after the step decided.
    inline void ApplyCmd(TickContext& ctx) {
        if (!g_active || !g_weaponSelect || !ctx.cmd.Ok()) return;
        ctx.cmd.SetWeaponSelect(g_weaponSelect);
    }
}

#include "Diag.hpp"
#include "Scenarios.hpp"
#include "Script.hpp"
#include "Overlay.hpp"

#else   // !SDK_TESTS: what the hooks call compiles to nothing
#include "../engine/TickContext.hpp"
#include "../math/Matrix.hpp"
namespace TestOverlay {
    inline void Draw(const Matrix4x4&, int, int) {}
}
namespace Tests {
    inline bool Active() { return false; }
    inline bool EjectRequested() { return false; }
    inline void Init() {}
    inline void Shutdown() {}
    inline void MarkUnloaded(bool) {}
    inline void PreCmd(TickContext&) {}
    inline void ApplyMove(TickContext&) {}
    inline void OnCreateMove(TickContext&) {}
    inline void ApplyCmd(TickContext&) {}
    inline void OnFrame() {}
    inline void AddRageCost(long long) {}
}
#endif
