#pragma once
#include "../input/Input.hpp"
#include <Windows.h>
#include <cstddef>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "EntityList.hpp"
#include "AntiAim.hpp"          // RefreshCrc
#include "../engine/Trace.hpp"

// Bunny hop (ROADMAP R3): edits the jump button in the command being sent.
//
// Runs on the game thread right after the original CreateMove has built the command.
// While the bhop key is held: on the ground the command presses jump, in the air it
// lets go of jump, so every landing is a fresh press. When the landing is predicted
// inside the coming tick, the press goes into that air tick instead (see ApplySeh). Nothing global is written: the
// edit only lives in this one command, so opening the menu, alt-tab or eject need no
// clean-up (the next command is the game's own again).
namespace Movement {

    inline uintptr_t m_fFlags     = 0x3F4;  // C_BaseEntity, uint32 (schema-resolved)
    constexpr uint32_t FL_ONGROUND = 1u << 0;

    constexpr uint64_t IN_JUMP = 1ull << 1;

    // ---- CUserCmd (verified, see hooks/CreateMove.hpp) ----
    constexpr size_t kCmdBase          = 0x10 + offsetof(CSGOUserCmdPB, base);
    constexpr size_t kCmdButtonValue   = 0x60;   // buttons held
    constexpr size_t kCmdButtonChanged = 0x68;   // buttons that changed since the last command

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

    // ---- subtick steps ----
    // Measured in game: the movement code starts each tick with the buttons of the
    // previous command and only changes them at the command's subtick steps. Setting
    // IN_JUMP in the button state alone therefore jumped one tick late every time (the
    // first grounded tick starts with jump up and has no step that presses it). A press
    // step at the start of the tick makes the jump happen on the landing tick itself.
    //
    // The step list is a protobuf RepeatedPtrField: Clear() keeps the message objects
    // (allocated_size) and only resets current_size, so a spare one can be reused
    // without allocating. If there is no spare, only the button state is set (the jump
    // then comes one tick later). The game rebuilds the list on every call, so the step
    // is added again each time.
    inline bool AddJumpStep(CBaseUserCmdPB* base) {
        auto& f = base->subtick_moves;
        auto* rep = f.rep;
        int n = f.current_size;
        if (n < 0 || n > 64) return false;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* st = rep ? rep->elements[i] : nullptr;
            if (st && st->button == IN_JUMP && st->pressed) return true;   // the game's own press
        }
        if (!rep || n >= rep->allocated_size || n >= f.total_size) return false;
        CSubtickMoveStep* st = rep->elements[n];
        if (!st) return false;
        st->has_bits = CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED | CSUBTICKMOVESTEP_BITS_WHEN;
        st->button  = IN_JUMP;
        st->pressed = true;
        st->when    = 0.f;
        st->analog_forward_delta = st->analog_left_delta = 0.f;
        st->pitch_delta = st->yaw_delta = 0.f;
        // steps are in time order: move it to the front
        for (int i = n; i > 0; --i) rep->elements[i] = rep->elements[i - 1];
        rep->elements[0] = st;
        f.current_size = n + 1;
        return true;
    }

    // A jump step (press or release) at `when` (fraction of the tick), kept in time order.
    inline bool AddStep(CBaseUserCmdPB* base, bool pressed, float when) {
        auto& f = base->subtick_moves;
        auto* rep = f.rep;
        int n = f.current_size;
        if (!rep || n < 0 || n > 64 || n >= rep->allocated_size || n >= f.total_size) return false;
        CSubtickMoveStep* st = rep->elements[n];
        if (!st) return false;
        st->has_bits = CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED | CSUBTICKMOVESTEP_BITS_WHEN;
        st->button  = IN_JUMP;
        st->pressed = pressed;
        st->when    = when;
        st->analog_forward_delta = st->analog_left_delta = 0.f;
        st->pitch_delta = st->yaw_delta = 0.f;
        int pos = n;
        while (pos > 0 && rep->elements[pos - 1] && rep->elements[pos - 1]->when > when) {
            rep->elements[pos] = rep->elements[pos - 1];
            --pos;
        }
        rep->elements[pos] = st;
        f.current_size = n + 1;
        return true;
    }

    // In the air: drop jump steps the game added. A press while airborne is used up in
    // the air and, with the key held, the landing would never see a fresh press
    // (measured: pressing in the last air tick stopped the bhop for good).
    inline void RemoveJumpSteps(CBaseUserCmdPB* base) {
        auto& f = base->subtick_moves;
        auto* rep = f.rep;
        int n = f.current_size;
        if (!rep || n <= 0 || n > 64) return;
        CSubtickMoveStep* removed[64]; int nr = 0, w = 0;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* st = rep->elements[i];
            if (st && st->button == IN_JUMP) removed[nr++] = st;
            else rep->elements[w++] = st;
        }
        if (!nr) return;
        // keep the removed objects allocated behind the live ones, so nothing leaks
        for (int i = 0; i < nr; ++i) rep->elements[w + i] = removed[i];
        f.current_size = w;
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

    // True if the game's own command has a jump press step (a fresh key press this tick).
    inline bool HasJumpPress(CBaseUserCmdPB* base) {
        auto& f = base->subtick_moves;
        int n = f.current_size;
        if (!f.rep || n <= 0 || n > 64) return false;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* st = f.rep->elements[i];
            if (st && st->button == IN_JUMP && st->pressed) return true;
        }
        return false;
    }

    // Writes the jump decision into the finished command. Returns true if it edited it,
    // including a fault after the first write (the CRC must be refreshed either way).
    inline bool ApplySeh(void* cmd, uintptr_t pawn) {
        volatile bool touched = false;
        __try {
            uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(c + kCmdBase);
            if (!base) return false;
            if (base->client_tick != g_tick) {
                // First tick after bhop was idle (menu just closed, window refocused) with the
                // key already held: the last command was the game's own and held jump, so a
                // press step is no new press. Measured before this: closing the menu with
                // space held left the player standing (a press step every tick, no jump)
                // until the key was let go. A release + press step at the same time did not
                // help reliably either (one of three tries stayed on the ground), so jump is
                // let go for this one tick and pressed on the next (measured: 4 of 4 menu
                // closes jumped 2 ticks later).
                bool heldBefore = g_tick < 0 &&
                    (*reinterpret_cast<uint64_t*>(c + kCmdButtonValue) & IN_JUMP) && !HasJumpPress(base);
                g_tick = base->client_tick;
                if (heldBefore) {
                    g_mode = Release;
                    g_airPressed = false;
                } else if (OnGround(pawn)) {
                    g_mode = g_airPressed ? Repress : PressGround;
                    g_airPressed = false;
                } else {
                    float f = PredictLandFrac(pawn);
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
            // The protobuf copy (buttons_pb) is still empty at this point: the game fills
            // it from these two fields when it serialises the command.
            auto* value   = reinterpret_cast<uint64_t*>(c + kCmdButtonValue);
            auto* changed = reinterpret_cast<uint64_t*>(c + kCmdButtonChanged);
            touched = true;
            if (g_press) {
                *value   |= IN_JUMP;
                *changed |= IN_JUMP;
            } else {
                *value   &= ~IN_JUMP;
                *changed &= ~IN_JUMP;
            }
            switch (g_mode) {
                case PressGround: AddJumpStep(base); break;
                case PressAir:    RemoveJumpSteps(base); AddStep(base, true, g_when); break;
                case Repress:     RemoveJumpSteps(base); AddStep(base, false, 0.f); AddStep(base, true, 0.f); break;
                default:          RemoveJumpSteps(base); break;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return touched;
        }
        return true;
    }

    // Called from hkCreateMove after the original, before aimbot / anti-aim (they refresh
    // the CRC again if they edit the command too).
    inline void OnCreateMove(void* input, void* cmd, bool active) {
        if (!g_cfg.bhop_enabled || !active || !input || !cmd || !(Input::Down(g_cfg.bhop_key) || g_testHold)) {
            g_tick = -1; g_press = false; g_airPressed = false;   // the game's own command goes out untouched
            return;
        }
        uintptr_t pawn = GetLocalPawn(Offsets::ClientBase());
        if (!pawn || !IsAlive(pawn)) return;

        if (ApplySeh(cmd, pawn)) AntiAim::RefreshCrc(input, cmd);
    }
}
