#pragma once
// Included by tests/Scenarios.hpp (SDK_TESTS only), before BuildScenario. T41: movement and
// visuals checks, tests/README.md "Movement / visuals checks (T41)":
//   bhop_long      bhop over 50+ landings: perfect re-jumps (no extra ground tick), grounded ticks per landing
//   strafe_theory  auto-strafe: d(speed^2) per whole air tick vs the air-acceleration maximum
//   move_env       ladder / water / stairs with the movement features on vs off (sdk_testmap_draft stations)
//   esp_align      ESP box / health bar / name vs the projected feet and head bone; no box for dead / dormant
//   vis_cost       our Present work per frame and the frame time, every visual on vs off
// Limits not measured in game yet are marked "provisional" (here and in the README); the first
// in-game run settles them.
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>
#include "../features/ESP.hpp"
#include "../debug/Profile.hpp"
#include "ScriptParse.hpp"   // Script::BinomFloor (bhop_long stand floor)

namespace Tests {
namespace MoveVis {

    // ---- shared helpers ----
    inline float Len2D(const Vector3& v) { return sqrtf(v.x * v.x + v.y * v.y); }
    inline bool  IsKnifeDef(int d) { return d == 42 || d == 59 || d >= 500; }

    // The knife out (250 u/s max speed: the same speed every run), as the script verb "weapon knife".
    inline Res SelectKnife(Run& r) {
        if (IsKnifeDef(GetWeaponDefIndex(GetActiveWeapon(r.client, r.local)))) { g_weaponSelect = 0; return Next; }
        int sel = ForOwnedWeapons(r.client, r.local, [](uintptr_t, int d) { return IsKnifeDef(d); });
        if (!sel) { if (r.First()) r.Cmd("give weapon_knife"); return Wait; }
        g_weaponSelect = sel;
        return Wait;
    }

    // Every movement feature and held key off.
    inline void MovementOff() {
        Hold(0);
        Movement::g_testHold = false;
        g_cfg.bhop_enabled = false;
        g_cfg.strafe_mode = 0;
        g_cfg.aa_enabled = false;
    }

    // Clear distance of the player's hull path along yaw: at eye height and 40 units above the
    // feet, on the centre line and 16 units to each side (as the antiaim scenario).
    inline float HullClear(Run& r, const Vector3& o, float yaw, float max) {
        const float kDeg = 0.017453292f;
        Vector3 side(-sinf(yaw * kDeg) * 16.f, cosf(yaw * kDeg) * 16.f, 0.f);
        Vector3 eye = EyePos(r.local), low = o; low.z += 40.f;
        float m = max;
        for (float sd : { 0.f, -1.f, 1.f }) {
            m = fminf(m, FreeDist(r.local, eye + side * sd, yaw, max));
            m = fminf(m, FreeDist(r.local, low + side * sd, yaw, max));
        }
        return m;
    }

    // A straight lane for movement bursts: where the player stands, the most open of 16
    // directions with `need` units clear; else (on de_nuke) the rage spot along its yaw.
    // The bhop / strafer spot (de_nuke, the user's pick, T43): the lane is looked for there first.
    // spot=x,y,z moves it, spot=here keeps the player where it stands (any other map: here).
    inline const char* kMoveSpotNuke = "1210,-1968,-352";
    struct Lane { Vector3 start{}; float yaw = 0.f, clear = 0.f; int spotState = 0; ULONGLONG spotAt = 0; };
    // 0 = not yet, 1 = moved there (wait for the setpos), 2 = done. Returns Wait while moving.
    inline Res GoMoveSpot(Run& r, int& state, ULONGLONG& at) {
        if (state == 0) {
            state = 2;
            const char* sp = r.Param("spot", GameState::MapIs("de_nuke") ? kMoveSpotNuke : "here");
            float x, y, z;
            if (strcmp(sp, "here") && sscanf_s(sp, "%f,%f,%f", &x, &y, &z) == 3) {
                r.Cmd("setpos %.1f %.1f %.1f", x, y, z);
                r.Out("move spot: setpos %.0f %.0f %.0f (spot=here keeps the player where it stands)", x, y, z);
                state = 1; at = GetTickCount64();
                return Wait;
            }
            return Next;
        }
        if (state == 1) {
            // the setpos lands: grounded and still for 300 ms (at most 3 s; T43: a lane measured
            // 600 ms after the setpos started 66 units off the spot)
            ULONGLONG el = GetTickCount64() - at;
            bool still = Grounded(r.local) && Speed2D(Velocity(r.local)) < 1.f;
            if (el < 300 || (!still && el < 3000)) return Wait;
            state = 2;
        }
        return Next;
    }
    inline Res FindLane(Run& r, Lane& lane, float need, ULONGLONG& movedAt) {
        if (!Trace::Ok()) return r.Failf("engine trace unavailable");
        if (GoMoveSpot(r, lane.spotState, lane.spotAt) == Wait) return Wait;
        if (movedAt && GetTickCount64() - movedAt < 600) return Wait;   // the setpos lands
        Vector3 o = GetAbsOrigin(r.local);
        if (!OnWorldFloor(r.local)) {
            // every trace of the void is "clear": no lane outside the map (tests/SpotCheck.hpp)
            if (r.StepMs() < 1500 || (movedAt && GetTickCount64() - movedAt < 2500)) return Wait;   // landing (a jump, a setpos)
            r.envFail = true;
            return r.Failf("lane: not standing on the map's floor at (%.0f %.0f %.0f) (in the air, or outside the map): stand somewhere open", o.x, o.y, o.z);
        }
        float view = ViewAngles(r.client).y, bestYaw = view, best = -1.f;
        // 72 absolute directions (5 deg; was 16 from the view: the move spot's best lane is narrow,
        // T43 measured 997-1,136 units there depending on the view the setpos left)
        (void)view;
        for (int k = 0; k < 72; ++k) {
            float yaw = Aimbot::AngleDiff(k * 5.f, 0.f);
            float c = HullClear(r, o, yaw, need + 64.f);
            if (c > best) { best = c; bestYaw = yaw; }
        }
        if (best >= need) {
            lane.start = o; lane.yaw = bestYaw; lane.clear = best;
            r.Out("lane: (%.0f %.0f %.0f) along yaw %.1f, %.0f units clear (need %.0f)", o.x, o.y, o.z, bestYaw, best, need);
            return Next;
        }
        if (!movedAt && GameState::MapIs("de_nuke")) {
            movedAt = GetTickCount64();
            r.Out("no lane with %.0f units clear at (%.0f %.0f %.0f) (best %.0f): trying the rage spot", need, o.x, o.y, o.z, best);
            r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", kNukeSpot.x, kNukeSpot.y, kNukeSpot.z, kNukeSpot.yaw);
            return Wait;
        }
        return r.Failf("no direction with %.0f units clear here (best %.0f along %.0f): stand somewhere open (lane=N lowers it)",
                       need, best, bestYaw);
    }

    // The player at p (feet), view (pitch, yaw), keys let go; Next once there for 300 ms
    // (ground: also grounded and still; water / ladder starts pass ground=false).
    inline Res PlaceAt(Run& r, const Vector3& p, float pitch, float yaw, ULONGLONG& still, bool ground) {
        if (r.First()) {
            MovementOff();
            r.Cmd("setpos %.1f %.1f %.1f; setang %.1f %.1f 0", p.x, p.y, p.z + 4.f, pitch, yaw);
            still = 0;
            return Wait;
        }
        Vector3 o = GetAbsOrigin(r.local), v = ViewAngles(r.client);
        bool ok = Dist2D(o, p) < (ground ? 4.f : 24.f) && fabsf(Aimbot::AngleDiff(v.y, yaw)) < 0.5f &&
                  (!ground || (Grounded(r.local) && Speed2D(Velocity(r.local)) < 1.f));
        if (!ok && r.StepMs() > 5000)
            return r.Failf("not at (%.0f %.0f %.0f): %.1f units off, speed %.1f, grounded %d, yaw %.1f (want %.1f)",
                           p.x, p.y, p.z, Dist2D(o, p), Speed2D(Velocity(r.local)), Grounded(r.local) ? 1 : 0, v.y, yaw);
        if (!ok && (r.tick % 64) == 0)
            r.Cmd("setpos %.1f %.1f %.1f; setang %.1f %.1f 0", p.x, p.y, p.z + 4.f, pitch, yaw);
        if (!ok) { still = 0; return Wait; }
        if (!still) still = GetTickCount64();
        return GetTickCount64() - still >= 300 ? Next : Wait;
    }

    // Takeoffs and grounded ticks per landing, sampled once per tick (the method of the bhop
    // scenario): a takeoff is the vertical speed rising > 150 u/s in one tick to above 100 u/s;
    // a landing's grounded ticks are the FL_ONGROUND ticks between two takeoffs. 1 grounded tick
    // = a perfect re-jump: the jump went out on the first command after the landing, so no tick
    // started on the ground with friction; each tick more is an extra ground tick.
    struct HopTrack {
        bool  have = false, chain = false;
        float lastVz = 0.f;
        int   grounded = 0, takeoffs = 0;
        void Reset() { have = false; chain = false; grounded = 0; }
        bool Tick(uintptr_t pawn, std::vector<int>& landings) {
            Vector3 v = Velocity(pawn);
            bool to = have && v.z - lastVz > 150.f && v.z > 100.f;
            if (to) { if (chain) landings.push_back(grounded); chain = true; grounded = 0; ++takeoffs; }
            else if (chain && Grounded(pawn)) ++grounded;
            lastVz = v.z; have = true;
            return to;
        }
        // End of a burst: a landing grounded 3+ ticks so far never jumped again in time (kept,
        // as such); a shorter one is cut by the burst's end (dropped).
        void End(std::vector<int>& landings) { if (chain && grounded >= 3) landings.push_back(grounded); Reset(); }
    };

    inline void Hist(const std::vector<int>& land, int h[5]) {
        for (int k = 0; k < 5; ++k) h[k] = 0;
        for (int g : land) ++h[g < 4 ? (g < 0 ? 0 : g) : 4];
    }

    // ================================================================================
    // bhop_long: the bhop over 50+ landings
    // ================================================================================
    // Modes (modes=stand,strafe): stand = jump held in place (bhop on, no move keys); strafe =
    // W + jump with auto-strafe Directional, knife, in bursts along a lane (back to its start
    // when the lane runs out; a burst's first takeoff starts a new chain, so no landing spans
    // two bursts). Per landing: grounded ticks (HopTrack). Limits (provisional, P = landings
    // with <= 1 grounded tick = no extra ground tick):
    //   stand:  measured P = 72 % (T43: 36 of 50, histogram 0:0 1:36 2:14 3+:0; a standing jump
    //           lands too slowly for the jump at the landing itself, so ~1 in 4 landings takes a
    //           second ground tick). The floor is binomial (T44 D1), not a flat percentage: the
    //           least count k with P(X < k) <= 0.001 for X ~ Binomial(n, 0.72), n the landings
    //           measured (50 -> 26 = 52 %): a real p of 0.72 fails it 1 run in 1,000, while a
    //           drop to ~45 % fails it most runs. stand_p=0.72 / stand_alpha=0.001 change it;
    //           stand_min=<pct> sets a flat floor instead (the old behaviour). No landing 3+.
    //   strafe: P >= 95 % (tests/README.md "Movement stability": lost bhops <= 5 %; strafe.txt
    //           dir measured ground_ticks_max 1), no landing 3+
    // Parameters: landings=50, modes=stand,strafe, burst=4 (s), lane=1200 (units clear), stand_p=0.72, stand_alpha=0.001
    // (or stand_min=<pct>), strafe_min=95.
    struct BhopLongState {
        std::vector<std::string> modes;
        size_t    mi = 0;
        Lane      lane;
        ULONGLONG movedAt = 0, still = 0, t0 = 0;
        HopTrack  hop;
        std::vector<int> land;
        int       bursts = 0, jumps0 = 0, wallEnds = 0, takeoffs = 0;
        float     prevSp = 0.f;
        struct Out { std::string mode; std::vector<int> land; int bursts, issued, takeoffs, walls; };
        std::vector<Out> res;
    };

    inline void BuildBhopLong(Run& r) {
        auto st = std::make_shared<BhopLongState>();
        {
            std::string list = r.Param("modes", "stand,strafe");
            size_t p = 0;
            while (p <= list.size()) {
                size_t e = list.find(',', p);
                std::string m = list.substr(p, e == std::string::npos ? std::string::npos : e - p);
                if (!m.empty()) st->modes.push_back(m);
                if (e == std::string::npos) break;
                p = e + 1;
            }
        }
        const int   want  = r.ParamI("landings", 50);
        const float burst = r.ParamF("burst", 4.f);
        const float need  = r.ParamF("lane", 1100.f);   // 1,100: the move spot (1210 -1968 -352) has 1,136 at best (T43); was 1,200
        r.cleanup = { "sv_autobunnyhopping 0" };

        // 0 setup
        r.steps.push_back({ "setup", [st](Run& r) -> Res {
            if (!Console::Ok()) return r.Failf("console commands unavailable");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
            for (auto& m : st->modes) if (m != "stand" && m != "strafe") return r.Failf("unknown mode \"%s\" (modes=stand,strafe)", m.c_str());
            if (st->modes.empty()) return r.Failf("no mode in modes=");
            TestConfig(r);
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; sv_autobunnyhopping 0");
            return Next;
        }, 1000 });
        // 1 knife
        r.steps.push_back({ "knife", [](Run& r) -> Res { return SelectKnife(r); }, 4000 });
        // 2 lane
        r.steps.push_back({ "lane", [st, need](Run& r) -> Res {
            if (std::find(st->modes.begin(), st->modes.end(), "strafe") == st->modes.end()) {
                if (GoMoveSpot(r, st->lane.spotState, st->lane.spotAt) == Wait) return Wait;
                st->lane.start = GetAbsOrigin(r.local); st->lane.yaw = ViewAngles(r.client).y;   // standing only: no lane needed
                return Next;
            }
            return FindLane(r, st->lane, need, st->movedAt);
        }, 3000 });
        // 3 place: the lane's start, facing along it
        r.steps.push_back({ "place", [st](Run& r) -> Res { return PlaceAt(r, st->lane.start, 0.f, st->lane.yaw, st->still, true); }, 6000 });
        // 4 hop: one burst (stand: the whole mode)
        r.steps.push_back({ "hop", [st, want, burst](Run& r) -> Res {
            const std::string& mode = st->modes[st->mi];
            bool strafe = mode == "strafe";
            if (r.First()) {
                g_cfg.bhop_enabled = true;
                Movement::g_testHold = true;
                g_cfg.strafe_mode = strafe ? 1 : 0;
                if (strafe) Hold(UserCmd::IN_JUMP | UserCmd::IN_FORWARD, true, 1.f, 0.f);
                else        Hold(UserCmd::IN_JUMP);
                if (st->bursts == 0) { st->jumps0 = Movement::g_jumps; st->takeoffs = 0; }
                st->t0 = GetTickCount64();
                st->hop.Reset();
                st->prevSp = 0.f;
                ++st->bursts;
                return Wait;
            }
            if (st->hop.Tick(r.local, st->land)) ++st->takeoffs;
            Vector3 o = GetAbsOrigin(r.local), v = Velocity(r.local);
            float sp = Speed2D(v);
            const float kDeg = 0.017453292f;
            float along = (o.x - st->lane.start.x) * cosf(st->lane.yaw * kDeg) + (o.y - st->lane.start.y) * sinf(st->lane.yaw * kDeg);
            ULONGLONG el = GetTickCount64() - st->t0;
            bool wall = strafe && st->prevSp > 100.f && sp < 0.7f * st->prevSp;   // a one-tick loss the air can't make
            bool end;
            if (strafe) end = wall || el > (ULONGLONG)(burst * 1000.f) || along >= st->lane.clear - (250.f + 0.35f * sp) ||
                              (int)st->land.size() >= want;
            else end = (int)st->land.size() >= want || el > (ULONGLONG)(want * 1000 + 20000);
            if (wall) { ++st->wallEnds; r.Out("  burst %d ended at a wall (%.0f -> %.0f u/s, %.0f units along)", st->bursts, st->prevSp, sp, along); }
            st->prevSp = sp;
            if (!end) return Wait;
            st->hop.End(st->land);
            MovementOff();
            return Next;
        }, (DWORD)(want * 1000 + 30000) });
        // 5 next burst / mode
        r.steps.push_back({ "next", [st, want](Run& r) -> Res {
            if (r.StepMs() < 300) return Wait;
            bool strafe = st->modes[st->mi] == "strafe";
            if (strafe && (int)st->land.size() < want && st->bursts < 60) { r.Goto(3); return Wait; }
            st->res.push_back({ st->modes[st->mi], st->land, st->bursts, Movement::g_jumps - st->jumps0, st->takeoffs, st->wallEnds });
            int h[5]; Hist(st->land, h);
            r.Out("%-6s %zu landings in %d burst(s): grounded ticks 0:%d 1:%d 2:%d 3:%d 4+:%d (takeoffs %d, jumps issued %d, wall ends %d)",
                  st->modes[st->mi].c_str(), st->land.size(), st->bursts, h[0], h[1], h[2], h[3], h[4],
                  st->takeoffs, Movement::g_jumps - st->jumps0, st->wallEnds);
            st->land.clear(); st->bursts = 0; st->wallEnds = 0;
            if (++st->mi < st->modes.size()) { r.Goto(3); return Wait; }
            return Next;
        }, 2000 });
        // 6 report
        r.steps.push_back({ "report", [st, want](Run& r) -> Res {
            for (auto& x : st->res) {
                int h[5]; Hist(x.land, h);
                int n = (int)x.land.size(), perfect = h[0] + h[1];
                double extra = 0.0, avg = 0.0;
                for (int g : x.land) { avg += g; extra += g > 1 ? g - 1 : 0; }
                float pct = n ? 100.f * perfect / n : 0.f;
                bool strafe = x.mode == "strafe";
                float floor = strafe ? r.ParamF("strafe_min", 95.f) : r.ParamF("stand_min", -1.f);
                if (!strafe && floor < 0.f && n > 0)   // D1: the binomial floor at the measured 72 %
                    floor = 100.f * (float)Script::BinomFloor(n, r.ParamF("stand_p", 0.72f), r.ParamF("stand_alpha", 0.001f)) / (float)n;
                r.Out("%s: perfect re-jumps %.1f %% (%d/%d), grounded ticks avg %.2f, extra ground ticks per landing %.2f",
                      x.mode.c_str(), pct, perfect, n, n ? avg / n : 0.0, n ? extra / n : 0.0);
                r.AddCheck(n >= want, "%s: %d landings measured (>= %d)", x.mode.c_str(), n, want);
                r.AddCheck(n > 0 && pct >= floor - 1e-3f, "%s: %.1f %% of landings re-jumped with no extra ground tick (>= %.0f %%%s)",
                           x.mode.c_str(), pct, floor, strafe ? ", provisional" : ": binomial floor at the measured 72 %, alpha 0.001");
                r.AddCheck(h[3] + h[4] == 0, "%s: landings grounded 3+ ticks (a missed bhop): %d (== 0); histogram 0:%d 1:%d 2:%d 3:%d 4+:%d",
                           x.mode.c_str(), h[3] + h[4], h[0], h[1], h[2], h[3], h[4]);
            }
            return Next;
        }, 0 });
    }

    // ================================================================================
    // strafe_theory: auto-strafe gain per air tick vs the air-acceleration maximum
    // ================================================================================
    // Theory (Source AirAccelerate, features/Movement.hpp "Physics"; strafe/NOTES.txt is not in
    // the repo, so derived here): per movement segment of 1/n tick,
    //   a = sv_airaccelerate (12) x wishspeed x surface friction / 64 / n,  cap = min(wishspeed, 30)
    //   v' = v + wishdir x s,  s = min(a, cap - v.wishdir)  =>  d(v^2) = 2 s (v.wishdir) + s^2
    // maximised over the wish angle: d = max(0, cap - a), so d(v^2)max = cap^2 (a >= cap) or
    // 2 cap a - a^2 (a < cap), the same at every speed above cap - a (~18-30 u/s): the theory
    // does not depend on the speed, only on wishspeed, friction and n. Tick max = n x that (equal
    // segments; unequal ones gain less, so this is an upper bound). Knife (250), hopping
    // (friction 0.25): 566 for 1 segment, 686 for 8; friction 1: 900 / 2538 (Movement.hpp: 566 /
    // 684 / 900 / 2538). The strafer aims d = cap - a - 1.5 (kStrafeMargin, its model error), which
    // by itself gives (57 - a) / (60 - a) of the maximum: 0.94 at friction 0.25, 1 segment.
    // Sampled as tests/Script.hpp does: on the first call of tick t, for a tick t - 1 the strafer
    // planned (g_strafeApplied) that was a whole air tick (no takeoff / landing in it), with the
    // plan reaching the tick's end (g_sEnd 1: no landing ahead) and >= 50 u/s; inputs are the
    // strafer's own wishspeed and movement parts of that plan (g_sW, g_strafeParts: its segments
    // split at kept steps), and the friction the server used: the plan's (g_sFric), or the one read
    // after the tick when that is higher (it can change during the tick, see the sample).
    // Limits (provisional): mean ratio >= 0.90 (the margin's 0.94 less noise), 10th percentile >=
    // 0.80, max <= 1.03 (above the theory = the server used other inputs: sv_airaccelerate,
    // wishspeed or friction not what the strafer read). Modes: dir (Directional), sub (Subtick,
    // strafe_steps `steps`). Knife, W + jump held, bhop on, bursts along a lane as bhop_long.
    // Parameters: modes=dir,sub, ticks=300 (samples per mode), steps=8, burst=4, lane=1200,
    // avg=0.90, p10=0.80, max=1.03.
    inline float AirGainMax(float wish, float fric, int n) {
        if (n < 1) n = 1;
        float cap = fminf(wish, Movement::kStrafeWishCap);
        float a = Movement::kStrafeAccel * wish * fric / 64.f / (float)n;
        float g = a >= cap ? cap * cap : 2.f * cap * a - a * a;
        return g * (float)n;
    }

    struct StrafeTheoryState {
        std::vector<std::string> modes;
        size_t    mi = 0;
        Lane      lane;
        ULONGLONG movedAt = 0, still = 0, t0 = 0;
        HopTrack  hop;
        std::vector<int> landDummy;
        bool      havePrev = false, prevGr = true;
        float     prevSp = 0.f;
        int       bursts = 0, wallEnds = 0;
        std::vector<float> ratio, speed;
        float     wMin = 1e9f, wMax = -1e9f, fMin = 1e9f, fMax = -1e9f;
        int       segHist[12] = {};
        struct Out { std::string mode; std::vector<float> ratio, speed; float wMin, wMax, fMin, fMax; int segHist[12]; int bursts, walls; };
        std::vector<Out> res;
    };

    inline float Pctile(std::vector<float> v, float p) {
        if (v.empty()) return 0.f;
        std::sort(v.begin(), v.end());
        size_t k = (size_t)(p * (float)(v.size() - 1) + 0.5f);
        return v[k < v.size() ? k : v.size() - 1];
    }

    inline void BuildStrafeTheory(Run& r) {
        auto st = std::make_shared<StrafeTheoryState>();
        {
            std::string list = r.Param("modes", "dir,sub");
            size_t p = 0;
            while (p <= list.size()) {
                size_t e = list.find(',', p);
                std::string m = list.substr(p, e == std::string::npos ? std::string::npos : e - p);
                if (!m.empty()) st->modes.push_back(m);
                if (e == std::string::npos) break;
                p = e + 1;
            }
        }
        const int   want  = r.ParamI("ticks", 300);
        const float burst = r.ParamF("burst", 4.f);
        const float need  = r.ParamF("lane", 1100.f);   // 1,100: the move spot (1210 -1968 -352) has 1,136 at best (T43); was 1,200
        r.cleanup = { "sv_autobunnyhopping 0" };

        r.steps.push_back({ "setup", [st](Run& r) -> Res {
            if (!Console::Ok()) return r.Failf("console commands unavailable");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
            for (auto& m : st->modes) if (m != "dir" && m != "sub") return r.Failf("unknown mode \"%s\" (modes=dir,sub)", m.c_str());
            if (st->modes.empty()) return r.Failf("no mode in modes=");
            TestConfig(r);
            g_cfg.aa_enabled = false;
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; sv_autobunnyhopping 0");
            return Next;
        }, 1000 });
        r.steps.push_back({ "knife", [](Run& r) -> Res { return SelectKnife(r); }, 4000 });
        r.steps.push_back({ "lane", [st, need](Run& r) -> Res { return FindLane(r, st->lane, need, st->movedAt); }, 3000 });
        r.steps.push_back({ "place", [st](Run& r) -> Res { return PlaceAt(r, st->lane.start, 0.f, st->lane.yaw, st->still, true); }, 6000 });
        // 4 one burst: W + jump, bhop, the mode's auto-strafe
        r.steps.push_back({ "strafe", [st, want, burst](Run& r) -> Res {
            bool sub = st->modes[st->mi] == "sub";
            if (r.First()) {
                g_cfg.bhop_enabled = true;
                Movement::g_testHold = true;
                g_cfg.strafe_mode = sub ? 2 : 1;
                g_cfg.strafe_steps = r.ParamI("steps", 8);
                g_cfg.strafe_follow = 0;
                Hold(UserCmd::IN_JUMP | UserCmd::IN_FORWARD, true, 1.f, 0.f);
                st->t0 = GetTickCount64();
                st->hop.Reset(); st->landDummy.clear();
                st->havePrev = false; st->prevGr = true; st->prevSp = 0.f;
                ++st->bursts;
                return Wait;
            }
            Vector3 v = Velocity(r.local), o = GetAbsOrigin(r.local);
            float sp = Speed2D(v);
            bool gr = Grounded(r.local);
            bool takeoff = st->hop.Tick(r.local, st->landDummy);
            bool strafed = Movement::g_strafeApplied == r.tick - 1;
            bool wholeAir = st->havePrev && !st->prevGr && !gr && !takeoff;
            bool wall = st->havePrev && st->prevSp > 100.f && sp < 0.7f * st->prevSp;
            if (strafed && wholeAir && !wall && st->prevSp >= 50.f && Movement::g_sEnd >= 0.999f) {
                // The friction the server moved tick t - 1 with: the one read after it (now), when it
                // is higher than the one the plan read before it. Measured (T46): once a burst the
                // friction went 0.25 -> 1.00 in the air, and the server already used 1.00 for the tick
                // whose start still read 0.25 (dir: gain 623 = the plan's angle at a = 46.9 instead of
                // 11.7, "1.10 of the theory"; sub: 2.25). The strafer can't know that ahead; the bound
                // must use what the server used. Parts: the plan's segments each split at kept steps
                // (the 30 u/s cap holds per part), Movement::g_strafeParts.
                float fr = Movement::g_sFric;
                if (Ragebot::m_pMovementServices && Ragebot::m_flSurfaceFriction) {
                    uintptr_t ms = Read<uintptr_t>(r.local + Ragebot::m_pMovementServices);
                    float now = ms ? Read<float>(ms + Ragebot::m_flSurfaceFriction) : -1.f;
                    if (std::isfinite(now) && now > fr && now <= 1.f) fr = now;
                }
                int parts = Movement::g_strafeParts > Movement::g_strafeSegs ? Movement::g_strafeParts : Movement::g_strafeSegs;
                float th = AirGainMax(Movement::g_sW, fr, parts);
                if (th > 1.f) {
                    st->ratio.push_back((sp * sp - st->prevSp * st->prevSp) / th);
                    st->speed.push_back(st->prevSp);
                    st->wMin = fminf(st->wMin, Movement::g_sW); st->wMax = fmaxf(st->wMax, Movement::g_sW);
                    st->fMin = fminf(st->fMin, Movement::g_sFric); st->fMax = fmaxf(st->fMax, Movement::g_sFric);
                    int s = Movement::g_strafeSegs; ++st->segHist[s < 0 ? 0 : s > 11 ? 11 : s];
                }
            }
            const float kDeg = 0.017453292f;
            float along = (o.x - st->lane.start.x) * cosf(st->lane.yaw * kDeg) + (o.y - st->lane.start.y) * sinf(st->lane.yaw * kDeg);
            bool end = wall || GetTickCount64() - st->t0 > (ULONGLONG)(burst * 1000.f) ||
                       along >= st->lane.clear - (250.f + 0.35f * sp) || (int)st->ratio.size() >= want;
            if (wall) { ++st->wallEnds; r.Out("  burst %d ended at a wall (%.0f -> %.0f u/s)", st->bursts, st->prevSp, sp); }
            st->havePrev = true; st->prevGr = gr; st->prevSp = sp;
            if (!end) return Wait;
            MovementOff();
            return Next;
        }, (DWORD)(burst * 1000.f) + 4000 });
        // 5 next burst / mode
        r.steps.push_back({ "next", [st, want](Run& r) -> Res {
            if (r.StepMs() < 300) return Wait;
            if ((int)st->ratio.size() < want && st->bursts < 30) { r.Goto(3); return Wait; }
            StrafeTheoryState::Out x{ st->modes[st->mi], st->ratio, st->speed, st->wMin, st->wMax, st->fMin, st->fMax, {}, st->bursts, st->wallEnds };
            for (int k = 0; k < 12; ++k) x.segHist[k] = st->segHist[k];
            st->res.push_back(x);
            st->ratio.clear(); st->speed.clear(); st->bursts = 0; st->wallEnds = 0;
            st->wMin = st->fMin = 1e9f; st->wMax = st->fMax = -1e9f;
            for (int& k : st->segHist) k = 0;
            if (++st->mi < st->modes.size()) { r.Goto(3); return Wait; }
            return Next;
        }, 2000 });
        // 6 report
        r.steps.push_back({ "report", [st, want](Run& r) -> Res {
            float avgMin = r.ParamF("avg", 0.90f), p10Min = r.ParamF("p10", 0.80f), maxMax = r.ParamF("max", 1.03f);
            for (auto& x : st->res) {
                int n = (int)x.ratio.size();
                double sum = 0.0; float mx = -1e9f;
                double bs[3] = {}; int bn[3] = {};
                for (int k = 0; k < n; ++k) {
                    sum += x.ratio[k]; mx = fmaxf(mx, x.ratio[k]);
                    int b = x.speed[k] < 300.f ? 0 : x.speed[k] < 400.f ? 1 : 2;
                    bs[b] += x.ratio[k]; ++bn[b];
                }
                float avg = n ? (float)(sum / n) : 0.f, p10 = Pctile(x.ratio, 0.10f), p50 = Pctile(x.ratio, 0.5f);
                char segs[160]; int o = 0; segs[0] = 0;
                for (int k = 0; k < 12 && o < (int)sizeof(segs) - 16; ++k) if (x.segHist[k]) o += snprintf(segs + o, sizeof(segs) - o, " %d:%d", k, x.segHist[k]);
                r.Out("%s: %d air ticks in %d burst(s) (%d wall ends): gain / theory avg %.3f, p10 %.3f, median %.3f, max %.3f; "
                      "by speed <300 %.3f (%d), 300-400 %.3f (%d), 400+ %.3f (%d); wishspeed %.1f-%.1f, friction %.2f-%.2f; segments%s",
                      x.mode.c_str(), n, x.bursts, x.walls, avg, p10, p50, n ? mx : 0.f,
                      bn[0] ? bs[0] / bn[0] : 0.0, bn[0], bn[1] ? bs[1] / bn[1] : 0.0, bn[1], bn[2] ? bs[2] / bn[2] : 0.0, bn[2],
                      n ? x.wMin : 0.f, n ? x.wMax : 0.f, n ? x.fMin : 0.f, n ? x.fMax : 0.f, segs);
                r.AddCheck(n >= want, "%s: %d whole air ticks measured (>= %d)", x.mode.c_str(), n, want);
                r.AddCheck(n > 0 && avg >= avgMin, "%s: gain per air tick %.3f of the theoretical max on average (>= %.2f, provisional)", x.mode.c_str(), avg, avgMin);
                r.AddCheck(n > 0 && p10 >= p10Min, "%s: 10th percentile %.3f of the max (>= %.2f, provisional)", x.mode.c_str(), p10, p10Min);
                r.AddCheck(n > 0 && mx <= maxMax, "%s: no tick above the theory: max %.3f (<= %.2f, provisional; above = the server's inputs differ)",
                           x.mode.c_str(), n ? mx : 0.f, maxMax);
                r.AddCheck(n > 0 && x.wMin >= 249.f && x.wMax <= 251.f, "%s: the strafer's wishspeed %.1f-%.1f is the knife's 250 (+-1)",
                           x.mode.c_str(), n ? x.wMin : 0.f, n ? x.wMax : 0.f);
            }
            return Next;
        }, 0 });
    }

    // ================================================================================
    // move_env: ladder / water / stairs, movement features off vs on
    // ================================================================================
    // On sdk_testmap_draft (tools/testmap/v2, MovementStrip; stations from
    // tests/maps/sdk_testmap_draft.stations.txt, copied here because this branch's scripts have
    // no station names yet). Per station and feature set: the player on the station, the keys held
    // until the goal is reached or `secs` pass; the time to the goal.
    //   ladder     st_move_ladder_bottom (-704 -6160 0, yaw 270), W, pitch -30: up the 192 ladder
    //              tower, goal feet z >= 184
    //   pool       st_move_pool_in (-64 -6144 -72) facing +x, W + jump: swim to the ramp and out,
    //              goal x >= 270 (past the pool's east rim) and z >= -1
    //   stairs_w   st_move_stairs_bottom (-1952 -6080 0, yaw 0), W: up the 128 stairs, goal z >= 120
    //   stairs_wj  the same with W + jump
    // Feature sets: off; move (bhop on, its key "held" when the keys jump; auto-strafe Directional);
    // aa (anti-aim, pitch down, yaw backward); all (move + aa). Checks (provisional): each set
    // reaches the goal, in <= 1.25 x the "off" time + 0.25 s (16 ticks). "off" not reaching it is
    // the station's problem, not a feature's: ENV for that station (its checks skipped).
    // Parameters: map=sdk_testmap_draft, stations=ladder,pool,stairs_w,stairs_wj, sets=off,move,aa,all,
    // <station>=x,y,z,yaw to move a station, slack=1.25.
    struct EnvStation { const char* name; float x, y, z, yaw, pitch; uint64_t keys; bool ground; float gx, gz; float secs; };
    inline const EnvStation kEnvStations[] = {
        { "ladder",    -704.f,  -6160.f,   0.f, 270.f, -30.f, UserCmd::IN_FORWARD,                     true,  -1e9f, 184.f, 4.f },
        { "pool",       -64.f,  -6144.f, -72.f,   0.f,   0.f, UserCmd::IN_FORWARD | UserCmd::IN_JUMP, false,  270.f,  -1.f, 6.f },
        { "stairs_w",  -1952.f, -6080.f,   0.f,   0.f,   0.f, UserCmd::IN_FORWARD,                     true,  -1e9f, 120.f, 4.f },
        { "stairs_wj", -1952.f, -6080.f,   0.f,   0.f,   0.f, UserCmd::IN_FORWARD | UserCmd::IN_JUMP, true,  -1e9f, 120.f, 4.f },
    };
    enum { FsOff = 0, FsMove, FsAA, FsAll, FsCount };
    inline const char* kFsNames[FsCount] = { "off", "move", "aa", "all" };

    inline void ApplyFs(int fs, uint64_t keys) {
        bool mv = fs == FsMove || fs == FsAll, aa = fs == FsAA || fs == FsAll;
        g_cfg.bhop_enabled = mv;
        Movement::g_testHold = mv && (keys & UserCmd::IN_JUMP);
        g_cfg.strafe_mode = mv ? 1 : 0;
        g_cfg.aa_enabled = aa;
        g_cfg.aa_pitch = AntiAim::PitchDown;
        g_cfg.aa_yaw = AntiAim::YawBackward;
        g_cfg.aa_yaw_offset = 0.f;
    }

    struct MoveEnvState {
        std::string map;
        bool      sent = false;
        ULONGLONG inMapAt = 0, lastJoin = 0, still = 0, t0 = 0, sentAt = 0;
        std::vector<EnvStation> stations;
        std::vector<int> sets;
        size_t    si = 0, fi = 0;
        Vector3   o0{};
        float     zMax = -1e9f, xMax = -1e9f;
        int       reachedMs = -1, ladderTicks = 0, aaLadderTicks = 0, aaTicks = 0, strafeTicks = 0;
        struct Out { int reachedMs; float zMax, xMax, dist; int ladderTicks, aaLadderTicks, aaTicks, strafeTicks; bool done; };
        std::vector<std::vector<Out>> res;   // [station][set]
        // T52 aa_water: ticks in water (m_flWaterLevel > 0) with anti-aim on in the config, per
        // set (aa / all), and how many of them sent angles != the camera's (anti-aim applied)
        int       lastSentTick = -1;
        int       wTicks[FsCount] = {}, wBad[FsCount] = {}, wNoCmd[FsCount] = {};
        float     wMax[FsCount] = {};
        std::vector<std::string> diag;
    };

    // T52 aa_water: the last finished tick (FixChecks, tests/Tests.hpp g_lastSent), once per tick:
    // in water with anti-aim on, the command's pitch / yaw must equal the camera's (anti-aim is
    // off in water: AntiAim::LocalCanAA). A direct check, not the swim time. A faked tick is
    // listed with the water level of its calls (first / last / min / max).
    constexpr float kAaWaterTol = 0.5f;   // deg; anti-aim here sends pitch 89 / yaw +180
    inline void AaWaterSample(MoveEnvState& st, int fs) {
        const SentTick& s = g_lastSent;
        if (s.tick < 0 || s.tick == st.lastSentTick) return;
        st.lastSentTick = s.tick;
        // in water on any CreateMove call of the tick (the level can flip within a tick at the
        // waterline; anti-aim keeps the whole tick off then: AntiAim::LocalCanAA)
        if (!s.aaOn || !(s.waterMax > 0.f)) return;
        ++st.wTicks[fs];
        if (!s.ok) { ++st.wNoCmd[fs]; return; }
        float d = fmaxf(fabsf(Aimbot::AngleDiff(s.sent.x, s.view.x)), fabsf(Aimbot::AngleDiff(s.sent.y, s.view.y)));
        st.wMax[fs] = fmaxf(st.wMax[fs], d);
        if (d > kAaWaterTol) {
            ++st.wBad[fs];
            char b[256];
            snprintf(b, sizeof b, "aa_water: faked tick %d: diff %.1f, water first %.3f last %.3f min %.3f max %.3f, calls %d, sent %.1f %.1f view %.1f %.1f",
                      s.tick, d, s.water, s.waterLast, s.waterMin, s.waterMax, s.calls, s.sent.x, s.sent.y, s.view.x, s.view.y);
            if (st.diag.size() < 8) st.diag.push_back(b);
        }
    }

    inline void AaWaterReport(Run& r, const MoveEnvState& st) {
        for (const auto& d : st.diag) r.Out("%s", d.c_str());
        for (int fs : st.sets) {
            if (fs != FsAA && fs != FsAll) continue;
            if (!AntiAim::m_flWaterLevel) {
                r.AddCheck(false, "aa_water (%s): C_BaseEntity::m_flWaterLevel unresolved: anti-aim has no water check", kFsNames[fs]);
                continue;
            }
            if (st.wTicks[fs] < 16) {
                r.Env("aa_water (%s): only %d tick(s) in water with anti-aim on (< 16): pool not reached, check skipped", kFsNames[fs], st.wTicks[fs]);
                continue;
            }
            r.AddCheck(st.wBad[fs] == 0 && st.wNoCmd[fs] == 0,
                       "aa_water (%s): anti-aim OFF in water: sent pitch / yaw == the camera's on %d/%d water ticks (max diff %.2f deg <= %.1f%s)",
                       kFsNames[fs], st.wTicks[fs] - st.wBad[fs] - st.wNoCmd[fs], st.wTicks[fs], st.wMax[fs], kAaWaterTol,
                       st.wNoCmd[fs] ? ", some commands unreadable" : "");
        }
    }

    inline void BuildMoveEnv(Run& r) {
        auto st = std::make_shared<MoveEnvState>();
        st->map = r.Param("map", "sdk_testmap_draft");
        {
            std::string list = r.Param("stations", "ladder,pool,stairs_w,stairs_wj");
            for (const EnvStation& s : kEnvStations) {
                std::string n = s.name;
                if (("," + list + ",").find("," + n + ",") == std::string::npos) continue;
                EnvStation c = s;
                // stairs_w / stairs_wj share "stairs=": the station, not the keys
                std::string key = n.compare(0, 6, "stairs") == 0 ? "stairs" : n;
                if (const char* p = r.Param(key.c_str(), nullptr)) {
                    float x, y, z, yaw;
                    if (sscanf(p, "%f,%f,%f,%f", &x, &y, &z, &yaw) == 4) { c.x = x; c.y = y; c.z = z; c.yaw = yaw; }
                }
                st->stations.push_back(c);
            }
            std::string sets = r.Param("sets", "off,move,aa,all");
            for (int f = 0; f < FsCount; ++f)
                if (f == FsOff || ("," + sets + ",").find(std::string(",") + kFsNames[f] + ",") != std::string::npos) st->sets.push_back(f);
            st->res.assign(st->stations.size(), std::vector<MoveEnvState::Out>(st->sets.size(), MoveEnvState::Out{ -1, 0, 0, 0, 0, 0, 0, 0, false }));
        }
        r.cleanup = { "sv_autobunnyhopping 0" };
        // T44 C2: the map the run started on (de_nuke if none) is loaded again at the end. A map
        // load runs the game mode's config again, which puts the bots (bot_quota) and the freeze
        // time back the way the server had them; the run kicked the bots and set mp_freezetime 0.
        {
            char prev[64] = {};
            GameState::Map(prev, sizeof(prev));
            std::string back = prev[0] && prev[0] != '<' ? prev : "de_nuke";
            r.cleanup.push_back("mp_ignore_round_win_conditions 0; " + MapCmd(back));
        }

        // 0 map: load it when it is not the current one, until the local player is alive in it
        r.steps.push_back({ "map", [st](Run& r) -> Res {
            if (st->stations.empty()) return r.Failf("no known station in stations=%s", r.Param("stations", ""));
            if (!Console::Ok()) return r.Failf("console commands unavailable");
            ULONGLONG now = GetTickCount64();
            // T44 D2: "map" sent, still ticking on the old map 10 s later: the map is not there
            // (not built / not installed). An environment problem: ENV, not a FAIL after 90 s.
            // (A real load stops the game ticks, and this step only runs on ticks.)
            if (st->sent && !GameState::MapIs(st->map.c_str()) && now - st->sentAt > 10000) {
                r.envFail = true;
                return r.Failf("map %s did not load within 10 s of \"map %s\" (still on another map: not built / not installed? tools/testmap/v2)",
                               st->map.c_str(), st->map.c_str());
            }
            if (GameState::MapIs(st->map.c_str())) {
                if (!st->inMapAt) st->inMapAt = now;
                if (r.local && IsAlive(r.local)) return now - st->inMapAt >= (st->sent ? 3000ull : 0ull) ? Next : Wait;
                if (now - st->lastJoin > 3000) { st->lastJoin = now; r.Cmd("jointeam 2 1"); }
                return Wait;
            }
            if (!st->sent) {
                st->sent = true;
                st->sentAt = now;
                r.Out("not on %s: loading it (tools/testmap/v2 builds it; map=<name> for another)", st->map.c_str());
                r.Cmd("%s", MapCmd(st->map).c_str());
            }
            return Wait;
        }, 90000 });
        // 1 setup: cheats, no freeze time, the knife
        r.steps.push_back({ "setup", [](Run& r) -> Res {
            if (r.First()) {
                TestConfig(r);
                MovementOff();
                r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; sv_autobunnyhopping 0; bot_kick; mp_freezetime 0; mp_ignore_round_win_conditions 1");
            }
            RoundState rs = ReadRound(r.client);
            if (rs.ok && rs.freeze) return Wait;
            return SelectKnife(r);
        }, 60000 });
        // 2 place on the station
        r.steps.push_back({ "place", [st](Run& r) -> Res {
            const EnvStation& s = st->stations[st->si];
            return PlaceAt(r, Vector3(s.x, s.y, s.z), s.pitch, s.yaw, st->still, s.ground);
        }, 6000 });
        // 3 go: keys held with the set's features until the goal or the station's time
        r.steps.push_back({ "go", [st](Run& r) -> Res {
            const EnvStation& s = st->stations[st->si];
            int fs = st->sets[st->fi];
            if (r.First()) {
                ApplyFs(fs, s.keys);
                Hold(s.keys, true, 1.f, 0.f);
                st->t0 = GetTickCount64();
                st->o0 = GetAbsOrigin(r.local);
                st->zMax = st->xMax = -1e9f;
                st->reachedMs = -1; st->ladderTicks = st->aaLadderTicks = st->aaTicks = st->strafeTicks = 0;
                return Wait;
            }
            Vector3 o = GetAbsOrigin(r.local);
            int ms = (int)(GetTickCount64() - st->t0);
            st->zMax = fmaxf(st->zMax, o.z); st->xMax = fmaxf(st->xMax, o.x);
            uint8_t mt = Read<uint8_t>(r.local + AntiAim::m_MoveType);
            if (mt == AntiAim::MOVETYPE_LADDER) { ++st->ladderTicks; if (AntiAim::g_active) ++st->aaLadderTicks; }
            if (AntiAim::g_active) ++st->aaTicks;
            if (Movement::g_strafeApplied == r.tick - 1) ++st->strafeTicks;
            AaWaterSample(*st, fs);
            bool goal = o.z >= s.gz && o.x >= s.gx;
            if (goal && st->reachedMs < 0) st->reachedMs = ms;
            if (st->reachedMs < 0 && ms < (int)(s.secs * 1000.f)) return Wait;
            MovementOff();
            MoveEnvState::Out& x = st->res[st->si][st->fi];
            x = { st->reachedMs, st->zMax, st->xMax, Len2D(o - st->o0), st->ladderTicks, st->aaLadderTicks, st->aaTicks, st->strafeTicks, true };
            r.Out("%-9s %-4s %s in %.2f s: z max %.0f (start %.0f), x max %.0f, moved %.0f units; ticks on the ladder %d (anti-aim active on it %d), anti-aim %d, strafed %d",
                  s.name, kFsNames[fs], x.reachedMs >= 0 ? "reached the goal" : "did NOT reach the goal",
                  (x.reachedMs >= 0 ? x.reachedMs : ms) / 1000.f, x.zMax, st->o0.z, x.xMax, x.dist, x.ladderTicks, x.aaLadderTicks, x.aaTicks, x.strafeTicks);
            return Next;
        }, 8000 });
        // 4 next set / station
        r.steps.push_back({ "next", [st](Run& r) -> Res {
            if (r.StepMs() < 200) return Wait;
            if (++st->fi < st->sets.size()) { r.Goto(2); return Wait; }
            st->fi = 0;
            if (++st->si < st->stations.size()) { r.Goto(2); return Wait; }
            return Next;
        }, 1000 });
        // 5 report
        r.steps.push_back({ "report", [st](Run& r) -> Res {
            float slack = r.ParamF("slack", 1.25f);
            for (size_t s = 0; s < st->stations.size(); ++s) {
                const EnvStation& e = st->stations[s];
                const MoveEnvState::Out& off = st->res[s][0];
                if (off.reachedMs < 0) {
                    ++r.env;
                    r.Out("[ENV] %s: features off did not reach the goal in %.1f s (z max %.0f, x max %.0f): the station / map, "
                          "not a feature; its checks skipped (is %s loaded, the station where tests/maps says?)",
                          e.name, e.secs, off.zMax, off.xMax, st->map.c_str());
                    continue;
                }
                if (!strcmp(e.name, "pool")) AaWaterReport(r, *st);
                for (size_t f = 1; f < st->sets.size(); ++f) {
                    const MoveEnvState::Out& x = st->res[s][f];
                    float lim = off.reachedMs * slack + 250.f;
                    r.AddCheck(x.reachedMs >= 0 && x.reachedMs <= lim,
                               "%s, %s: goal reached in %.2f s vs %.2f s with the features off (<= %.2f s = %.2f x + 0.25, provisional)",
                               e.name, kFsNames[st->sets[f]], x.reachedMs >= 0 ? x.reachedMs / 1000.f : -1.f, off.reachedMs / 1000.f,
                               lim / 1000.f, slack);
                }
            }
            return Next;
        }, 0 });
    }

    // ================================================================================
    // esp_align: ESP boxes, health bars and names vs the players' projected bones
    // ================================================================================
    // The rage setup (de_nuke spot, one still enemy bot, test damage scales), the bot at 300 /
    // 800 / 1500 units (cases ak300, ak800, ak1500 of the rage table: only their distances
    // matter). ESP on (full boxes, health bar, name, skeleton). For 1 s per distance, every new
    // frame the ESP test hook recorded (features/ESP.hpp ESPTest: the box as drawn and the origin
    // / head bone of that frame, its view matrix and screen) is compared with those points
    // projected again here, tol = max(4 px, 8 % of the box height) (provisional: the box is the
    // collision AABB's projection, 0.8 x its width; its bottom edge is the near bottom corners, which
    // project below the origin by ~64 x f x 16 / d^2 px: ~8 px at 300 units on 1080p (f = 720),
    // 4.8 % of the box there, ~1 px at 800):
    //   bottom edge vs the projected origin (feet) y, the box centre x vs the feet x: within tol
    //   the head bone y between the box top - tol and 20 % of the box height + tol below it
    //   (standing: the head bone ~64 of 72 units: ~11 %), its x inside the box
    //   the name centred on the box (1 px) and above it; the bar drawn with the bot's health
    //   the drawn origin within 2 units of the pawn's origin read now (not stale)
    //   the bot drawn in >= 95 % of the frames
    // T44 B1: the reference is independent of ESP's own inputs. The game thread keeps a ring of
    // the bot's m_vecAbsOrigin and head bone per tick plus the view matrix it reads itself
    // (dwViewMatrix); a new ESP frame (seen at tick T) is graded against those of ticks T-3..T
    // (the frame was drawn inside that window), projected with the game thread's matrix, the
    // closest one counting. Then a "moving" window per distance: for 1 s the bot is moved 3 units
    // a tick (192 u/s, a walk) back and forth along the line to us, 0-64 units, by setpos_player
    // on every tick; the box and the drawn origin against the ring: a stale origin (a cache several
    // ticks old) is off by 3+ units a tick and fails "not stale", which a still bot could never
    // show. (The bot's own walk was not reliable here: with bot_stop 0 it saw us and stood aiming,
    // 0 / 0 / 23 units in 1 s, and with bot_ignore_players 1 as well it still stood, 0 units in
    // 2.5 s on every distance, T50.)
    // Then: health set to 63 (ent_fire): the bar's health follows within 0.5 s and equals it;
    // optional dormant=x,y,z: the bot moved there (out of view, maybe dormant): no box while
    // dormant; bot_kill (respawn off): no box for the dead bot from 2 frames after its death.
    // Every frame sampled during the run: no box on a pawn that is dead or dormant now ("ghost").
    struct EspState {
        std::shared_ptr<RageState> rs;
        std::shared_ptr<ESPTest::Frame> fr = std::make_shared<ESPTest::Frame>();
        long      lastFrame = 0, frame0 = 0;
        ULONGLONG t0 = 0, mark = 0;
        uintptr_t pawn = 0; int slot = 0;
        int       samples = 0, drawn = 0, bad = 0, nameBad = 0, hpBad = 0, stale = 0, ghost = 0, ghostChecked = 0;
        float     eBottom = 0.f, eCx = 0.f, headLo = 1e9f, headHi = -1e9f, eOrigin = 0.f, tolAt = 0.f;
        std::string ghostWhy, badWhy;
        int       phase = 0, deadFrame = 0, deadSamples = 0, deadGhost = 0, kills = 0;
        // B1: the game thread's own reference (ring by tick)
        struct RefTick { int tick = -1; Vector3 origin{}, head{}; bool headOk = false; };
        RefTick   ref[8];
        int       refTick = -1;
        Matrix4x4 vmGame{};
        float     vmDiff = 0.f;              // largest |ESP's matrix - the game thread's| element
        int       movSamples = 0, movDrawn = 0, movStale = 0, movBad = 0; float movOrigin = 0.f, movDist = 0.f;
        Vector3   movStart{};
        int       slideTick = -1, slideTick0 = -1;   // the moving window: last tick moved, its first tick
        ULONGLONG revAt = 0;
    };
    // The game thread's reference of this tick (B1).
    inline void EspRefTick(Run& r, EspState& s, uintptr_t pawn) {
        if (!r.ctx || r.tick == s.refTick) return;
        s.refTick = r.tick;
        EspState::RefTick& t = s.ref[r.tick & 7];
        t.tick = r.tick;
        t.origin = pawn ? GetAbsOrigin(pawn) : Vector3{};
        t.headOk = pawn && Skeleton::BonePos(pawn, Skeleton::Head, t.head);
        s.vmGame = Read<Matrix4x4>(r.client + offsets::client::dwViewMatrix);
    }
    // The box of ESP record x against the reference ticks T-3..T: the smallest bottom / centre
    // error of the feet, whether the head is in the box, and the drawn origin's distance to the
    // closest reference origin (segments between ticks, 4 sub-steps).
    struct EspGrade { bool ok = false; float eb = 1e9f, ec = 1e9f, eo = 1e9f; bool headIn = false; Vector2 feet{}, head{}; };
    inline EspGrade EspGradeRec(const EspState& s, const ESPTest::Rec& x, const ESPTest::Frame& f, int tick) {
        EspGrade g;
        float tol = fmaxf(4.f, 0.08f * x.h), cx = x.x + x.w * 0.5f;
        const EspState::RefTick* prev = nullptr;
        for (int dt = 3; dt >= 0; --dt) {
            const EspState::RefTick& t = s.ref[(tick - dt) & 7];
            if (t.tick != tick - dt) { prev = nullptr; continue; }
            for (int k = prev ? 1 : 4; k <= 4; ++k) {       // the segment prev -> t (and t alone)
                float a = k / 4.f;
                Vector3 o = prev ? prev->origin + (t.origin - prev->origin) * a : t.origin;
                float eo = Len2D(x.origin - o) + fabsf(x.origin.z - o.z);
                if (eo < g.eo) g.eo = eo;
                Vector2 feet, head;
                if (!W2S(o, feet, s.vmGame, f.sw, f.sh)) continue;
                float eb = fabsf(x.y + x.h - feet.y), ec = fabsf(cx - feet.x);
                bool hIn = false;
                if (t.headOk && (!prev || prev->headOk)) {
                    Vector3 hw = prev ? prev->head + (t.head - prev->head) * a : t.head;
                    hIn = W2S(hw, head, s.vmGame, f.sw, f.sh) && head.y >= x.y - tol && head.y <= x.y + 0.2f * x.h + tol &&
                          fabsf(head.x - cx) <= x.w * 0.5f;
                }
                if (fmaxf(eb, ec) < fmaxf(g.eb, g.ec)) { g.eb = eb; g.ec = ec; g.feet = feet; g.head = head; g.headIn = hIn; }
            }
            prev = &t;
        }
        g.ok = g.eb <= tol && g.ec <= tol && g.headIn;
        return g;
    }

    // One ghost pass over a frame: a box whose pawn is not alive or is dormant now.
    inline void EspGhosts(EspState& s, const ESPTest::Frame& f) {
        for (int k = 0; k < f.n; ++k) {
            const ESPTest::Rec& x = f.rec[k];
            ++s.ghostChecked;
            if (!IsAlive(x.pawn) || IsDormant(x.pawn)) {
                if (!s.ghost++) {
                    char b[160]; snprintf(b, sizeof(b), "slot %d pawn %p %s", x.slot, (void*)x.pawn, IsAlive(x.pawn) ? "dormant" : "dead");
                    s.ghostWhy = b;
                }
            }
        }
    }

    // The moving window of "align" (B1): the bot moved along the line to us every tick for 1 s
    // (see above); every new frame's box and drawn origin against the game thread's reference
    // ring. Then the next distance (or the next step).
    inline Res EspMoving(Run& r, EspState& s, const char* name) {
        uintptr_t pawn = 0;
        int slot = EnemySlot(r.local, pawn);
        ULONGLONG el = GetTickCount64() - s.t0;
        if (pawn && slot && r.tick != s.slideTick) {
            // a triangle 0..64 units toward us and back, 3 units a tick (quiet: no log line a tick)
            if (s.slideTick0 < 0) s.slideTick0 = r.tick;
            s.slideTick = r.tick;
            float ph = fmodf((r.tick - s.slideTick0) * 3.f, 128.f), off = ph < 64.f ? ph : 128.f - ph;
            Vector3 to = GetAbsOrigin(r.local) - s.movStart; to.z = 0.f;
            float len = Len2D(to);
            if (len > 1.f) {
                Vector3 p = s.movStart + to * (off / len);
                int idx = s.rs->idxMode == 1 ? slot - 1 : slot;
                Console::ExecF("setpos_player %d %.1f %.1f %.1f 64", idx, p.x, p.y, s.movStart.z + 4.f);
            }
        }
        ESPTest::Snapshot(*s.fr);
        const ESPTest::Frame& f = *s.fr;
        if (el >= 150 && f.frame != s.lastFrame) {
            s.lastFrame = f.frame;
            EspGhosts(s, f);
            if (pawn) {
                ++s.movSamples;
                for (int k = 0; k < f.n; ++k) {
                    if (f.rec[k].pawn != pawn) continue;
                    ++s.movDrawn;
                    EspGrade g = EspGradeRec(s, f.rec[k], f, r.tick);
                    s.movOrigin = fmaxf(s.movOrigin, g.eo);
                    if (g.eo > 2.f) ++s.movStale;
                    if (!g.ok) ++s.movBad;
                    break;
                }
                s.movDist = fmaxf(s.movDist, Len2D(GetAbsOrigin(pawn) - s.movStart));
            }
        }
        if (el < 1150) return Wait;
        bool moved = s.movDist >= 32.f;
        r.Out("%s moving: the bot moved %.0f units (setpos_player a tick); %d/%d frames drew it, %d off the reference, drawn origin max %.2f units off",
              name, s.movDist, s.movDrawn, s.movSamples, s.movBad, s.movOrigin);
        if (!moved) r.AddCheck(false, "%s moving: the bot moved only %.0f units in 1 s (setpos_player every tick, >= 32 needed to tell a stale origin)", name, s.movDist);
        else {
            r.AddCheck(s.movDrawn > 0 && s.movStale == 0, "%s moving: the drawn origin follows the walking bot (max %.2f units off ticks T-3..T, <= 2; %d of %d frames stale)",
                       name, s.movOrigin, s.movStale, s.movDrawn);
            r.AddCheck(s.movDrawn > 0 && s.movBad * 10 <= s.movDrawn, "%s moving: box on the walking bot's reference feet / head in %d of %d frames (>= 90 %%, provisional)",
                       name, s.movDrawn - s.movBad, s.movDrawn);
        }
        s.phase = 0;
        if (++s.rs->ci < s.rs->cases.size()) { r.Goto(3); return Wait; }
        return Next;
    }

    inline void EspOn() {
        g_cfg.esp_enabled = true; g_cfg.esp_boxes = true; g_cfg.esp_box_style = 0; g_cfg.esp_health_bar = true;
        g_cfg.esp_name = true; g_cfg.esp_skeleton = true; g_cfg.esp_armor_bar = true; g_cfg.esp_vis_check = false;
    }

    inline void BuildEspAlign(Run& r) {
        auto es = std::make_shared<EspState>();
        es->rs = std::make_shared<RageState>();
        for (const char* n : { "ak300", "ak800", "ak1500" })
            for (const RageCase& c : kRageCases) if (!strcmp(c.name, n)) es->rs->cases.push_back(&c);
        r.cleanup = { "mp_respawn_on_death_t 1; mp_respawn_on_death_ct 1; bot_stop 1", "ent_fire player sethealth 100",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, es->rs, 1.f, 0);   // steps 0-4: setup, spot, bot, weapon, place

        // 5 align at this distance
        r.steps.push_back({ "align", [es](Run& r) -> Res {
            EspState& s = *es;
            const RageCase& c = *s.rs->cases[s.rs->ci];
            if (r.First()) {
                g_cfg.rage_enabled = false;
                EspOn();
                s.t0 = GetTickCount64();
                s.samples = s.drawn = s.bad = s.nameBad = s.hpBad = s.stale = 0;
                s.eBottom = s.eCx = s.eOrigin = 0.f; s.headLo = 1e9f; s.headHi = -1e9f; s.badWhy.clear();
                s.vmDiff = 0.f; s.refTick = -1;
                for (auto& t : s.ref) t = EspState::RefTick{};
                s.phase = 0;
                return Wait;
            }
            uintptr_t pawn = 0;
            EnemySlot(r.local, pawn);
            EspRefTick(r, s, pawn);
            ULONGLONG el = GetTickCount64() - s.t0;
            if (s.phase == 1) return EspMoving(r, s, c.name);
            if (el < 300) return Wait;                 // the box's smoothing (0.45 a frame) settles
            ESPTest::Snapshot(*s.fr);
            const ESPTest::Frame& f = *s.fr;
            if (f.frame != s.lastFrame) {
                s.lastFrame = f.frame;
                EspGhosts(s, f);
                for (int k = 0; k < 16; ++k) s.vmDiff = fmaxf(s.vmDiff, fabsf((&f.vm.m[0][0])[k] - (&s.vmGame.m[0][0])[k]));
                if (pawn) {
                    ++s.samples;
                    const ESPTest::Rec* x = nullptr;
                    for (int k = 0; k < f.n; ++k) if (f.rec[k].pawn == pawn) x = &f.rec[k];
                    if (x) {
                        ++s.drawn;
                        float tol = fmaxf(4.f, 0.08f * x->h);
                        EspGrade g = EspGradeRec(s, *x, f, r.tick);
                        float hf = g.headIn ? (g.head.y - x->y) / x->h : -1.f;   // the head's depth into the box, x height
                        if (g.eb > s.eBottom && g.eb < 1e8f) { s.eBottom = g.eb; s.tolAt = tol; }
                        if (g.ec < 1e8f) s.eCx = fmaxf(s.eCx, g.ec);
                        if (g.headIn) { s.headLo = fminf(s.headLo, hf); s.headHi = fmaxf(s.headHi, hf); }
                        if (!g.ok) {
                            if (!s.bad++) {
                                char b[200];
                                snprintf(b, sizeof(b), "box %.0f,%.0f %.0fx%.0f, reference feet %.0f,%.0f (errors %.1f / %.1f), head in %d, tol %.1f",
                                         x->x, x->y, x->w, x->h, g.feet.x, g.feet.y, g.eb, g.ec, g.headIn, tol);
                                s.badWhy = b;
                            }
                        }
                        float cx = x->x + x->w * 0.5f;
                        if (!x->name || fabsf(x->nameX + x->nameW * 0.5f - cx) > 1.f || x->nameY + x->nameH > x->y + 1.f) ++s.nameBad;
                        if (!x->bar || x->hp != Read<int32_t>(pawn + EO::m_iHealth)) ++s.hpBad;
                        s.eOrigin = fmaxf(s.eOrigin, g.eo);
                        if (g.eo > 2.f) ++s.stale;
                    }
                }
            }
            if (el < 1300) return Wait;
            int n = s.samples, d = s.drawn;
            r.Out("%s: %d/%d frames drew the bot; bottom vs feet max %.1f px (tol %.1f there), centre vs feet max %.1f px, head bone at %.0f-%.0f %% of the box from its top",
                  c.name, d, n, s.eBottom, s.tolAt, s.eCx, s.headLo * 100.f, s.headHi * 100.f);
            r.AddCheck(n >= 20 && d * 100 >= n * 95, "%s: bot boxed in %d/%d sampled frames (>= 95 %%, >= 20 frames)", c.name, d, n);
            r.AddCheck(d > 0 && s.bad == 0, "%s: box edges on the projected feet / head (tol max(4 px, 8 %% of the height), provisional): %d frame(s) off%s%s",
                       c.name, s.bad, s.bad ? ": first " : "", s.badWhy.c_str());
            r.AddCheck(d > 0 && s.nameBad == 0, "%s: name centred on the box (1 px) and above it: %d frame(s) off", c.name, s.nameBad);
            r.AddCheck(d > 0 && s.hpBad == 0, "%s: health bar drawn with the bot's health: %d frame(s) off", c.name, s.hpBad);
            r.AddCheck(d > 0 && s.stale == 0, "%s: the drawn origin is the pawn's of ticks T-3..T (max %.2f units off, <= 2: not stale)", c.name, s.eOrigin);
            r.AddCheck(s.vmDiff <= 1e-3f, "%s: ESP's view matrix == the one the game thread reads (largest element difference %g; the player does not turn)", c.name, s.vmDiff);
            // the moving window (B1): the bot moved every tick for 1 s (EspMoving)
            s.phase = 1; s.t0 = GetTickCount64();
            s.movSamples = s.movDrawn = s.movStale = s.movBad = 0; s.movOrigin = 0.f; s.movDist = 0.f;
            s.movStart = pawn ? GetAbsOrigin(pawn) : Vector3{};
            s.slideTick = s.slideTick0 = -1;
            return Wait;
        }, 6000 });

        // 6 health: the bar follows a health change
        r.steps.push_back({ "health", [es](Run& r) -> Res {
            EspState& s = *es;
            if (r.First()) {
                s.pawn = 0; s.slot = EnemySlot(r.local, s.pawn);
                if (!s.pawn) return r.Failf("no enemy bot alive for the health check");
                r.Cmd("ent_fire player sethealth 63");
                s.mark = 0; s.samples = s.hpBad = 0;
                return Wait;
            }
            if (!s.mark) {
                if (Read<int32_t>(s.pawn + EO::m_iHealth) != 63) return r.StepMs() > 3000 ? r.Failf("sethealth 63 did not reach the bot") : Wait;
                s.mark = GetTickCount64();
                return Wait;
            }
            ULONGLONG el = GetTickCount64() - s.mark;
            ESPTest::Snapshot(*s.fr);
            if (el >= 500 && s.fr->frame != s.lastFrame) {
                s.lastFrame = s.fr->frame;
                EspGhosts(s, *s.fr);
                for (int k = 0; k < s.fr->n; ++k)
                    if (s.fr->rec[k].pawn == s.pawn) { ++s.samples; if (s.fr->rec[k].hp != 63) ++s.hpBad; }
            }
            if (el < 1000) return Wait;
            r.AddCheck(s.samples >= 5 && s.hpBad == 0, "health 100 -> 63: the bar drew 63 in %d/%d frames from 0.5 s after the change (all)",
                       s.samples - s.hpBad, s.samples);
            r.Cmd("ent_fire player sethealth 100");
            return Next;
        }, 6000 });

        // 7 dormant (dormant=x,y,z): the bot moved out of view; no box while it is dormant
        r.steps.push_back({ "dormant", [es](Run& r) -> Res {
            EspState& s = *es;
            const char* p = r.Param("dormant", nullptr);
            if (!p) {
                r.Env("dormant: not forced (dormant=x,y,z moves the bot there): no dormant box check this run (every sampled frame was still checked for boxes on dormant pawns)");
                return Next;
            }
            if (r.First()) {
                float x, y, z;
                if (sscanf(p, "%f,%f,%f", &x, &y, &z) != 3) return r.Failf("dormant=%s: want x,y,z", p);
                s.pawn = 0; s.slot = EnemySlot(r.local, s.pawn);
                if (!s.pawn) return r.Failf("no enemy bot alive for the dormant check");
                int idx = s.rs->idxMode == 1 ? s.slot - 1 : s.slot;
                r.Cmd("setpos_player %d %.1f %.1f %.1f", idx, x, y, z);
                s.mark = 0; s.samples = 0; s.deadGhost = 0;
                return Wait;
            }
            if (!s.mark) {
                if (!IsDormant(s.pawn)) {
                    if (r.StepMs() < 3000) return Wait;
                    r.Env("dormant: the bot never went dormant at %s in 3 s: not checked", p);
                    return Next;
                }
                ESPTest::Snapshot(*s.fr);
                s.deadFrame = (int)s.fr->frame;
                s.mark = GetTickCount64();
                return Wait;
            }
            ESPTest::Snapshot(*s.fr);
            if (IsDormant(s.pawn) && s.fr->frame >= s.deadFrame + 2 && s.fr->frame != s.lastFrame) {
                s.lastFrame = s.fr->frame;
                ++s.samples;
                for (int k = 0; k < s.fr->n; ++k) if (s.fr->rec[k].pawn == s.pawn) { ++s.deadGhost; break; }
            }
            if (GetTickCount64() - s.mark < 600) return Wait;
            r.AddCheck(s.samples >= 5 && s.deadGhost == 0, "dormant bot: no box in %d/%d frames while dormant (all, >= 5 frames)",
                       s.samples - s.deadGhost, s.samples);
            return Next;
        }, 6000 });

        // 8 dead: respawn off, bot_kill; no box for the dead bot
        r.steps.push_back({ "dead", [es](Run& r) -> Res {
            EspState& s = *es;
            if (r.First()) {
                s.pawn = 0; s.slot = EnemySlot(r.local, s.pawn);
                if (!s.pawn) return r.Failf("no enemy bot alive for the dead check");
                r.Cmd("mp_respawn_on_death_t 0; mp_respawn_on_death_ct 0; bot_kill");
                s.mark = 0; s.deadSamples = s.deadGhost = 0; s.kills = 1;
                return Wait;
            }
            ESPTest::Snapshot(*s.fr);
            if (!s.mark) {
                if (IsAlive(s.pawn)) return r.StepMs() > 3000 ? r.Failf("bot_kill did not kill the bot in 3 s") : Wait;
                s.deadFrame = (int)s.fr->frame;
                s.mark = GetTickCount64();
                return Wait;
            }
            // T44 D3: the bot must stay dead for the window. Respawn is off, but the warmup can
            // still bring it back: then it is killed again (up to 3 times) and the frames while
            // it lives do not count. A box on the slot counts only while the slot has no live
            // pawn (a respawned pawn drawn on the same slot is not a ghost of the dead one).
            uintptr_t slotPawn = s.slot >= 1 && s.slot <= 64 ? EntityCache::g_slotPawn[s.slot].load(std::memory_order_relaxed) : 0;
            bool slotAlive = slotPawn && IsAlive(slotPawn);
            if ((IsAlive(s.pawn) || slotAlive) && s.kills < 3) {
                ++s.kills;
                r.Out("dead: the bot came back (warmup respawn): bot_kill again (%d)", s.kills);
                r.Cmd("mp_respawn_on_death_t 0; mp_respawn_on_death_ct 0; bot_kill");
                s.mark = 0;
                return Wait;
            }
            if (!IsAlive(s.pawn) && !slotAlive && s.fr->frame >= s.deadFrame + 2 && s.fr->frame != s.lastFrame) {
                s.lastFrame = s.fr->frame;
                ++s.deadSamples;
                EspGhosts(s, *s.fr);
                for (int k = 0; k < s.fr->n; ++k)
                    if (s.fr->rec[k].pawn == s.pawn || s.fr->rec[k].slot == s.slot) { ++s.deadGhost; break; }
            }
            if (GetTickCount64() - s.mark < 600 || (s.deadSamples < 5 && GetTickCount64() - s.mark < 3000)) return Wait;
            r.AddCheck(s.deadSamples >= 5 && s.deadGhost == 0, "dead bot: no box in %d/%d frames after its death (all, >= 5 frames)",
                       s.deadSamples - s.deadGhost, s.deadSamples);
            return Next;
        }, 6000 });

        // 9 revive (T44 C3): respawn on again, the bot back alive (kicked and re-added if the
        // respawn does not bring it), everyone's health back to 100
        r.steps.push_back({ "revive", [es](Run& r) -> Res {
            EspState& s = *es;
            if (r.First()) {
                r.Cmd("mp_respawn_on_death_t 1; mp_respawn_on_death_ct 1; bot_stop 1");
                s.revAt = 0;
                return Wait;
            }
            uintptr_t pawn = 0;
            if (EnemySlot(r.local, pawn) && pawn && IsAlive(pawn)) {
                r.Cmd("ent_fire player sethealth 100");
                r.Out("revive: the enemy bot is alive again after %.1f s; health 100", r.StepMs() / 1000.0);
                return Next;
            }
            if (!s.revAt && r.StepMs() > 3000) {
                s.revAt = GetTickCount64();
                r.Out("revive: the dead bot did not respawn in 3 s: kicked and a new one added");
                r.Cmd("bot_kick; bot_quota_mode normal; %s", Read<uint8_t>(r.local + EO::m_iTeamNum) == 2 ? "bot_add_ct" : "bot_add_t");
            }
            return Wait;
        }, 12000 });

        // 10 report: ghost boxes over every sampled frame
        r.steps.push_back({ "report", [es](Run& r) -> Res {
            EspState& s = *es;
            g_cfg.esp_enabled = false;
            r.AddCheck(s.ghostChecked > 0 && s.ghost == 0, "no box on a dead or dormant pawn: %d of %d boxes checked%s%s",
                       s.ghost, s.ghostChecked, s.ghost ? ", first " : "", s.ghostWhy.c_str());
            return Next;
        }, 0 });
    }

    // ================================================================================
    // vis_cost: what the visuals cost a frame
    // ================================================================================
    // The rage setup with the bot at 300 units (on screen, large), then phases of `secs` s
    // (the first 0.5 s of each left out): a priming phase with every visual on (chams materials
    // made, not counted), then off / on / off / on ... (rounds=2). Every visual on: ESP (boxes,
    // skeleton, health / armor bars, names, visibility colours), glow (team too), chams Galaxy
    // (three passes) through walls + the Galaxy overlay through walls, velocity graph, pen
    // crosshair, hit markers / numbers. Measured from the profiler (debug/Profile.hpp): the
    // render thread's "frame" zone (our work per Present: sum / calls, read every tick; the
    // once-a-second Report reset is detected and its partial second dropped) and the frame rate
    // (its calls per second). Chams draw inside the game's own scene rendering, outside "frame":
    // only the frame time shows them. Limits (provisional): our work with everything on <= 300 us a
    // frame (the budget, ROADMAP Phase 5 / debug/Profile.hpp), the visuals' share <= 250 us of it,
    // the frame time on <= 1.15 x off + 1 ms. Parameters: secs=4, rounds=2, budget=300, extra=250,
    // ftslack=1.15.
    struct ZoneRead { int64_t sum = 0; int32_t calls = 0; bool have = false; };
    inline Profile::Zone* FindZone(const char* name, const char* thread) {
        int n = Profile::g_count.load();
        if (n > Profile::kMaxZones) n = Profile::kMaxZones;
        for (int i = 0; i < n; ++i) {
            Profile::Zone& z = Profile::g_zones[i];
            if (z.name && z.thread && !strcmp(z.name, name) && !strcmp(z.thread, thread)) return &z;
        }
        return nullptr;
    }
    // Sum / calls since the last read; after Report's reset (the counters went down) only what
    // came since the reset (the frames between the last read and the reset are lost, in sum and
    // calls alike).
    inline void ZoneDelta(Profile::Zone* z, ZoneRead& last, int64_t& dSum, int32_t& dCalls) {
        int32_t c = z->calls.load(std::memory_order_relaxed);
        int64_t s = z->sum.load(std::memory_order_relaxed);
        if (!last.have || c < last.calls || s < last.sum) { dCalls = last.have ? c : 0; dSum = last.have ? s : 0; }
        else { dCalls = c - last.calls; dSum = s - last.sum; }
        last.sum = s; last.calls = c; last.have = true;
    }

    inline void VisualsAll(bool on) {
        if (on) EspOn(); else g_cfg.esp_enabled = false;
        g_cfg.esp_vis_check = on;
        g_cfg.glow_enabled = on; g_cfg.glow_team = on;
        g_cfg.chams_enabled = on; g_cfg.chams_xqz = on; g_cfg.chams_team = on; g_cfg.chams_material = 5;   // Galaxy: three passes
        g_cfg.chams_ov_enabled = on; g_cfg.chams_ov_type = 4; g_cfg.chams_ov_xqz = on;                       // Galaxy overlay
        g_cfg.velgraph_enabled = on;
        g_cfg.pen_enabled = on;
        g_cfg.hitfx_marker = on; g_cfg.hitfx_numbers = on;
    }

    struct CostState {
        std::shared_ptr<RageState> rs;
        Profile::Zone* zFrame = nullptr; Profile::Zone* zEsp = nullptr;
        ZoneRead lf, le;
        int       phase = 0;               // 0 prime, then off / on alternating
        ULONGLONG t0 = 0;
        double    sum[2] = {}, sumEsp[2] = {}, ms[2] = {};
        long      calls[2] = {};
        ULONGLONG last = 0;
    };

    inline void BuildVisCost(Run& r) {
        auto cs = std::make_shared<CostState>();
        cs->rs = std::make_shared<RageState>();
        for (const RageCase& c : kRageCases) if (!strcmp(c.name, "ak300")) cs->rs->cases.push_back(&c);
        r.cleanup = { "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, cs->rs, 1.f, 0);   // steps 0-4

        const float secs = r.ParamF("secs", 4.f);
        const int rounds = r.ParamI("rounds", 2);
        r.steps.push_back({ "measure", [cs, secs, rounds](Run& r) -> Res {
            CostState& s = *cs;
            ULONGLONG now = GetTickCount64();
            if (r.First()) {
#if !SDK_PROFILE
                return r.Failf("the profiler is compiled out (SDK_PROFILE 0): nothing to measure");
#endif
                s.zFrame = FindZone("frame", "render");
                s.zEsp = FindZone("esp", "render");
                if (!s.zFrame) return r.Failf("profiler zone \"frame\" (render) not registered");
                g_cfg.rage_enabled = false;
                s.phase = 0; s.t0 = now; s.last = 0;
                VisualsAll(true);
                s.lf = ZoneRead{}; s.le = ZoneRead{};
                r.Out("priming: every visual on for 1.5 s (chams materials made), then %d x off / on, %.1f s each", rounds, secs);
                return Wait;
            }
            int64_t ds = 0, dse = 0; int32_t dc = 0, dce = 0;
            ZoneDelta(s.zFrame, s.lf, ds, dc);
            if (s.zEsp) ZoneDelta(s.zEsp, s.le, dse, dce);
            ULONGLONG el = now - s.t0;
            float len = s.phase == 0 ? 1500.f : secs * 1000.f;
            if (s.phase > 0 && el >= 500 && s.last) {   // frames and time over the same span: since the last counted read
                int on = (s.phase - 1) & 1;    // phases 1, 3, ...: off; 2, 4, ...: on
                s.sum[on] += ds * Profile::UsPerTick(); s.sumEsp[on] += dse * Profile::UsPerTick();
                s.calls[on] += dc;
                s.ms[on] += (double)(now - s.last);
            }
            s.last = s.phase > 0 && el >= 500 ? now : 0;
            if (el < (ULONGLONG)len) return Wait;
            if (s.phase >= rounds * 2) {
                VisualsAll(false);
                for (int on = 0; on < 2; ++on)
                    r.Out("visuals %s: %ld frames in %.1f s (%.1f fps, frame time %.2f ms), our Present work %.1f us a frame (esp zone %.1f)",
                          on ? "on " : "off", s.calls[on], s.ms[on] / 1000.0, s.ms[on] > 0 ? s.calls[on] * 1000.0 / s.ms[on] : 0.0,
                          s.calls[on] ? s.ms[on] / s.calls[on] : 0.0, s.calls[on] ? s.sum[on] / s.calls[on] : 0.0,
                          s.calls[on] ? s.sumEsp[on] / s.calls[on] : 0.0);
                double work[2], ft[2];
                for (int on = 0; on < 2; ++on) { work[on] = s.calls[on] ? s.sum[on] / s.calls[on] : 0.0; ft[on] = s.calls[on] ? s.ms[on] / s.calls[on] : 0.0; }
                float budget = r.ParamF("budget", 300.f), extra = r.ParamF("extra", 250.f), ftslack = r.ParamF("ftslack", 1.15f);
                r.AddCheck(s.calls[0] >= 50 && s.calls[1] >= 50, "frames measured: off %ld, on %ld (>= 50 each)", s.calls[0], s.calls[1]);
                r.AddCheck(s.calls[1] > 0 && work[1] <= budget, "our Present work with every visual on: %.1f us a frame (<= %.0f, the frame budget; provisional)",
                           work[1], budget);
                r.AddCheck(s.calls[1] > 0 && work[1] - work[0] <= extra, "the visuals' share of it: %.1f us a frame (%.1f on - %.1f off, <= %.0f; provisional)",
                           work[1] - work[0], work[1], work[0], extra);
                // T44 B9: both phases pinned at a frame cap (fps_max or vsync) hide any frame cost:
                // the frame time check is then ENV, not a pass. Capped = on and off within 3 % of
                // each other AND at the monitor's refresh rate (or half of it) or a common fps_max
                // value, within 2 %. (fps_max itself can't be read from here: no convar access.)
                double fpsOn = ft[1] > 0.0 ? 1000.0 / ft[1] : 0.0, fpsOff = ft[0] > 0.0 ? 1000.0 / ft[0] : 0.0;
                bool same = fpsOff > 0.0 && fabs(fpsOn - fpsOff) / fpsOff < 0.03;
                const char* capWhy = nullptr; char capBuf[64] = {};
                if (same) {
                    DEVMODEA dm{}; dm.dmSize = sizeof(dm);
                    double hz = EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 ? (double)dm.dmDisplayFrequency : 0.0;
                    auto atCap = [&](double cap) { return cap > 0.0 && fabs(fpsOff - cap) / cap < 0.02 && fabs(fpsOn - cap) / cap < 0.02; };
                    if (atCap(hz) || atCap(hz / 2.0)) { snprintf(capBuf, sizeof(capBuf), "the monitor's %.0f Hz (vsync)", hz); capWhy = capBuf; }
                    for (double cap : { 60.0, 64.0, 120.0, 128.0, 144.0, 165.0, 200.0, 240.0, 300.0, 400.0, 500.0 })
                        if (!capWhy && atCap(cap)) { snprintf(capBuf, sizeof(capBuf), "%.0f fps (fps_max?)", cap); capWhy = capBuf; }
                }
                if (capWhy)
                    r.Env("frame time on vs off not measurable: both at %.1f / %.1f fps = %s; lift the cap (fps_max 0, vsync off) to measure it",
                          fpsOn, fpsOff, capWhy);
                else
                    r.AddCheck(s.calls[1] > 0 && ft[1] <= ft[0] * ftslack + 1.0, "frame time %.2f ms on vs %.2f off (<= %.2f x + 1 ms, chams' draw passes included; provisional)",
                               ft[1], ft[0], ftslack);
                return Next;
            }
            ++s.phase;
            s.t0 = now; s.last = 0;
            VisualsAll(((s.phase - 1) & 1) != 0);
            return Wait;
        }, (DWORD)(secs * 1000.f * rounds * 2 + 8000) });
    }
}
}
