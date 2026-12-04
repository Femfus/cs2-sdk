#pragma once
#include <Windows.h>
#include <cmath>
#include <cstddef>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "EntityList.hpp"

// Base anti-aim. Runs on the game thread AFTER the original CreateMove has built the
// command, rewrites the angles that get sent, fixes movement so WASD still follows the
// camera, then refreshes the move CRC.
//
// Only for -insecure / HvH servers. Valve servers clamp and validate sent angles.
//
// Movement fix note: forward/left are rotated as analog values and the movement keys are
// re-sent as the nearest of 8 directions (RemapKeys). Measured with W held for 0.7 s:
// Backward, Jitter 40 and 180 and Spin 45 walk 157-169 units straight ahead with
// sv_quantize_movement_input 1, like anti-aim off. With 0, Spin is still about 10 deg off
// (the analog value seems to carry over from the previous command's frame); jitter is fine.
namespace AntiAim {

    // ---- button bits (InputBitMask_t) ----
    constexpr uint64_t IN_ATTACK  = 1ull << 0;
    constexpr uint64_t IN_JUMP    = 1ull << 1;
    constexpr uint64_t IN_USE     = 1ull << 5;
    constexpr uint64_t IN_ATTACK2 = 1ull << 11;

    // ---- schema ----
    inline uintptr_t m_MoveType = 0x525;          // C_BaseEntity, MoveType_t (uint8), schema-resolved
    constexpr uint8_t   MOVETYPE_NOCLIP = 7, MOVETYPE_OBSERVER = 8, MOVETYPE_LADDER = 9;

    // ---- CUserCmd (verified, see hooks/CreateMove.hpp) ----
    constexpr size_t kCmdBase        = 0x10 + offsetof(CSGOUserCmdPB, base);
    constexpr size_t kCmdButtonValue = 0x60;

    enum Pitch : int { PitchNone = 0, PitchDown, PitchUp, PitchZero, PitchCount };
    enum Yaw   : int { YawNone = 0, YawBackward, YawJitter, YawSpin, YawCount };
    inline const char* kPitchNames = "Off\0Down\0Up\0Zero\0";
    inline const char* kYawNames   = "Off\0Backward\0Jitter\0Spin\0";

    inline bool  g_active      = false;   // AA applied on the last tick
    inline float g_sentYaw     = 0.f;     // for debug / third-person model angles later
    inline float g_sentPitch   = 0.f;

    // ---- keeping the camera on the real angles ----
    // CreateMove runs once per tick on a new command and again on every frame inside the
    // tick on that same command. When the game moves on to the next command it copies
    // the finished command's view angles into the camera (dwViewAngles) and starts the
    // new command from them; the first call of the new tick (measured: the original does
    // not refresh the angles on that call) then hands us a command that still holds the
    // fake angles of the last one.
    //
    // Before the fix only the camera was put back. With several calls per tick the later
    // calls rebuilt the command from the camera, so the stale angles were never sent. But
    // a tick with a single call (a hitch: bot_place, map load, low fps) sent "real = last
    // fake": the fake of the fake was finished and copied back, and the restore then put
    // the camera on the old fake (pitch 89, yaw turned around), where it stayed.
    //
    // Whoever sends fake angles (anti-aim, silent aim) records them with SaveFake. At the
    // first call on a new command, RestoreView puts the camera back on the real angles if
    // it took the fake ones, and FixStaleCmd (after the original) puts the real angles
    // into the command if it was started from the fake ones, so every feature (and a
    // command nobody edits, e.g. menu open or shooting) starts from the real view.
    inline bool  g_fakeSent = false, g_savedThisCall = false, g_checkStale = false;
    inline void* g_fakeCmd = nullptr;      // command the last fake angles went into
    inline void* g_curCmd  = nullptr;      // command of the current call
    inline float g_realX = 0.f, g_realY = 0.f, g_fakeX = 0.f, g_fakeY = 0.f;
    inline float g_staleX = 0.f, g_staleY = 0.f;
    inline volatile bool g_stop = false;   // set by eject: send real angles from now on
    inline volatile LONG g_restores = 0;   // debug: times the camera had to be put back
    inline volatile LONG g_staleFixes = 0; // debug: commands started from fake angles

    inline void SaveFake(float realX, float realY, float fakeX, float fakeY) {
        if (!g_savedThisCall) { g_realX = realX; g_realY = realY; g_savedThisCall = true; }
        g_fakeX = fakeX; g_fakeY = fakeY;    // the last writer's angles are what gets sent
        g_fakeSent = true;
        g_fakeCmd  = g_curCmd;
    }

    // Copies are exact (measured), so a small tolerance is enough; both components must
    // match so a camera the game or the user moved (setang, teleport, spawn) is left alone.
    inline bool SameAngles(float x0, float y0, float x1, float y1) {
        auto diff = [](float a, float b) { float d = fmodf(a - b + 540.f, 360.f) - 180.f; return fabsf(d); };
        return diff(x0, x1) < 0.01f && diff(y0, y1) < 0.01f;
    }

    // Start of hkCreateMove, before the original.
    inline void RestoreView(uintptr_t client_base, void* cmd) {
        g_savedThisCall = false;
        g_checkStale    = false;
        g_curCmd        = cmd;
        if (!g_fakeSent || !client_base) return;
        if (cmd == g_fakeCmd) return;        // same command: not finished, nothing copied yet
        g_fakeSent = false;
        g_checkStale = true; g_staleX = g_fakeX; g_staleY = g_fakeY;
        uintptr_t va = client_base + offsets::client::dwViewAngles;
        Vector3 v = Read<Vector3>(va);
        if (SameAngles(v.x, v.y, g_fakeX, g_fakeY)) {
            v.x = g_realX; v.y = g_realY;
            Write<Vector3>(va, v);
            InterlockedIncrement(&g_restores);
        }
    }

    // Returns true if it changed the command (the caller refreshes the CRC). `touched` is
    // set before the first write, so a fault halfway still gets the CRC refreshed.
    inline bool FixStaleSeh(void* cmd, const Vector3& view, volatile bool& touched) {
        __try {
            auto* pb   = reinterpret_cast<CSGOUserCmdPB*>(reinterpret_cast<uintptr_t>(cmd) + 0x10);
            auto* base = pb->base;
            if (!base || !base->viewangles) return false;
            if (!SameAngles(base->viewangles->x, base->viewangles->y, g_staleX, g_staleY)) return false;
            if (SameAngles(view.x, view.y, g_staleX, g_staleY)) return false;   // camera says so too
            touched = true;
            base->viewangles->x = view.x;
            base->viewangles->y = view.y;
            int n = pb->input_history.current_size;
            auto* rep = pb->input_history.rep;
            if (rep && n > 0 && n <= 64) {
                for (int i = 0; i < n; ++i) {
                    CSGOInputHistoryEntryPB* e = rep->elements[i];
                    if (!e || !e->view_angles) continue;
                    if (!SameAngles(e->view_angles->x, e->view_angles->y, g_staleX, g_staleY)) continue;
                    e->view_angles->x = view.x;
                    e->view_angles->y = view.y;
                }
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    inline float Normalize(float a) {
        if (!std::isfinite(a)) return 0.f;
        a = fmodf(a + 180.f, 360.f);
        if (a < 0.f) a += 360.f;
        return a - 180.f;
    }

    inline bool LocalCanAA(uintptr_t client_base, uintptr_t pawn) {
        if (!pawn || !IsAlive(pawn)) return false;
        uint8_t mt = Read<uint8_t>(pawn + m_MoveType);
        if (mt == MOVETYPE_NOCLIP || mt == MOVETYPE_OBSERVER || mt == MOVETYPE_LADDER) return false;
        // never while a grenade is out: the throw would go in the fake direction
        if (IsGrenadeDef(GetWeaponDefIndex(GetActiveWeapon(client_base, pawn)))) return false;
        return true;
    }

    // Removes the mouse-look deltas from subtick steps (they would leak the real angles).
    // Button steps (WASD, jump, attack) are kept so the step list stays valid.
    inline void StripViewDeltas(CBaseUserCmdPB* base) {
        int n = base->subtick_moves.current_size;
        auto* rep = base->subtick_moves.rep;
        if (!rep || n <= 0 || n > 64) return;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* s = rep->elements[i];
            if (!s) continue;
            s->has_bits &= ~(CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA);
            s->pitch_delta = 0.f;
            s->yaw_delta   = 0.f;
        }
    }

    // ---- movement keys ----
    constexpr uint64_t IN_FORWARD   = 1ull << 3;
    constexpr uint64_t IN_BACK      = 1ull << 4;
    constexpr uint64_t IN_MOVELEFT  = 1ull << 9;
    constexpr uint64_t IN_MOVERIGHT = 1ull << 10;
    constexpr uint64_t kMoveKeys    = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;
    constexpr size_t   kCmdButtonChanged = 0x68;

    struct Rot { float c, s; };
    inline void Rotate(const Rot& r, float f, float l, float& nf, float& nl) {
        // in the sent frame, the wish direction must point the same way in world space
        nf =  f * r.c + l * r.s;
        nl = -f * r.s + l * r.c;
    }

    // The keys to send for a set of held movement keys: their combined direction, rotated
    // into the sent frame, as one of 8 directions (a key per axis whose component is more
    // than sin 22.5 deg of the length). Mapping the whole set, not key by key, keeps two keys
    // from merging into one (W+A at 45 deg used to become W,W, and a release of A then
    // released W).
    inline uint64_t MapState(const Rot& r, uint64_t keys) {
        float f = ((keys & IN_FORWARD)   ? 1.f : 0.f) - ((keys & IN_BACK)      ? 1.f : 0.f);
        float l = ((keys & IN_MOVELEFT)  ? 1.f : 0.f) - ((keys & IN_MOVERIGHT) ? 1.f : 0.f);
        if (f == 0.f && l == 0.f) return 0;          // nothing held, or opposite keys cancel
        float nf, nl; Rotate(r, f, l, nf, nl);
        float k = 0.38268343f * sqrtf(nf * nf + nl * nl);
        uint64_t out = 0;
        if (nf > k) out |= IN_FORWARD;  else if (nf < -k) out |= IN_BACK;
        if (nl > k) out |= IN_MOVELEFT; else if (nl < -k) out |= IN_MOVERIGHT;
        return out;
    }

    // A step that presses or releases one movement key.
    inline bool IsKeyStep(const CSubtickMoveStep* st) {
        if (!st || !(st->has_bits & CSUBTICKMOVESTEP_BITS_BUTTON)) return false;
        uint64_t b = st->button;
        return b && !(b & ~kMoveKeys) && !(b & (b - 1));
    }

    // The movement keys the server holds at the start of this tick. Measured: the game sets
    // the changed mask (cmd+0x68) to "previous sent buttons ^ these buttons", where the
    // previous buttons are the ones actually sent (after our edits), so they can be read back.
    inline uint64_t PrevSentKeys(uintptr_t c) {
        uint64_t value   = *reinterpret_cast<uint64_t*>(c + kCmdButtonValue);
        uint64_t changed = *reinterpret_cast<uint64_t*>(c + kCmdButtonChanged);
        return (changed ^ value) & kMoveKeys;
    }

    // The keys the player held at the start of this tick: the end state with this
    // tick's key steps undone.
    inline uint64_t RawStartKeys(CBaseUserCmdPB* base, uint64_t rawEnd) {
        uint64_t k = rawEnd;
        auto& f = base->subtick_moves;
        int n = f.current_size;
        if (!f.rep || n <= 0 || n > 64) return k;
        for (int i = n - 1; i >= 0; --i) {
            CSubtickMoveStep* st = f.rep->elements[i];
            if (!IsKeyStep(st)) continue;
            k = st->pressed ? (k & ~st->button) : (k | st->button);
        }
        return k;
    }

    inline void SetKeyStep(CSubtickMoveStep* st, uint64_t key, bool pressed, float when) {
        st->has_bits = CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED | CSUBTICKMOVESTEP_BITS_WHEN;
        st->button   = key;
        st->pressed  = pressed;
        st->when     = when;
        st->analog_forward_delta = st->analog_left_delta = 0.f;
        st->pitch_delta = st->yaw_delta = 0.f;
    }

    // Rewrites the command's movement keys (button state and key steps) for the rotation r.
    //
    // Measured in game: the server starts each tick with the keys of the previous command
    // and only changes them at this command's steps; the button state itself only becomes
    // the start of the next tick. So whenever the mapping changes between two commands
    // (jitter, spin, anti-aim switching on or off) the new keys need steps of their own:
    // before this, jitter with a 180 deg range walked backwards with W held, and spin walked
    // 45 deg off, because every tick ran on the previous tick's keys.
    //
    // The key steps are rebuilt: at when = 0 the keys go from what the previous command left
    // held to the mapped start state, then at each of the player's key steps to the mapped
    // new state. Step objects come from the replaced key steps and the list's spare ones; if
    // they run out the rest is dropped and the next tick's when = 0 steps catch up.
    inline void RemapKeys(void* cmd, CBaseUserCmdPB* base, const Rot& r) {
        uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
        auto* value   = reinterpret_cast<uint64_t*>(c + kCmdButtonValue);
        auto* changed = reinterpret_cast<uint64_t*>(c + kCmdButtonChanged);
        uint64_t rawEnd   = *value & kMoveKeys;
        uint64_t prevSent = PrevSentKeys(c);

        auto& f = base->subtick_moves;
        auto* rep = f.rep;
        int n = f.current_size;
        if (n < 0 || n > 64 || (n > 0 && !rep)) return;
        int alloc = rep ? rep->allocated_size : 0;
        if (alloc > f.total_size) alloc = f.total_size;
        if (alloc > 64) alloc = 64;
        if (alloc < n) alloc = n;

        // (the spare objects only exist up to the most steps a command has had so far, and
        // a jitter flip needs up to four key changes, so every reusable object counts)
        // events: key changes to send, in time order
        struct Ev { uint64_t key; bool pressed; float when; };
        Ev ev[64]; int ne = 0;
        uint64_t cur = prevSent;
        auto emit = [&](uint64_t target, float when) {
            for (uint64_t k : { IN_FORWARD, IN_BACK, IN_MOVELEFT, IN_MOVERIGHT })   // releases first
                if ((cur & k) && !(target & k) && ne < 64) ev[ne++] = { k, false, when };
            for (uint64_t k : { IN_FORWARD, IN_BACK, IN_MOVELEFT, IN_MOVERIGHT })
                if (!(cur & k) && (target & k) && ne < 64) ev[ne++] = { k, true, when };
            cur = target;
        };
        uint64_t state = RawStartKeys(base, rawEnd);
        emit(MapState(r, state), 0.f);

        CSubtickMoveStep* keep[64]; int nk = 0;    // steps kept as they are
        CSubtickMoveStep* pool[64]; int np = 0;    // objects free for the key events
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* st = rep->elements[i];
            if (!st) continue;
            // nothing left but its time (a mouse step after StripViewDeltas): reusable
            if (!(st->has_bits & ~CSUBTICKMOVESTEP_BITS_WHEN)) { pool[np++] = st; continue; }
            if (!IsKeyStep(st)) { keep[nk++] = st; continue; }
            state = st->pressed ? (state | st->button) : (state & ~st->button);
            emit(MapState(r, state), st->when);
            constexpr uint32_t kAnalog = CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA;
            if (st->has_bits & kAnalog) {
                // also carries an analog change: keep that part (rotated by FixMovement), drop the key
                st->has_bits &= ~(CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED);
                st->button = 0; st->pressed = false;
                keep[nk++] = st;
            } else {
                pool[np++] = st;
            }
        }
        for (int i = n; i < alloc && np < 64; ++i)
            if (CSubtickMoveStep* st = rep->elements[i]) pool[np++] = st;

        // apply as many events as there are objects; the keys then end where the steps end
        int use = ne < np ? ne : np;
        uint64_t sent = prevSent;
        for (int i = 0; i < use; ++i)
            sent = ev[i].pressed ? (sent | ev[i].key) : (sent & ~ev[i].key);

        if (rep) {
            // merge kept steps and events by time; unused objects go behind the live ones
            CSubtickMoveStep* out[64]; int no = 0, ik = 0, ie = 0;
            while ((ik < nk || ie < use) && no < 64) {
                if (ie < use && (ik >= nk || ev[ie].when <= keep[ik]->when)) {
                    CSubtickMoveStep* st = pool[ie];
                    SetKeyStep(st, ev[ie].key, ev[ie].pressed, ev[ie].when);
                    out[no++] = st; ++ie;
                } else {
                    out[no++] = keep[ik++];
                }
            }
            int live = no;
            for (int i = use; i < np && no < 64; ++i) out[no++] = pool[i];
            for (int i = 0; i < no; ++i) rep->elements[i] = out[i];
            f.current_size = live;
        }

        *value   = (*value   & ~kMoveKeys) | sent;
        *changed = (*changed & ~kMoveKeys) | (prevSent ^ sent);
        if (CInButtonStatePB* pb = base->buttons_pb) {   // protobuf copy, if already filled
            if (pb->buttonstate1 & kMoveKeys) pb->buttonstate1 = (pb->buttonstate1 & ~kMoveKeys) | sent;
            if (pb->buttonstate2 & kMoveKeys) pb->buttonstate2 = (pb->buttonstate2 & ~kMoveKeys) | (prevSent ^ sent);
        }
    }

    // Makes the sent command move the player relative to the real view yaw.
    //
    // CS2 also sends the movement keys (button state + per-key subtick steps) and the steps'
    // analog deltas; they are rotated the same way so the command never says "W" while the
    // analog value says "back". (The player standing still with yaw Backward was a
    // different bug: fake angles leaking into the camera, see RestoreView.)
    inline void FixMovement(void* cmd, CBaseUserCmdPB* base, float realYaw, float sentYaw) {
        float delta = (sentYaw - realYaw) * (3.14159265f / 180.f);
        Rot r{ cosf(delta), sinf(delta) };

        float nf, nl; Rotate(r, base->forwardmove, base->leftmove, nf, nl);
        base->forwardmove = (nf > 1.f) ? 1.f : (nf < -1.f ? -1.f : nf);
        base->leftmove    = (nl > 1.f) ? 1.f : (nl < -1.f ? -1.f : nl);
        base->has_bits |= CBASEUSERCMDPB_BITS_FORWARDMOVE | CBASEUSERCMDPB_BITS_LEFTMOVE;

        RemapKeys(cmd, base, r);

        // analog deltas of the remaining steps
        int n = base->subtick_moves.current_size;
        auto* rep = base->subtick_moves.rep;
        if (!rep || n <= 0 || n > 64) return;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* st = rep->elements[i];
            if (!st) continue;
            if (st->has_bits & (CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA)) {
                float df, dl; Rotate(r, st->analog_forward_delta, st->analog_left_delta, df, dl);
                st->analog_forward_delta = df;
                st->analog_left_delta    = dl;
                st->has_bits |= CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA;
            }
        }
    }

    // Refresh the move CRC: CCSGOInput vtable[6](input, cmd), which re-serialises the
    // base command (verified: it reads cmd+0x40 -> base -> viewangles).
    inline void RefreshCrc(void* input, void* cmd) {
        __try {
            void** vt = *reinterpret_cast<void***>(input);
            using fn_t = void(__fastcall*)(void*, void*);
            reinterpret_cast<fn_t>(vt[6])(input, cmd);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // For a command nobody rotated (anti-aim off or skipped this tick, menu open, eject):
    // if the previous command was rotated, the server still holds its keys, so steps at
    // when = 0 put the player's own keys back. Without this the first tick after anti-aim
    // (or a shot with it on) ran on the rotated keys. A no-op when nothing was rotated.
    inline bool SyncKeysSeh(void* cmd) {
        __try {
            uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(c + kCmdBase);
            if (!base) return false;
            uint64_t raw = *reinterpret_cast<uint64_t*>(c + kCmdButtonValue) & kMoveKeys;
            if (PrevSentKeys(c) == RawStartKeys(base, raw)) return false;
            RemapKeys(cmd, base, Rot{ 1.f, 0.f });
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return true;   // may have edited part of it: refresh the CRC anyway
        }
    }

    // hkCreateMove, right after the original: the first call on a new command may have
    // been handed the previous command's fake angles (see RestoreView).
    inline void FixStaleCmd(uintptr_t client_base, void* input, void* cmd) {
        if (!g_checkStale || !client_base || !cmd || cmd != g_curCmd) return;
        g_checkStale = false;
        Vector3 view = Read<Vector3>(client_base + offsets::client::dwViewAngles);
        volatile bool touched = false;
        bool fixed = FixStaleSeh(cmd, view, touched);
        if (fixed || touched) RefreshCrc(input, cmd);
        if (fixed) InterlockedIncrement(&g_staleFixes);
    }

    inline bool ApplySeh(void* input, void* cmd, float pitchOut, float yawOut) {
        volatile bool touched = false;   // set before the first write: a fault halfway still refreshes the CRC
        __try {
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(reinterpret_cast<uintptr_t>(cmd) + kCmdBase);
            if (!base || !base->viewangles) return false;
            touched = true;

            float realYaw   = base->viewangles->y;
            float realPitch = base->viewangles->x;
            float yaw       = Normalize(realYaw + yawOut);

            if (std::isfinite(pitchOut)) base->viewangles->x = pitchOut; // NaN = keep real pitch
            base->viewangles->y = yaw;
            base->viewangles->has_bits |= 0x3;                 // x, y present
            base->has_bits |= CBASEUSERCMDPB_BITS_VIEWANGLES;

            StripViewDeltas(base);
            FixMovement(cmd, base, realYaw, yaw);

            g_sentPitch = base->viewangles->x;
            g_sentYaw   = yaw;
            SaveFake(realPitch, realYaw, g_sentPitch, g_sentYaw);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            if (touched) RefreshCrc(input, cmd);
            return false;
        }
        RefreshCrc(input, cmd);
        return true;
    }

    // True if the command presses any of `mask`: held at the end of the tick, or pressed by a
    // subtick step. A click pressed and released inside one tick (short tap at high fps)
    // is only in the steps; the server still fires it, so it counts as a shot tick.
    inline bool PressesSeh(void* cmd, uint64_t mask) {
        __try {
            uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
            if (*reinterpret_cast<uint64_t*>(c + kCmdButtonValue) & mask) return true;
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(c + kCmdBase);
            if (!base) return false;
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (!f.rep || n <= 0 || n > 64) return false;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = f.rep->elements[i];
                if (st && st->pressed && (st->button & mask)) return true;
            }
            return false;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return true;   // unknown: treat as a shot (anti-aim then leaves the command alone)
        }
    }

    // The command's tick number, or -1 if it can't be read.
    inline int CmdTickSeh(void* cmd) {
        __try {
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(reinterpret_cast<uintptr_t>(cmd) + kCmdBase);
            return base ? base->client_tick : -1;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return -1;
        }
    }

    inline void SyncKeys(void* input, void* cmd) {
        if (input && cmd && SyncKeysSeh(cmd)) RefreshCrc(input, cmd);
    }

    // Called from hkCreateMove after the original.
    inline void Run(void* input, void* cmd) {
        g_active = false;
        if (!g_cfg.aa_enabled || g_stop || !input || !cmd) return;
        if (g_cfg.aa_pitch == PitchNone && g_cfg.aa_yaw == YawNone) return;

        uintptr_t client_base = Offsets::ClientBase();
        uintptr_t pawn = GetLocalPawn(client_base);
        if (!LocalCanAA(client_base, pawn)) return;

        // never while shooting or using: those must go where you actually look
        if (PressesSeh(cmd, IN_ATTACK | IN_ATTACK2 | IN_USE)) return;

        // ---- pitch ----
        float pitch = NAN;
        switch (g_cfg.aa_pitch) {
            case PitchDown: pitch =  89.f; break;
            case PitchUp:   pitch = -89.f; break;
            case PitchZero: pitch =   0.f; break;
            default: break;
        }

        // ---- yaw (offset from the real view yaw) ----
        // Jitter and spin step once per tick. Run is called on every CreateMove call, and
        // there are several per tick (one per frame); stepping per call made the spin
        // speed scale with the frame rate (measured: 100 deg/tick at 400 fps, 40 at 64
        // fps, set to 20) and froze jitter on one side when a tick had an even number of
        // calls (64 fps: +20 on every tick).
        static bool  s_flip = false;
        static float s_spin = 0.f;
        static int   s_tick = -1;
        int  tick    = CmdTickSeh(cmd);
        bool newTick = tick != s_tick;
        s_tick = tick;
        float yawOff = 0.f;
        switch (g_cfg.aa_yaw) {
            case YawBackward:
                yawOff = 180.f + g_cfg.aa_yaw_offset;
                break;
            case YawJitter:
                if (newTick) s_flip = !s_flip;
                yawOff = 180.f + g_cfg.aa_yaw_offset + (s_flip ? g_cfg.aa_jitter : -g_cfg.aa_jitter) * 0.5f;
                break;
            case YawSpin:
                if (newTick) s_spin = Normalize(s_spin + g_cfg.aa_spin_speed);
                yawOff = s_spin;
                break;
            default:
                yawOff = 0.f;
                break;
        }

        g_active = ApplySeh(input, cmd, pitch, yawOff);
    }
}
