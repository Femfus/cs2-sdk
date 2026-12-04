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
#include "../Config.hpp"
#include "../input/Input.hpp"
#include "../features/EntityList.hpp"
#include "../features/EntityCache.hpp"
#include "../features/ShotLog.hpp"
#include "../features/Movement.hpp"
#include "../engine/Console.hpp"
#include "../engine/TickContext.hpp"

// tests/Overlay.hpp (included at the end): the in-game panel and shot markers, fed from here
namespace Tests { struct Run; }
namespace TestOverlay {
    inline void Publish(const Tests::Run& r);
    inline void OnFinish(const Tests::Run& r, int pass, int fail, double secs, const char* failLine, bool gameThread);
    inline void SetCase(int idx, int count, const char* name, const char* desc, const char* params, int want, int logStart);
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
// Triggers (all end up in Request(), picked up by the next game tick):
//   F6  run the default scenario ("rage"), F7 abort the running one (F8 hides the overlay)
//   %APPDATA%\MollySDK\tests\run.txt: one line "<scenario> [key=value ...]", or "abort",
//       or "eject" (unload the SDK like INSERT). Polled from Present every 250 ms and
//       deleted once read, so an agent can drive tests from a shell (tests/run.py).
// Output: every line goes to the debug console and log.txt; each run also writes
// %APPDATA%\MollySDK\tests\results\<scenario>-<yyyymmdd-hhmmss>.txt, and the last log
// line of a run is always "DONE <scenario> pass=N fail=M result=<path>".
// While a run is active the SDK config is a copy set by the scenario (the player's own
// config is put back at the end, in memory only: autoload.json on disk is never
// touched), and the game's per-tick features run even when CS2 is not focused.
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
        Res Failf(const char* fmt, ...) {
            char buf[512];
            va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
            failMsg = buf;
            return Fail;
        }
        bool Cmd(const char* fmt, ...) {
            char buf[512];
            va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
            Log::Info("[test] > %s", buf);
            return Console::Exec(buf);
        }
        const char* Param(const char* key, const char* def) const {
            for (auto& p : params) if (p.first == key) return p.second.c_str();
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

    // ---- state ----
    inline SRWLOCK      g_reqLock = SRWLOCK_INIT;
    inline std::string  g_request;           // pending "<scenario> k=v ..." / "abort"
    inline std::unique_ptr<Run> g_run;       // game thread only
    inline volatile bool g_active = false;   // a run is going (read by the hooks)
    inline volatile bool g_eject  = false;   // "eject" requested through run.txt
    inline volatile ULONGLONG g_lastTickMs = 0;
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

    inline bool Active() { return g_active; }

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
            fprintf(f, "pid=%lu\nbuild=%s %s\n", GetCurrentProcessId(), __DATE__, __TIME__);
            fclose(f);
        }
        DeleteFileA((d + "\\run.txt").c_str());   // a stale request from before injection
        Log::Info("[test] tests: F6 = run \"rage\", F7 = abort, F8 = hide the overlay, or write \"<scenario> [k=v ...]\" to %s\\run.txt (scenarios: %s)",
                  d.c_str(), ScenarioList());
    }
    inline void Shutdown() {
        std::string d = Dir();
        if (!d.empty()) DeleteFileA((d + "\\loaded.txt").c_str());
    }

    // ---- run lifecycle (game thread, except Finish from the render thread on a stall) ----
    inline void Finish(bool aborted, const char* why, bool canSendCmds) {
        Run& r = *g_run;
        g_cfg = g_savedCfg;                      // the player's config back
        g_weaponSelect = 0;
        Hold(0);
        g_strafe = 0; g_strafeT0 = -1;
        ForceStopReset();
        Movement::g_testHold = false;
        ShotLog::g_enabled = false;
        if (canSendCmds) for (auto& c : r.cleanup) r.Cmd("%s", c.c_str());
        // the overlay really drew (tests/Overlay.hpp): frames of this run's panel, its rect
        if (r.tick >= 0) {
            char ov[160]; float rc[4] = {}, scr[2] = {}; bool hidden = false;
            int frames = TestOverlay::Stats(ov, sizeof(ov), rc, scr, &hidden);
            double s = (GetTickCount64() - r.runStart) / 1000.0;
            bool on = r.ParamI("overlay", 1) != 0 && !hidden;
            r.Out("overlay: %s (overlay=%d%s, %.1f s)", ov, r.ParamI("overlay", 1), hidden ? ", hidden by F8" : "", s);
            if (on) {
                int want = (int)(25.0 * s);   // ~30 fps x run time, a little under (unfocused frame rate)
                bool inside = frames > 0 && rc[2] > 0.f && rc[3] > 0.f && rc[0] >= 0.f && rc[1] >= 0.f &&
                              rc[0] + rc[2] <= scr[0] + 0.5f && rc[1] + rc[3] <= scr[1] + 0.5f;
                r.AddCheck(frames > 0 && frames >= want, "overlay: panel drawn in %d frames (> 0, >= %d = 25/s)", frames, want);
                r.AddCheck(inside, "overlay: panel rect %.0f,%.0f %.0fx%.0f inside the screen %.0fx%.0f", rc[0], rc[1], rc[2], rc[3], scr[0], scr[1]);
            } else r.AddCheck(frames == 0, "overlay: hidden, panel drawn in %d frames (== 0)", frames);
        }
        int pass = 0, fail = 0;
        for (auto& c : r.checks) (c.pass ? pass : fail)++;
        char buf[600] = "";
        if (aborted || !r.failMsg.empty()) {
            ++fail;
            snprintf(buf, sizeof(buf), "%s at step %zu/%zu \"%s\": %s", aborted ? "ABORTED" : "FAILED",
                     r.i + 1, r.steps.size(), r.i < r.steps.size() ? r.steps[r.i].name : "-",
                     why ? why : r.failMsg.c_str());
            Log::Error("[test] \x1b[31m[FAIL]\x1b[0m %s", buf);
            r.out += "[FAIL] "; r.out += buf; r.out += "\r\n";
        }
        double secs = (GetTickCount64() - r.runStart) / 1000.0;
        char tail[256];
        snprintf(tail, sizeof(tail), "%s: %d passed, %d failed in %.1f s", r.scenario.c_str(), pass, fail, secs);
        r.out += tail; r.out += "\r\n";

        // result file
        std::string path;
        std::string d = Dir("results");
        if (!d.empty()) {
            SYSTEMTIME t; GetLocalTime(&t);
            char name[128];
            snprintf(name, sizeof(name), "\\%s-%04d%02d%02d-%02d%02d%02d.txt", r.scenario.c_str(),
                     t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            path = d + name;
            if (FILE* f = fopen(path.c_str(), "wb")) { fwrite(r.out.data(), 1, r.out.size(), f); fclose(f); }
            else path.clear();
        }
        (fail ? Log::Error : Log::Ok)("[test] %s", tail);
        Log::Info("DONE %s pass=%d fail=%d result=%s", r.scenario.c_str(), pass, fail, path.empty() ? "-" : path.c_str());
        TestOverlay::OnFinish(r, pass, fail, secs, buf, canSendCmds);   // the panel's result (tests/Overlay.hpp)
        g_active = false;
        g_run.reset();
    }

    inline void Start(const std::string& line, uintptr_t client, uintptr_t local) {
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
        r->runStart = r->stepStart = GetTickCount64();
        r->client = client; r->local = local;
        g_savedCfg = g_cfg;
        g_run = std::move(r);
        g_active = true;
        g_rageQpc = g_rageMaxQpc = 0; g_rageCalls = 0;
        Run& run = *g_run;
        run.Out("==== test \"%s\" (%s) ====", run.scenario.c_str(), line.c_str());
        if (!BuildScenario(run)) {
            run.failMsg = std::string("unknown scenario; known: ") + ScenarioList();
            Finish(false, nullptr, false);
        }
    }

    // hkCreateMove, right after the context is built, before any feature: the held keys.
    inline void PreCmd(TickContext& ctx) {
        if (!(g_holdButtons | g_releaseButtons) && !g_holdMove) return;
        if (!ctx.cmd.Ok()) return;
        for (int b = 0; b < 64; ++b) {
            uint64_t bit = 1ull << b;
            if (g_holdButtons & bit)         ctx.cmd.SetHeld(bit, true);
            else if (g_releaseButtons & bit) ctx.cmd.SetHeld(bit, false);
        }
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

    // hkCreateMove, after the ragebot.
    inline void OnCreateMove(TickContext& ctx) {
        g_lastTickMs = GetTickCount64();
        int tick = ctx.tick;
        uintptr_t client = ctx.client;
        uintptr_t local  = ctx.pawn;
        ShotLog::Tick(ctx);

        std::string req;
        AcquireSRWLockExclusive(&g_reqLock);
        req.swap(g_request);
        ReleaseSRWLockExclusive(&g_reqLock);
        if (!req.empty()) {
            if (req == "abort") { if (g_run) Finish(true, "abort requested", true); }
            else if (g_run) Log::Warn("[test] \"%s\" ignored: \"%s\" is still running (F7 / \"abort\" stops it)", req.c_str(), g_run->scenario.c_str());
            else Start(req, client, local);
        }
        if (!g_run) return;
        Run& r = *g_run;
        if (tick == r.tick) return;              // once per tick (CreateMove also runs per frame)
        r.tick = tick; r.client = client; r.local = local;
        TestOverlay::Publish(r);                 // the overlay's snapshot (tests/Overlay.hpp)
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

    // Present: keys, the request file, and a run whose game ticks stopped.
    inline void OnFrame() {
        static Input::Edge f6, f7;
        if (f6.Pressed(VK_F6)) Request("rage");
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
                    if (!strcmp(line, "eject")) { Log::Info("[test] eject requested through run.txt"); g_eject = true; }
                    else if (line[0]) { Log::Info("[test] request from run.txt: %s", line); Request(line); }
                }
            }
        }
        // a run but no game tick for 30 s (map load failed, main menu): stop it here
        if (g_active && g_lastTickMs && now - g_lastTickMs > 30000 && g_run)
            Finish(true, "no game ticks for 30 s (not in a map?)", false);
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

#include "Scenarios.hpp"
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
    inline void PreCmd(TickContext&) {}
    inline void ApplyMove(TickContext&) {}
    inline void OnCreateMove(TickContext&) {}
    inline void ApplyCmd(TickContext&) {}
    inline void OnFrame() {}
    inline void AddRageCost(long long) {}
}
#endif
