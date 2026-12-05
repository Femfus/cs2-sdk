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
    inline bool g_press = false;   // this tick's command presses jump (debug)
    inline int  g_jumps = 0;       // presses issued (debug)
    inline bool g_testHold = false; // tests: act as if the bhop key were held (tests/Scenarios.hpp "bhop")

    inline uintptr_t m_vecAbsVelocity = 0x3F8;  // C_BaseEntity, Vector (schema-resolved)

    // Trace mask for the landing prediction: the camera mask plus bit 4 (player clip in
    // the usual CS2 contents layout; not read from the movement code). With the plain
    // camera mask, two landings near the steps in Inferno's middle street came about a
    // third of a tick earlier than predicted; with this mask no such miss was seen.
    constexpr uint64_t kMaskMove = Trace::kMaskCamera | 0x10;

    // Landing inside the coming tick: the fraction of the tick at which the player's hull,
    // moved along this tick's velocity, hits something, or -1. Gravity is applied half
    // before and half after the move, so within one tick the path is a straight line with
    // vertical speed vz - g*dt/2. The sweep follows the horizontal motion too: a trace
    // straight down missed landings on rising ground by up to a third of a tick.
    // Measured: the game's landing time (quantized to 1/64 tick) came out about 0.1 tick
    // before the predicted one.
    inline float PredictLandFrac(uintptr_t pawn) {
        if (!Trace::Ok()) return -1.f;
        Vector3 o = GetAbsOrigin(pawn);
        Vector3 v = Read<Vector3>(pawn + m_vecAbsVelocity);
        const float dt = 1.f / 64.f, g = 800.f, half = 15.9f;
        float vmid = v.z - g * dt * 0.5f;
        if (vmid >= 0.f) return -1.f;
        // cube centred half a hull above the feet (its bottom just above the origin)
        Vector3 a{ o.x, o.y, o.z + half + 0.1f };
        Vector3 b{ a.x + v.x * dt, a.y + v.y * dt, a.z + vmid * dt };
        float f = Trace::Fraction(pawn, a, b, kMaskMove, 4, half);
        return f < 1.f ? f : -1.f;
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
    // friction. So when PredictLandFrac says the landing is inside this tick (before 0.9
    // of it), the press goes into this air tick at f - 0.1 (the measured bias of the
    // prediction), and the grounded-tick press is skipped. If the pawn is still on the
    // ground on the next tick (no jump at L, e.g. too slow), the key is released and
    // pressed again at the start of that tick, which jumps at L + 1 tick as before.
    // Measured with strafing above 245 u/s: 11 of 11 mid-tick landings jumped at L
    // with no grounded tick and kept 99.6% of their speed (66.6% before).
    enum Mode : int { Release = 0, PressGround, PressAir, Repress };
    inline int   g_tick = -1;
    inline int   g_mode = Release;
    inline float g_when = 0.f;
    inline bool  g_airPressed = false;   // last tick pressed in the air for a predicted landing
    inline int   g_groundPresses = 0;    // grounded ticks in a row that pressed jump

    // Writes the jump decision into the finished command.
    inline void Apply(TickContext& ctx) {
        UserCmd::Cmd& cmd = ctx.cmd;
        if (ctx.tick < 0) return;   // no readable command
        if (ctx.tick != g_tick) {
            // First tick after bhop was idle (menu just closed, window refocused) with the
            // key already held: the last command was the game's own and held jump, so a
            // press step is no new press. Measured before this: closing the menu with
            // space held left the player standing (a press step every tick, no jump)
            // until the key was let go. A release + press step at the same time did not
            // help reliably either (one of three tries stayed on the ground), so jump is
            // let go for this one tick and pressed on the next (measured: 4 of 4 menu
            // closes jumped 2 ticks later).
            bool heldBefore = g_tick < 0 && (cmd.Buttons() & IN_JUMP) && !cmd.HasStep(IN_JUMP, true);
            g_tick = ctx.tick;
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
                    g_mode = g_airPressed ? Repress : PressGround;
                    ++g_groundPresses;
                }
                g_airPressed = false;
            } else {
                g_groundPresses = 0;
                float f = PredictLandFrac(ctx.pawn);
                if (f >= 0.f && f < 0.9f) {
                    g_mode = PressAir;
                    g_when = f - 0.1f < 0.f ? 0.f : (f - 0.1f > 0.99f ? 0.99f : f - 0.1f);
                    g_airPressed = true;
                } else {
                    g_mode = Release;
                    g_airPressed = false;
                }
            }
            bool press = g_mode != Release;
            if (press && !g_press) ++g_jumps;
            g_press = press;
        }
        // The button state: held + changed on a press tick, neither otherwise.
        cmd.SetButtonBits(IN_JUMP, g_press, g_press);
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
            case PressGround:   // the game's own press counts; else one at the very front (when = 0)
                cmd.AddStep(IN_JUMP, true, 0.f, UserCmd::StepDedupe | UserCmd::StepFront);
                break;
            case PressAir:
                cmd.RemoveSteps(IN_JUMP);
                cmd.AddStep(IN_JUMP, true, g_when);
                break;
            case Repress:
                cmd.RemoveSteps(IN_JUMP);
                cmd.AddStep(IN_JUMP, false, 0.f);
                cmd.AddStep(IN_JUMP, true, 0.f);
                break;
            default:
                cmd.RemoveSteps(IN_JUMP);
                break;
        }
    }

    // Called from hkCreateMove after the original, before aimbot / anti-aim (the CRC is
    // refreshed once at the end of hkCreateMove).
    inline void OnCreateMove(TickContext& ctx) {
        if (!g_cfg.bhop_enabled || !ctx.active || !ctx.cmd.Ok() || !(Input::Down(g_cfg.bhop_key) || g_testHold)) {
            g_tick = -1; g_press = false; g_airPressed = false; g_groundPresses = 0;   // the game's own command goes out untouched
            return;
        }
        if (!ctx.pawn || !ctx.alive) {
            g_tick = -1; g_press = false; g_airPressed = false; g_groundPresses = 0;   // nothing carries over to the respawn
            return;
        }
        Apply(ctx);
    }
}
