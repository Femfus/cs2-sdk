#pragma once
// Included by tests/Tests.hpp after Scenarios.hpp (SDK_TESTS only).
//
// In-game test overlay: while a test runs (and for 10 s after) a panel in the top-right
// corner shows the scenario, the step, the progress, the current case with its live shot
// counters, the last shots, the check lines and the result; in the world the test bot is
// boxed and every ragebot shot gets a marker at its aimed point, coloured by its result.
// F8 hides / shows it; "overlay=0" in the request (python tests/run.py rage overlay=0)
// hides it for that run. Drawing: tests/OverlayDraw.hpp.
//
// Threads: the runner and ShotLog live on the game thread (CreateMove). Publish() builds a
// Snap there once per tick (fixed-size, no pointers into game memory) and copies it into
// g_shared under a short exclusive SRW lock. Draw() (Present, render thread) copies it out
// under a shared lock only when g_seq changed, then draws from its own copy: the only game
// data it touches is the view matrix it is given (W2S of stored positions).
#include <atomic>
#include "OverlayDraw.hpp"
#include "../math/W2S.hpp"

namespace TestOverlay {

    static_assert(ShotLog::RCount == kReasonCount, "TestOverlay::kReasonNames out of sync with ShotLog::Reason");
    static_assert(ShotLog::Pending == SPending && ShotLog::Hit == SHit && ShotLog::Miss == SMiss && ShotLog::NoFire == SNoFire,
                  "TestOverlay::ShotState out of sync with ShotLog::State");

    // ---- shared ----
    inline SRWLOCK               g_lock = SRWLOCK_INIT;
    inline Snap                  g_shared;           // under g_lock
    inline std::atomic<uint32_t> g_seq{ 0 };         // bumped after every write of g_shared

    // ---- game thread ----
    struct GameState {
        ULONGLONG runStart = 0;
        int       caseIdx = -1, caseCount = 0, want = 0, logStart = 0;
        char      caseName[24] = {}, caseDesc[64] = {}, caseParams[80] = {};
        int       seen = 0;                          // ShotLog shots given a press time so far
        ULONGLONG pressMs[ShotLog::kMax] = {}, doneMs[ShotLog::kMax] = {};
    };
    inline GameState g_game;

    inline void Copy(char* dst, size_t n, const char* src) { snprintf(dst, n, "%s", src ? src : ""); }

    // A scenario's current case (game thread, from a step). logStart: ShotLog::g_count when
    // the case starts; its shots are counted from there.
    inline void SetCase(int idx, int count, const char* name, const char* desc, const char* params, int want, int logStart) {
        g_game.caseIdx = idx; g_game.caseCount = count; g_game.want = want; g_game.logStart = logStart;
        Copy(g_game.caseName, sizeof(g_game.caseName), name);
        Copy(g_game.caseDesc, sizeof(g_game.caseDesc), desc);
        Copy(g_game.caseParams, sizeof(g_game.caseParams), params);
    }

    // ShotLog::Reset during a run (game thread, script "setup"): shot indices start at 0
    // again, so the case's start and the per-shot times do too.
    inline void OnShotLogReset() {
        g_game.logStart = 0;
        g_game.seen = 0;
    }

    inline void Commit(const Snap& s) {
        AcquireSRWLockExclusive(&g_lock);
        g_shared = s;
        ReleaseSRWLockExclusive(&g_lock);
        g_seq.fetch_add(1, std::memory_order_release);
    }

    // Run fields: any thread that owns the run (Finish may run on the render thread).
    inline void FillRun(Snap& s, const Tests::Run& r) {
        s.enabled = r.ParamI("overlay", 1) != 0;
        s.runStart = r.runStart;
        Copy(s.scenario, sizeof(s.scenario), r.scenario.c_str());
        int o = 0; s.params[0] = 0;
        for (auto& p : r.params) {
            if (o >= (int)sizeof(s.params) - 1) break;
            int n = snprintf(s.params + o, sizeof(s.params) - o, o ? " %s=%s" : "%s=%s", p.first.c_str(), p.second.c_str());
            if (n < 0) break;
            o += n;
        }
        s.steps = (int)r.steps.size();
        s.step = (int)(r.i < r.steps.size() ? r.i : (r.steps.empty() ? 0 : r.steps.size() - 1));
        Copy(s.stepName, sizeof(s.stepName), r.i < r.steps.size() ? r.steps[r.i].name : "-");
        s.stepStart = r.stepStart;
        s.stepTimeout = r.i < r.steps.size() ? (unsigned)r.steps[r.i].timeoutMs : 0;
        ::GameState::Summary(s.game, sizeof(s.game));
        // checks: the latest kChecks lines, counts over all
        s.pass = s.fail = 0;
        for (auto& c : r.checks) (c.pass ? s.pass : s.fail)++;
        size_t first = r.checks.size() > (size_t)kChecks ? r.checks.size() - kChecks : 0;
        s.nChecks = 0;
        for (size_t i = first; i < r.checks.size(); ++i) {
            CheckRow& row = s.checks[s.nChecks++];
            row.pass = r.checks[i].pass;
            Copy(row.text, sizeof(row.text), r.checks[i].text.c_str());
        }
    }

    // Shots, case counters, markers, the bot: game thread only (reads ShotLog and the pawns).
    inline void FillShots(Snap& s, const Tests::Run& r) {
        ULONGLONG now = GetTickCount64();
        GameState& g = g_game;
        int count = ShotLog::g_count;
        if (count < g.seen) g.seen = g.logStart = 0;          // ShotLog::Reset not told (OnShotLogReset)
        for (; g.seen < count; ++g.seen) { g.pressMs[g.seen] = now; g.doneMs[g.seen] = 0; }
        int m0 = count > kMarks ? count - kMarks : 0;
        s.nMarks = 0;
        for (int i = m0; i < count; ++i) {
            const ShotLog::Shot& sh = ShotLog::g_shots[i];
            if (sh.state != ShotLog::Pending && !g.doneMs[i]) g.doneMs[i] = now;
            ULONGLONG t = g.doneMs[i] ? g.doneMs[i] : g.pressMs[i];
            if (now - t > kMarkMs + 500) continue;            // long faded: not worth sending
            Mark& m = s.marks[s.nMarks++];
            m.point = sh.in.point; m.state = (uint8_t)sh.state; m.reason = (uint8_t)sh.reason;
            m.head = sh.head; m.pressMs = g.pressMs[i]; m.doneMs = g.doneMs[i];
        }

        s.caseIdx = g.caseIdx; s.caseCount = g.caseCount; s.want = g.want;
        Copy(s.caseName, sizeof(s.caseName), g.caseName);
        Copy(s.caseDesc, sizeof(s.caseDesc), g.caseDesc);
        Copy(s.caseParams, sizeof(s.caseParams), g.caseParams);
        s.presses = s.fired = s.hits = s.head = s.killed = s.nofire = s.misses = s.pending = 0;
        s.nCase = 0; s.nRows = 0;
        if (g.caseIdx >= 0) {
            int start = g.logStart <= count ? g.logStart : count;
            for (int i = start; i < count; ++i) {
                const ShotLog::Shot& sh = ShotLog::g_shots[i];
                ++s.presses;
                switch (sh.state) {
                    case ShotLog::Pending: ++s.pending; break;
                    case ShotLog::NoFire:  ++s.nofire; break;
                    case ShotLog::Hit:     ++s.fired; ++s.hits; if (sh.killed) ++s.killed; else if (sh.head) ++s.head; break;
                    default:               ++s.fired; ++s.misses; break;
                }
                if (s.nCase < kCaseShots) s.caseShots[s.nCase++] = (uint8_t)(sh.state | (sh.state == ShotLog::Hit && sh.head ? 0x80 : 0));
            }
            for (int i = count - 1; i >= start && s.nRows < kRows; --i) {
                const ShotLog::Shot& sh = ShotLog::g_shots[i];
                ShotRow& row = s.rows[s.nRows++];
                row.n = i - start + 1; row.state = (uint8_t)sh.state; row.reason = (uint8_t)sh.reason;
                row.head = sh.head; row.killed = sh.killed; row.dmg = sh.dmg; row.lat = sh.latency;
                row.hc = sh.state == ShotLog::Pending ? -1 : sh.hc;
            }
        }

        // the scenario's enemy bot (shot-logging scenarios only)
        s.bot = false;
        if (ShotLog::g_enabled && r.local) {
            uintptr_t pawn = 0;
            if (Tests::EnemySlot(r.local, pawn) && pawn) {
                s.bot = true;
                s.botOrigin = GetAbsOrigin(pawn);
                s.botDist = Tests::Dist2D(GetAbsOrigin(r.local), s.botOrigin);
            }
        }
    }

    // ---- frame counter (the run's overlay check, Tests::Finish) ----
    // Frames in which the render thread drew the panel of the run g_countRun (a lingering
    // panel of the previous run does not count), its last rect and the screen size.
    inline std::atomic<ULONGLONG> g_countRun{ 0 };
    inline std::atomic<int>       g_panelFrames{ 0 };
    inline std::atomic<int>       g_rect[4] = {}, g_screen[2] = {};
    inline bool g_hidden = false;                             // F8 (render thread writes)

    inline int Stats(char* buf, size_t n, float* rect4, float* screen2, bool* hidden) {
        int f = g_panelFrames.load();
        for (int i = 0; i < 4; ++i) rect4[i] = (float)g_rect[i].load();
        for (int i = 0; i < 2; ++i) screen2[i] = (float)g_screen[i].load();
        *hidden = g_hidden;
        snprintf(buf, n, "%d panel frames at %.0f,%.0f %.0fx%.0f", f, rect4[0], rect4[1], rect4[2], rect4[3]);
        return f;
    }

    // Tests::OnCreateMove, once per tick while a run is active.
    inline void Publish(const Tests::Run& r) {
        if (r.runStart != g_game.runStart) {                  // a new run
            g_panelFrames = 0;
            for (auto& v : g_rect) v = 0;
            g_countRun = r.runStart;
            g_game = GameState{};
            g_game.runStart = r.runStart;
            g_game.seen = ShotLog::g_count;                   // earlier shots are not this run's
        }
        Snap s;
        FillRun(s, r);
        FillShots(s, r);
        Commit(s);
    }

    // Tests::Finish, before the run is freed. gameThread = false when Finish runs on the
    // render thread (stalled run) or before any tick (unknown scenario): the shot part is
    // then kept from the last publish instead of reading ShotLog.
    inline void OnFinish(const Tests::Run& r, int pass, int fail, double secs, const char* failLine, bool gameThread) {
        Snap s;
        if (gameThread) {
            if (r.runStart != g_game.runStart) { g_game = GameState{}; g_game.runStart = r.runStart; g_game.seen = ShotLog::g_count; }
            FillShots(s, r);
        } else {
            AcquireSRWLockShared(&g_lock);
            if (g_shared.runStart == r.runStart) s = g_shared;
            ReleaseSRWLockShared(&g_lock);
        }
        FillRun(s, r);
        s.done = true;
        s.endMs = GetTickCount64();
        s.secs = (float)secs;
        s.pass = pass; s.fail = fail;
        snprintf(s.summary, sizeof(s.summary), "%s: %d passed, %d failed in %.1f s", r.scenario.c_str(), pass, fail, secs);
        Copy(s.failLine, sizeof(s.failLine), failLine);
        Commit(s);
    }

    // Tests::OnFrame (render thread): a request waiting for a map has no run yet; its panel
    // shows the request and the load state. Its runStart (the wait's start) is never a run's,
    // so these frames do not count for the run's overlay check. done: the wait failed.
    inline void PublishWait(const std::string& line, const char* status, ULONGLONG start, bool done, const char* failLine) {
        Snap s;
        s.enabled = line.find("overlay=0") == std::string::npos;
        s.runStart = start;
        size_t sp = line.find(' ');
        Copy(s.scenario, sizeof(s.scenario), line.substr(0, sp).c_str());
        Copy(s.params, sizeof(s.params), sp == std::string::npos ? "" : line.c_str() + sp + 1);
        Copy(s.stepName, sizeof(s.stepName), status);
        s.steps = 0;
        ::GameState::Summary(s.game, sizeof(s.game));
        if (done) {
            s.done = true;
            s.endMs = GetTickCount64();
            s.secs = (float)(s.endMs - start) / 1000.f;
            s.fail = 1;
            snprintf(s.summary, sizeof(s.summary), "%s: no map, not run", s.scenario);
            Copy(s.failLine, sizeof(s.failLine), failLine);
        }
        Commit(s);
    }

    // ---- render thread (Present, inside the ImGui frame) ----
    inline void Draw(const Matrix4x4& vm, int sw, int sh) {
        static Input::Edge f8;
        if (f8.Pressed(VK_F8)) {
            g_hidden = !g_hidden;
            Log::Info("[test] overlay %s (F8)", g_hidden ? "hidden" : "shown");
        }
        static Snap s;                                        // the render thread's copy
        static uint32_t have = ~0u;
        uint32_t seq = g_seq.load(std::memory_order_acquire);
        if (seq != have) {
            AcquireSRWLockShared(&g_lock);
            s = g_shared;
            ReleaseSRWLockShared(&g_lock);
            have = seq;
        }
        if (!s.runStart || !s.enabled || g_hidden) return;
        ULONGLONG now = GetTickCount64();
        ULONGLONG since = s.done ? now - s.endMs : 0;
        if (s.done && since > kLingerMs) return;              // idle: one atomic load per frame
        DrawWorld(s, [&](const Vector3& w, Vector2& o) { return W2S(w, o, vm, sw, sh); },
                  ImGui::GetBackgroundDrawList(), (float)sw, (float)sh, now);
        float alpha = 1.f;
        if (s.done && since + 1000 > kLingerMs) alpha = (float)(kLingerMs - since) / 1000.f;
        float rc[4] = {};
        if (DrawPanel(s, (float)sw, now, alpha, rc) && s.runStart == g_countRun.load()) {
            ++g_panelFrames;
            for (int i = 0; i < 4; ++i) g_rect[i] = (int)lroundf(rc[i]);
            g_screen[0] = sw; g_screen[1] = sh;
        }
    }
}
