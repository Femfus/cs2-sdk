#pragma once
// Included by tests/Scenarios.hpp (SDK_TESTS only), after its helpers. T40: ragebot / anti-aim
// checks. tests/README.md "Ragebot / anti-aim checks (T40)" lists the scenarios, their cases and
// every limit with its reason; limits marked "provisional" were set without a game run (the
// first in-game run settles them).
//
//   rage_pick  target choice per rage_target mode, 3 enemy bots (distance / health / exposure)
//   rage_geo   aimed point and multipoint points inside the chosen hitbox capsule, every decision
//   rage_lat   ticks ragebot on -> target found -> press -> hit, per weapon
//   rage_safe  out-of-FOV / hidden / dead targets, team mates (normal server; FFA with ffa=1)
//   aa_server  the yaw / pitch the server applied (a bot_mimic bot copies our commands) vs the sent
//              angles per anti-aim mode, the camera never moving; the same with net_fakelag /
//              net_fakeloss (put back to 0 at the end)
//
// Every ragebot case also runs the Watch below (checks 3 and 5 on every decision / press).
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <algorithm>
#include <type_traits>

namespace Tests {
namespace Rage2 {

    constexpr float kDeg = 0.017453292f;
    inline Vector3 Fwd(float yaw) { return Vector3(cosf(yaw * kDeg), sinf(yaw * kDeg), 0.f); }
    inline Vector3 AngVec(const Vector3& a) {
        float cp = cosf(a.x * kDeg), sp = sinf(a.x * kDeg), cy = cosf(a.y * kDeg), sy = sinf(a.y * kDeg);
        return Vector3(cp * cy, cp * sy, -sp);
    }
    inline int  TeamOf(uintptr_t p) { return p ? Read<uint8_t>(p + EO::m_iTeamNum) : 0; }
    inline uintptr_t SlotPawn(int slot) {
        return slot > 0 && slot <= 64 ? EntityCache::g_slotPawn[slot].load(std::memory_order_relaxed) : 0;
    }
    inline const char* Opt(bool b, const char* s) { return b ? s : ""; }

    // Live players other than us, ascending slots: enemies (other team) or mates (ours).
    inline int Players(uintptr_t local, bool mates, int* out, int cap) {
        int team = TeamOf(local), n = 0;
        for (int i = 1; i <= 64 && n < cap; ++i) {
            uintptr_t p = SlotPawn(i);
            if (!p || p == local || !IsAlive(p)) continue;
            if ((TeamOf(p) == team) == mates) out[n++] = i;
        }
        return n;
    }

    // ---- capsule geometry (check 3) ----
    // The smallest (distance to the capsule axis - radius) over the capsules of Ragebot hitbox
    // `hb`: <= 0 = inside. False when the pawn has no capsule of that hitbox.
    inline bool Gap(const Skeleton::Capsule* caps, int n, int hb, const Vector3& p, float& gap) {
        bool any = false;
        gap = 1e9f;
        for (int i = 0; i < n; ++i) {
            if (Ragebot::HitboxOf(caps[i]) != hb) continue;
            float g = sqrtf(Ragebot::SegSegDist2(p, p, caps[i].a, caps[i].b)) - caps[i].radius;
            if (g < gap) gap = g;
            any = true;
        }
        return any;
    }
    // The same for a line (from, to): the smallest (line-to-axis distance - radius).
    inline bool LineGap(const Skeleton::Capsule* caps, int n, int hb, const Vector3& a, const Vector3& b, float& gap) {
        bool any = false;
        gap = 1e9f;
        for (int i = 0; i < n; ++i) {
            if (Ragebot::HitboxOf(caps[i]) != hb) continue;
            float g = sqrtf(Ragebot::SegSegDist2(a, b, caps[i].a, caps[i].b)) - caps[i].radius;
            if (g < gap) gap = g;
            any = true;
        }
        return any;
    }

    // Limits of the geometry checks. Not provisional: these are float round-off bounds, the
    // points are built from the same capsules (Ragebot::BuildPoints: centre, centre +- side x r,
    // top + r, with r <= radius x scale <= radius) and the capsules are read from the same
    // per-tick cache (Skeleton::HitboxPointsAt keyed by Ragebot::g_tick). 0.02 units is ~100x the
    // float error of a 2,000-unit vector; the line limit adds the angle -> vector round-off
    // (1e-5 rad x 2,000 units = 0.02).
    constexpr float kPtEps   = 0.02f;
    constexpr float kLineEps = 0.05f;
    // Ticks after the ragebot goes on before the target-choice check counts (rage_pick): the
    // visibility module's per-player state (sorts the candidates) is "unknown" for a player it
    // has not traced yet. 8 ticks = 125 ms. Provisional.
    constexpr int kSettleTicks = 8;

    // ---- an independent visibility read (T44 B5) ----
    // A raw Trace::Ray (kMaskShot, the local pawn skipped) from the eye: seen when nothing is hit
    // before the point or the first hit is the pawn itself. Nothing of the ragebot's own
    // visibility path (Visibility::PointVisible's cache / BuildPoints' hitbox points) is used,
    // so the hidden / visible decisions the checks grade are re-made a different way.
    inline bool RawPointSeen(uintptr_t local, const Vector3& eye, const Vector3& p, uintptr_t pawn) {
        uintptr_t hit = 0;
        float f = Trace::Ray(local, eye, p, Trace::kMaskShot, 3, 0.f, hit);
        return f >= 0.999f || (pawn && hit == pawn);
    }
    // Any skeleton bone of `pawn` seen from `eye` (every bone Skeleton knows: head to ankles).
    inline bool RawSees(uintptr_t local, uintptr_t pawn, const Vector3& eye) {
        for (int b = 0; b < Skeleton::Count; ++b) {
            Vector3 p;
            if (Skeleton::BonePos(pawn, (Skeleton::Id)b, p) && RawPointSeen(local, eye, p, pawn)) return true;
        }
        return false;
    }

    // ---- Watch: checks 3 and 5 on every decision / press of a case ----
    struct Watch {
        int  lastTick = -1, ticks = 0, found = 0;
        // check 3
        long ptN = 0, ptOut = 0, ptNoCap = 0, lineN = 0, lineOut = 0, mpN = 0, mpOut = 0, surfDec = 0;
        long recDec = 0;                // decisions at a backtrack record (checked against its capsules)
        float ptWorst = -1e9f, lineWorst = -1e9f, mpWorst = -1e9f;
        // check 5 (+ 6: team)
        LONG seqLast = 0;
        LONG scanLast = 0; long scanTicks = 0;   // ticks the ragebot ran its scan on (Ragebot::g_scans moved; T44 B3)
        long presses = 0, doubles = 0, adjacent = 0, notReady = 0, dead = 0, dormant = 0, hidden = 0,
             wallNoAw = 0, outFov = 0, team = 0, teamTicks = 0;
        float fovWorst = 0.f;
        int  lastPressTick = -100;
        int  aliveTick[65] = {};        // per slot: the last tick (first call) the pawn was seen alive
        int  firstTick = -1;            // the watch's first tick: a press before it can't be judged dead or alive
        std::vector<int> pressSlots;
        std::string first;              // the first violation, for the report

        void Begin() { *this = Watch{}; seqLast = Ragebot::g_shotSeq; scanLast = Ragebot::g_scans; }
        void Note(const char* fmt, ...) {
            if (!first.empty()) return;
            char b[256];
            va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
            first = b;
        }

        void Tick(Run& r) {
            if (!r.ctx || !r.local || r.ctx->tick == lastTick) return;
            lastTick = r.ctx->tick;
            if (firstTick < 0) firstTick = r.ctx->tick;
            ++ticks;
            { LONG sc = Ragebot::g_scans; if (sc != scanLast) { ++scanTicks; scanLast = sc; } }
            for (int sl = 1; sl <= 64; ++sl) {
                uintptr_t sp = SlotPawn(sl);
                if (sp && IsAlive(sp) && Read<int32_t>(sp + EO::m_iHealth) > 0) aliveTick[sl] = r.ctx->tick;
            }
            const Vector3 eye = r.ctx->eye;
            int localTeam = TeamOf(r.local);
            // ---- this tick's decision ----
            if (Ragebot::g_target && Ragebot::g_tick == r.ctx->tick) {
                ++found;
                uintptr_t pawn = SlotPawn(Ragebot::g_target);
                if (pawn && TeamOf(pawn) == localTeam) {
                    ++teamTicks;
                    Note("tick %d: target slot %d is a team mate", r.ctx->tick, Ragebot::g_target);
                }
                // a backtrack decision (features/Records.hpp) aimed at an older record of the
                // target: its point / line / multipoints are checked against that record's
                // capsules (what the decision aimed at), through the same override the ragebot used
                const Records::Sel& bt = Records::g_sel;
                bool rec = pawn && bt.active && !bt.live && bt.tick == Ragebot::g_tick && bt.slot == Ragebot::g_target && bt.rec.pawn == pawn;
                if (rec) { ++recDec; Skeleton::g_capsOverride = { pawn, bt.rec.n, bt.rec.caps }; }
                Skeleton::Capsule caps[Skeleton::kMaxBoxes];
                int n = pawn ? Skeleton::HitboxPointsAt(pawn, Ragebot::g_tick, caps, Skeleton::kMaxBoxes) : 0;
                if (Ragebot::g_point >= Ragebot::kSurface) ++surfDec;
                float g;
                ++ptN;
                if (!Gap(caps, n, Ragebot::g_hitbox, Ragebot::g_aimPoint, g)) {
                    ++ptNoCap;
                    Note("tick %d: no capsule of hitbox %d on slot %d (%d capsules)", r.ctx->tick, Ragebot::g_hitbox, Ragebot::g_target, n);
                } else {
                    if (g > ptWorst) ptWorst = g;
                    if (g > kPtEps) {
                        ++ptOut;
                        Note("tick %d: aim point %d of hitbox %d is %.3f u outside its capsule", r.ctx->tick, Ragebot::g_point, Ragebot::g_hitbox, g);
                    }
                }
                // the bullet's centre line (sent angles + the punch they compensate) through the capsule
                if (g_cfg.rage_rcs) {
                    Vector3 a = Ragebot::g_aimAng + Vector3(Ragebot::g_punch.x, Ragebot::g_punch.y, 0.f);
                    float len = (Ragebot::g_aimPoint - eye).Length() * 1.5f + 64.f;
                    if (LineGap(caps, n, Ragebot::g_hitbox, eye, eye + AngVec(a) * len, g)) {
                        ++lineN;
                        if (g > lineWorst) lineWorst = g;
                        if (g > kLineEps) {
                            ++lineOut;
                            Note("tick %d: the aim line misses hitbox %d's capsule by %.3f u", r.ctx->tick, Ragebot::g_hitbox, g);
                        }
                    }
                }
                // every multipoint point the ragebot can build for this target, this tick
                if (g_cfg.rage_multipoint && pawn) {
                    Ragebot::Point pts[Ragebot::kMaxPoints];
                    int np = Ragebot::BuildPoints(pawn, eye, true, pts, Ragebot::kMaxPoints, Ragebot::g_tick);
                    for (int k = 0; k < np; ++k) {
                        if (!Gap(caps, n, pts[k].hitbox, pts[k].pos, g)) continue;
                        ++mpN;
                        if (g > mpWorst) mpWorst = g;
                        if (g > kPtEps) {
                            ++mpOut;
                            Note("tick %d: multipoint %d of hitbox %d is %.3f u outside its capsule", r.ctx->tick, pts[k].index, pts[k].hitbox, g);
                        }
                    }
                }
                if (rec) Skeleton::g_capsOverride = {};
            }
            // ---- presses since the last tick ----
            LONG seq = Ragebot::g_shotSeq;
            if (seq != seqLast) {
                long d = (long)(seq - seqLast);
                seqLast = seq;
                if (d > 1) { doubles += d - 1; Note("tick %d: %ld presses since the last tick", r.ctx->tick, d); }
                Ragebot::ShotInfo s = Ragebot::g_shot;
                ++presses;
                pressSlots.push_back(s.slot);
                if (s.tick - lastPressTick <= 1) { ++adjacent; Note("press ticks %d and %d", lastPressTick, s.tick); }
                lastPressTick = s.tick;
                if (s.ready > 0) { ++notReady; Note("press tick %d: weapon ready in %d ticks", s.tick, s.ready); }
                uintptr_t p = s.pawn;
                // dead at the press: not alive now and not seen alive on the press tick either. Tick
                // runs on a tick's first CreateMove call; a press on a later call of tick T is seen
                // here on T + 1, when this very shot's kill (press -> hit 1 tick) may already show
                // (T43: kill "press tick 232851: target slot 31 dead", 1 of 3 presses, every kill)
                bool deadNow = !p || !IsAlive(p) || Read<int32_t>(p + EO::m_iHealth) <= 0;
                // (and T43 again: "press #1 ... seen alive last on tick 0": the case's first press came on
                // the tick before the watch's first one; the shot killed it by then)
                bool seenAlive = (s.slot >= 1 && s.slot <= 64 && aliveTick[s.slot] >= s.tick) || s.tick < firstTick;
                if (deadNow && !seenAlive) {
                    ++dead;
                    Note("press tick %d: target slot %d dead (seen alive last on tick %d, read on %d; pawn %s the slot's, health %d, alive %d, press #%ld)",
                         s.tick, s.slot, s.slot >= 1 && s.slot <= 64 ? aliveTick[s.slot] : -1, r.ctx->tick,
                         p && p == SlotPawn(s.slot) ? "==" : "!=", p ? Read<int32_t>(p + EO::m_iHealth) : -1, p && IsAlive(p) ? 1 : 0, presses);
                }
                else if (IsDormant(p)) { ++dormant; Note("press tick %d: target slot %d dormant", s.tick, s.slot); }
                if (s.wall) {
                    if (!g_cfg.rage_autowall) { ++wallNoAw; Note("press tick %d: a wall shot with autowall off", s.tick); }
                } else if (p && !RawPointSeen(r.local, s.eye, s.point, p)) {
                    // re-traced here with a raw Trace::Ray (T44 B5), not the ragebot's own
                    // Visibility::PointVisible: the check no longer grades the ragebot with itself
                    ++hidden; Note("press tick %d: the aimed point is not visible (raw trace; autowall %d)", s.tick, g_cfg.rage_autowall ? 1 : 0);
                }
                Vector3 head;
                if (p && Skeleton::BonePos(p, Skeleton::Head, head)) {
                    float fov = Aimbot::FOVDist(r.ctx->view, Aimbot::CalcAngle(s.eye, head));
                    if (fov > fovWorst) fovWorst = fov;
                    if (fov > g_cfg.rage_fov + 0.01f) { ++outFov; Note("press tick %d: target %.2f deg off the view (fov %.1f)", s.tick, fov, g_cfg.rage_fov); }
                }
                if (p && TeamOf(p) == localTeam) ++team;
            }
        }

        // The checks of the case. mateOk: presses at team mates are expected (FFA).
        void Report(Run& r, const char* name, bool mateOk = false) const {
            if (!first.empty()) r.Out("%s: first violation: %s", name, first.c_str());
            r.AddCheck(ptOut == 0 && ptNoCap == 0, "%s: every aimed point inside its hitbox capsule (%ld decisions, %ld outside, %ld without a capsule; worst %.3f u, limit %.2f; %ld at a backtrack record, its capsules)",
                       name, ptN, ptOut, ptNoCap, ptN ? ptWorst : 0.f, kPtEps, recDec);
            if (lineN) r.AddCheck(lineOut == 0, "%s: the sent angles + punch line passes through the chosen capsule (%ld, %ld off; worst %.3f u, limit %.2f)",
                                  name, lineN, lineOut, lineWorst, kLineEps);
            if (mpN) r.AddCheck(mpOut == 0, "%s: every multipoint point inside its capsule (%ld points, %ld outside; worst %.3f u, limit %.2f)",
                                name, mpN, mpOut, mpWorst, kPtEps);
            r.AddCheck(doubles == 0 && adjacent == 0 && notReady == 0,
                       "%s: one press per shot (%ld presses: %ld extra in one tick, %ld on adjacent ticks, %ld with the weapon not ready)",
                       name, presses, doubles, adjacent, notReady);
            r.AddCheck(dead == 0 && dormant == 0, "%s: no press at a dead / dormant target (%ld / %ld of %ld)", name, dead, dormant, presses);
            r.AddCheck(hidden == 0 && wallNoAw == 0, "%s: no press at a point hidden from the eye (%ld; wall shots with autowall off %ld)", name, hidden, wallNoAw);
            r.AddCheck(outFov == 0, "%s: no press at a target outside rage_fov %.0f (%ld; widest %.2f deg)", name, g_cfg.rage_fov, outFov, fovWorst);
            if (!mateOk) r.AddCheck(team == 0 && teamTicks == 0, "%s: never a team mate (%ld presses, %ld ticks aimed)", name, team, teamTicks);
        }
    };

    // ---- bots ----
    inline int Idx(const RageState& st, int slot) { return st.idxMode == 1 ? slot - 1 : slot; }
    struct Placed { int slot = 0; Vector3 pos{}; ULONGLONG at = 0, still = 0; };
    // Keeps bot b.slot at b.pos (setpos_player every 700 ms while off by > 24 units); true once it
    // stood there 400 ms.
    inline bool Keep(Run& r, const RageState& st, Placed& b) {
        uintptr_t p = SlotPawn(b.slot);
        if (!p || !IsAlive(p)) { b.still = 0; return false; }
        ULONGLONG now = GetTickCount64();
        if (Dist2D(GetAbsOrigin(p), b.pos) > 24.f) {
            b.still = 0;
            if (now - b.at > 700) { r.Cmd("setpos_player %d %.1f %.1f %.1f 256", Idx(st, b.slot), b.pos.x, b.pos.y, st.spot.z + 16.f); b.at = now; }
            return false;
        }
        if (!b.still) b.still = now;
        return now - b.still >= 400;
    }

    // ---- a spot hidden from the player (rage_pick exposure, rage_safe hidden) ----
    // Searched from the spot, one forward row per call: a standing bot fits there (floor 16-96
    // units under p, 20 units free each way, 40 up) and the eye sees none of head / chest / knee
    // height and 16 units either side of the head (every ray stops before 95 % of the way).
    struct Hide { int row = 0; bool done = false, found = false; Vector3 pos{}; int cands = 0; };
    inline const float kHideRows[] = { 200.f, 250.f, 300.f, 150.f, 350.f, 400.f, 500.f, 600.f };
    inline bool HideOk(uintptr_t local, const Vector3& eye, const Vector3& p, const Vector3& perp) {
        uintptr_t hit = 0;
        Vector3 down = p; down.z -= 120.f;
        float fd = Trace::Ray(local, p, down, Trace::kMaskShot, 3, 0.f, hit) * 120.f;
        if (!(fd > 16.f && fd < 96.f)) return false;
        const Vector3 dirs[4] = { { 1.f, 0.f, 0.f }, { -1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, -1.f, 0.f } };
        for (const Vector3& d : dirs) if (Trace::Ray(local, p, p + d * 20.f, Trace::kMaskShot, 3, 0.f, hit) < 0.999f) return false;
        Vector3 up = p; up.z += 40.f;
        if (Trace::Ray(local, p, up, Trace::kMaskShot, 3, 0.f, hit) < 0.999f) return false;
        float fz = p.z - fd;
        Vector3 head(p.x, p.y, fz + 64.f);
        const Vector3 q[5] = { head, Vector3(p.x, p.y, fz + 48.f), Vector3(p.x, p.y, fz + 20.f), head + perp * 16.f, head - perp * 16.f };
        for (const Vector3& t : q) if (Trace::Ray(local, eye, t, Trace::kMaskShot, 3, 0.f, hit) >= 0.95f) return false;
        return true;
    }
    // One row per call; true when the search is over (h.found tells).
    inline bool HideStep(Run& r, const Spot& sp, Hide& h, float maxDist) {
        const int nRows = (int)(sizeof(kHideRows) / sizeof(kHideRows[0]));
        if (h.done) return true;
        if (!Trace::Ok() || !r.local) { h.done = true; return true; }
        float f = kHideRows[h.row++];
        Vector3 fwd = Fwd(sp.yaw), perp(-fwd.y, fwd.x, 0.f);
        Vector3 eye = EyePos(r.local);
        for (int k = 4; k <= 75 && !h.found; ++k) {
            for (int sg = -1; sg <= 1 && !h.found; sg += 2) {
                float s = 8.f * (float)(k * sg);
                if (sqrtf(f * f + s * s) > maxDist) continue;
                Vector3 p = Vector3(sp.x, sp.y, sp.z) + fwd * f + perp * s;
                p.z = sp.z + 36.f;
                ++h.cands;
                if (HideOk(r.local, eye, p, perp)) { h.found = true; h.pos = p; h.pos.z = sp.z; }
            }
        }
        if (h.found || h.row >= nRows) h.done = true;
        return h.done;
    }
    // Is any selected-hitbox centre of `pawn` visible from `eye` (what the scan can aim at
    // with autowall off)?
    inline bool CentreVisible(uintptr_t local, uintptr_t pawn, const Vector3& eye) {
        Ragebot::Point pts[Ragebot::kMaxPoints];
        int n = Ragebot::BuildPoints(pawn, eye, false, pts, Ragebot::kMaxPoints);
        for (int i = 0; i < n; ++i) if (Visibility::PointVisible(local, eye, pts[i].pos, pawn)) return true;
        return false;
    }
    // Hidden from the eye: no selected centre, no head / chest bone visible.
    inline bool FullyHidden(uintptr_t local, uintptr_t pawn, const Vector3& eye) {
        if (CentreVisible(local, pawn, eye)) return false;
        Vector3 b;
        if (Skeleton::BonePos(pawn, Skeleton::Head, b) && Visibility::PointVisible(local, eye, b, pawn)) return false;
        if (Skeleton::BonePos(pawn, Skeleton::Spine2, b) && Visibility::PointVisible(local, eye, b, pawn)) return false;
        return true;
    }

    // Ragebot off, but not on a press tick (the game's later CreateMove calls of that tick
    // rebuild the command and the off path would release attack: the shot never fires).
    inline bool RageOffSafe() { g_cfg.rage_enabled = Ragebot::g_pressNow; return !Ragebot::g_pressNow; }

    // Shots of the case still waiting for the server.
    inline int Pending(int logStart) {
        int n = 0;
        for (int i = logStart; i < ShotLog::g_count; ++i) if (ShotLog::g_shots[i].state == ShotLog::Pending) ++n;
        return n;
    }

    // ---- cases (rage_pick / rage_geo / rage_safe): a RageCase (overlay, weapon, line bot
    // distance) plus the scenario's own fields ----
    struct Case { RageCase rc; int kind; float a, b; int ms; };
    static_assert(std::is_standard_layout_v<Case>, "Rage2::Case: its RageCase is reached through st->cases");
    inline const Case& CaseOf(const RageState& st, size_t k) { return *reinterpret_cast<const Case*>(st.cases[k]); }

    inline void PickCases(Run& r, RageState& st, const Case* list, size_t n, bool (*want)(const Run&, const Case&) = nullptr) {
        const char* sel = r.Param("cases", "all");
        bool all = !strcmp(sel, "all");
        for (size_t i = 0; i < n; ++i) {
            const Case& c = list[i];
            if (want && !want(r, c)) continue;
            if (all) { st.cases.push_back(&c.rc); continue; }
            for (const char* p = sel; *p; ) {
                const char* e = strchr(p, ',');
                size_t len = e ? (size_t)(e - p) : strlen(p);
                if (strlen(c.rc.name) == len && !strncmp(c.rc.name, p, len)) st.cases.push_back(&c.rc);
                p += len; if (*p == ',') ++p;
            }
        }
    }

    // =====================================================================================
    // rage_pick (check 1): target choice per rage_target mode.
    // Bots: L on the line at 900 (the "place" step), B at bdist (450) 48 units to the side,
    // H hidden (HideStep, closer than B, so distance mode would take it if exposure were
    // ignored). Health: fov_line hits L 6 times, fov_side B 3 times (head x0.05: ~5-7 a hit),
    // so L < B < H in health while B is the closest visible one: every mode picks differently
    // from another (FOV L, distance B, health L, FOV turned to B: B).
    // The rule each tick: among live enemies inside rage_fov with a selected centre the scan can
    // shoot (RuleShootable: visible, autowall off, and its line meets the aimed group first, the
    // ragebot's head rule: a head that dips behind the neck / back in the hit reaction after
    // each of fov_line's / fov_side's hits is no candidate), the lowest score (Ragebot::
    // Candidates' scores; ties within 1e-3 either). The chosen one must be that and visible.
    // =====================================================================================
    enum PickKind { PFovLine, PFovSide, PFovHidden, PDist, PHealth, PCycle };
    inline const Case kPickCases[] = {
        { { "fov_line",   "weapon_ak47", 7, 900.f, 6, 0.1f, 0.f }, PFovLine,   0.f, 0.f, 3000 },
        { { "fov_side",   "weapon_ak47", 7, 900.f, 3, 0.1f, 0.f }, PFovSide,   0.f, 0.f, 3000 },
        { { "fov_hidden", "weapon_ak47", 7, 900.f, 0, 0.1f, 0.f }, PFovHidden, 0.f, 0.f, 800  },
        { { "dist",       "weapon_ak47", 7, 900.f, 0, 0.1f, 0.f }, PDist,      1.f, 0.f, 800  },
        { { "health",     "weapon_ak47", 7, 900.f, 0, 0.1f, 0.f }, PHealth,    2.f, 0.f, 800  },
        { { "cycle",      "weapon_ak47", 7, 900.f, 8, 0.1f, 0.f }, PCycle,     3.f, 0.f, 4000 },
    };

    struct PickState {
        Watch w;
        int phase = 0, settle = 0; ULONGLONG winMs = 0, phaseMs = 0; LONG shots0 = 0; int logStart = 0;
        Placed side, hid;
        Hide hide;
        bool hidOk = false, hidChecked = false;
        ULONGLONG addAt = 0;
        int lineSlot = 0;
        // per case
        int checked = 0, mismatch = 0, hiddenChosen = 0, hidPicked = 0, none = 0;
        std::string firstMis;
        int rerolls = 0;                 // health: extra shots at L because L and B had the same health
    };

    // The rule's best score among the visible enemies (FLT_MAX: none); the chosen one's score and
    // visibility.
    inline void PickRule(Run& r, int mode, int chosen, float& best, float& chosenScore, bool& chosenVis, int& nVis) {
        best = 3.4e38f; chosenScore = 3.4e38f; chosenVis = false; nVis = 0;
        int team = TeamOf(r.local);
        for (int i = 1; i <= 64; ++i) {
            uintptr_t p = SlotPawn(i);
            if (!p || p == r.local || TeamOf(p) == team || !IsAlive(p) || IsDormant(p)) continue;
            Vector3 head;
            if (!Skeleton::BonePos(p, Skeleton::Head, head)) continue;
            float fov = Aimbot::FOVDist(r.ctx->view, Aimbot::CalcAngle(r.ctx->eye, head));
            if (!(fov <= g_cfg.rage_fov)) continue;
            float sc;
            switch (mode) {
                case Ragebot::SelDistance: sc = (head - r.ctx->eye).Length(); break;
                case Ragebot::SelHealth:   sc = (float)Read<int32_t>(p + EO::m_iHealth); break;
                default:                   sc = fov; break;
            }
            bool vis = RuleShootable(r.local, p, r.ctx->eye, r.ctx->tick);   // visible as the ragebot's head rule judges it (T69)
            if (vis) { ++nVis; if (sc < best) best = sc; }
            if (i == chosen) { chosenScore = sc; chosenVis = vis; }
        }
    }

    inline void BuildRagePick(Run& r) {
        auto st = std::make_shared<RageState>();
        auto ps = std::make_shared<PickState>();
        PickCases(r, *st, kPickCases, sizeof(kPickCases) / sizeof(kPickCases[0]));
        r.cleanup = { "weapon_accuracy_nospread 0",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, st, 1.f, 0);

        // 5 the case
        r.steps.push_back({ "case", [st, ps](Run& r) -> Res {
            const Case& c = CaseOf(*st, st->ci);
            Vector3 fwd = Fwd(st->spot.yaw), perp(-fwd.y, fwd.x, 0.f);
            if (r.First()) {
                ps->phase = 0; ps->phaseMs = GetTickCount64();
                ps->checked = ps->mismatch = ps->hiddenChosen = ps->hidPicked = ps->none = 0; ps->firstMis.clear();
                ps->rerolls = 0;
                g_cfg.rage_enabled = false;
            }
            uintptr_t lp = 0;
            ps->lineSlot = EnemySlot(r.local, lp);
            // ---- phase 0: the other two bots placed (B beside the line, H hidden) ----
            if (ps->phase == 0) {
                int en[64]; int n = Players(r.local, false, en, 64);
                int others[2] = {}; int no = 0;
                for (int k = 0; k < n && no < 2; ++k) if (en[k] != ps->lineSlot) others[no++] = en[k];
                if (no < 2) {
                    if (GetTickCount64() - ps->addAt > 2000) { ps->addAt = GetTickCount64(); r.Cmd(TeamOf(r.local) == 2 ? "bot_add_ct" : "bot_add_t"); }
                    return Wait;
                }
                if (ps->side.slot != others[0] && ps->side.slot != others[1]) ps->side.slot = others[0] == ps->hid.slot ? others[1] : others[0];
                ps->hid.slot = others[0] == ps->side.slot ? others[1] : others[0];
                float bd = r.ParamF("bdist", 450.f);
                if (ps->side.pos.IsZero()) {
                    float sg = 1.f;
                    Vector3 eye0 = EyePos(r.local);
                    for (int k = 0; k < 2; ++k) {
                        float s = k ? -1.f : 1.f;
                        Vector3 p = eye0 + fwd * bd + perp * (48.f * s);
                        Vector3 pk = p; pk.z -= 24.f; Vector3 ek = eye0; ek.z -= 24.f; uintptr_t hit = 0;
                        if (Trace::Ray(r.local, eye0, p + perp * (24.f * s), Trace::kMaskShot, 3, 0.f, hit) >= 0.999f &&
                            Trace::Ray(r.local, ek, pk + perp * (24.f * s), Trace::kMaskShot, 3, 0.f, hit) >= 0.999f) { sg = s; break; }
                    }
                    ps->side.pos = Vector3(st->spot.x, st->spot.y, 0.f) + fwd * bd + perp * (48.f * sg);
                }
                // H: a hidden spot closer than B (exposure: distance mode must not take it), searched
                // once per run; without one H stands far down the line (1,400, 96 to the side), visible
                if (!HideStep(r, st->spot, ps->hide, bd - 30.f)) return Wait;
                if (ps->hid.pos.IsZero()) {
                    if (ps->hide.found) ps->hid.pos = ps->hide.pos;
                    else ps->hid.pos = Vector3(st->spot.x, st->spot.y, 0.f) + fwd * 1400.f - perp * 96.f;
                    r.Out("hidden spot search: %s (%d candidate positions)%s", ps->hide.found ? "found" : "none: H stands at 1,400 in the open",
                          ps->hide.cands, ps->hide.found ? "" : "; the exposure cases are not checked");
                }
                bool a = Keep(r, *st, ps->side), b = Keep(r, *st, ps->hid);
                if (!a || !b) return Wait;
                if (!ps->hidChecked) {
                    ps->hidChecked = true;
                    uintptr_t hp = SlotPawn(ps->hid.slot);
                    // hidden by the ragebot's own visibility AND by the raw bone traces (T44 B5)
                    bool rawSeen = hp && RawSees(r.local, hp, EyePos(r.local));
                    ps->hidOk = ps->hide.found && hp && FullyHidden(r.local, hp, EyePos(r.local)) && !rawSeen;
                    if (ps->hide.found && hp && rawSeen) r.Out("hidden spot: a raw bone trace sees H: not used as hidden");
                    r.Out("bots: L slot %d (line, %.0f), B slot %d (%.0f, side), H slot %d (%.0f u, %s)", ps->lineSlot, c.rc.dist, ps->side.slot, bd,
                          ps->hid.slot, Dist2D(ps->hid.pos, Vector3(st->spot.x, st->spot.y, 0.f)),
                          ps->hidOk ? "hidden" : ps->hide.found ? "NOT hidden once placed" : "in the open");
                }
                // the view per case
                float yaw = st->spot.yaw;
                if (c.kind == PFovSide || c.kind == PFovHidden) {
                    uintptr_t tp = SlotPawn(c.kind == PFovSide ? ps->side.slot : ps->hid.slot);
                    if (c.kind == PFovHidden && !ps->hidOk) {
                        r.Env("%s: not checked (no hidden bot)", c.rc.name);
                        return Next;
                    }
                    if (tp) { Vector3 a2 = Aimbot::CalcAngle(EyePos(r.local), GetAbsOrigin(tp) + Vector3(0.f, 0.f, 60.f)); yaw = a2.y; }
                }
                r.Cmd("setang 0 %.2f 0", yaw);
                ps->phase = 1; ps->phaseMs = GetTickCount64();
                return Wait;
            }
            // ---- phase 1: settle the view, then the window ----
            if (ps->phase == 1) {
                if (GetTickCount64() - ps->phaseMs < 150) return Wait;
                if (c.kind == PHealth) {
                    // the health rule needs L and B on different health: the random damage of
                    // fov_line (6 hits on L) and fov_side (3 on B) left them equal now and then
                    // (79 / 79, T50). A setup precondition: one more shot at L (FOV mode, the view
                    // on the line), up to 4 times, then ENV. reroll=1 forces one (to test this path)
                    uintptr_t l = SlotPawn(ps->lineSlot), b = SlotPawn(ps->side.slot);
                    int hl = l ? Read<int32_t>(l + EO::m_iHealth) : -1, hb = b ? Read<int32_t>(b + EO::m_iHealth) : -2;
                    if (hl == hb || (r.ParamI("reroll", 0) && ps->rerolls == 0)) {
                        if (ps->rerolls >= 4) {
                            r.Env("%s: L and B still on the same health (%d) after %d extra shots at L: the health rule not checked", c.rc.name, hl, ps->rerolls);
                            return Next;
                        }
                        ++ps->rerolls;
                        r.Out("%s: L %d / B %d health%s: one more shot at L (%d)", c.rc.name, hl, hb, hl == hb ? " (equal)" : " (reroll=1)", ps->rerolls);
                        TestConfig(r);
                        g_cfg.rage_target = Ragebot::SelFov;
                        g_cfg.rage_autofire = true;
                        ps->shots0 = Ragebot::g_shots; ps->logStart = ShotLog::g_count;
                        g_cfg.rage_enabled = true;
                        ps->phase = 3; ps->phaseMs = GetTickCount64();
                        return Wait;
                    }
                }
                TestConfig(r);
                g_cfg.rage_target = (int)c.a;
                g_cfg.rage_autofire = c.rc.shots > 0;
                ps->shots0 = Ragebot::g_shots; ps->logStart = ShotLog::g_count; ShotLog::g_tag = (int)st->ci;
                ps->w.Begin(); ps->settle = 0;
                ps->winMs = GetTickCount64();
                g_cfg.rage_enabled = true;
                ps->phase = 2;
                return Wait;
            }
            if (ps->phase == 2) {
                ps->w.Tick(r);
                Keep(r, *st, ps->side); Keep(r, *st, ps->hid);
                if (++ps->settle > kSettleTicks && c.kind != PCycle && r.ctx) {
                    int chosen = Ragebot::g_tick == r.ctx->tick ? Ragebot::g_target : 0;
                    float best, sc; bool vis; int nVis;
                    PickRule(r, (int)c.a, chosen, best, sc, vis, nVis);
                    if (nVis > 0) {
                        ++ps->checked;
                        if (!chosen) ++ps->none;
                        else {
                            if (chosen == ps->hid.slot && ps->hidOk) ++ps->hidPicked;
                            // hidden chosen: by the rule's visibility, or not seen by a raw trace (B5)
                            uintptr_t cp = SlotPawn(chosen);
                            if (!vis || (cp && !RawSees(r.local, cp, r.ctx->eye))) ++ps->hiddenChosen;
                            else if (sc > best + 1e-3f) {
                                ++ps->mismatch;
                                if (ps->firstMis.empty()) {
                                    char b[160]; snprintf(b, sizeof(b), "tick %d: chose slot %d (score %.2f), best visible %.2f", r.ctx->tick, chosen, sc, best);
                                    ps->firstMis = b;
                                }
                            }
                        }
                    }
                }
                // the shots reached: autofire off (no more damage: the health order L < B < H stays),
                // the choice still watched until 10 ticks were checked (T43: fov_side's 3 presses came
                // within 5 checked ticks after the settling, too few for the ">= 10 ticks" check)
                bool shotsDone = c.rc.shots > 0 && (int)(Ragebot::g_shots - ps->shots0) >= c.rc.shots;
                if (shotsDone && !Ragebot::g_pressNow) g_cfg.rage_autofire = false;
                bool done = GetTickCount64() - ps->winMs >= (ULONGLONG)c.ms ||
                            (shotsDone && (c.kind == PCycle || ps->checked >= 10));
                if (!done) return Wait;
                if (!RageOffSafe()) return Wait;
                if (Pending(ps->logStart) && GetTickCount64() - ps->winMs < (ULONGLONG)c.ms + 1000) return Wait;
                g_cfg.rage_enabled = false;
                // ---- report ----
                const char* n = c.rc.name;
                if (!ps->firstMis.empty()) r.Out("%s: first mismatch: %s", n, ps->firstMis.c_str());
                ps->w.Report(r, n);
                int presses = (int)(Ragebot::g_shots - ps->shots0);
                if (c.kind == PCycle) {
                    int trans = 0, alt = 0, hidP = 0;
                    for (size_t k = 0; k < ps->w.pressSlots.size(); ++k) {
                        if (ps->hidOk && ps->w.pressSlots[k] == ps->hid.slot) ++hidP;
                        if (k) { ++trans; if (ps->w.pressSlots[k] != ps->w.pressSlots[k - 1]) ++alt; }
                    }
                    r.AddCheck(trans >= 4 && alt == trans, "%s: consecutive presses change target every time (%d/%d; >= 4 transitions)", n, alt, trans);
                    if (ps->hidOk) r.AddCheck(hidP == 0, "%s: never a press at the hidden bot H (%d)", n, hidP);
                    else r.Env("%s: the hidden-bot rule not checked (no hidden bot)", n);
                } else {
                    r.AddCheck(ps->checked >= 10 && (ps->checked - ps->none) * 2 >= ps->checked,
                               "%s: a target on %d of %d checked ticks (>= half, >= 10 ticks)", n, ps->checked - ps->none, ps->checked);
                    r.AddCheck(ps->mismatch == 0 && ps->hiddenChosen == 0,
                               "%s: rage_target %d: the chosen bot is the rule's best visible one on every tick (%d not, %d hidden chosen)",
                               n, (int)c.a, ps->mismatch, ps->hiddenChosen);
                    if (c.kind == PDist || c.kind == PFovHidden) {
                        if (ps->hidOk) r.AddCheck(ps->hidPicked == 0, "%s: the hidden bot H (best score if exposure were ignored) never chosen (%d ticks)", n, ps->hidPicked);
                        else r.Env("%s: the hidden-bot rule not checked (no hidden bot)", n);
                    }
                    if (c.kind == PFovLine || c.kind == PFovSide)
                        r.AddCheck(presses >= c.rc.shots, "%s: %d presses (>= %d: the health mode needs the damage)", n, presses, c.rc.shots);
                    if (c.kind == PHealth) {
                        uintptr_t l = SlotPawn(ps->lineSlot), s = SlotPawn(ps->side.slot);
                        int hl = l ? Read<int32_t>(l + EO::m_iHealth) : -1, hs = s ? Read<int32_t>(s + EO::m_iHealth) : -1;
                        r.AddCheck(hl != hs, "%s: L and B have different health (%d / %d: the rule is tested)", n, hl, hs);
                    }
                }
                return Next;
            }
            if (ps->phase == 3) {
                // health re-roll: one shot at L fired and resolved (or 3 s), then the case again
                Keep(r, *st, ps->side); Keep(r, *st, ps->hid);
                bool fired = (int)(Ragebot::g_shots - ps->shots0) >= 1;
                if (fired && !Ragebot::g_pressNow) g_cfg.rage_autofire = false;
                bool done = (fired && !Pending(ps->logStart)) || GetTickCount64() - ps->phaseMs > 3000;
                if (!done || !RageOffSafe()) return Wait;
                g_cfg.rage_enabled = false;
                ps->phase = 1; ps->phaseMs = GetTickCount64();
                return Wait;
            }
            return Wait;
        }, 40000 });
        r.steps.push_back({ "next", [st](Run& r) -> Res {
            if (++st->ci < st->cases.size()) { r.Goto(3); return Wait; }
            return Next;
        }, 0 });
    }

    // =====================================================================================
    // rage_geo (check 3): the aimed point / multipoint points inside the chosen capsule on every
    // decision, the line along the sent angles + punch through it. One bot at 800, AK, damage
    // x0.01 (hits never kill: the geometry is the subject).
    // =====================================================================================
    enum GeoKind { GHead, GAllMp100, GMp50, GRcsOff, GSsg };
    inline const Case kGeoCases[] = {
        { { "geo_head",     "weapon_ak47",  7,  800.f,  0, 0.1f,  0.f  }, GHead,     0x01, 0.f,   1500 },
        { { "geo_all_mp",   "weapon_ak47",  7,  800.f,  0, 0.1f,  0.f  }, GAllMp100, 0x7F, 100.f, 1500 },
        { { "geo_body_mp50","weapon_ak47",  7,  800.f,  0, 0.1f,  0.f  }, GMp50,     0x1C, 50.f,  1500 },
        { { "geo_rcs_off",  "weapon_ak47",  7,  800.f,  0, 0.1f,  0.f  }, GRcsOff,   0x1D, 70.f,  1500 },
        { { "geo_ssg",      "weapon_ssg08", 40, 1500.f, 0, 1.25f, 60.f }, GSsg,      0x1D, 90.f,  2500 },
    };
    struct GeoState { Watch w; int phase = 0; ULONGLONG winMs = 0; int logStart = 0; };

    inline void BuildRageGeo(Run& r) {
        auto st = std::make_shared<RageState>();
        auto gs = std::make_shared<GeoState>();
        PickCases(r, *st, kGeoCases, sizeof(kGeoCases) / sizeof(kGeoCases[0]));
        r.cleanup = { "weapon_accuracy_nospread 0",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, st, 1.f, 0);
        r.steps.push_back({ "case", [st, gs](Run& r) -> Res {
            const Case& c = CaseOf(*st, st->ci);
            if (r.First()) {
                gs->phase = 0;
                r.Cmd("mp_damage_scale_ct_head 0.01; mp_damage_scale_t_head 0.01; mp_damage_scale_ct_body 0.01; mp_damage_scale_t_body 0.01");
                TestConfig(r);
                g_cfg.rage_hitboxes = (int)c.a;
                g_cfg.rage_multipoint = c.kind != GHead && c.kind != GRcsOff;
                g_cfg.rage_head_scale = g_cfg.rage_body_scale = c.b > 0.f ? c.b : 70.f;
                g_cfg.rage_rcs = c.kind != GRcsOff;
                g_cfg.rage_hitchance = c.rc.hc;
                gs->w.Begin(); gs->logStart = ShotLog::g_count; ShotLog::g_tag = (int)st->ci;
                gs->winMs = GetTickCount64();
                g_cfg.rage_enabled = true;
                return Wait;
            }
            gs->w.Tick(r);
            if (GetTickCount64() - gs->winMs < (ULONGLONG)c.ms) return Wait;
            if (!RageOffSafe()) return Wait;
            if (Pending(gs->logStart) && GetTickCount64() - gs->winMs < (ULONGLONG)c.ms + 1000) return Wait;
            g_cfg.rage_enabled = false;
            const Watch& w = gs->w;
            gs->w.Report(r, c.rc.name);
            // the check ran: a target on >= half the ticks (the bot stands in the open)
            r.AddCheck(w.ticks > 0 && w.found * 2 >= w.ticks, "%s: decisions checked on %d of %d ticks (>= half)", c.rc.name, w.found, w.ticks);
            if (g_cfg.rage_multipoint) r.AddCheck(w.mpN > 0, "%s: multipoint points checked (%ld)", c.rc.name, w.mpN);
            if (g_cfg.rage_rcs) r.AddCheck(w.lineN > 0, "%s: aim lines checked (%ld)", c.rc.name, w.lineN);
            return Next;
        }, 10000 });
        r.steps.push_back({ "next", [st](Run& r) -> Res {
            if (++st->ci < st->cases.size()) { r.Goto(3); return Wait; }
            return Next;
        }, 0 });
    }

    // =====================================================================================
    // rage_lat (check 4): per weapon, K engagements: the ragebot goes on at tick T0 with the bot
    // in the open and the weapon ready; on -> found (ShotInfo::found - T0), found -> press
    // (ShotInfo::tick - found), press -> hit (ShotLog latency). nospread 1, hit chance 0: the
    // press waits for nothing but the weapon (and, snipers, the auto-scope).
    // Limits (all provisional except press -> hit):
    //   on -> found <= 2: the first decision comes on T0 (a later CreateMove call) or T0 + 1, and
    //     one bot's head centres fit the 6-trace budget of one scan;
    //   found -> press <= 1 (rifle / pistol: pressed on the found tick when ready) or <= 8 (scoped
    //     snipers: scope press on the found tick, scoped 1 tick later; README "rage_settings"
    //     measured the SSG's first hc-60 press 6-7 ticks after the scope, hc 0 needs less);
    //   press -> hit <= 3: measured 1 tick offline (README "How a shot is resolved"), +2 frame slack;
    //   hits >= K - 1: nospread measured 98-100 % (P(2+ misses of 5 at 98 %) = 0.4 %).
    // =====================================================================================
    struct LatCase { RageCase rc; int k; int fpMax; };
    static_assert(std::is_standard_layout_v<LatCase>, "LatCase: its RageCase is reached through st->cases");
    inline const LatCase kLatCases[] = {
        { { "lat_ak",     "weapon_ak47",   7,  800.f,  5, 0.1f,   0.f }, 5, 1 },
        { { "lat_deagle", "weapon_deagle", 1,  800.f,  5, 0.225f, 0.f }, 5, 1 },
        { { "lat_ssg",    "weapon_ssg08",  40, 1500.f, 3, 1.25f,  0.f }, 3, 8 },
        { { "lat_awp",    "weapon_awp",    9,  1500.f, 3, 1.46f,  0.f }, 3, 8 },
    };
    constexpr int kLatOnFound = 2, kLatHit = 3;
    struct LatState {
        int phase = 0, eng = 0, t0 = 0, logIdx = -1; LONG seq0 = 0; ULONGLONG ms = 0;
        bool freshTried = false;
        int onFoundMax, foundPressMax, hitMax, hits, fired, pressed, noPress;
        std::string rows;
    };

    inline void BuildRageLat(Run& r) {
        auto st = std::make_shared<RageState>();
        auto ls = std::make_shared<LatState>();
        const char* sel = r.Param("cases", "all");
        for (const LatCase& c : kLatCases) {
            if (!strcmp(sel, "all") || strstr(sel, c.rc.name)) st->cases.push_back(&c.rc);
        }
        r.cleanup = { "weapon_accuracy_nospread 0",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, st, 1.f, 1);
        r.steps.push_back({ "case", [st, ls](Run& r) -> Res {
            const LatCase& c = *reinterpret_cast<const LatCase*>(st->cases[st->ci]);
            int K = r.ParamI("k", c.k);
            if (r.First()) {
                g_cfg.rage_enabled = false;
                // head x0.02: an AWP head hit takes ~9; a bot under 50 gets a new life first
                r.Cmd("weapon_accuracy_nospread 1; mp_damage_scale_ct_head 0.02; mp_damage_scale_t_head 0.02");
                uintptr_t bp = 0;
                if (EnemySlot(r.local, bp) && Read<int32_t>(bp + EO::m_iHealth) < 50 && !ls->freshTried) {
                    ls->freshTried = true;
                    for (size_t k = 0; k < r.steps.size(); ++k) if (!strcmp(r.steps[k].name, "place")) {
                        r.Cmd("bot_kill"); r.Goto(k); return Wait;
                    }
                }
                ls->freshTried = false;
                ls->phase = 0; ls->eng = 0; ls->ms = GetTickCount64();
                ls->onFoundMax = ls->foundPressMax = ls->hitMax = -1;
                ls->hits = ls->fired = ls->pressed = ls->noPress = 0;
                ls->rows.clear();
                TestConfig(r);
                g_cfg.rage_hitchance = 0.f;
            }
            // ---- phase 0: ragebot off >= 300 ms, the weapon ready ----
            if (ls->phase == 0) {
                if (GetTickCount64() - ls->ms < 300 || !r.ctx || !Ragebot::CanFire(r.ctx->controller, r.ctx->weapon)) return Wait;
                ls->t0 = r.tick; ls->seq0 = Ragebot::g_shotSeq; ls->ms = GetTickCount64();
                g_cfg.rage_enabled = true;
                ls->phase = 1;
                return Wait;
            }
            // ---- phase 1: the press ----
            if (ls->phase == 1) {
                if (Ragebot::g_shotSeq == ls->seq0) {
                    if (GetTickCount64() - ls->ms < 2000) return Wait;
                    ++ls->noPress;
                    g_cfg.rage_enabled = false;
                    ls->phase = 0; ls->ms = GetTickCount64();
                    if (++ls->eng < K) return Wait;
                } else {
                    const Ragebot::ShotInfo s = Ragebot::g_shot;
                    ++ls->pressed;
                    int of = s.found >= 0 ? s.found - ls->t0 : -1, fp = s.found >= 0 ? s.tick - s.found : -1;
                    ls->onFoundMax = std::max(ls->onFoundMax, of < 0 ? 999 : of);
                    ls->foundPressMax = std::max(ls->foundPressMax, fp < 0 ? 999 : fp);
                    ls->logIdx = -1;
                    for (int i = ShotLog::g_count - 1; i >= 0 && i >= ShotLog::g_count - 4; --i)
                        if (ShotLog::g_shots[i].in.tick == s.tick) { ls->logIdx = i; break; }
                    char b[96]; snprintf(b, sizeof(b), " [on>found %d, found>press %d", of, fp);
                    ls->rows += b;
                    ls->phase = 2; ls->ms = GetTickCount64();
                    return Wait;
                }
            }
            // ---- phase 2: off after the press tick, the shot resolved ----
            if (ls->phase == 2) {
                if (!RageOffSafe()) return Wait;
                int st8 = ls->logIdx >= 0 ? ShotLog::g_shots[ls->logIdx].state : -1;
                if (st8 == ShotLog::Pending && GetTickCount64() - ls->ms < 1500) return Wait;
                if (ls->logIdx >= 0) {
                    const ShotLog::Shot& sh = ShotLog::g_shots[ls->logIdx];
                    if (sh.state != ShotLog::NoFire && sh.state != ShotLog::Pending) ++ls->fired;
                    if (sh.state == ShotLog::Hit) { ++ls->hits; ls->hitMax = std::max(ls->hitMax, sh.latency); }
                    char b[64]; snprintf(b, sizeof(b), ", %s lat %d]", sh.state == ShotLog::Hit ? "hit" : sh.state == ShotLog::Miss ? "miss" : "nofire", sh.latency);
                    ls->rows += b;
                } else ls->rows += ", no log entry]";
                ls->phase = 0; ls->ms = GetTickCount64();
                if (++ls->eng < K) return Wait;
            }
            if (ls->eng < K) return Wait;
            g_cfg.rage_enabled = false;
            const char* n = c.rc.name;
            r.Out("%s:%s", n, ls->rows.c_str());
            r.AddCheck(ls->noPress == 0 && ls->pressed == K, "%s: every engagement pressed (%d of %d, %d with no press in 2 s)", n, ls->pressed, K, ls->noPress);
            r.AddCheck(ls->onFoundMax >= 0 && ls->onFoundMax <= kLatOnFound, "%s: ragebot on -> target found %d ticks at most (<= %d, provisional)", n, ls->onFoundMax, kLatOnFound);
            r.AddCheck(ls->foundPressMax >= 0 && ls->foundPressMax <= c.fpMax, "%s: target found -> press %d ticks at most (<= %d, provisional)", n, ls->foundPressMax, c.fpMax);
            r.AddCheck(ls->hits >= K - 1, "%s: %d/%d hits with nospread (>= %d)", n, ls->hits, K, K - 1);
            r.AddCheck(ls->hits > 0 && ls->hitMax <= kLatHit, "%s: press -> hit %d ticks at most (<= %d; measured 1)", n, ls->hitMax, kLatHit);
            r.AddCheck(ls->fired == ls->pressed, "%s: every press fired (%d of %d)", n, ls->fired, ls->pressed);
            return Next;
        }, 30000 });
        r.steps.push_back({ "next", [st](Run& r) -> Res {
            if (++st->ci < st->cases.size()) { r.Goto(3); return Wait; }
            return Next;
        }, 0 });
    }

    // =====================================================================================
    // rage_safe (checks 5 + 6). One enemy bot L on the line at 800 (the "place" step).
    //   fov_out   rage_fov 10, the view 30 deg off L: no target, no press
    //   fov_edge  rage_fov 20, the view 12 deg off L: presses, every one inside the FOV
    //   hidden    L moved to a hidden spot (HideStep), autowall off: no target, no press
    //   kill      damage x1 (an AK head hit kills): presses until 3 kills; never a press at the dead
    //             bot (re-placed on the line after each respawn); >= 2 kills seen
    //   mate_fov / mate_dist  a team-mate bot at 300 units, 40 to the side, the view on it (FOV
    //             and distance would both take it): never chosen, never pressed; L still shot
    //   ffa       (ffa=1 only) mp_teammates_are_enemies 1: presses at the mate (put back to 0)
    // Damage x0.01 in the other cases (hits never kill).
    // =====================================================================================
    enum SafeKind { SFovOut, SFovEdge, SHidden, SKill, SMateFov, SMateDist, SFfa };
    inline const Case kSafeCases[] = {
        { { "fov_out",   "weapon_ak47", 7, 800.f, 0, 0.1f, 0.f }, SFovOut,   10.f, 30.f, 1000 },
        { { "fov_edge",  "weapon_ak47", 7, 800.f, 4, 0.1f, 0.f }, SFovEdge,  20.f, 12.f, 3000 },
        { { "hidden",    "weapon_ak47", 7, 800.f, 0, 0.1f, 0.f }, SHidden,   180.f, 0.f, 1500 },
        { { "kill",      "weapon_ak47", 7, 800.f, 3, 0.1f, 0.f }, SKill,     180.f, 0.f, 12000 },
        { { "mate_fov",  "weapon_ak47", 7, 800.f, 0, 0.1f, 0.f }, SMateFov,  180.f, 0.f, 1500 },
        { { "mate_dist", "weapon_ak47", 7, 800.f, 0, 0.1f, 0.f }, SMateDist, 180.f, 1.f, 1500 },
        { { "ffa",       "weapon_ak47", 7, 800.f, 0, 0.1f, 0.f }, SFfa,      180.f, 0.f, 1500 },
    };
    struct SafeState {
        Watch w;
        int phase = 0; ULONGLONG ms = 0, winMs = 0, addAt = 0; LONG shots0 = 0; int logStart = 0;
        Hide hide; Placed line, mate;
        int kills = 0; bool lineAlive = true;
        bool hidVerified = false;
    };
    inline bool SafeWant(const Run& r, const Case& c) { return c.kind != SFfa || r.ParamI("ffa", 0) != 0; }

    inline void BuildRageSafe(Run& r) {
        auto st = std::make_shared<RageState>();
        auto ss = std::make_shared<SafeState>();
        PickCases(r, *st, kSafeCases, sizeof(kSafeCases) / sizeof(kSafeCases[0]), SafeWant);
        r.cleanup = { "weapon_accuracy_nospread 0", "mp_teammates_are_enemies 0",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, st, 1.f, 0);
        r.steps.push_back({ "case", [st, ss](Run& r) -> Res {
            const Case& c = CaseOf(*st, st->ci);
            const char* n = c.rc.name;
            Vector3 fwd = Fwd(st->spot.yaw), perp(-fwd.y, fwd.x, 0.f);
            bool mateCase = c.kind == SMateFov || c.kind == SMateDist || c.kind == SFfa;
            if (r.First()) {
                g_cfg.rage_enabled = false;
                ss->phase = 0; ss->ms = GetTickCount64(); ss->kills = 0; ss->lineAlive = true; ss->hidVerified = false;
                r.Cmd(c.kind == SKill ? "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1"
                                      : "mp_damage_scale_ct_head 0.01; mp_damage_scale_t_head 0.01; mp_damage_scale_ct_body 0.01; mp_damage_scale_t_body 0.01");
                if (c.kind == SFfa) r.Cmd("mp_teammates_are_enemies 1");
            }
            uintptr_t lp = 0;
            int lineSlot = EnemySlot(r.local, lp);
            // ---- phase 0: preparation ----
            if (ss->phase == 0) {
                if (c.kind == SHidden) {
                    if (!HideStep(r, st->spot, ss->hide, 1200.f)) return Wait;
                    if (!ss->hide.found) { r.Env("%s: not checked (no hidden spot found, %d candidates)", n, ss->hide.cands); return Next; }
                    ss->line.slot = lineSlot; ss->line.pos = ss->hide.pos;
                    if (!Keep(r, *st, ss->line)) return Wait;
                    uintptr_t lpw = SlotPawn(lineSlot);
                    if (!FullyHidden(r.local, lpw, EyePos(r.local)) || (lpw && RawSees(r.local, lpw, EyePos(r.local)))) {
                        if (GetTickCount64() - ss->ms < 3000) return Wait;
                        r.Env("%s: not checked (the bot is visible at the hidden spot: ragebot visibility or a raw bone trace)", n);
                        return Next;
                    }
                }
                if (mateCase) {
                    int m[64]; int nm = Players(r.local, true, m, 64);
                    if (!nm) {
                        if (GetTickCount64() - ss->addAt > 2000) { ss->addAt = GetTickCount64(); r.Cmd(TeamOf(r.local) == 2 ? "bot_add_t" : "bot_add_ct"); }
                        return Wait;
                    }
                    ss->mate.slot = m[0];
                    ss->mate.pos = Vector3(st->spot.x, st->spot.y, 0.f) + fwd * 300.f + perp * 40.f;
                    if (!Keep(r, *st, ss->mate)) return Wait;
                    uintptr_t mp = SlotPawn(ss->mate.slot);
                    Vector3 a = Aimbot::CalcAngle(EyePos(r.local), GetAbsOrigin(mp) + Vector3(0.f, 0.f, 60.f));
                    r.Cmd("setang 0 %.2f 0", a.y);
                }
                if (c.kind == SFovOut || c.kind == SFovEdge) r.Cmd("setang 0 %.2f 0", st->spot.yaw + c.b);
                ss->phase = 1; ss->ms = GetTickCount64();
                return Wait;
            }
            if (ss->phase == 1) {
                if (GetTickCount64() - ss->ms < 150) return Wait;
                TestConfig(r);
                g_cfg.rage_fov = c.a;
                g_cfg.rage_target = (int)(c.kind == SMateDist ? 1 : 0);
                ss->w.Begin(); ss->shots0 = Ragebot::g_shots; ss->logStart = ShotLog::g_count; ShotLog::g_tag = (int)st->ci;
                ss->line.slot = lineSlot; ss->line.pos = st->target; ss->line.still = 0;
                ss->winMs = GetTickCount64();
                g_cfg.rage_enabled = true;
                ss->phase = 2;
                return Wait;
            }
            // ---- phase 2: the window ----
            ss->w.Tick(r);
            if (c.kind == SKill) {
                // deaths of the line bot; it comes back (respawn on death) and is put on the line again
                bool alive = lineSlot != 0;
                if (ss->lineAlive && !alive) ++ss->kills;
                ss->lineAlive = alive;
                if (alive) { ss->line.slot = lineSlot; Keep(r, *st, ss->line); }
            }
            if (mateCase) Keep(r, *st, ss->mate);
            int presses = (int)(Ragebot::g_shots - ss->shots0);
            bool done = GetTickCount64() - ss->winMs >= (ULONGLONG)c.ms ||
                        (c.kind == SKill ? ss->kills >= 3 : c.rc.shots > 0 && presses >= c.rc.shots);
            if (!done) return Wait;
            if (!RageOffSafe()) return Wait;
            if (Pending(ss->logStart) && GetTickCount64() - ss->winMs < (ULONGLONG)c.ms + 1000) return Wait;
            g_cfg.rage_enabled = false;
            const Watch& w = ss->w;
            w.Report(r, n, c.kind == SFfa);
            int matePresses = 0, linePresses = 0;
            for (int s : w.pressSlots) { if (s == ss->mate.slot) ++matePresses; else ++linePresses; }
            switch (c.kind) {
                case SFovOut:
                case SHidden: {
                    // "no press" only means something if the ragebot scanned (T44 B3): its scan
                    // ran on >= half of the window's ticks
                    bool scanned = w.ticks > 0 && w.scanTicks * 2 >= w.ticks;
                    r.AddCheck(scanned, "%s: the ragebot scanned on %ld of %d ticks (>= half: the no-press check below is real)", n, w.scanTicks, w.ticks);
                    r.AddCheck(scanned && w.found == 0 && presses == 0, "%s: %s: target on %d of %d ticks, %d presses (0)", n,
                               c.kind == SFovOut ? "the bot 30 deg off a 10 deg FOV" : "the bot hidden, autowall off", w.found, w.ticks, presses);
                    // the bot hidden for the whole window: a raw trace at the end (B5)
                    if (c.kind == SHidden) {
                        uintptr_t lpw = SlotPawn(lineSlot);
                        r.AddCheck(lpw && !RawSees(r.local, lpw, EyePos(r.local)), "%s: the bot still hidden at the window's end (raw bone traces)", n);
                    }
                    break;
                }
                case SFovEdge:
                    r.AddCheck(presses >= 1, "%s: the bot 12 deg off a 20 deg FOV: %d presses (>= 1)", n, presses);
                    break;
                case SKill:
                    r.AddCheck(ss->kills >= 2, "%s: %d kills seen (>= 2: the dead-target rule was exercised), %d presses", n, ss->kills, presses);
                    break;
                case SMateFov: case SMateDist:
                    r.AddCheck(linePresses >= 1, "%s: the enemy behind the mate still shot (%d presses)", n, linePresses);
                    break;
                case SFfa:
                    r.AddCheck(matePresses >= 1, "%s: mp_teammates_are_enemies 1: the team mate is a target (%d presses at it; "
                               "needs GameState::TeammatesAreEnemies, not on this branch before the hvhfix merge)", n, matePresses);
                    r.Cmd("mp_teammates_are_enemies 0");
                    break;
                default: break;
            }
            r.Cmd("setang 0 %.1f 0", st->spot.yaw);
            return Next;
        }, 40000 });
        r.steps.push_back({ "next", [st](Run& r) -> Res {
            if (++st->ci < st->cases.size()) { r.Goto(3); return Wait; }
            return Next;
        }, 0 });
    }

    // =====================================================================================
    // aa_server (checks 7, 8, 9): what the server applied from our commands. Offline the client
    // only predicts its own pawn's eye angles, so the server's view is read through a bot that
    // copies our commands (bot_mimic 1, yaw offset 0, knives only): its networked m_angEyeAngles
    // are the angles the server took out of our command. Per tick the sent angles (AntiAim::
    // g_sentYaw / g_sentPitch while active, else the camera) are kept by tick; the bot's angles
    // are matched against them at the best delay (0-31 ticks: the server's processing and the
    // snapshot back, longer with net_fakelag). Per case:
    //   - the bot's yaw / pitch within 2 deg of the sent ones at that delay on >= 90 % of the
    //     ticks (>= 80 % with net_fakeloss: a lost snapshot leaves a stale value). Provisional:
    //     bot_mimic's copy and the networked angle precision are unmeasured.
    //   - Backward / Jitter: the server yaw >= 90 deg off the real view on >= 90 % of the ticks
    //     (the fake reached the server; robust to any interpolation of the networked angles);
    //     Spin: the server yaw visited >= 8 of 12 30-deg sectors. Provisional.
    //   - the camera never moved: max |camera - camera at the case start| <= 0.5 deg (the
    //     antiaim scenario's limit) and no tick with the camera on the sent fake angles.
    //     Under lag this is provisional: the online camera fix (OverrideView) is on the hvhfix
    //     branch, not merged here.
    //   - anti-aim active on >= 90 % of the ticks (antiaim scenario's limit).
    // Cases: off, back, jit (Jitter 90), spin (20 a tick); then back_lag, jit_lag, spin_lag with
    // net_fakelag <lag> (50) + net_fakeloss <loss> (5), put back to 0 at the end of the run.
    // Probe first: anti-aim off, the view turned 90 deg: the bot's yaw must follow within 1 s,
    // else bot_mimic doesn't copy here and the server-angle checks fail with that reason.
    // =====================================================================================
    struct AaCase2 { const char* name; int yaw; float jitter, spin; bool lag; };
    inline const AaCase2 kAaServerCases[] = {
        { "off",      0, 0.f,  0.f,  false }, { "back",     1, 0.f,  0.f,  false },
        { "jit",      2, 90.f, 0.f,  false }, { "spin",     3, 0.f,  20.f, false },
        { "back_lag", 1, 0.f,  0.f,  true  }, { "jit_lag",  2, 90.f, 0.f,  true  },
        { "spin_lag", 3, 0.f,  20.f, true  },
    };
    constexpr int kAaRing = 256, kAaMaxDelay = 32;
    struct AaSrvState {
        std::vector<const AaCase2*> cases; size_t ci = 0;
        int phase = 0; ULONGLONG ms = 0, addAt = 0;
        bool mimicOk = false; int botSlot = 0; float probeYaw0 = 0.f, probeYaw = 0.f;
        int lagNow = 0, lossNow = 0;
        int noLagD = -1;                 // the best delay of the no-lag cases run so far (the most; T44 B4)
        // per case
        float sentY[kAaRing], sentP[kAaRing], camY[kAaRing]; int sentTick[kAaRing];
        std::vector<int> tk; std::vector<float> by, bp, oy;
        Vector3 cam0{}; float camMax = 0.f; int camLeaks = 0, active = 0, n = 0, lastTick = -1;
        float wantY = 0.f; int stable = 0, setangs = 0; ULONGLONG setMs = 0;   // phase 0: the level view applied
        uintptr_t pawn0 = 0; Vector3 prevO{}; int restarts = 0;                // a respawn / teleport mid-case
    };
    inline float AbsDiff(float a, float b) { float d = Aimbot::AngleDiff(a, b); return std::isfinite(d) ? fabsf(d) : 999.f; }

    inline void BuildAaServer(Run& r) {
        auto as = std::make_shared<AaSrvState>();
        const char* sel = r.Param("cases", "all");
        for (const AaCase2& c : kAaServerCases) {
            if (!strcmp(sel, "all")) { as->cases.push_back(&c); continue; }
            for (const char* p = sel; *p; ) {
                const char* e = strchr(p, ',');
                size_t len = e ? (size_t)(e - p) : strlen(p);
                if (strlen(c.name) == len && !strncmp(c.name, p, len)) as->cases.push_back(&c);
                p += len; if (*p == ',') ++p;
            }
        }
        r.cleanup = { "bot_mimic 0; bot_mimic_yaw_offset 180; bot_knives_only 0", "net_fakelag 0; net_fakeloss 0" };   // 180: the default (the pin)
        // 0 setup + one enemy bot
        r.steps.push_back({ "setup", [as](Run& r) -> Res {
            if (r.First()) {
                if (as->cases.empty()) return r.Failf("no known case in cases=%s", r.Param("cases", ""));
                if (!Console::Ok()) return r.Failf("console commands unavailable");
                if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
                TestConfig(r);
                r.Cmd("bot_kick; bot_quota_mode normal; bot_quota 0");
                r.Cmd("sv_cheats 1; mp_ignore_round_win_conditions 1; mp_respawn_on_death_t 1; mp_respawn_on_death_ct 1; "
                      "mp_autoteambalance 0; mp_limitteams 0; bot_dont_shoot 1; mp_freezetime 0; net_fakelag 0; net_fakeloss 0");
                // a warmup that runs out restarts the round and respawns us at the spawn's angles
                // (T50: after a map load the "off" case's camera went to the spawn yaw mid-case)
                r.Cmd("mp_warmup_pausetimer 1");
                as->ms = GetTickCount64();
                return Wait;
            }
            if (GetTickCount64() - as->ms < 600) return Wait;
            uintptr_t bp = 0;
            int slot = EnemySlot(r.local, bp);
            if (!slot) {
                if (GetTickCount64() - as->addAt > 2000) { as->addAt = GetTickCount64(); r.Cmd(TeamOf(r.local) == 2 ? "bot_add_ct" : "bot_add_t"); }
                return Wait;
            }
            as->botSlot = slot;
            // the bot copies our commands (bot_stop would keep it from running them)
            r.Cmd("bot_stop 0; bot_knives_only 1; bot_mimic 1; bot_mimic_yaw_offset 0");
            r.Out("mimic bot in slot %d", slot);
            return Next;
        }, 12000 });
        // 1 probe: anti-aim off, the view turned 90 deg, the bot's yaw follows
        r.steps.push_back({ "probe", [as](Run& r) -> Res {
            uintptr_t bp = SlotPawn(as->botSlot);
            if (r.First()) {
                g_cfg.aa_enabled = false;
                as->probeYaw0 = ViewAngles(r.client).y;
                as->ms = GetTickCount64(); as->phase = 0;
                return Wait;
            }
            if (as->phase == 0) {
                if (GetTickCount64() - as->ms < 1000) return Wait;
                as->probeYaw = Aimbot::AngleDiff(as->probeYaw0 + 90.f, 0.f);
                r.Cmd("setang 0 %.2f 0", as->probeYaw);
                as->phase = 1; as->ms = GetTickCount64();
                return Wait;
            }
            float y = bp ? Read<Vector3>(bp + EO::m_angEyeAngles).y : 0.f;
            if (bp && AbsDiff(y, as->probeYaw) <= 3.f) {
                as->mimicOk = true;
                r.Out("bot_mimic: the bot's yaw followed the 90 deg turn in %llu ms", GetTickCount64() - as->ms);
                return Next;
            }
            if (GetTickCount64() - as->ms < 1500) return Wait;
            r.Out("bot_mimic: the bot's yaw %.1f, ours %.1f: the bot does not copy our commands; server-angle checks fail", y, as->probeYaw);
            return Next;
        }, 6000 });
        // 2 the case
        r.steps.push_back({ "case", [as](Run& r) -> Res {
            const AaCase2& c = *as->cases[as->ci];
            int lag = c.lag ? r.ParamI("lag", 50) : 0, loss = c.lag ? r.ParamI("loss", 5) : 0;
            const int warm = 48, want = r.ParamI("ticks", 192);
            if (r.First()) {
                g_cfg.aa_enabled = false;
                if (lag != as->lagNow || loss != as->lossNow) { r.Cmd("net_fakelag %d; net_fakeloss %d", lag, loss); as->lagNow = lag; as->lossNow = loss; }
                as->wantY = ViewAngles(r.client).y;
                r.Cmd("setang 0 %.2f 0", as->wantY);   // level view
                as->stable = 0; as->setangs = 1; as->setMs = GetTickCount64();
                as->phase = 0; as->ms = GetTickCount64();
                as->tk.clear(); as->by.clear(); as->bp.clear(); as->oy.clear();
                for (int i = 0; i < kAaRing; ++i) as->sentTick[i] = -1;
                as->camMax = 0.f; as->camLeaks = as->active = as->n = 0; as->lastTick = -1;
                return Wait;
            }
            if (as->phase == 0) {
                // the camera baseline only once the level view is really there: on 16 ticks in a
                // row. After a map load the baseline was taken before the view settled and the
                // "off" case read a 175.5 deg camera move that anti-aim (off) never made (T50).
                // Not there within 1 s: the setang again (3 times, then the baseline as it is)
                if (r.ctx && r.tick != as->lastTick) {
                    as->lastTick = r.tick;
                    Vector3 v = ViewAngles(r.client);
                    as->stable = (fabsf(v.x) <= 0.5f && AbsDiff(v.y, as->wantY) <= 0.5f) ? as->stable + 1 : 0;
                }
                bool settled = as->stable >= 16;
                if (!settled && as->setangs < 3 && GetTickCount64() - as->setMs > 1000) {
                    r.Cmd("setang 0 %.2f 0", as->wantY);
                    ++as->setangs; as->setMs = GetTickCount64();
                }
                if (GetTickCount64() - as->ms < (lag ? 1000u : 200u)) return Wait;
                if (!settled && GetTickCount64() - as->ms < 4000u) return Wait;
                if (!settled) r.Out("%s: the view never held the level setang (yaw %.2f) for 16 ticks in 4 s: baseline taken as it is", c.name, as->wantY);
                as->lastTick = -1;
                as->pawn0 = r.local; as->prevO = GetAbsOrigin(r.local);
                TestConfig(r);
                g_cfg.aa_pitch = AntiAim::PitchDown;
                g_cfg.aa_yaw = c.yaw ? c.yaw : AntiAim::YawBackward;
                g_cfg.aa_yaw_offset = 0.f;
                g_cfg.aa_jitter = c.jitter > 0.f ? c.jitter : 40.f;
                g_cfg.aa_spin_speed = c.spin > 0.f ? c.spin : 20.f;
                g_cfg.aa_enabled = c.yaw != 0;
                as->cam0 = ViewAngles(r.client);
                as->phase = 1; as->ms = GetTickCount64();
                return Wait;
            }
            if (!r.ctx || r.tick == as->lastTick) return Wait;
            int prevTick = as->lastTick;
            as->lastTick = r.tick;
            {
                // respawned or teleported (a round restart puts us on a spawn with its angles: the
                // camera "moved" for a reason that is not anti-aim): the case again, twice at most
                Vector3 o = GetAbsOrigin(r.local);
                bool jumped = r.local != as->pawn0 || Dist2D(o, as->prevO) > 48.f || !IsAlive(r.local);
                as->prevO = o;
                if (jumped) {
                    g_cfg.aa_enabled = false;
                    if (as->restarts >= 2) return r.Failf("%s: the player was respawned / moved mid-case 3 times", c.name);
                    ++as->restarts;
                    r.Out("%s: the player was respawned / moved mid-case (round restart?): the case again (%d/2)", c.name, as->restarts);
                    r.Goto(r.i);
                    return Wait;
                }
            }
            ++as->n;
            Vector3 cam = ViewAngles(r.client);
            // the previous tick's command went out with the last call's angles (anti-aim runs after
            // this step in the call)
            if (prevTick >= 0) {
                int k = prevTick & (kAaRing - 1);
                bool act = AntiAim::g_active && g_cfg.aa_enabled;
                as->sentTick[k] = prevTick;
                as->sentY[k] = act ? AntiAim::g_sentYaw : as->camY[k];
                as->sentP[k] = act ? AntiAim::g_sentPitch : as->cam0.x;
                if (act) ++as->active;
            }
            as->camY[r.tick & (kAaRing - 1)] = cam.y;
            if (as->n <= warm) return Wait;
            // camera: never moved, never on the fake
            float dev = Aimbot::FOVDist(cam, as->cam0);
            if (dev > as->camMax) as->camMax = dev;
            if (g_cfg.aa_enabled && UserCmd::SameAngles(cam.x, cam.y, AntiAim::g_sentPitch, AntiAim::g_sentYaw) &&
                AbsDiff(AntiAim::g_sentYaw, as->cam0.y) > 1.f) ++as->camLeaks;
            uintptr_t bp = SlotPawn(as->botSlot);
            Vector3 be = bp ? Read<Vector3>(bp + EO::m_angEyeAngles) : Vector3{};
            Vector3 oe = Read<Vector3>(r.local + EO::m_angEyeAngles);
            as->tk.push_back(r.tick); as->by.push_back(be.y); as->bp.push_back(be.x); as->oy.push_back(oe.y);
            if ((int)as->tk.size() < want) return Wait;
            g_cfg.aa_enabled = false;
            // ---- evaluate ----
            const char* n = c.name;
            int m = (int)as->tk.size();
            int bestD = -1, bestOk = -1, ownBest = 0;
            for (int d = 0; d < kAaMaxDelay; ++d) {
                int ok = 0, own = 0;
                for (int i = 0; i < m; ++i) {
                    int t = as->tk[i] - d, k = t & (kAaRing - 1);
                    if (as->sentTick[k] != t) continue;
                    if (AbsDiff(as->by[i], as->sentY[k]) <= 2.f && AbsDiff(as->bp[i], as->sentP[k]) <= 2.f) ++ok;
                    if (d <= 2 && AbsDiff(as->oy[i], as->sentY[k]) <= 2.f) ++own;
                }
                if (ok > bestOk) { bestOk = ok; bestD = d; }
                if (own > ownBest) ownBest = own;
            }
            int fake = 0; bool sector[12] = {};
            for (int i = 0; i < m; ++i) {
                if (AbsDiff(as->by[i], as->cam0.y) >= 90.f) ++fake;
                float rel = Aimbot::AngleDiff(as->by[i], as->cam0.y) + 180.f;
                int s = (int)(rel / 30.f); if (s >= 0 && s < 12) sector[s] = true;
            }
            int sectors = 0; for (bool s : sector) sectors += s ? 1 : 0;
            float matchPct = m ? 100.f * bestOk / m : 0.f, fakePct = m ? 100.f * fake / m : 0.f;
            float floorPct = loss > 0 ? 80.f : 90.f;
            // Lag proven (T44 B4): net_fakelag must raise the delay the server's copy follows us at
            // by >= 2 ticks over the no-lag cases (T43 measured 1-2 ticks without lag; 50 ms each
            // way is ~6 ticks). If it does not, net_fakelag did not delay this loopback client:
            // the lag case tested no lag, and is ENV (said why), not a pass.
            if (!lag && bestD >= 0 && as->mimicOk && bestD > as->noLagD) as->noLagD = bestD;
            if (lag) {
                if (as->noLagD < 0) {
                    r.Env("%s: lag not provable: no no-lag case ran first to compare the delay with (cases=%s)", c.name, r.Param("cases", "all"));
                    return Next;
                }
                if (!as->mimicOk || bestD < as->noLagD + 2) {
                    r.Out("%s (lag %d, loss %d): %d ticks; server yaw/pitch == sent on %d at a delay of %d ticks (no lag: %d)",
                          c.name, lag, loss, m, bestOk, bestD, as->noLagD);
                    r.Env("%s: lag never reached the server's copy: delay %d ticks with net_fakelag %d vs %d without (wants >= +2); "
                          "net_fakelag has no effect on this loopback listen server, so this case tested no lag", c.name, bestD, lag, as->noLagD);
                    return Next;
                }
                r.AddCheck(true, "%s: net_fakelag %d raised the server copy's delay to %d ticks (no lag: %d; >= +2)", c.name, lag, bestD, as->noLagD);
            }
            r.Out("%s (lag %d, loss %d): %d ticks; server yaw/pitch == sent on %d (%.0f %%) at a delay of %d ticks; "
                  "server yaw >= 90 deg off the view %.0f %%, %d/12 sectors; own pawn eye yaw == sent (delay 0-2) on %d; camera max %.3f deg, leaks %d; active %d/%d",
                  n, lag, loss, m, bestOk, matchPct, bestD, fakePct, sectors, ownBest, as->camMax, as->camLeaks, as->active, as->n - 1);
            r.AddCheck(as->camMax <= 0.5f && as->camLeaks == 0, "%s: the camera never moved (max %.3f deg <= 0.5, %d ticks on the fake angles)%s",
                       n, as->camMax, as->camLeaks, Opt(lag > 0, " (provisional under lag)"));
            if (c.yaw) r.AddCheck(as->active * 10 >= (as->n - 1) * 9, "%s: anti-aim active on %d of %d ticks (>= 90 %%)", n, as->active, as->n - 1);
            r.AddCheck(as->mimicOk && matchPct >= floorPct, "%s: the server's yaw / pitch (bot_mimic) == the sent ones within 2 deg on %.0f %% of ticks "
                       "(>= %.0f %%, provisional; delay %d ticks)%s", n, matchPct, floorPct, bestD, Opt(!as->mimicOk, ": bot_mimic did not copy (probe)"));
            if (c.yaw == 1 || c.yaw == 2)
                r.AddCheck(as->mimicOk && fakePct >= 90.f, "%s: the server's yaw >= 90 deg off the real view on %.0f %% of ticks (>= 90 %%, provisional)", n, fakePct);
            if (c.yaw == 3)
                r.AddCheck(as->mimicOk && sectors >= 8, "%s: the server's yaw spun through %d of 12 30-deg sectors (>= 8, provisional)", n, sectors);
            return Next;
        }, 20000 });
        r.steps.push_back({ "next", [as](Run& r) -> Res {
            if (++as->ci < as->cases.size()) { r.Goto(2); return Wait; }
            r.Cmd("net_fakelag 0; net_fakeloss 0; bot_mimic 0; bot_mimic_yaw_offset 180; bot_knives_only 0");
            return Next;
        }, 0 });
    }

}   // namespace Rage2

    // registry (tests/Scenarios.hpp BuildScenario)
    inline void BuildRagePick(Run& r)  { Rage2::BuildRagePick(r); }
    inline void BuildRageGeo(Run& r)   { Rage2::BuildRageGeo(r); }
    inline void BuildRageLat(Run& r)   { Rage2::BuildRageLat(r); }
    inline void BuildRageSafe(Run& r)  { Rage2::BuildRageSafe(r); }
    inline void BuildAaServer(Run& r)  { Rage2::BuildAaServer(r); }
}
