#pragma once
#include "../input/Input.hpp"
#include <Windows.h>
#include <cstddef>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "EntityList.hpp"
#include "AntiAim.hpp"          // RefreshCrc

// Bunny hop (ROADMAP R3): edits the jump button in the command being sent.
//
// Runs on the game thread right after the original CreateMove has built the command.
// While the bhop key is held: on the ground the command presses jump, in the air it
// lets go of jump, so every landing is a fresh press. Nothing global is written: the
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
    inline int g_tick = -1;

    // Writes the jump decision into the finished command. Returns true if it edited it.
    inline bool ApplySeh(void* cmd, uintptr_t pawn) {
        __try {
            uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(c + kCmdBase);
            if (!base) return false;
            if (base->client_tick != g_tick) {
                g_tick = base->client_tick;
                bool press = OnGround(pawn);
                if (press && !g_press) ++g_jumps;
                g_press = press;
            }
            // The protobuf copy (buttons_pb) is still empty at this point: the game fills
            // it from these two fields when it serialises the command.
            auto* value   = reinterpret_cast<uint64_t*>(c + kCmdButtonValue);
            auto* changed = reinterpret_cast<uint64_t*>(c + kCmdButtonChanged);
            if (g_press) {
                *value   |= IN_JUMP;
                *changed |= IN_JUMP;
                AddJumpStep(base);
            } else {
                *value   &= ~IN_JUMP;
                *changed &= ~IN_JUMP;
                RemoveJumpSteps(base);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
        return true;
    }

    // Called from hkCreateMove after the original, before aimbot / anti-aim (they refresh
    // the CRC again if they edit the command too).
    inline void OnCreateMove(void* input, void* cmd) {
        if (!g_cfg.bhop_enabled || !g_active || !input || !cmd || !Input::Down(g_cfg.bhop_key)) {
            g_tick = -1; g_press = false;   // the game's own command goes out untouched
            return;
        }
        uintptr_t pawn = GetLocalPawn(Offsets::ClientBase());
        if (!pawn || !IsAlive(pawn)) return;

        if (ApplySeh(cmd, pawn)) AntiAim::RefreshCrc(input, cmd);
    }
}
