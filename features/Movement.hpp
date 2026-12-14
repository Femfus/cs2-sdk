#pragma once
#include "../input/Input.hpp"
#include <Windows.h>
#include <cstddef>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "EntityList.hpp"
#include "../engine/Trace.hpp"
#include "../engine/UserCmd.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/GameState.hpp"
#include "../memory/Pattern.hpp"
#include "../debug/Log.hpp"
#include "../interfaces/Schema.hpp"
#include "AntiAim.hpp"
#include <cmath>
#include <cstring>
#include <climits>

// Bunny hop (ROADMAP R3): edits the jump button in the command being sent.
//
// Runs on the game thread right after the original CreateMove has built the command.
// While the bhop key is held: on the ground the command presses jump, in the air it
// lets go of jump, so every landing is a fresh press. When the landing is predicted
// inside the coming tick, the press goes into that air tick instead (see Apply). Nothing global is written: the
// edit only lives in this one command, so opening the menu, alt-tab or eject need no
// clean-up (the next command is the game's own again).
namespace Movement {

    inline uintptr_t m_fFlags     = 0x3F4;  // C_BaseEntity, uint32 (schema-resolved)
    constexpr uint32_t FL_ONGROUND = 1u << 0;

    constexpr uint64_t IN_JUMP = UserCmd::IN_JUMP;

    // Set from Present each frame: game focused and menu closed.
    inline volatile bool g_active = false;
    // OnCreateMove, every call: the command's movement keys and jump before any feature
    // edits them, and the bhop held (read by the auto-strafe, which runs last)
    inline uint64_t g_rawKeys = 0;
    inline bool     g_rawJump = false, g_bhopOn = false;
    inline bool g_press = false;   // this tick's command presses jump (debug)
    inline int  g_jumps = 0;       // presses issued (debug)
    inline bool g_testHold = false; // tests: act as if the bhop key were held (tests/Scenarios.hpp "bhop")

    inline uintptr_t m_vecAbsVelocity = 0x3F8;  // C_BaseEntity, Vector (schema-resolved)

    // Trace mask for the landing prediction: the camera mask plus bit 4 (player clip in
    // the usual CS2 contents layout; not read from the movement code). With the plain
    // camera mask, two landings near the steps in Inferno's middle street came about a
    // third of a tick earlier than predicted; with this mask no such miss was seen.
    constexpr uint64_t kMaskMove = Trace::kMaskCamera | 0x10;

    // Landing ahead: the time (in ticks from now) at which the player's hull, moved along
    // its velocity, hits something, or -1 if not within `horizon` ticks. Gravity is applied
    // half before and half after the move, so within one tick the path is a straight line
    // with vertical speed vz - g*dt/2 (the next tick starts lower and g*dt slower). The sweep
    // follows the horizontal motion too: a trace straight down missed landings on rising
    // ground by up to a third of a tick.
    // Measured: the game's landing time (quantized to 1/64 tick) came out about 0.1 tick
    // (kLandBias) before the predicted one. So a prediction in [1, 1.1) is a landing inside
    // THIS tick: a sweep of one tick only (-1 there) let the strafer steer through it and
    // the bhop release the jump (review finding 1); the callers look kLandHorizon ahead.
    constexpr float kLandBias    = 0.1f;   // ticks: the game lands this much before the prediction
    constexpr float kLandHorizon = 1.3f;   // ticks the callers look ahead

    // ---- the server's jump / gravity cvars (replicated: the client's copy follows the server) ----
    // Found once by their registration in client.dll (GameState::detail, the same sites the
    // strafer's sv_airaccelerate comes from); not found / out of range: the defaults below, the
    // values the bhop was measured with. The tick interval stays 1/64 (CS2 runs 64 ticks; the
    // SDK has no reader for the interval).
    constexpr float kGravityDefault  = 800.f;          // sv_gravity
    constexpr float kSpamTimeDefault = 1.f / 64.f;     // sv_jump_spam_penalty_time (s)
    inline uintptr_t g_cvGravity = 0, g_cvSpamTime = 0, g_cvLegacyJump = 0;
    inline bool      g_bhopCvTried = false;
    inline void FindBhopCvars() {
        g_bhopCvTried = true;
        g_cvGravity    = GameState::detail::FindFloatCvar("sv_gravity");
        g_cvSpamTime   = GameState::detail::FindFloatCvar("sv_jump_spam_penalty_time");
        g_cvLegacyJump = GameState::detail::FindBoolCvar("sv_legacy_jump");
        Log::Info("[bhop] server cvars: sv_gravity %s, sv_jump_spam_penalty_time %s, sv_legacy_jump %s",
                  g_cvGravity ? "found" : "not found (using 800)", g_cvSpamTime ? "found" : "not found (using 0.015625)",
                  g_cvLegacyJump ? "found" : "not found (using 0)");
    }
    inline float ServerGravity() {
        if (!g_bhopCvTried) FindBhopCvars();
        float v = GameState::detail::ReadFloatCvar(g_cvGravity);
        if (!(v > 0.f && v <= 10000.f)) v = kGravityDefault;
        static float s_last = -1.f;
        if (v != s_last) { if (s_last >= 0.f || v != kGravityDefault) Log::Info("[bhop] sv_gravity %.1f", v); s_last = v; }
        return v;
    }
    // The spam penalty in ticks + a 2/64 margin (SpamFree).
    inline float SpamTicks() {
        if (!g_bhopCvTried) FindBhopCvars();
        float v = GameState::detail::ReadFloatCvar(g_cvSpamTime);
        if (!(v >= 0.f && v <= 1.f)) v = kSpamTimeDefault;
        static float s_last = -1.f;
        if (v != s_last) { if (s_last >= 0.f || v != kSpamTimeDefault) Log::Info("[bhop] sv_jump_spam_penalty_time %.4f", v); s_last = v; }
        return v * 64.f + 2.f / 64.f;
    }
    // sv_legacy_jump 1: no jump window around the landing (the modern jump below), so no air press.
    inline bool LegacyJump() {
        if (!g_bhopCvTried) FindBhopCvars();
        int v = GameState::detail::ReadBoolCvar(g_cvLegacyJump);
        static int s_last = -2;
        if (v != s_last) { if (s_last != -2 || v == 1) Log::Info("[bhop] sv_legacy_jump %d%s", v, v == 1 ? ": no air presses" : ""); s_last = v; }
        return v == 1;
    }
    // lift: the time the feet come within this many units of the ground instead (the cube is
    // swept that much lower; already that close: 0).
    inline float PredictLandFrac(uintptr_t pawn, float horizon = 1.f, float lift = 0.f) {
        if (!Trace::Ok()) return -1.f;
        Vector3 o = GetAbsOrigin(pawn);
        Vector3 v = Read<Vector3>(pawn + m_vecAbsVelocity);
        const float dt = 1.f / 64.f, g = ServerGravity(), half = 15.9f;
        // cube centred half a hull above the feet (its bottom just above the origin)
        Vector3 a{ o.x, o.y, o.z + half + 0.1f - lift };
        float vz = v.z;
        for (float t0 = 0.f; t0 < horizon; t0 += 1.f) {
            float span = horizon - t0 < 1.f ? horizon - t0 : 1.f;   // the part of this tick swept
            float vmid = vz - g * dt * 0.5f;
            if (vmid < 0.f) {
                Vector3 b{ a.x + v.x * dt * span, a.y + v.y * dt * span, a.z + vmid * dt * span };
                float f = Trace::Fraction(pawn, a, b, kMaskMove, 4, half);
                if (f < 1.f) return t0 + f * span;
            }
            a = { a.x + v.x * dt, a.y + v.y * dt, a.z + vmid * dt };   // the next tick's start
            vz -= g * dt;
        }
        return -1.f;
    }

    // ================================================================================
    // The game's own jump record + a second landing model (bhop review 2026-12)
    // ================================================================================
    // Fields by the schema (names checked against the s2docs schema of client.dll):
    //   C_BasePlayerPawn::m_pMovementServices -> CCSPlayer_MovementServices::m_ModernJump, an
    //   embedded CCSPlayerModernJump: m_nLastActualJumpPressTick / m_flLastActualJumpPressFrac (the
    //   last jump press the movement code saw), m_nLastLandedTick / m_flLastLandedFrac /
    //   m_flLastLandedVelocityZ (the last landing).
    // Static check (client.dll on disk, 2026-12-14): RecordLanding (reverie's signature, one match,
    // client+0x8DE290) solves the landing time inside the movement sub-step from the fall height,
    // writes the tick to CModernJump+0x20 and the fraction to +0x24, then the landing velocity
    // to +0x28 / +0x2C / +0x30 through the network quantizer. It is client code, so the client's
    // own prediction fills these fields: the values read here are the client's predicted ones
    // (whether the server's copy reaches the client is not known). The tick is converted by the game
    // (reverie: FromGlobal(tick base, world group)) and is not our command sequence: the offset
    // between the two is learned from our own presses (LearnTickOffset).
    // Not done: the engine-predicted landing (reverie runs the game's movement for the command being
    // built and hooks RecordLanding / SetGroundEntity during it). Both reverie signatures still match
    // once in client.dll on disk (RecordLanding client+0x8DE290, SetGroundEntity client+0x8E46E0),
    // but running the movement needs, all unverified here: the movement-player global, the globals
    // (tick_count, current_time, frame_time) and the prediction flag written and put back, the
    // movement services' SetPredictionCommand / BackupInputState / RestoreInputState /
    // FinishInputState / ResetPredictionCommand, CheckMovingGround, SetupMove / DoMovement /
    // FinishMove / ProcessImpacts (vtable indices), a CMoveData of the right size, and a full save /
    // restore of the pawn + movement-services state the run changes (origin, velocity, flags, ground
    // entity, duck state, the jump record itself, the tick base). A missed field corrupts the
    // client's own prediction. Measure first (LandMeasure): only if the sweep's error is the problem.
    namespace MJ {
        inline intptr_t o_ms = -1, o_mj = -1, o_pressTick = -1, o_pressFrac = -1;
        inline intptr_t o_landTick = -1, o_landFrac = -1, o_landVz = -1;
        inline intptr_t o_grav = -1, o_collAttr = -1, o_interacts = -1;
        inline int g_state = 0;   // 0 not resolved yet, 1 the jump record resolved, -1 missing (one line)

        struct Rec { int pressTick; float pressFrac; int landTick; float landFrac; float landVz; };

        inline intptr_t Off(const char* cls, const char* field, bool inner) {
            int32_t o = Schema::Offset(cls, field);
            bool ok = inner ? (o >= 0 && o < 0x100) : (o > 0 && o < 0x10000);
            return ok ? (intptr_t)o : -1;
        }
        // Once the schema is up (retried while it is not).
        inline bool Resolve() {
            if (g_state) return g_state > 0;
            if (!Schema::Ready()) return false;
            o_ms        = Off("C_BasePlayerPawn", "m_pMovementServices", false);
            o_mj        = Off("CCSPlayer_MovementServices", "m_ModernJump", false);
            o_pressTick = Off("CCSPlayerModernJump", "m_nLastActualJumpPressTick", true);
            o_pressFrac = Off("CCSPlayerModernJump", "m_flLastActualJumpPressFrac", true);
            o_landTick  = Off("CCSPlayerModernJump", "m_nLastLandedTick", true);
            o_landFrac  = Off("CCSPlayerModernJump", "m_flLastLandedFrac", true);
            o_landVz    = Off("CCSPlayerModernJump", "m_flLastLandedVelocityZ", true);
            o_grav      = Off("C_BaseEntity", "m_flGravityScale", false);
            o_collAttr  = Off("CCollisionProperty", "m_collisionAttribute", true);
            o_interacts = Off("VPhysicsCollisionAttribute_t", "m_nInteractsWith", true);
            bool ok = o_ms >= 0 && o_mj >= 0 && o_pressTick >= 0 && o_pressFrac >= 0 && o_landTick >= 0 && o_landFrac >= 0 && o_landVz >= 0;
            g_state = ok ? 1 : -1;
            if (ok) Log::Ok("[bhop] jump record: movement services 0x%X, m_ModernJump 0x%X (press tick +0x%X frac +0x%X, landed tick +0x%X frac +0x%X vz +0x%X)",
                            (unsigned)o_ms, (unsigned)o_mj, (unsigned)o_pressTick, (unsigned)o_pressFrac,
                            (unsigned)o_landTick, (unsigned)o_landFrac, (unsigned)o_landVz);
            else    Log::Warn("[bhop] jump record (m_ModernJump) not in the schema: landing measurement off, spam penalty from our own presses");
            Log::Info("[bhop] m_flGravityScale %s, collision m_nInteractsWith %s", o_grav >= 0 ? "found" : "not found (scale 1)",
                      (o_collAttr >= 0 && o_interacts >= 0) ? "found" : "not found (dbg.bhop_mask has no effect)");
            return ok;
        }
        inline bool ReadRaw(uintptr_t pawn, Rec* r) {
            __try {
                uintptr_t ms = *reinterpret_cast<uintptr_t*>(pawn + o_ms);
                if (!ms) return false;
                uintptr_t j = ms + (uintptr_t)o_mj;
                r->pressTick = *reinterpret_cast<int*>(j + o_pressTick);
                r->pressFrac = *reinterpret_cast<float*>(j + o_pressFrac);
                r->landTick  = *reinterpret_cast<int*>(j + o_landTick);
                r->landFrac  = *reinterpret_cast<float*>(j + o_landFrac);
                r->landVz    = *reinterpret_cast<float*>(j + o_landVz);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // The record, or false (not resolved, no movement services, a fraction outside [0, 1)).
        inline bool ReadRec(uintptr_t pawn, Rec& r) {
            if (!pawn || !Resolve()) return false;
            if (!ReadRaw(pawn, &r)) return false;
            auto fracOk = [](float f) { return std::isfinite(f) && f >= 0.f && f < 1.f; };
            return fracOk(r.pressFrac) && fracOk(r.landFrac);
        }
        inline float GravityScale(uintptr_t pawn) {
            if (!Resolve() && g_state == 0) return 1.f;
            if (o_grav < 0) return 1.f;
            float s = Read<float>(pawn + o_grav);
            return (std::isfinite(s) && s > 0.f && s <= 10.f) ? s : 1.f;
        }
        // The pawn's collision attribute m_nInteractsWith (0 unknown).
        inline uint64_t InteractsWith(uintptr_t pawn) {
            Resolve();
            if (o_collAttr < 0 || o_interacts < 0) return 0;
            uintptr_t col = Read<uintptr_t>(pawn + EO::m_pCollision);
            return col ? Read<uint64_t>(col + (uintptr_t)o_collAttr + (uintptr_t)o_interacts) : 0;
        }
    }

    // ---- landing model switches (tests: Tests.hpp DbgSet "dbg.bhop_*"; tests/scripts/bhop_land.txt) ----
    // dbg.bhop_model: the hull model (PredictLandHull) instead of the cube sweep (PredictLandFrac).
    // dbg.bhop_lift:  the landing is the time the feet come within kLandLift units of the ground,
    //                 no time bias (instead of the sweep's contact - kLandBias ticks). A constant
    //                 0.1-tick bias is a different distance at each fall speed, a ground-snap
    //                 distance is not; 0.1 tick at ~-300 u/s is ~0.47 units.
    // dbg.bhop_mask:  the hull model traces with the pawn's collision m_nInteractsWith (when read)
    //                 instead of kMaskMove. (UNVERIFIED which mask the movement code uses: euphoria
    //                 reads a raw pawn offset that does not map to one schema field in a known build.)
    // dbg.bhop_spam_own: the spam penalty from our own press memory only (the old way).
    // dbg.bhop_landlog: one log line per measured landing (predicted vs the game's).
    // Defaults: the measured old model; the game's press record for the spam penalty.
    inline bool g_dbgLandModel = false, g_dbgLandLift = false, g_dbgLandMask = false;
    inline bool g_dbgSpamOwn = false, g_dbgLandLog = false;
    constexpr float kLandLift = 0.5f;   // units (dbg.bhop_lift)

    // Hull model (dbg.bhop_model): PredictLandFrac with the pawn's real collision hull (m_vecMins /
    // m_vecMaxs: the duck hull while ducked), the gravity scale, surfaces flatter than
    // sv_standable_normal only (a steeper one is not ground: the sweep goes on with the next tick),
    // the hull at the origin (no 0.1 start offset). `lift` lowers the hull's bottom.
    inline uintptr_t g_cvStandable = 0;
    inline bool      g_standTried = false;
    inline float StandableNormal() {
        if (!g_standTried) {
            g_standTried = true;
            g_cvStandable = GameState::detail::FindFloatCvar("sv_standable_normal");
            Log::Info("[bhop] sv_standable_normal %s", g_cvStandable ? "found" : "not found (using 0.7)");
        }
        float v = GameState::detail::ReadFloatCvar(g_cvStandable);
        return (v > 0.f && v <= 1.f) ? v : 0.7f;
    }
    inline volatile LONG g_landSteep = 0, g_landNoNormal = 0, g_landNoHull = 0;   // debug counters of the hull model
    inline bool PawnHull(uintptr_t pawn, Vector3& mins, Vector3& maxs) {
        uintptr_t col = Read<uintptr_t>(pawn + EO::m_pCollision);
        if (!col) return false;
        mins = Read<Vector3>(col + EO::m_vecMins);
        maxs = Read<Vector3>(col + EO::m_vecMaxs);
        return mins.x >= -20.f && mins.x <= -10.f && mins.y >= -20.f && mins.y <= -10.f &&
               maxs.x >= 10.f && maxs.x <= 20.f && maxs.y >= 10.f && maxs.y <= 20.f &&
               mins.z >= -1.f && mins.z <= 1.f && maxs.z >= 40.f && maxs.z <= 80.f;
    }
    inline float PredictLandHull(uintptr_t pawn, float horizon = 1.f, float lift = 0.f) {
        if (!Trace::Ok()) return -1.f;
        Vector3 mins, maxs;
        if (!PawnHull(pawn, mins, maxs)) { InterlockedIncrement(&g_landNoHull); mins = { -16.f, -16.f, 0.f }; maxs = { 16.f, 16.f, 72.f }; }
        mins.z -= lift;
        uint64_t mask = kMaskMove;
        if (g_dbgLandMask) {
            uint64_t m = MJ::InteractsWith(pawn);
            static uint64_t s_logged = ~0ull;
            if (m != s_logged) { s_logged = m; Log::Info("[bhop] collision m_nInteractsWith 0x%llX (kMaskMove 0x%llX)%s", (unsigned long long)m, (unsigned long long)kMaskMove, m ? "" : ": kMaskMove used"); }
            if (m) mask = m;
        }
        Vector3 o = GetAbsOrigin(pawn);
        Vector3 v = Read<Vector3>(pawn + m_vecAbsVelocity);
        const float dt = 1.f / 64.f, g = ServerGravity() * MJ::GravityScale(pawn), stand = StandableNormal();
        Vector3 a = o;
        float vz = v.z;
        for (float t0 = 0.f; t0 < horizon; t0 += 1.f) {
            float span = horizon - t0 < 1.f ? horizon - t0 : 1.f;
            float vmid = vz - g * dt * 0.5f;
            if (vmid < 0.f) {
                Vector3 b{ a.x + v.x * dt * span, a.y + v.y * dt * span, a.z + vmid * dt * span };
                Vector3 n; bool nOk = false;
                float f = Trace::Hull(pawn, a, b, mins, maxs, mask, 4, n, nOk);
                if (f < 1.f) {
                    if (!nOk) InterlockedIncrement(&g_landNoNormal);   // taken as ground (the old model's way)
                    if (!nOk || n.z >= stand) return t0 + f * span;
                    InterlockedIncrement(&g_landSteep);                 // too steep to stand on: not a landing
                }
            }
            a = { a.x + v.x * dt, a.y + v.y * dt, a.z + vmid * dt };
            vz -= g * dt;
        }
        return -1.f;
    }
    // The bhop's landing L in ticks from the pawn read (-1 none within `horizon`), by the switches
    // above; `raw`: the sweep's own time before the bias.
    inline float PredictLanding(uintptr_t pawn, float horizon, float& raw) {
        float lift = g_dbgLandLift ? kLandLift : 0.f;
        raw = g_dbgLandModel ? PredictLandHull(pawn, horizon, lift) : PredictLandFrac(pawn, horizon, lift);
        if (raw < 0.f) return -1.f;
        return g_dbgLandLift ? raw : raw - kLandBias;
    }

    inline bool OnGround(uintptr_t pawn) {
        if (!pawn) return false;
        return (Read<uint32_t>(pawn + m_fFlags) & FL_ONGROUND) != 0;
    }

    // One decision per tick. CreateMove also runs on frames inside a tick (same command,
    // same client_tick), and the client predicts the partial tick in between: right after
    // the press the pawn already reads as airborne. Deciding again on those calls would
    // clear the jump we just pressed from the command that is finally sent.
    //
    // Modern jump (sv_legacy_jump 0, static analysis + measured): after landing at time L
    // a jump is allowed at L + 1 tick, or at L itself (velocity kept) when the press lies
    // in [L - 0.25 tick, L + 0.25 tick) and the landing speed is high enough. A press at
    // the start of the first grounded tick is only inside that window when L is in the
    // last quarter of the previous tick. Landings earlier in a tick (measured above
    // 245 u/s: 6 of 22) jumped at L + 1 tick and lost a third of their speed to ground
    // friction. So when PredictLandFrac puts the landing before kBhopAirPress (1.2 ticks:
    // with the 0.1 bias that is a landing up to ~0.1 into the next tick, and a press at the
    // end of this one is still inside its window), the press goes into this air tick at
    // f - 0.1 (the measured bias of the prediction, at most 0.99), and the grounded-tick
    // press is skipped. (The cutoff used to be 0.9 of this tick on a one-tick sweep, which
    // left out the landings at 0.8-1.1 the bias puts inside the tick: review finding 6.)
    // Pressed in the last air tick too (the landing came later than predicted): the key is
    // let go at 0 first, so this press is a fresh one. If the pawn is still on the
    // ground on the next tick (no jump at L), the key is released at the start of that tick
    // and pressed again (at its start, or later in it for the spam penalty below), which
    // jumps at L + 1 tick as before.
    // Measured with strafing above 245 u/s: 11 of 11 mid-tick landings jumped at L
    // with no grounded tick and kept 99.6% of their speed (66.6% before).
    //
    // The jump at L needs speed (kBhopAirMinSpeed): below it the air press only used up the
    // press. And the jump spam penalty (sv_jump_spam_penalty_time, 0.015625 s = 1 tick by
    // default): a press one tick or less after the last press is taken as no press at all, so
    // the repress goes at least SpamTicks() after the air press (SpamFree). Measured (T46, the
    // standing bhop, 0 u/s): with landings early in a tick (air press at 0.12) the repress at 0 of
    // the next tick, 0.88 tick after it, was ignored, and every landing then stayed 5 ticks on the
    // ground (the release / press fallback below); which phase a run got depended on its first
    // jump, so it looked like map state ("fails on a fresh map, passes after rage_quick").
    //
    // Placing a press (review 2026-12, findings 3 / 4 / 8): every press goes at or after SpamFree.
    //   - On the ground with the last press too recent for this tick (SpamFree past kPressLast, e.g.
    //     an air press at 0.97 of the last tick): jump is let go for this tick and pressed on the
    //     next one at SpamFree - 1. (It used to be clamped to 0.99 here: a press the server ignored,
    //     and the next grounded tick's dedupe press on a held key was no press either, so the jump
    //     came on the 4th grounded tick.)
    //   - On the ground with jump still held from the last command (an air press, or a ground press
    //     that did not jump): a release at 0 and a press at SpamFree (at least kRepressGap after
    //     the release), a real release + press, never a dedupe press on a held key.
    //   - An air press on the tick after an air press: when the earlier press already lies inside
    //     the new landing's window it is kept (HoldAir: held, no steps); otherwise the new press
    //     goes at SpamFree, or none (Release) if that is past the window or the tick.
    // Ticks are counted in commands (CmdSeq: the command number, else client_tick), and the press
    // memory is forgotten on a reset (bhop off, death, map change) and for another tick base.
    enum Mode : int { Release = 0, PressGround, PressAir, Repress, HoldAir };
    inline int   g_tick = -1;            // the command the decision was made for (CmdSeq)
    inline int   g_mode = Release;
    inline float g_when = 0.f;
    inline bool  g_airPressed = false;   // last tick pressed in the air for a predicted landing (or held that press)
    inline bool  g_airRepress = false;   // PressAir with the last tick's air press still held: release at 0 first
    inline bool  g_releaseStep = false;  // Release with our press still held: a release step at 0 (the press on the next tick is then a tick after it)
    constexpr float kBhopAirPress = 1.2f; // ticks: press in this air tick when the landing is predicted before this
    constexpr float kPressLast  = 0.99f;  // the latest press time in a tick
    constexpr float kRepressGap = 1.f / 64.f;   // a press after a release in the same command: at least this later
    constexpr float kJumpWindow = 0.25f;  // ticks: the jump at L takes a press in [L - this, L + this)
    inline int   g_groundPresses = 0;    // grounded ticks in a row that pressed jump
    inline int   g_lastPressTick = -1;   // the last press we sent (CmdSeq, when), for the spam penalty
    inline float g_lastPressWhen = 0.f;
    // Horizontal speed below which no air press is made (the landing tick presses instead).
    // Measured with the knife (T46): air presses at 30-168 u/s never jumped at L (0 of 13), at
    // 194 u/s and up they did (all of 60+ with Directional / Subtick). Kept above the gap.
    // (A measured constant, not a server cvar.)
    constexpr float kBhopAirMinSpeed = 200.f;

    // ---- the landing measured against the game's (review 2026-12; tests/scripts/bhop_land.txt) ----
    // Every air decision with a prediction is remembered (its command, the landing L it used, the
    // sweep's raw time). When the game's jump record (MJ) shows a new landing whose command is past,
    // its time in our command sequence (landed tick - the learned offset + fraction) is compared
    // with the prediction made in that command, else the one before it:
    // err = the game's landing - the predicted one, in ticks (> 0: the game landed later).
    // The offset between the game's ticks and our sequence: learned from the record's last press,
    // matched by its fraction to one of our own presses of the last 8 commands, taken after two
    // matches agree. No offset yet: the landing is counted in g_landNoOff only.
    struct LandPredRec { int seq; float land, raw; };
    struct PressRec    { int seq; float when; };
    constexpr int kLandRing = 8;
    inline LandPredRec g_preds[kLandRing] = {};
    inline PressRec    g_pressRing[kLandRing] = {};
    inline int  g_predN = 0, g_pressN = 0;               // entries written (ring index = n % kLandRing)
    inline MJ::Rec g_rec{};                               // the record read at this decision
    inline bool g_recOk = false;
    inline bool g_tickOffOk = false;
    inline int  g_tickOff = 0, g_tickOffCand = 0, g_tickOffConfirm = 0;
    inline int  g_pressSeenTick = INT_MIN, g_landSeenTick = INT_MIN;
    inline float g_pressSeenFrac = -1.f, g_landSeenFrac = -1.f;
    // totals since injection (tests take differences; g_landErrMax is reset by the tests)
    inline double g_landErrSum = 0.0, g_landRawSum = 0.0;
    inline long  g_landErrN = 0, g_landMiss = 0, g_landNoOff = 0, g_landRepred = 0, g_tickOffChanges = 0;
    inline float g_landErrMax = 0.f;                      // largest |err| since the tests' last reset
    inline long  g_spamGameLater = 0;                     // spam penalties the game's record moved later than our memory

    inline void PushPred(int seq, float land, float raw) { g_preds[g_predN++ % kLandRing] = { seq, land, raw }; }
    inline void PushPress(int seq, float when) { g_pressRing[g_pressN++ % kLandRing] = { seq, when }; }
    inline const LandPredRec* FindPred(int seq) {
        for (int i = 0; i < kLandRing && i < g_predN; ++i) {
            const LandPredRec& p = g_preds[(g_predN - 1 - i) % kLandRing];
            if (p.seq == seq) return &p;
        }
        return nullptr;
    }
    inline void ResetLandMeasure() {
        g_predN = g_pressN = 0; g_recOk = false;
        g_pressSeenTick = g_landSeenTick = INT_MIN; g_pressSeenFrac = g_landSeenFrac = -1.f;
        g_tickOffOk = false; g_tickOffConfirm = 0;   // learned again (a map change / reconnect moves it)
    }
    // A new press in the record: the offset from the matching press of ours.
    inline void LearnTickOffset(int seq) {
        if (g_rec.pressTick == g_pressSeenTick && g_rec.pressFrac == g_pressSeenFrac) return;
        g_pressSeenTick = g_rec.pressTick; g_pressSeenFrac = g_rec.pressFrac;
        bool found = false; int cand = 0;
        for (int i = 0; i < kLandRing && i < g_pressN; ++i) {   // newest first
            const PressRec& p = g_pressRing[(g_pressN - 1 - i) % kLandRing];
            if (p.seq >= seq || seq - p.seq > kLandRing) continue;
            if (std::fabs(p.when - g_rec.pressFrac) > 1.5f / 64.f) continue;
            int c = g_rec.pressTick - p.seq;
            if (g_tickOffOk && c == g_tickOff) { cand = c; found = true; break; }
            if (!found) { cand = c; found = true; }
        }
        if (!found) return;
        if (g_tickOffConfirm > 0 && cand == g_tickOffCand) ++g_tickOffConfirm;
        else { g_tickOffCand = cand; g_tickOffConfirm = 1; }
        if (g_tickOffConfirm >= 2 && (!g_tickOffOk || g_tickOff != cand)) {
            if (g_tickOffOk) ++g_tickOffChanges;
            Log::Info("[bhop] jump record tick offset %d%s", cand, g_tickOffOk ? " (moved)" : "");
            g_tickOff = cand; g_tickOffOk = true;
        }
    }
    // Once per decision, before any press is placed: reads the record, learns the offset, counts a
    // finished landing (its command before this one; a landing in this command, seen through the
    // client's prediction of part of the tick, waits for the next decision).
    inline void LandMeasure(uintptr_t pawn, int seq) {
        g_recOk = MJ::ReadRec(pawn, g_rec);
        if (!g_recOk) return;
        LearnTickOffset(seq);
        if (g_landSeenTick == INT_MIN) { g_landSeenTick = g_rec.landTick; g_landSeenFrac = g_rec.landFrac; return; }   // baseline
        if (g_rec.landTick == g_landSeenTick && g_rec.landFrac == g_landSeenFrac) return;
        int dt = g_rec.landTick - g_landSeenTick;
        if (dt > -4 && dt < 4) {   // the same landing predicted again (a packet came in): not a new one
            ++g_landRepred; g_landSeenTick = g_rec.landTick; g_landSeenFrac = g_rec.landFrac; return;
        }
        if (!g_tickOffOk) { ++g_landNoOff; g_landSeenTick = g_rec.landTick; g_landSeenFrac = g_rec.landFrac; return; }
        int ls = g_rec.landTick - g_tickOff;   // the landing's command in our sequence
        if (ls >= seq) return;
        g_landSeenTick = g_rec.landTick; g_landSeenFrac = g_rec.landFrac;
        const LandPredRec* p = FindPred(ls);
        if (!p) p = FindPred(ls - 1);
        if (!p) {
            ++g_landMiss;
            if (g_dbgLandLog) Log::Info("[bhop] landing cmd %d + %.3f (vz %.0f): no prediction in it or the one before", ls, g_rec.landFrac, g_rec.landVz);
            return;
        }
        float err = (float)(ls - p->seq) + g_rec.landFrac - p->land;
        float rawErr = (float)(ls - p->seq) + g_rec.landFrac - p->raw;
        ++g_landErrN; g_landErrSum += err; g_landRawSum += rawErr;
        if (std::fabs(err) > g_landErrMax) g_landErrMax = std::fabs(err);
        if (g_dbgLandLog)
            Log::Info("[bhop] landing cmd %d + %.3f (vz %.0f) | predicted in cmd %d: %.3f (sweep %.3f, %s%s) | err %+.3f tick (sweep %+.3f)",
                      ls, g_rec.landFrac, g_rec.landVz, p->seq, p->land, p->raw, g_dbgLandModel ? "hull" : "cube",
                      g_dbgLandLift ? ", lift" : ", bias", err, rawErr);
    }
    // The record's last press relative to the start of command `seq` (ticks, negative), if usable.
    inline bool GamePress(int seq, float& t) {
        if (!g_recOk || !g_tickOffOk) return false;
        int s = g_rec.pressTick - g_tickOff;
        if (s >= seq || seq - s > 64) return false;
        t = (float)(s - seq) + g_rec.pressFrac;
        return true;
    }

    // The earliest time in command `seq` at or after `want` for a press the spam penalty doesn't
    // eat. The last press is the later of our own last press and the game's record of it
    // (GamePress: the press the movement code saw, so also one it made itself or placed later than
    // we asked; off with dbg.bhop_spam_own). Our memory stays: the record only has a command once
    // the client predicted it, so our newest press may not be in it yet. No press, one from another
    // tick base (the sequence went back: map change, reconnect) or long ago: `want`.
    inline float SpamFree(int seq, float want) {
        bool any = false;
        float last = 0.f;
        if (g_lastPressTick >= 0) {
            int d = seq - g_lastPressTick;
            if (d >= 0 && d <= 64) { last = g_lastPressWhen - (float)d; any = true; }
        }
        float gp;
        if (!g_dbgSpamOwn && GamePress(seq, gp)) {
            if (!any || gp > last + 0.5f / 64.f) { if (any) ++g_spamGameLater; last = gp; }
            any = true;
        }
        if (!any) return want;
        float min = last + SpamTicks();
        return want > min ? want : min;
    }

    // ---- command identity (review finding 6) ----
    // Online, clock correction can give two commands the same client_tick (or skip one): a new
    // command would then pass as a later call of the last one and repeat its decision. The
    // command number (CBaseUserCmdPB::legacy_command_number) counts commands. It is used when it
    // behaves: a later call of the same command object with the same client_tick keeps its
    // number, and a new client_tick brings a new number. Anything else (the number set only
    // after CreateMove, or never) falls back to client_tick for good (logged once).
    inline int       g_seqSrc = -1;          // 1: command number, 0: client_tick, -1: none yet
    inline bool      g_seqBad = false;       // the command number misbehaved: client_tick from now on
    inline uintptr_t g_seqCmd = 0;           // the last call's command object, number and tick
    inline int       g_seqNum = 0, g_seqTickSeen = -1;
    inline volatile LONG g_seqNewSameTick = 0;   // new commands that repeated the last client_tick (finding 6, debug)

    inline int ReadCmdNumber(uintptr_t c) {
        __try {
            CBaseUserCmdPB* base = UserCmd::Raw::Base(c);
            return base ? base->legacy_command_number : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    // This command's sequence for the bhop's per-command state; `src` 1 = command number, 0 = client_tick.
    inline int CmdSeq(TickContext& ctx, int& src) {
        uintptr_t c = ctx.cmd.C();
        int num = c ? ReadCmdNumber(c) : 0;
        if (!g_seqBad && g_seqCmd) {
            bool sameCmd = c == g_seqCmd && ctx.tick == g_seqTickSeen;
            if ((sameCmd && num != g_seqNum) || (ctx.tick != g_seqTickSeen && num == g_seqNum)) {
                g_seqBad = true;
                Log::Warn("[bhop] command number unusable (%d -> %d, client_tick %d -> %d): client_tick used as the command identity",
                          g_seqNum, num, g_seqTickSeen, ctx.tick);
            } else if (!sameCmd && ctx.tick == g_seqTickSeen && num != g_seqNum) {
                InterlockedIncrement(&g_seqNewSameTick);
            }
        }
        g_seqCmd = c; g_seqNum = num; g_seqTickSeen = ctx.tick;
        src = (!g_seqBad && num > 0) ? 1 : 0;
        return src ? num : ctx.tick;
    }

    // ---- the landing time against the command's own tick (review finding 2, debug switch) ----
    // Every timing decision reads the pawn on the first CreateMove call of a command and takes it
    // as the state at the START of the command's tick. Nothing checks that: the client predicts the
    // pawn into the tick between frames (see Apply), and online it also re-predicts from the
    // server's acknowledged state when a packet arrives. The command itself says which time its
    // frame's prediction is at: the newest input history entry's player_tick_count +
    // player_tick_fraction (the shot's time; AimPunch::At matched the server on 550 of 550 shots
    // with it). With g_dbgLandPhase on, a landing predicted from the pawn read is taken as
    // measured from that fraction into the tick: f + fraction. Off by default (not verified in
    // game: whether the pawn read is at the fraction or at the tick start is what the switch tests);
    // the fraction is recorded either way (g_landPhase*, for the tests / the online log).
    // Tests: Tests.hpp DbgSet "dbg.bhop_phase" (tests/scripts/bhop_lag.txt *_phase cases).
    inline bool  g_dbgLandPhase = false;
    inline float g_landPhase = -1.f;       // the fraction of the last decision's command (-1 unknown)
    inline float g_landPred = -1.f;        // the last air decision's predicted landing (ticks from the tick start, as used)
    inline double g_landPhaseSum = 0.0;    // fractions of the decisions with a known one (mean = sum / n)
    inline int   g_landPhaseN = 0;

    inline bool ReadPlayerFrac(uintptr_t c, float& frac) {
        __try {
            CSGOUserCmdPB* pb = UserCmd::Raw::Pb(c);
            int n = pb->input_history.current_size;
            auto* rep = pb->input_history.rep;
            if (!rep || n <= 0 || n > UserCmd::kMaxSteps) return false;
            CSGOInputHistoryEntryPB* e = rep->elements[n - 1];   // the newest: this frame's
            if (!e || e->player_tick_count <= 0) return false;
            frac = e->player_tick_fraction;
            return std::isfinite(frac) && frac >= 0.f && frac < 1.f;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // The fraction of the tick the command's frame is predicted at, recorded; the shift to add to
    // a landing predicted from the pawn read (0 unless g_dbgLandPhase).
    inline float LandPhaseShift(TickContext& ctx) {
        float frac = 0.f;
        bool ok = ctx.cmd.Ok() && ReadPlayerFrac(ctx.cmd.C(), frac);
        g_landPhase = ok ? frac : -1.f;
        if (ok) { g_landPhaseSum += frac; ++g_landPhaseN; }
        return (ok && g_dbgLandPhase) ? frac : 0.f;
    }

    // Writes the jump decision into the finished command.
    inline void Apply(TickContext& ctx) {
        UserCmd::Cmd& cmd = ctx.cmd;
        if (ctx.tick < 0) return;   // no readable command
        int src = 0;
        int seq = CmdSeq(ctx, src);
        if (src != g_seqSrc) {   // another sequence: nothing of the old one compares
            if (g_seqSrc >= 0) { g_tick = -1; g_lastPressTick = -1; }
            g_seqSrc = src;
        }
        if (seq != g_tick) {
            // First tick after bhop was idle (menu just closed, window refocused) with the
            // key already held: the last command was the game's own and held jump, so a
            // press step is no new press. Measured before this: closing the menu with
            // space held left the player standing (a press step every tick, no jump)
            // until the key was let go. A release + press step at the same time did not
            // help reliably either (one of three tries stayed on the ground), so jump is
            // let go for this one tick and pressed on the next (measured: 4 of 4 menu
            // closes jumped 2 ticks later).
            bool heldBefore = g_tick < 0 && (cmd.Buttons() & IN_JUMP) && !cmd.HasStep(IN_JUMP, true);
            bool wasHeld = g_tick >= 0 && g_press;   // the last command we sent ended with jump held
            g_tick = seq;
            LandMeasure(ctx.pawn, seq);   // the game's jump record: landing error, offset, spam penalty
            g_airRepress = false;
            g_releaseStep = false;
            if (heldBefore) {
                g_mode = Release;
                g_airPressed = false;
                g_groundPresses = 0;
            } else if (OnGround(ctx.pawn)) {
                // Still on the ground after two ticks that pressed there: the server took
                // the press as a key already held (it never saw jump go up), and pressing on
                // would hold it for good. Measured: the first "bhop on" of a test run
                // sometimes pressed on every tick for 12 s without one jump. Let go for one
                // tick, then press again. (A standing landing normally jumps after one or
                // two grounded ticks, see the bhop scenario.)
                if (g_groundPresses >= 2) {
                    g_mode = Release;
                    g_groundPresses = 0;
                } else {
                    float w = SpamFree(seq, 0.f);
                    if (w > kPressLast) {
                        g_mode = Release;                 // the press goes on the next tick (finding 3)
                        g_releaseStep = wasHeld;
                    } else if (wasHeld) {
                        g_mode = Repress;                 // release at 0 + press: a real edge
                        g_when = w < kRepressGap ? kRepressGap : w;
                        ++g_groundPresses;
                    } else {
                        g_mode = PressGround;
                        g_when = w;
                        ++g_groundPresses;
                    }
                }
                g_airPressed = false;
            } else {
                g_groundPresses = 0;
                Vector3 v = Read<Vector3>(ctx.pawn + m_vecAbsVelocity);
                bool fast = v.x * v.x + v.y * v.y >= kBhopAirMinSpeed * kBhopAirMinSpeed;
                // the landing L (ticks from this tick's start) and the sweep's own time (`raw`, -1 none)
                float raw = -1.f, land = -1.f;
                if (fast && !LegacyJump()) land = PredictLanding(ctx.pawn, kLandHorizon, raw);
                float shift = LandPhaseShift(ctx);
                if (raw >= 0.f) { raw += shift; land += shift; PushPred(seq, land, raw); }
                g_landPred = raw;
                if (raw >= 0.f && land < kBhopAirPress - kLandBias) {
                    float want = land < 0.f ? 0.f : (land > kPressLast ? kPressLast : land);
                    // the last tick's air press, still held: kept when it is inside this landing's window (finding 4)
                    bool keep = false;
                    if (g_airPressed && wasHeld && g_lastPressTick >= 0 && seq - g_lastPressTick >= 0) {
                        float last = g_lastPressWhen - (float)(seq - g_lastPressTick);
                        keep = last >= land - kJumpWindow && last < land + kJumpWindow;
                    }
                    if (keep) {
                        g_mode = HoldAir;
                    } else {
                        float w = SpamFree(seq, want);
                        if (wasHeld && w < kRepressGap) w = kRepressGap;   // after the release at 0
                        if (w > kPressLast || w >= land + kJumpWindow) {
                            g_mode = Release;            // no press the server takes inside the window: the ground path
                            g_releaseStep = wasHeld;
                            g_airPressed = false;
                        } else {
                            g_mode = PressAir;
                            g_when = w;
                            g_airRepress = wasHeld;
                            g_airPressed = true;
                        }
                    }
                } else {
                    g_mode = Release;
                    g_airPressed = false;
                }
            }
            if (g_mode != PressAir && g_mode != Repress && g_mode != PressGround) g_when = 0.f;
            bool press = g_mode != Release;
            if (g_mode == PressAir || g_mode == Repress || g_mode == PressGround) {
                g_lastPressTick = seq; g_lastPressWhen = g_when;
                PushPress(seq, g_when);
            }
            if (press && !g_press) ++g_jumps;
            g_press = press;
        }
        // The button state: held + changed on a press tick, neither on a release tick; held only
        // while an earlier air press is kept (HoldAir).
        cmd.SetButtonBits(IN_JUMP, g_press, g_press && g_mode != HoldAir);
        // Subtick steps. Measured in game: the movement code starts each tick with the
        // buttons of the previous command and only changes them at the command's subtick
        // steps. Setting IN_JUMP in the button state alone therefore jumped one tick late
        // every time (the first grounded tick starts with jump up and has no step that
        // presses it). A press step at the start of the tick makes the jump happen on the
        // landing tick itself. It comes from a spare step object (UserCmd::Raw::AddStep);
        // if there is none, only the button state is set (the jump then comes one tick
        // later). The game rebuilds the list on every call, so the step is added each time.
        //
        // In the air the jump steps the game added are dropped: a press while airborne is
        // used up in the air and, with the key held, the landing would never see a fresh
        // press (measured: pressing in the last air tick stopped the bhop for good).
        switch (g_mode) {
            case PressGround:
                if (g_when <= 0.f) {   // the game's own press counts; else one at the very front (when = 0)
                    cmd.AddStep(IN_JUMP, true, 0.f, UserCmd::StepDedupe | UserCmd::StepFront);
                } else {               // later for the spam penalty: the game's earlier press would be eaten
                    cmd.RemoveSteps(IN_JUMP);
                    cmd.AddStep(IN_JUMP, true, g_when);
                }
                break;
            case PressAir:
                cmd.RemoveSteps(IN_JUMP);
                if (g_airRepress) cmd.AddStep(IN_JUMP, false, 0.f);
                cmd.AddStep(IN_JUMP, true, g_when);
                break;
            case Repress:
                cmd.RemoveSteps(IN_JUMP);
                cmd.AddStep(IN_JUMP, false, 0.f);
                cmd.AddStep(IN_JUMP, true, g_when);
                break;
            default:   // Release, HoldAir: no jump steps (the key stays as the button state says)
                cmd.RemoveSteps(IN_JUMP);
                if (g_mode == Release && g_releaseStep) cmd.AddStep(IN_JUMP, false, 0.f);
                break;
        }
    }

    // Nothing of the bhop carries over (bhop off, death / respawn, map change).
    inline void ResetBhop() {
        g_tick = -1; g_press = false; g_airPressed = false; g_groundPresses = 0;
        g_lastPressTick = -1; g_lastPressWhen = 0.f;   // finding 8: the spam-penalty memory too
        ResetLandMeasure();
    }

    // Called from hkCreateMove after the original, before aimbot / anti-aim (the CRC is
    // refreshed once at the end of hkCreateMove).
    inline void OnCreateMove(TickContext& ctx) {
        // for the auto-strafe (runs last, after anti-aim rotated the keys): the player's own
        // movement keys and jump, and whether the bhop is held
        uint64_t b = ctx.cmd.Ok() ? ctx.cmd.Buttons() : 0;
        g_rawKeys = b & UserCmd::kMoveKeys;
        g_rawJump = (b & IN_JUMP) != 0;
        g_bhopOn  = g_cfg.bhop_enabled && ctx.active && (Input::Down(g_cfg.bhop_key) || g_testHold);
        // off: the game's own command goes out untouched; no pawn / dead: nothing carries over to the respawn
        if (!g_bhopOn || !ctx.cmd.Ok() || !ctx.pawn || !ctx.alive) { ResetBhop(); return; }
        Apply(ctx);
    }
    // ================================================================================
    // Auto-strafe (in the air, with the bhop held or jump pressed)
    // ================================================================================
    //
    // Physics (static, client / server build 2000951; research notes strafe/NOTES.txt 1):
    //   AirAccelerate: addspeed = min(wishspeed, sv_air_max_wishspeed 30) - v . wishdir; if > 0
    //   v += wishdir * min(addspeed, sv_airaccelerate 12 x wishspeed x surface friction x dt).
    //   The cap of 30 holds per movement SEGMENT: the server runs one segment per subtick
    //   step time, and with sv_subtick_movement_view_angles 1 (the default) each segment
    //   moves with the angles of the step that ends it (engine/UserCmd.hpp ApplyYawPlan).
    //   With a = the acceleration of a segment and d = v . wishdir, the gain of a segment is
    //   d(v^2) = 2 s d + s^2, s = min(a, 30 - d): best at d = max(0, 30 - a), i.e. the wish
    //   direction at acos(d / |v|) from the heading. The surface friction (movement services
    //   m_flSurfaceFriction, read each tick; 0.25 while bunny hopping, 1 after a plain jump,
    //   measured by the ragebot's air stop) scales a: a = 12 x 250 x 0.25 / 64 = 11.7 u/s per
    //   tick at 250 max speed while hopping, 46.9 after a plain jump.
    //
    // Directional (StrafeDirectional): one segment per tick. The wish direction goes to the
    //   side of the velocity heading where the player wants to go (view yaw + the held WASD
    //   keys, none: along the view; strafe_follow 1: the view only), at the angle above, or
    //   the angle that turns exactly onto the far edge of a +-turn/2 band around it (PlanStrafe).
    //   Done with per-step view angles: one movement key held all tick and ONE angle-only
    //   step at when = 1.0 whose running yaw puts that key along the wish direction. The
    //   base angles stay what aim / anti-aim sent.
    // Subtick (StrafeSubtick): N segments (strafe_steps, 2-11) ending at k/N (rounded to
    //   1/64, the last 1.0), each with its own best yaw from the predicted velocity at its
    //   start: alternating sides around the wish direction to go straight, one side to turn
    //   toward it. Model (64 tick, 250 max speed): with a plain jump's friction 1 the gain
    //   per tick goes 900 (1 segment) -> 2538 (8); while hopping (friction 0.25) 566 -> 684.
    //
    // Steps: only spare / reused step objects (UserCmd::Raw::ApplyYawPlan), never allocated.
    //   N is capped by the objects there are (YawBudget) and by kStrafeMaxTotal steps per
    //   command in all (more broke the server's shoot position history). The held key is
    //   the one the previous command left held when it has a direction (no key step needed),
    //   else A.
    //
    // Coexistence: runs LAST in hkCreateMove, after the ragebot, aimbot and anti-aim (each of
    //   which strips the step angles with ViewStrip): nothing strips them after it, and it
    //   never touches the base angles, so aim / anti-aim stay free. It yields (the command
    //   goes out as the others left it) on a tick where the ragebot owns the movement (ground
    //   auto-stop, air stop, slow walk), presses attack / attack2, or is on the ground. A tick
    //   with a landing ahead (PredictLandFrac, 1.3 ticks) steers only up to 0.15 tick before
    //   it and lets the keys go there (StrafeDecide); with less than 2/64 of the tick left
    //   before it, it yields. A plan is made once per tick and the command edited only when
    //   it fits (UserCmd::StepSnap).
    // Classic (StrafeClassic; automatic when sv_subtick_movement_view_angles is 0): that cvar
    //   0 makes the server move every segment with the command's BASE view angles and ignore
    //   the step angles both modes above steer with, so they do nothing there (HvH community
    //   server dm_hvh_cross_nixware, log of 2026-12-05: "strafe=subtick (cvar 0)" all session).
    //   Then one segment per tick moves with the movement keys (rounded to 8 directions,
    //   sv_quantize_movement_input) relative to the BASE yaw. The one-segment plan's wish
    //   direction (PlanStrafe n = 1, with the server's sv_airaccelerate / sv_air_max_wishspeed)
    //   is hit exactly by turning the BASE yaw: the key the last command left held stays held
    //   (a key change needs step objects a command often lacks) and the yaw is the wish
    //   direction minus that key's angle; with anti-aim on, the key set nearest the wish
    //   relative to anti-aim's yaw and a turn of at most 22.5 deg when the key change fits (the
    //   only mode that edits the base angles; recorded with AntiAim::SaveFake so the camera
    //   never shows it). Only keys when someone else set the base yaw (silent aim). No step
    //   angles (the mouse steps' deltas are stripped). Landing ticks and the bhop's grounded
    //   tick point the held key along the velocity.
    enum StrafeMode : int { StrafeOff = 0, StrafeDirectional, StrafeSubtick, StrafeCount };
    inline const char* kStrafeNames = "Off\0Directional\0Subtick\0";

    constexpr float kStrafeAccel    = 12.f;    // sv_airaccelerate (default; the server's is read)
    constexpr float kStrafeWishCap  = 30.f;    // sv_air_max_wishspeed (per segment; default, the server's is read)
    constexpr float kStrafeMargin   = 1.5f;    // d = 30 - a - this (the model's error)
    constexpr float kStrafeFric     = 0.25f;   // surface friction if it can't be read (bhop)
    constexpr float kStrafeDuck     = 0.34f;   // wishspeed x this while ducked
    constexpr float kStrafeSideTol  = 0.1f;    // deg: closer to the wish direction = alternate sides
    constexpr int   kStrafeMaxTotal = 11;      // steps per command in all (ours + the others')
    constexpr int   kStrafeMinSteps = 2, kStrafeMaxSteps = 11;
    constexpr float kStrafeLandLead = 0.15f;   // ticks: the plan ends this far before a predicted landing (its 0.1 bias + 0.05)
    constexpr float kStrafeMinEnd   = 2.f / 64.f;   // less of the tick than this before the landing: no strafe
    constexpr float kStrafeSnapLift = 2.5f;    // units: the server's ground check (~2) + 0.5; see StrafeDecide

    // ---- sv_subtick_movement_view_angles ----
    // Its ConVar handle (client.dll) is found by its registration:
    //   mov byte [rsp+37h], <default> ; lea rdx, "<name>" ; lea rcx, <handle> ; call
    // (client+0xB2A1B on build 2000951, the only match with that name). The handle holds the
    // value's data at +8; the movement code's own getter (client 0x8E6EA0) reads
    // [handle+8] -> byte [+0x58].
    inline uintptr_t g_cvHandle = 0;
    inline bool      g_cvTried  = false;
    inline int       g_cvLast   = -2;          // last value logged
    inline int       g_testClassic = 0;        // tests (test hook "strafe_classic"): 1 = classic even with the cvar on
    inline bool      g_sClassic = false;       // this tick strafes classic (cvar 0 or the test hook)
    inline bool      g_sNeutral = false;       // classic: this tick only points the held key along the velocity (StrafeClassicNeutral)
    inline volatile LONG g_strafeClassicTicks = 0;

    inline void FindSubtickAnglesCvar() {
        g_cvTried = true;
        static const char kName[] = "sv_subtick_movement_view_angles";
        Pattern::Range img = Pattern::Image("client.dll");
        if (!img.begin) return;
        Pattern::ForEach("client.dll", "C6 44 24 37 ? 48 8D 15 ? ? ? ? 48 8D 0D ? ? ? ? E8", [&](uintptr_t a) {
            uintptr_t s = Pattern::Rel(a + 5);
            if (s < img.begin || s + sizeof(kName) > img.end) return true;
            if (memcmp(reinterpret_cast<const void*>(s), kName, sizeof(kName)) != 0) return true;
            g_cvHandle = Pattern::Rel(a + 12);
            return false;
        });
        if (g_cvHandle)
            Log::Ok("[strafe] sv_subtick_movement_view_angles handle @ client+0x%llX",
                    (unsigned long long)(g_cvHandle - img.begin));
        else
            Log::Warn("[strafe] sv_subtick_movement_view_angles not found: assumed 1 (the default)");
    }

    inline int ReadCvarByte(uintptr_t handle) {
        __try {
            uintptr_t d = *reinterpret_cast<uintptr_t*>(handle + 8);
            if (!d) return -1;
            return *reinterpret_cast<uint8_t*>(d + 0x58) ? 1 : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // 1 on, 0 off, -1 unknown (then the default, 1, is assumed).
    inline int SubtickViewAngles() {
        if (!g_cvTried) FindSubtickAnglesCvar();
        return g_cvHandle ? ReadCvarByte(g_cvHandle) : -1;
    }

    // ---- state ----
    // decided on the first call of a tick (later calls of the tick see a partly predicted
    // pawn); the plan is made once per tick too and applied on every call (the game rebuilds
    // the step list each call), so every call of a tick sends the same segments and sides
    inline int      g_sTick   = -1;
    inline bool     g_sOn     = false;        // strafing this tick
    inline float    g_sVx = 0.f, g_sVy = 0.f; // velocity at the tick start
    inline float    g_sWish   = 0.f;          // wish direction (world yaw, deg)
    inline float    g_sW      = 250.f;        // wishspeed
    inline float    g_sFric   = kStrafeFric;
    inline float    g_sAccel  = kStrafeAccel;   // sv_airaccelerate (the server's, GameState::AirAccelerate)
    inline float    g_sCap    = kStrafeWishCap; // sv_air_max_wishspeed
    inline uint64_t g_sKeys   = 0;            // movement keys held this tick
    inline float    g_sKeyAng = 90.f;         // their direction relative to the step yaw (deg)
    inline float    g_sEnd    = 1.f;          // the steered plan ends here (< 1: a landing follows, a neutral tail to 1)
    inline int      g_sSide0  = 1, g_sSideEnd = 1;   // side at the tick start / after the last segment applied
    inline float    g_sPrevV2 = 0.f;          // speed^2 at the start of the last strafed tick
    inline int      g_sPrevTick = -1;
    // the plan of this tick (g_sPlanTick): reused on the tick's later calls
    inline int             g_sPlanTick = -1;
    inline UserCmd::YawPlan g_sPlan;
    inline float           g_sPlanVx = 0.f, g_sPlanVy = 0.f;
    inline int             g_sPlanSide = 1;
    inline int             g_sPlanParts = 0;
    // debug / tests (game thread writes, render thread reads)
    inline const char*   g_strafeWhy   = "off";  // why it did not strafe (or "air")
    inline int           g_strafeSegs  = 0;      // segments of the last applied plan
    inline int           g_strafeAdded = 0;      // angle steps it added
    inline int           g_strafeTotal = 0;      // live steps in the command after it
    inline int           g_strafeTotalMax = 0;   // since the last debug print
    inline int           g_strafeApplied = -1;   // tick of the last applied plan
    inline float         g_strafeGain  = 0.f;    // measured d(v^2) over the last strafed tick
    inline float         g_strafePredGain = 0.f; // predicted d(v^2) of the last plan
    inline float         g_strafePredSpeed = 0.f;// predicted speed after g_strafeApplied
    inline float         g_strafeModelErr = 0.f; // |predicted - read| speed of the last strafed tick
    inline volatile LONG g_strafeTicks = 0, g_strafeYields = 0, g_strafeStarved = 0, g_strafeGateFails = 0;
    inline volatile LONG g_strafeReplans = 0;    // a later call of a tick could not fit the tick's plan: fewer segments
    inline volatile LONG g_strafeRestores = 0;   // no plan fit after the command was edited: put back as it was
    inline volatile LONG g_strafeCuts = 0;       // ticks whose plan ended before a predicted landing (keys let go there)
    // the last tick's final state (the last call's command is the one sent), for the velocity graph
    inline int           g_strafeDoneTick = -1;
    inline bool          g_strafeDone = false;   // that tick was strafed
    inline const char*   g_strafeWhyDone = "off";
    // pool-capped: a plan with fewer segments than wanted because the command slot had too
    // few spare step objects (the strafer never allocates: the game sizes the pool from its
    // own steps, so an unfocused test run with only W / jump steps keeps it at 1-4)
    inline int           g_strafePool   = 0;    // spare objects for the last applied plan (freeAfter)
    inline int           g_strafeWant   = 0;     // segments it wanted then
    inline bool          g_strafeCapped = false; // the last applied plan was pool-capped
    inline int           g_strafeParts = 0;      // movement parts the server runs for the last applied plan's steered
                                                 // segments: each split again at a kept (button) step inside it, and
                                                 // the 30 u/s cap holds per part (tests/ScenariosMoveVis.hpp strafe_theory)
    inline float         g_strafePlanWish = 0.f; // world yaw of the last segment's wish direction (tests: measured vs the velocity change)
    // Tests (tests/Script.hpp test hook "strafe_yaw_ref"): which yaw the running sum of step yaw
    // deltas starts from. 0: this command's base yaw (what the server does: tests/scripts/
    // yawref.txt); 1: the previous sent command's (the control that shows the difference).
    inline int           g_testYawRef = 0;
    inline int           g_sBaseTick = -1;          // tick of g_sBaseYaw
    inline float         g_sBaseYaw = 0.f;          // base yaw at the last call (what the command is sent with: nothing after us changes it)
    inline float         g_sPrevBaseYaw = NAN;      // the previous tick's sent base yaw (NaN: unknown)

    // The turn (deg) of a segment that moves with the wish direction phi (rad) off the heading:
    // the velocity (speed sp along the heading) gets s = min(a, cap - sp cos phi) along it.
    inline float SegTurn(float sp, float a, float cap, float phi) {
        float s = cap - sp * cosf(phi);
        if (s > a) s = a;
        if (s <= 0.f) return 0.f;
        return atan2f(s * sinf(phi), sp + s * cosf(phi)) / 0.017453292f;
    }
    // The wish angle (rad, in [no gain, phiMax]) whose segment turns the velocity by `want` deg
    // (0 <= want <= SegTurn(phiMax)): the turn grows with the angle there, so a bisection.
    inline float SolveTurn(float sp, float a, float cap, float phiMax, float want) {
        float lo = acosf(cap / sp < 1.f ? cap / sp : 1.f), hi = phiMax;
        if (lo > hi) lo = hi;
        for (int i = 0; i < 24; ++i) {
            float mid = 0.5f * (lo + hi);
            if (SegTurn(sp, a, cap, mid) < want) lo = mid; else hi = mid;
        }
        return hi;
    }

    // The plan for n segments over [0, end] from the tick-start state (pure: the same inputs
    // give the same plan). `splits`: the times of the steps the command keeps (buttons): the
    // server ends a segment at each of them too, with the same angles, so the speed model runs
    // those parts apart (the 30 u/s cap holds per part). Returns the predicted velocity after
    // the plan and the side of its last turn.
    //
    // Each segment's wish direction: d = the wish direction - the velocity heading; thMax = the
    // turn of the best-gain angle (acos(d* / |v|)). The heading is steered to the far edge of a
    // band thMax / 2 wide on each side of the wish direction: turn d + side x thMax / 2 (side:
    // toward the wish, or across it when on it), at most thMax, with the angle that turns
    // exactly that much. Once settled every segment turns thMax across the wish (full gain) and
    // the heading swings +-thMax / 2 around it. (Before: always thMax, the side only flipping
    // within 0.1 deg, so one segment per tick zigzagged and overshot 2-8 deg a tick: review
    // finding 4.)
    inline int g_planParts = 0;   // movement parts of the last PlanStrafe (segments split at the kept steps)
    inline void PlanStrafe(int n, float end, const float* splits, int ns, UserCmd::YawPlan& p,
                           float& vxOut, float& vyOut, int& sideOut) {
        const float kRad = 0.017453292f;
        float vx = g_sVx, vy = g_sVy, prev = 0.f;
        float accel = g_sAccel * g_sW * g_sFric;                  // u/s per second
        float cap = g_sW < g_sCap ? g_sW : g_sCap;
        int side = g_sSide0;
        int parts = 0;
        p.n = n;
        for (int k = 0; k < n; ++k) {
            float w = (k == n - 1) ? end : roundf(64.f * end * (float)(k + 1) / (float)n) / 64.f;
            float a = accel * (w - prev) / 64.f;                  // this segment's share of the tick
            float sp = sqrtf(vx * vx + vy * vy);
            float dstar = cap - a - kStrafeMargin;
            if (dstar < 0.f) dstar = 0.f;
            float wish = g_sWish;                                 // too slow to strafe: straight at it
            if (sp > dstar + 1.f) {
                float head = atan2f(vy, vx) / kRad;
                float d = AntiAim::Normalize(g_sWish - head);
                float phiMax = acosf(dstar / sp);
                float thMax = SegTurn(sp, a, cap, phiMax);
                if (d > kStrafeSideTol) side = 1;
                else if (d < -kStrafeSideTol) side = -1;
                else side = -side;
                float t = d + (float)side * 0.5f * thMax;
                if (t > thMax) t = thMax;
                if (t < -thMax) t = -thMax;
                side = t >= 0.f ? 1 : -1;
                float at = fabsf(t);
                float phi = at >= thMax - 1e-4f ? phiMax : SolveTurn(sp, a, cap, phiMax, at);
                wish = head + (float)side * phi / kRad;
            }
            float wr = wish * kRad, wx = cosf(wr), wy = sinf(wr);
            auto part = [&](float len) {
                if (len > 1e-6f) ++parts;
                float add = cap - (vx * wx + vy * wy), ap = accel * len / 64.f;
                if (add > 0.f && ap > 0.f) { float s = ap < add ? ap : add; vx += wx * s; vy += wy * s; }
            };
            float t0 = prev;
            for (int i = 0; i < ns; ++i)
                if (splits[i] > t0 + 1e-6f && splits[i] < w - 1e-6f) { part(splits[i] - t0); t0 = splits[i]; }
            part(w - t0);
            prev = w;
            p.when[k] = w;
            p.yaw[k]  = AntiAim::Normalize(wish - g_sKeyAng);   // the held key's angle is added back by the game
        }
        sideOut = side;
        vxOut = vx; vyOut = vy;
        g_planParts = parts;
    }

    // Key set -> forward / left (-1..1 each) and its angle relative to the view (deg).
    inline bool KeyDir(uint64_t keys, float& f, float& l, float& ang) {
        f = ((keys & UserCmd::IN_FORWARD)  ? 1.f : 0.f) - ((keys & UserCmd::IN_BACK)      ? 1.f : 0.f);
        l = ((keys & UserCmd::IN_MOVELEFT) ? 1.f : 0.f) - ((keys & UserCmd::IN_MOVERIGHT) ? 1.f : 0.f);
        if (f == 0.f && l == 0.f) return false;
        ang = atan2f(l, f) / 0.017453292f;
        return true;
    }

    // The direction the strafer speeds up toward (world yaw): the view yaw, plus the player's
    // movement keys with strafe_follow 0 (none held: along the view), or the view alone with 1.
    inline float StrafeWishYaw(float viewYaw, uint64_t rawKeys) {
        float f, l, ang = 0.f;
        bool keys = g_cfg.strafe_follow == 0 && KeyDir(rawKeys, f, l, ang);
        return AntiAim::Normalize(viewYaw + (keys ? ang : 0.f));
    }

    // The decision of a new tick.
    template<typename VmaxFn>
    inline void StrafeDecide(TickContext& ctx, VmaxFn&& vmaxFn) {
        int lastSide = g_sSideEnd;
        g_sOn = false;
        g_sNeutral = false;
        g_sSide0 = lastSide;
        int mode = g_cfg.strafe_mode;
        if (mode <= StrafeOff || mode >= StrafeCount) { g_strafeWhy = "off"; return; }
        int cv = SubtickViewAngles();
        if (cv != g_cvLast) {
            if (cv == 0) Log::Warn("[strafe] subtick movement off on this server (sv_subtick_movement_view_angles 0: the step angles are ignored): using classic (keys from the sent yaw)");
            else if (g_cvLast == 0) Log::Info("[strafe] sv_subtick_movement_view_angles is %d again: %s strafing", cv, mode == StrafeSubtick ? "subtick" : "directional");
            g_cvLast = cv;
        }
        g_sClassic = cv == 0 || g_testClassic == 1;
        if (!ctx.active || !ctx.pawn || !ctx.alive || !ctx.cmd.Ok()) { g_strafeWhy = "inactive"; return; }
        if (!g_bhopOn && !g_rawJump) { g_strafeWhy = "no jump"; return; }
        uint8_t mt = Read<uint8_t>(ctx.pawn + AntiAim::m_MoveType);
        if (mt == AntiAim::MOVETYPE_NOCLIP || mt == AntiAim::MOVETYPE_OBSERVER || mt == AntiAim::MOVETYPE_LADDER) { g_strafeWhy = "movetype"; return; }
        if (OnGround(ctx.pawn)) {
            g_strafeWhy = "ground";
            // classic: the bhop's grounded tick right after a strafed one keeps the held key, along the velocity
            if (g_sClassic && g_strafeApplied == ctx.tick - 1) {
                Vector3 v = Read<Vector3>(ctx.pawn + m_vecAbsVelocity);
                if (std::isfinite(v.x) && std::isfinite(v.y)) { g_sVx = v.x; g_sVy = v.y; g_sNeutral = true; }
            }
            return;
        }
        // A landing ahead (kLandHorizon ticks): the game lands ~kLandBias before the prediction,
        // so the steered plan ends kStrafeLandLead before it; the rest of the tick (the landing,
        // the bhop's jump at it) is one neutral segment whose angle points the held key along the
        // velocity: no air acceleration (v . wish > 30) and none on the ground (v . wish > the
        // wishspeed), only what the game does to a landing anyway. (Letting the key go there
        // instead cost the next air tick a key press step, more than the unfocused test runs'
        // step pool has.)
        // (Before: the sweep saw one tick only, so a landing in the last ~0.1 of the tick was
        // steered through, and its ground part ran with the side key held: review finding 1.)
        // Too little of the tick left before it: no strafe this tick.
        //
        // The steered segment ends must also stay out of the ground-snap zone before the landing
        // (kStrafeSnapLift): the server checks for ground at the end of every segment and counts a
        // pawn whose feet are within ~2 units of it as landed THERE, snapped down. A segment end
        // in that zone (about half a tick at 250 u/s down) moved the landing up to ~0.4 tick
        // before the contact the bhop times its air press for (f - 0.1), out of the jump's
        // [L - 0.25, L + 0.25) window: the press was used up in the air and the landing tick
        // stayed on the ground (measured, T46: Subtick 8 missed 6 of 9 landings at ~395 u/s; the
        // same run with one steered segment on the landing tick, whose only end there was within
        // 0.07 of the press, missed 0 of 12; two segments 1 of 10). Directional (one segment)
        // was never hit for the same reason. So the plan ends before the zone, and the rest up to
        // the press is the neutral tail.
        g_sEnd = 1.f;
        // (The zone can start in this tick with the contact still past kLandHorizon: checked on its own.)
        float lf = PredictLandFrac(ctx.pawn, kLandHorizon);
        // (Not for classic: it sends no segment ends inside the tick, one segment to the tick's end.)
        float ls = g_sClassic ? -1.f : PredictLandFrac(ctx.pawn, 1.f, kStrafeSnapLift);
        if (g_dbgLandPhase) {   // the same shift as the bhop's (LandPhaseShift): the pawn read taken as at the frame's fraction
            float frac = 0.f;
            if (ReadPlayerFrac(ctx.cmd.C(), frac)) { if (lf >= 0.f) lf += frac; if (ls >= 0.f) ls += frac; }
        }
        if (lf >= 0.f || ls >= 0.f) {
            float e = lf >= 0.f ? floorf((lf - kStrafeLandLead) * 64.f) / 64.f : 1.f;
            if (ls >= 0.f) { float es = floorf(ls * 64.f) / 64.f; if (es < e) e = es; }
            if (e < 1.f) {
                if (e < kStrafeMinEnd) {
                    g_strafeWhy = "landing";
                    if (g_sClassic) {   // classic: the held key along the velocity (StrafeClassicNeutral)
                        Vector3 v = Read<Vector3>(ctx.pawn + m_vecAbsVelocity);
                        if (std::isfinite(v.x) && std::isfinite(v.y)) { g_sVx = v.x; g_sVy = v.y; g_sNeutral = true; }
                    }
                    return;
                }
                g_sEnd = e;
            }
        }

        Vector3 v = Read<Vector3>(ctx.pawn + m_vecAbsVelocity);
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) { g_strafeWhy = "velocity"; return; }
        g_sVx = v.x; g_sVy = v.y;
        // the gain of the last strafed tick, measured now
        float v2 = v.x * v.x + v.y * v.y;
        if (g_sPrevTick >= 0 && g_sPrevTick == ctx.tick - 1 && g_strafeApplied == ctx.tick - 1) {
            g_strafeGain = v2 - g_sPrevV2;
            g_strafeModelErr = fabsf(sqrtf(v2) - g_strafePredSpeed);
        }
        g_sPrevV2 = v2; g_sPrevTick = ctx.tick;

        g_sWish = StrafeWishYaw(ctx.view.y, g_rawKeys);
        // the key held: what the last command left held if it has a direction, else A
        float f, l, ang = 0.f;
        uint64_t prev = ctx.cmd.PrevSentKeys();
        if (KeyDir(prev, f, l, ang)) { g_sKeys = prev; g_sKeyAng = ang; }
        else { g_sKeys = UserCmd::IN_MOVELEFT; g_sKeyAng = 90.f; }
        // wishspeed and the surface friction
        float vmax = 0.f;
        if (!vmaxFn(vmax) || !(vmax > 1.f)) vmax = 250.f;
        if (Read<uint32_t>(ctx.pawn + m_fFlags) & (1u << 1)) vmax *= kStrafeDuck;   // FL_DUCKING
        g_sW = vmax;
        g_sFric = kStrafeFric;
        g_sAccel = GameState::AirAccelerate();
        g_sCap   = GameState::AirMaxWishspeed();
        g_strafeWhy = g_sEnd < 1.f ? "air (landing cut)" : "air";
        g_sOn = true;
    }

    // A call of a strafing tick that leaves the command alone: counted once per tick, and the
    // tick no longer counts as strafed (the last call's command is the one sent).
    inline int g_sSkipTick = -1;
    inline void StrafeSkip(int tick, volatile LONG& counter) {
        if (g_sSkipTick != tick) { g_sSkipTick = tick; InterlockedIncrement(&counter); }
        if (g_strafeApplied == tick) g_strafeApplied = -1;
    }

    // Classic strafe (see StrafeMode). The server moves the whole tick with the command's
    // base yaw and the movement keys, and it changes keys only at key steps (the button state
    // becomes the next tick's start): a key change costs step objects, and a command often has
    // none spare (online_move.txt run 3: 0 spare on every strafed tick, so the A / D flips of
    // the first classic version were dropped and the server kept W: 1-5 u^2/s^2 gained a tick,
    // speed max 38). So the keys stay what the last command left held (no key step) and the
    // BASE yaw does the steering: yaw = the plan's wish direction - the held key's angle
    // (PlanStrafe n = 1; at a high sv_airaccelerate the 30 cap is reached in one tick and the
    // wish direction is 90 deg off the velocity). No key held: A (one press; if it is dropped
    // the button state still makes it the next tick's key).
    // Anti-aim on: its yaw is kept within 22.5 deg (the key set nearest the wish direction
    // relative to anti-aim's yaw, the yaw turned by the rest) when the command has the step
    // objects for that key change; otherwise this tick steers like above (anti-aim's yaw lost
    // for the tick). A base yaw someone else set (silent aim): keys only, from that yaw.
    // The turned yaw is recorded as a sent angle (AntiAim::SaveFake, |turn| >= 1 deg) so the
    // camera never takes it.
    // Landing ticks and the bhop's grounded tick (g_sNeutral): the held key points along the
    // velocity (no air gain to lose, no ground push sideways: a key change there costs objects
    // too, and a dropped one left the side key held on the ground).
    inline volatile LONG g_strafeClassicTurns = 0;   // ticks the classic strafer turned the base yaw
    inline volatile LONG g_strafeClassicHeld  = 0;   // ... of them steered with the held key (yaw free)
    inline float         g_strafeClassicTurn  = 0.f; // its last turn off the reference yaw (deg, debug)
    static const uint64_t kClassicKeys[8] = {
        UserCmd::IN_FORWARD, UserCmd::IN_FORWARD | UserCmd::IN_MOVELEFT, UserCmd::IN_MOVELEFT,
        UserCmd::IN_BACK | UserCmd::IN_MOVELEFT, UserCmd::IN_BACK, UserCmd::IN_BACK | UserCmd::IN_MOVERIGHT,
        UserCmd::IN_MOVERIGHT, UserCmd::IN_FORWARD | UserCmd::IN_MOVERIGHT };

    // Sends base yaw `yaw` (pitch kept) and holds `keys` all tick. False: the command refused.
    inline bool ClassicSend(TickContext& ctx, const Vector3& va, float yaw, uint64_t keys, bool aa) {
        UserCmd::Cmd& cmd = ctx.cmd;
        if (fabsf(AntiAim::AngDiff(yaw, va.y)) >= 0.01f) {
            if (!cmd.SetViewAngles(NAN, yaw, UserCmd::ViewStrip)) return false;
            // recorded so the camera restore knows it (tiny turns are not: a fake that close to
            // the real view could later match a real view the player turned to)
            if (fabsf(AntiAim::AngDiff(yaw, ctx.view.y)) >= 1.f || fabsf(va.x - ctx.view.x) >= 1.f)
                AntiAim::SaveFake(ctx.view.x, ctx.view.y, va.x, yaw);
            if (aa) { AntiAim::g_sentYaw = yaw; AntiAim::g_aaFakeY = yaw; AntiAim::g_aaFakeMs = GetTickCount64(); }
        }
        float f = 0.f, l = 0.f, ang = 0.f;
        KeyDir(keys, f, l, ang);
        return cmd.SetMoveKeys(keys, f, l);
    }

    // The key the command can hold without a key step: what the last command left held (if
    // it has a direction), else A.
    inline uint64_t ClassicHeldKeys(TickContext& ctx, float& ang) {
        float f, l;
        uint64_t prev = ctx.cmd.PrevSentKeys() & UserCmd::kMoveKeys;
        if (KeyDir(prev, f, l, ang)) return prev;
        ang = 90.f;
        return UserCmd::IN_MOVELEFT;
    }

    // Anti-aim on (review finding 10: this tick used to be left to anti-aim's rotated keys, and a
    // dropped release step could leave the side key held on the ground): anti-aim's yaw stays,
    // the key set nearest the velocity relative to it is held (within 22.5 deg: no air gain, and
    // at bhop speeds none on the ground either) when that key change fits the step objects;
    // otherwise the keys the last command left held stay (no key change to drop).
    inline void StrafeClassicNeutral(TickContext& ctx) {
        Vector3 va{};
        if (AntiAim::g_stop || !ctx.cmd.ViewAngles(va) || !std::isfinite(va.y)) return;
        bool aa = AntiAim::g_active;
        float ref = aa ? AntiAim::g_sentYaw : ctx.view.y;
        if (fabsf(AntiAim::AngDiff(va.y, ref)) >= 0.01f) return;   // someone else's yaw
        float sp = sqrtf(g_sVx * g_sVx + g_sVy * g_sVy);
        if (sp < 1.f) return;
        if (aa) {
            float rel = AntiAim::Normalize(atan2f(g_sVy, g_sVx) / 0.017453292f - va.y);
            int k = (int)floorf(rel / 45.f + 0.5f);
            uint64_t keys = kClassicKeys[((k % 8) + 8) % 8];
            ctx.cmd.StripViewDeltas();
            int kept = 0, avail = 0, moveSteps = 0, ev = 0;
            bool budget = ctx.cmd.YawBudget(kept, avail, moveSteps);
            for (uint64_t d = ((ctx.cmd.PrevSentKeys() & UserCmd::kMoveKeys) ^ keys); d; d &= d - 1) ++ev;
            if (!budget || ev > avail + moveSteps) { float a = 0.f; keys = ClassicHeldKeys(ctx, a); }
            if (ClassicSend(ctx, va, va.y, keys, true)) g_strafeWhy = "landing (classic, anti-aim, along the velocity)";
            return;
        }
        float ang = 0.f;
        uint64_t keys = ClassicHeldKeys(ctx, ang);
        ctx.cmd.StripViewDeltas();
        float yaw = AntiAim::Normalize(atan2f(g_sVy, g_sVx) / 0.017453292f - ang);
        if (ClassicSend(ctx, va, yaw, keys, false)) g_strafeWhy = "landing (classic, along the velocity)";
    }

    inline void StrafeClassic(TickContext& ctx) {
        UserCmd::Cmd& cmd = ctx.cmd;
        if (g_sEnd < 1.f) { StrafeClassicNeutral(ctx); StrafeSkip(ctx.tick, g_strafeYields); return; }
        Vector3 va{};
        if (!cmd.ViewAngles(va) || !std::isfinite(va.y)) { g_strafeWhy = "no angles"; StrafeSkip(ctx.tick, g_strafeStarved); return; }
        const float kRad = 0.017453292f;
        // the one-segment plan: its wish direction (world yaw)
        UserCmd::YawPlan p;
        float tx = 0.f, ty = 0.f; int side = g_sSide0;
        PlanStrafe(1, 1.f, nullptr, 0, p, tx, ty, side);
        float wish = AntiAim::Normalize(p.yaw[0] + g_sKeyAng);
        bool aa = AntiAim::g_active;
        float ref = aa ? AntiAim::g_sentYaw : ctx.view.y;
        bool free = fabsf(AntiAim::AngDiff(va.y, ref)) < 0.01f || fabsf(AntiAim::AngDiff(va.y, ctx.view.y)) < 0.01f;
        if (AntiAim::g_stop) free = false;   // ejecting: no more sent angles of ours
        // the key change from the last command needs objects: the mouse steps go first
        cmd.StripViewDeltas();
        int kept = 0, avail = 0, moveSteps = 0;
        bool budget = cmd.YawBudget(kept, avail, moveSteps);
        uint64_t prev = cmd.PrevSentKeys() & UserCmd::kMoveKeys;
        auto events = [&](uint64_t keys) { int n = 0; for (uint64_t d = (prev ^ keys); d; d &= d - 1) ++n; return n; };

        uint64_t keys = 0; float yaw = va.y, turn = 0.f;
        bool held = false;
        if (!free || aa) {
            // the key set nearest the wish relative to the reference, the yaw turned by the rest
            float r = free ? ref : va.y;
            float rel = AntiAim::Normalize(wish - r);
            int k = (int)floorf(rel / 45.f + 0.5f);
            turn = AntiAim::Normalize(rel - 45.f * (float)k);
            keys = kClassicKeys[((k % 8) + 8) % 8];
            yaw = free ? AntiAim::Normalize(r + turn) : r;
            if (free && (!budget || events(keys) > avail + moveSteps)) held = true;   // no objects for the key change
        } else {
            held = true;
        }
        if (held) {
            float ang = 0.f;
            keys = ClassicHeldKeys(ctx, ang);
            yaw  = AntiAim::Normalize(wish - ang);
            turn = AntiAim::Normalize(yaw - ref);
        }
        if (!ClassicSend(ctx, va, free ? yaw : va.y, keys, aa)) { g_strafeWhy = "no command"; StrafeSkip(ctx.tick, g_strafeStarved); return; }
        if (!free) yaw = va.y;
        // what the tick does with that (one segment, the whole tick)
        float f = 0.f, l = 0.f, ang = 0.f;
        KeyDir(keys, f, l, ang);
        float sent = AntiAim::Normalize(yaw + ang);
        float accel = g_sAccel * g_sW * g_sFric / 64.f;
        float cap = g_sW < g_sCap ? g_sW : g_sCap;
        float wx = cosf(sent * kRad), wy = sinf(sent * kRad);
        float add = cap - (g_sVx * wx + g_sVy * wy), bvx = g_sVx, bvy = g_sVy;
        if (add > 0.f) { float s = accel < add ? accel : add; bvx += wx * s; bvy += wy * s; }
        g_sSideEnd = side;
        if (g_strafeApplied != ctx.tick) {
            InterlockedIncrement(&g_strafeTicks); InterlockedIncrement(&g_strafeClassicTicks);
            if (free) InterlockedIncrement(&g_strafeClassicTurns);
            if (free && held) InterlockedIncrement(&g_strafeClassicHeld);
        }
        g_strafeClassicTurn = free ? turn : 0.f;
        g_strafeApplied  = ctx.tick;
        g_strafeCapped   = false;
        g_strafeSegs     = 1;
        g_strafeAdded    = 0;
        g_strafePredSpeed = sqrtf(bvx * bvx + bvy * bvy);
        g_strafePredGain  = bvx * bvx + bvy * bvy - (g_sVx * g_sVx + g_sVy * g_sVy);
        g_strafePlanWish  = sent;
        g_strafeWhy = !free ? "air (classic, keys only)" : held ? "air (classic, held key)" : "air (classic, anti-aim keys)";
    }

    // Called LAST from hkCreateMove (after anti-aim, before the CRC refresh), every call.
    //   rageOwns: the ragebot drives the movement this tick (auto-stop, air stop, slow walk)
    //   fric:     the movement services' surface friction (<= 0: unknown)
    //   vmaxFn(float&): the weapon's max speed, false if unknown
    //   attackActs: a shot / hit / throw goes out this tick (features/AttackTick.hpp): the strafer
    //     yields so the tick keeps the real view. Not merely a held button (it used to skip every
    //     tick attack or attack2 was held: an AWP cycling its bolt, M2 for the scope, an empty clip).
    //
    // The command is edited only for a plan that fits: it is saved first (UserCmd::StepSnap)
    // and put back as it was when no plan fits (before, the keys were already forced and the
    // mouse steps stripped then, so the tick went out with the side key held and no angle
    // step: a sideways push; review finding 2).
    template<typename VmaxFn>
    inline void Strafe(TickContext& ctx, bool rageOwns, bool attackActs, float fric, VmaxFn&& vmaxFn) {
        if (ctx.tick < 0) return;
        {   // the base yaw this call's command goes out with (anti-aim ran before us), and the last tick's
            Vector3 va{};
            bool have = ctx.cmd.ViewAngles(va);
            if (ctx.tick != g_sBaseTick) g_sPrevBaseYaw = g_sBaseTick == ctx.tick - 1 ? g_sBaseYaw : NAN;
            if (have) { g_sBaseYaw = va.y; g_sBaseTick = ctx.tick; }
        }
        if (ctx.tick != g_sTick) {
            g_strafeDoneTick = g_sTick;
            g_strafeDone     = g_sTick >= 0 && g_strafeApplied == g_sTick;
            g_strafeWhyDone  = g_strafeWhy;
            g_sTick = ctx.tick;
            g_sPlanTick = -1;
            StrafeDecide(ctx, vmaxFn);
            if (g_sOn && std::isfinite(fric) && fric > 0.01f && fric <= 1.f) g_sFric = fric;
        }
        if (!g_sOn) {
            if (g_sNeutral && !rageOwns && !attackActs) StrafeClassicNeutral(ctx);
            return;
        }
        UserCmd::Cmd& cmd = ctx.cmd;
        if (rageOwns || attackActs) {
            g_strafeWhy = rageOwns ? "rage" : "shot";
            StrafeSkip(ctx.tick, g_strafeYields);
            return;
        }
        if (g_sClassic) { StrafeClassic(ctx); return; }
        bool cut = g_sEnd < 1.f;
        UserCmd::StepSnap snap;
        // a landing tick that cannot fit its cut plan yields as a landing tick always did (the
        // command as the others left it); any other tick is starved
        if (!cmd.SaveSteps(snap)) { g_strafeWhy = cut ? "landing" : "no steps"; StrafeSkip(ctx.tick, cut ? g_strafeYields : g_strafeStarved); return; }
        auto giveUp = [&]() {
            cmd.RestoreSteps(snap);
            InterlockedIncrement(&g_strafeRestores);
            g_strafeWhy = cut ? "landing" : "no steps";
            StrafeSkip(ctx.tick, cut ? g_strafeYields : g_strafeStarved);
        };
        // objects: the key change from the previous command (none when it is the same key)
        // costs a step each, and a landing cut's neutral tail one angle step; the player's key
        // steps are freed by SetMoveKeys (the mouse deltas go first: a mouse step is then a free
        // object for the key change too)
        cmd.StripViewDeltas();
        int kept = 0, avail = 0, moveSteps = 0;
        if (!cmd.YawBudget(kept, avail, moveSteps)) { giveUp(); return; }
        uint64_t prev = cmd.PrevSentKeys() & UserCmd::kMoveKeys;
        uint64_t diff = prev ^ g_sKeys;
        int keyEv = 0, tail = cut ? 1 : 0;
        for (uint64_t d = diff; d; d &= d - 1) ++keyEv;
        int keptAfter = kept - moveSteps + keyEv + tail, freeAfter = avail + moveSteps - keyEv - tail;
        int want = g_cfg.strafe_mode == StrafeDirectional ? 1
                 : (g_cfg.strafe_steps < kStrafeMinSteps ? kStrafeMinSteps : (g_cfg.strafe_steps > kStrafeMaxSteps ? kStrafeMaxSteps : g_cfg.strafe_steps));
        int ends = (int)(g_sEnd * 64.f + 0.5f);                  // distinct 1/64 segment ends there are
        int n = want;
        if (n > freeAfter) n = freeAfter;
        if (n > kStrafeMaxTotal - keptAfter) n = kStrafeMaxTotal - keptAfter;
        if (n > UserCmd::kMaxYawSegs - tail) n = UserCmd::kMaxYawSegs - tail;
        if (n > ends) n = ends;
        if (n < 1) { giveUp(); return; }
        // the most segments the step limits allow without the spare-object limit
        int nNoPool = want;
        if (nNoPool > kStrafeMaxTotal - keptAfter) nNoPool = kStrafeMaxTotal - keptAfter;
        if (nNoPool > UserCmd::kMaxYawSegs) nNoPool = UserCmd::kMaxYawSegs;
        if (nNoPool > ends) nNoPool = ends;
        int nTried = n;

        float f = 0.f, l = 0.f, ang = 0.f;
        KeyDir(g_sKeys, f, l, ang);
        cmd.SetMoveKeys(g_sKeys, f, l);
        float splits[UserCmd::kMaxSteps];
        int ns = cmd.KeptStepTimes(splits, UserCmd::kMaxSteps);
        float ref = g_testYawRef == 1 ? g_sPrevBaseYaw : NAN;

        // the plan: the tick's own when an earlier call made one, else one segment fewer each
        // time it does not fit (a step the estimate missed)
        UserCmd::YawPlan p;
        float vx = 0.f, vy = 0.f;
        int added = -1, side = g_sSide0;
        if (g_sPlanTick == ctx.tick) {
            p = g_sPlan; vx = g_sPlanVx; vy = g_sPlanVy; side = g_sPlanSide; g_planParts = g_sPlanParts;
            added = cmd.ApplyYawPlan(p, kStrafeMaxTotal, ref);
            if (added < 0) {
                InterlockedIncrement(&g_strafeReplans);
                int had = cut ? p.n - 1 : p.n;
                if (n > had - 1) n = had - 1;
            }
        }
        for (; added < 0 && n >= 1; --n) {
            PlanStrafe(n, g_sEnd, splits, ns, p, vx, vy, side);
            if (cut) {   // the neutral tail: the held key along the velocity the plan ends with
                p.when[n] = 1.f;
                p.yaw[n]  = AntiAim::Normalize(atan2f(vy, vx) / 0.017453292f - g_sKeyAng);
                p.n = n + 1;
            }
            added = cmd.ApplyYawPlan(p, kStrafeMaxTotal, ref);
            if (added >= 0) {
                g_sPlanTick = ctx.tick; g_sPlan = p; g_sPlanVx = vx; g_sPlanVy = vy; g_sPlanSide = side; g_sPlanParts = g_planParts;
                break;
            }
        }
        if (added < 0) { giveUp(); return; }
        g_sSideEnd = side;

        int total = 0;
        if (!cmd.GateOk(total)) InterlockedIncrement(&g_strafeGateFails);
        // pool-capped: fewer than the step limits allow, because of the spare objects (freeAfter
        // under it, or a bigger plan did not fit the objects ApplyYawPlan found)
        bool capped = (cut ? p.n - 1 : p.n) < nNoPool && (freeAfter < nNoPool || (cut ? p.n - 1 : p.n) < nTried);
        if (g_strafeApplied != ctx.tick) {
            InterlockedIncrement(&g_strafeTicks);
            if (cut) InterlockedIncrement(&g_strafeCuts);
        }
        g_strafeCapped   = capped;
        g_strafePool     = freeAfter;
        g_strafeWant     = want;
        g_strafeApplied  = ctx.tick;
        int steered = cut ? p.n - 1 : p.n;            // the neutral tail is no strafe segment
        g_strafeSegs     = steered;
        g_strafeParts    = g_planParts;
        g_strafeAdded    = added;
        g_strafeTotal    = total;
        if (total > g_strafeTotalMax) g_strafeTotalMax = total;
        g_strafePredSpeed = sqrtf(vx * vx + vy * vy);
        g_strafePredGain  = vx * vx + vy * vy - (g_sVx * g_sVx + g_sVy * g_sVy);
        g_strafePlanWish  = AntiAim::Normalize(p.yaw[steered - 1] + g_sKeyAng);
        g_strafeWhy = cut ? "air (landing cut)" : (p.n < want ? "air (capped)" : "air");
    }
}
