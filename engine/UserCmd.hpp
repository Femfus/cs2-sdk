#pragma once
#include <Windows.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "../interfaces/CUserCMD.hpp"
#include "../math/Vector.hpp"
#include "StepAlloc.hpp"

// One user command, for one CreateMove call (ROADMAP O3). Every feature that edits the
// command (bhop, ragebot, aimbot, anti-aim, the tests, later Lua) goes through this
// instead of poking the CUserCmd itself.
//
// CCSGOInput::CreateMove (client.dll, verified on the 2026-11 build):
//   void* CreateMove(CCSGOInput* input, int slot, CUserCmd* cmd)
// CUserCmd layout (checked against the binary's own field accesses):
//   +0x10 CSGOUserCmdPB  (has_bits @+0x20, input_history @+0x28, base @+0x40)
//   +0x58 CInButtonState (value @+0x60, changed @+0x68, scroll @+0x70)
//
// Rules:
//   - Every access is SEH-guarded (a Cmd method is one __try frame; the Raw helpers have
//     none and are only called from inside one). No C++ objects with destructors in them.
//   - The move CRC is refreshed ONCE, by Finish() at the end of hkCreateMove, if anything
//     edited the command. `dirty` is set before the first write of an edit, so a fault
//     halfway through still gets the CRC refreshed (the old per-feature `touched` flag).
//   - The protobuf copy of the buttons (base->buttons_pb) is still empty after the
//     original CreateMove: the game fills it from value / changed when it serialises
//     the command (RefreshCrc does that too). Edits go to value / changed.
namespace UserCmd {

    // ---- button bits (InputBitMask_t) ----
    constexpr uint64_t IN_ATTACK    = 1ull << 0;
    constexpr uint64_t IN_JUMP      = 1ull << 1;
    constexpr uint64_t IN_FORWARD   = 1ull << 3;
    constexpr uint64_t IN_BACK      = 1ull << 4;
    constexpr uint64_t IN_USE       = 1ull << 5;
    constexpr uint64_t IN_MOVELEFT  = 1ull << 9;
    constexpr uint64_t IN_MOVERIGHT = 1ull << 10;
    constexpr uint64_t IN_ATTACK2   = 1ull << 11;
    constexpr uint64_t IN_SPEED     = 1ull << 16;   // walk (shift)
    constexpr uint64_t kMoveKeys    = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;

    // ---- layout ----
    constexpr size_t kCsgoCmd       = 0x10;
    constexpr size_t kButtonValue   = 0x60;   // buttons held at the end of the tick
    constexpr size_t kButtonChanged = 0x68;   // buttons that changed since the last command
    constexpr int    kMaxSteps      = 64;     // sanity bound for the repeated fields
    static_assert(offsetof(CSGOUserCmdPB, has_bits) == 0x10, "CSGOUserCmdPB layout changed");
    static_assert(offsetof(CSGOUserCmdPB, base) == 0x30, "CSGOUserCmdPB layout changed");
    static_assert(offsetof(CSGOUserCmdPB, attack1_start_history_index) == 0x3C, "CSGOUserCmdPB layout changed");
    static_assert(offsetof(CBaseUserCmdPB, buttons_pb) == 0x38, "CBaseUserCmdPB layout changed");
    static_assert(offsetof(CBaseUserCmdPB, viewangles) == 0x40, "CBaseUserCmdPB layout changed");

    // AddStep flags
    enum StepFlags : int {
        StepPlain   = 0,
        StepDedupe  = 1,   // a step with the same button and direction is there already: done
        StepFront   = 2,   // insert at the front instead of after the steps with when <= `when`
        StepOntoFree = 4,  // no spare object: put the button onto a step that has none (see AddStep)
        StepRetime  = 8,   // with StepOntoFree: that step moves to `when` (kept in time order)
    };

    // Both components within 0.01 deg. Copies are exact (measured), so a small tolerance
    // is enough.
    inline bool SameAngles(float x0, float y0, float x1, float y1) {
        auto diff = [](float a, float b) { float d = fmodf(a - b + 540.f, 360.f) - 180.f; return fabsf(d); };
        return diff(x0, x1) < 0.01f && diff(y0, y1) < 0.01f;
    }

    // Movement yaw per subtick segment (Raw::ApplyYawPlan): segment k ends at when[k]
    // (multiples of 1/64, increasing, the last 1.0) and moves with yaw[k] (absolute, deg).
    constexpr int kMaxYawSegs = 16;
    struct YawPlan {
        int   n = 0;
        float when[kMaxYawSegs] = {};
        float yaw[kMaxYawSegs]  = {};
    };

    // Everything the auto-strafe edits in a command (Cmd::SaveSteps / RestoreSteps): the step
    // list (the objects' order up to the allocated ones and each one's fields), the button
    // state, forward / left and their has_bits, the protobuf button copy. Plain data.
    struct StepSnap {
        struct Fields { uint32_t has_bits; uint64_t button; bool pressed; float when, af, al, pd, yd; };
        bool ok = false;
        int n = 0, alloc = 0;
        CSubtickMoveStep* el[kMaxSteps] = {};
        Fields f[kMaxSteps] = {};
        uint64_t value = 0, changed = 0, pb1 = 0, pb2 = 0;
        bool pb = false;
        float forward = 0.f, left = 0.f;
        uint32_t baseBits = 0;
        int64_t heldKeys = -1;
    };

    // Test-only (tests/Tests.hpp DbgSet "dbg.no_spares"): act as if the commands had no spare
    // step objects of the game's behind their live steps, the state in which a key change had
    // no object for its step (seen in the tests after long unfocused runs). Objects the SDK
    // made (engine/StepAlloc.hpp) still count, so with the allocator the steps still go out.
    inline bool g_dbgNoSpares = false;
    // Test-only (dbg.no_alloc): never make new step objects (the behaviour before the allocator).
    inline bool g_dbgNoAlloc = false;
    // Key changes / button steps that got no step object (tests: stop_phys, "steps").
    inline volatile LONG g_stepsDropped = 0;
    // Cmd::Finish's step check: commands it fixed, our steps it dropped for that, commands
    // that still fail (the game's own steps do).
    inline volatile LONG g_gateFixed = 0, g_gateDropped = 0, g_gateUnfixable = 0;

    // ---- raw helpers: no SEH, only call them from inside a __try ----
    namespace Raw {
        inline CSGOUserCmdPB*  Pb(uintptr_t c)      { return reinterpret_cast<CSGOUserCmdPB*>(c + kCsgoCmd); }
        inline CBaseUserCmdPB* Base(uintptr_t c)    { return Pb(c)->base; }
        inline uint64_t*       Value(uintptr_t c)   { return reinterpret_cast<uint64_t*>(c + kButtonValue); }
        inline uint64_t*       Changed(uintptr_t c) { return reinterpret_cast<uint64_t*>(c + kButtonChanged); }

        using StepField = RepeatedPtrField_t<CSubtickMoveStep>;

        // Objects the list holds (live + spare), within the sanity bounds.
        inline int AllocOf(const StepField& f) {
            int alloc = f.rep ? f.rep->allocated_size : 0;
            if (alloc > f.total_size) alloc = f.total_size;
            if (alloc > kMaxSteps) alloc = kMaxSteps;
            if (alloc < f.current_size) alloc = f.current_size;
            return alloc;
        }

        // A spare object (behind the live steps) we may use: any, or with dbg.no_spares only
        // one the SDK made.
        inline bool SpareUsable(const CSubtickMoveStep* st) {
            return st && (!g_dbgNoSpares || StepAlloc::Ours(st));
        }

        // One more spare object from the game's allocator (engine/StepAlloc.hpp), or null.
        // f.rep may move: re-read it after.
        inline CSubtickMoveStep* NewSpare(StepField& f) {
            if (g_dbgNoAlloc) return nullptr;
            return StepAlloc::NewSpare(f);
        }

        // Index of a usable spare object, making one when there is none; -1 if none.
        inline int SpareIndex(StepField& f) {
            int n = f.current_size;
            int alloc = AllocOf(f);
            for (int i = n; i < alloc; ++i) if (SpareUsable(f.rep->elements[i])) return i;
            if (!NewSpare(f)) return -1;
            return f.rep->allocated_size - 1;
        }

        // Up to `max` usable spare objects into out (no new ones). Returns how many.
        inline int CollectSpares(const StepField& f, CSubtickMoveStep** out, int max) {
            int n = f.current_size, alloc = AllocOf(f), k = 0;
            for (int i = n; i < alloc && k < max; ++i)
                if (SpareUsable(f.rep->elements[i])) out[k++] = f.rep->elements[i];
            return k;
        }

        // The list becomes `out` (no objects, the first `live` of them live), followed by every
        // other object it holds (spares not in out, dbg.no_spares' hidden ones): no object is
        // lost or listed twice, whatever subset of them out names.
        inline void Commit(StepField& f, CSubtickMoveStep* const* out, int no, int live) {
            auto* rep = f.rep;
            if (!rep) return;
            int alloc = AllocOf(f);
            CSubtickMoveStep* old[kMaxSteps];
            for (int i = 0; i < alloc; ++i) old[i] = rep->elements[i];
            int w = 0;
            for (int i = 0; i < no && w < alloc; ++i) rep->elements[w++] = out[i];
            for (int i = 0; i < alloc && w < alloc; ++i) {
                bool in = false;
                for (int j = 0; j < no && !in; ++j) in = out[j] == old[i];
                if (!in) rep->elements[w++] = old[i];
            }
            f.current_size = live;
        }

        inline bool HasStep(CBaseUserCmdPB* base, uint64_t button, bool pressed) {
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (!f.rep || n <= 0 || n > kMaxSteps) return false;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = f.rep->elements[i];
                if (st && st->button == button && st->pressed == pressed) return true;
            }
            return false;
        }

        inline void SetButtonStep(CSubtickMoveStep* st, uint64_t button, bool pressed, float when) {
            st->has_bits = CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED | CSUBTICKMOVESTEP_BITS_WHEN;
            st->button   = button;
            st->pressed  = pressed;
            st->when     = when;
            st->analog_forward_delta = st->analog_left_delta = 0.f;
            st->pitch_delta = st->yaw_delta = 0.f;
        }

        // A step object put behind current_size: emptied, because protobuf's Add() hands it
        // out again as it is (no Clear), and the game's next call on the same command would
        // get our stale button / when / deltas (a phantom jump or key step).
        inline void ClearStep(CSubtickMoveStep* st) {
            if (!st) return;
            st->has_bits = 0;
            st->button   = 0;
            st->pressed  = false;
            st->when     = 0.f;
            st->analog_forward_delta = st->analog_left_delta = 0.f;
            st->pitch_delta = st->yaw_delta = 0.f;
        }

        // A button step (press or release) at `when` (fraction of the tick), from a spare
        // step object, or a new one when there is none (engine/StepAlloc.hpp).
        //
        // The step list is a protobuf RepeatedPtrField: Clear() keeps the message objects
        // (allocated_size) and only resets current_size, so a spare one can be reused
        // without allocating. The game rebuilds the list on every call, so a step is added
        // again each time. Steps are kept in time order: after the steps with when <=
        // `when` (StepFront: at the very front).
        //
        // The game only makes objects for the steps it writes itself, so a command often had
        // one spare or none for ours (and later calls of the game on the same command take a
        // spare back for their own mouse step); the allocator now makes the missing ones, also
        // when the command has no object at all (a CS2 that has had no keyboard / mouse input:
        // the class is then checked by RTTI, engine/StepAlloc.hpp; f.rep may be null before).
        // StepOntoFree, when no object can be had at all (allocator off, or at its cap): the
        // button goes onto the step without a button (a mouse step) whose time is nearest to
        // `when`, at that step's time; its view deltas stay (the aimed path strips them
        // anyway). StepRetime: at `when` instead, moved earlier or later to stay in time order
        // (Cmd::SetHeld: a key held from the start of the tick; a press at a subtick time).
        // False if no step could be added: the button bits alone then act one tick later.
        inline bool AddStep(CBaseUserCmdPB* base, uint64_t button, bool pressed, float when, int flags) {
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (n < 0 || n > kMaxSteps || (n > 0 && !f.rep)) return false;
            if ((flags & StepDedupe) && HasStep(base, button, pressed)) return true;   // the game's own, or an earlier call's
            int si = n < kMaxSteps ? SpareIndex(f) : -1;
            auto* rep = f.rep;                                     // after SpareIndex: it may have grown the list
            if (si < 0 || !rep) {
                if (!(flags & StepOntoFree) || !rep) { InterlockedIncrement(&g_stepsDropped); return false; }
                int best = -1;
                float bestD = 0.f;
                for (int i = 0; i < n; ++i) {                      // the free step nearest to `when` (the first of equals)
                    CSubtickMoveStep* m = rep->elements[i];
                    if (!m || m->button) continue;
                    float d = fabsf(m->when - when);
                    if (best < 0 || d < bestD) { best = i; bestD = d; }
                }
                if (best < 0) { InterlockedIncrement(&g_stepsDropped); return false; }
                CSubtickMoveStep* m = rep->elements[best];
                m->has_bits |= CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED | CSUBTICKMOVESTEP_BITS_WHEN;
                m->button  = button;
                m->pressed = pressed;
                if (flags & StepRetime) {
                    m->when = when;
                    int pos = best;
                    for (; pos > 0 && rep->elements[pos - 1] && rep->elements[pos - 1]->when > when; --pos)
                        rep->elements[pos] = rep->elements[pos - 1];
                    for (; pos + 1 < n && rep->elements[pos + 1] && rep->elements[pos + 1]->when < when; ++pos)
                        rep->elements[pos] = rep->elements[pos + 1];
                    rep->elements[pos] = m;
                }
                return true;
            }
            CSubtickMoveStep* st = rep->elements[si];
            if (!st) return false;
            rep->elements[si] = rep->elements[n];                  // the spare to slot n (a swap among the spares)
            SetButtonStep(st, button, pressed, when);
            int pos = n;
            if (flags & StepFront) {
                for (; pos > 0; --pos) rep->elements[pos] = rep->elements[pos - 1];
            } else {
                while (pos > 0 && rep->elements[pos - 1] && rep->elements[pos - 1]->when > when) {
                    rep->elements[pos] = rep->elements[pos - 1];
                    --pos;
                }
            }
            rep->elements[pos] = st;
            f.current_size = n + 1;
            return true;
        }

        // Drops every step of `button`; the objects stay allocated behind the live ones,
        // so nothing leaks and they can be reused as spares.
        inline void RemoveSteps(CBaseUserCmdPB* base, uint64_t button) {
            auto& f = base->subtick_moves;
            auto* rep = f.rep;
            int n = f.current_size;
            if (!rep || n <= 0 || n > kMaxSteps) return;
            CSubtickMoveStep* removed[kMaxSteps]; int nr = 0, w = 0;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = rep->elements[i];
                if (st && st->button == button) removed[nr++] = st;
                else rep->elements[w++] = st;
            }
            if (!nr) return;
            for (int i = 0; i < nr; ++i) { ClearStep(removed[i]); rep->elements[w + i] = removed[i]; }
            f.current_size = w;
        }

        // Removes the mouse-look deltas from subtick steps (they would leak the real angles,
        // or re-add the pre-aim movement on an aimed command). Button steps (WASD, jump,
        // attack) are kept so the step list stays valid.
        inline void StripViewDeltas(CBaseUserCmdPB* base) {
            int n = base->subtick_moves.current_size;
            auto* rep = base->subtick_moves.rep;
            if (!rep || n <= 0 || n > kMaxSteps) return;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* s = rep->elements[i];
                if (!s) continue;
                s->has_bits &= ~(CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA);
                s->pitch_delta = 0.f;
                s->yaw_delta   = 0.f;
            }
        }

        // ---- movement keys ----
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

        // The buttons the server holds at the start of this tick. Measured: the game sets
        // the changed mask (cmd+0x68) to "previous sent buttons ^ these buttons", where the
        // previous buttons are the ones actually sent (after our edits), so they can be read
        // back. Only valid before value / changed are edited on this command.
        inline uint64_t PrevSent(uintptr_t c) { return *Changed(c) ^ *Value(c); }
        inline uint64_t PrevSentKeys(uintptr_t c) { return PrevSent(c) & kMoveKeys; }

        // The keys the player held at the start of this tick: the end state with this
        // tick's key steps undone.
        inline uint64_t RawStartKeys(CBaseUserCmdPB* base, uint64_t rawEnd) {
            uint64_t k = rawEnd;
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (!f.rep || n <= 0 || n > kMaxSteps) return k;
            for (int i = n - 1; i >= 0; --i) {
                CSubtickMoveStep* st = f.rep->elements[i];
                if (!IsKeyStep(st)) continue;
                k = st->pressed ? (k & ~st->button) : (k | st->button);
            }
            return k;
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
        // new state. Step objects come from the replaced key steps, the list's spare ones and
        // new ones (engine/StepAlloc.hpp); only if none can be had is the rest dropped (the next
        // tick's when = 0 steps then catch up).
        //
        // forced >= 0 (Cmd::SetMoveKeys, ragebot auto-stop): the keys are held all tick, whatever
        // key steps the list has: every key step is replaced, and only the when = 0 change from
        // the previous command's keys to the mapped forced keys is sent.
        //
        // next (player's keys only, not forced): the rotation the NEXT command will be sent with
        // (anti-aim knows its next yaw). The button state (value) is then the end keys mapped
        // for that rotation instead of this one: the server starts the next tick on them, so
        // that tick needs no when = 0 steps for the change of frame. A command often has a
        // single spare step object (W held, no mouse: only the object of the first W press),
        // and a jitter flip needs two key changes (W at +-90: release L, press R); with one
        // object only the release went out and the keys alternated "none, R, none, R", the
        // player moving on every other tick (tests antiaim jitter180: 79.6 units vs 115.4).
        // The steps of this tick are unchanged: they still map with r.
        inline void RemapKeys(uintptr_t c, CBaseUserCmdPB* base, const Rot& r, int64_t forced = -1, const Rot* next = nullptr) {
            uint64_t* value   = Value(c);
            uint64_t* changed = Changed(c);
            uint64_t rawEnd   = *value & kMoveKeys;
            uint64_t prevSent = PrevSentKeys(c);

            auto& f = base->subtick_moves;
            auto* rep = f.rep;
            int n = f.current_size;
            if (n < 0 || n > kMaxSteps || (n > 0 && !rep)) return;

            // (the game's spare objects only exist up to the most steps a command has had so
            // far, and a jitter flip needs up to four key changes: reusable objects first, then
            // new ones from the allocator for the rest)
            // events: key changes to send, in time order
            struct Ev { uint64_t key; bool pressed; float when; };
            Ev ev[kMaxSteps]; int ne = 0;
            // mapped key state from each point in time on. Points at the same time are one: only
            // the last state there counts (the server moves no distance between them). Without
            // this a key step at when = 0 on top of the start state (a press the previous
            // command's rotated keys made look new) released and re-pressed every mapped key at
            // 0: up to four events for no change, more than the spare step objects of a tick,
            // so the last press was dropped and the keys alternated tick by tick (Backward +45:
            // B+L, B, B+L, ... = 17-19 deg off and 10 % slower; tests/scripts/aa_sweep.txt).
            struct Cp { float when; uint64_t keys; };
            Cp cp[kMaxSteps + 1]; int ncp = 0;
            auto point = [&](float when, uint64_t target) {
                if (ncp > 0 && cp[ncp - 1].when == when) cp[ncp - 1].keys = target;
                else if (ncp <= kMaxSteps) cp[ncp++] = { when, target };
            };
            uint64_t state = forced >= 0 ? ((uint64_t)forced & kMoveKeys) : RawStartKeys(base, rawEnd);
            point(0.f, MapState(r, state));

            CSubtickMoveStep* keep[kMaxSteps]; int nk = 0;    // steps kept as they are
            CSubtickMoveStep* pool[kMaxSteps]; int np = 0;    // objects free for the key events
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = rep->elements[i];
                if (!st) continue;
                // nothing left but its time (a mouse step after StripViewDeltas): reusable
                if (!(st->has_bits & ~CSUBTICKMOVESTEP_BITS_WHEN)) { pool[np++] = st; continue; }
                if (!IsKeyStep(st)) { keep[nk++] = st; continue; }
                if (forced < 0) {
                    state = st->pressed ? (state | st->button) : (state & ~st->button);
                    point(st->when, MapState(r, state));
                }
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
            if (rep) np += CollectSpares(f, pool + np, kMaxSteps - np);

            // the key changes between the points, releases first at each
            uint64_t cur = prevSent;
            for (int p = 0; p < ncp; ++p) {
                uint64_t target = cp[p].keys;
                for (uint64_t k : { IN_FORWARD, IN_BACK, IN_MOVELEFT, IN_MOVERIGHT })
                    if ((cur & k) && !(target & k) && ne < kMaxSteps) ev[ne++] = { k, false, cp[p].when };
                for (uint64_t k : { IN_FORWARD, IN_BACK, IN_MOVELEFT, IN_MOVERIGHT })
                    if (!(cur & k) && (target & k) && ne < kMaxSteps) ev[ne++] = { k, true, cp[p].when };
                cur = target;
            }

            // objects the events still lack: new ones (the live steps stay within kMaxSteps)
            while (np < ne && nk + np < kMaxSteps) {
                CSubtickMoveStep* st = NewSpare(f);
                if (!st) break;
                pool[np++] = st;
            }
            rep = f.rep;
            // apply as many events as there are objects; the keys then end where the steps end
            int use = ne < np ? ne : np;
            if (use < ne) InterlockedAdd(&g_stepsDropped, ne - use);
            uint64_t sent = prevSent;
            for (int i = 0; i < use; ++i)
                sent = ev[i].pressed ? (sent | ev[i].key) : (sent & ~ev[i].key);
            // the next command's start state, mapped for its rotation (see `next` above)
            if (next && forced < 0) sent = MapState(*next, state);

            if (rep) {
                // merge kept steps and events by time; unused objects go behind the live ones
                CSubtickMoveStep* out[kMaxSteps]; int no = 0, ik = 0, ie = 0;
                while ((ik < nk || ie < use) && no < kMaxSteps) {
                    if (ie < use && (ik >= nk || ev[ie].when <= keep[ik]->when)) {
                        CSubtickMoveStep* st = pool[ie];
                        SetButtonStep(st, ev[ie].key, ev[ie].pressed, ev[ie].when);
                        out[no++] = st; ++ie;
                    } else {
                        out[no++] = keep[ik++];
                    }
                }
                int live = no;
                for (int i = use; i < np && no < kMaxSteps; ++i) { ClearStep(pool[i]); out[no++] = pool[i]; }
                Commit(f, out, no, live);
            }

            *value   = (*value   & ~kMoveKeys) | sent;
            *changed = (*changed & ~kMoveKeys) | (prevSent ^ sent);
            if (CInButtonStatePB* pb = base->buttons_pb) {   // protobuf copy, if already filled
                if (pb->has_bits & CINBUTTONSTATEPB_BITS_BUTTONSTATE1) pb->buttonstate1 = (pb->buttonstate1 & ~kMoveKeys) | sent;
                if (pb->has_bits & CINBUTTONSTATEPB_BITS_BUTTONSTATE2) pb->buttonstate2 = (pb->buttonstate2 & ~kMoveKeys) | (prevSent ^ sent);
            }
        }

        // Makes the sent command move the player relative to the real view yaw.
        //
        // The movement keys (button state + per-key subtick steps) are mapped to the nearest
        // of 8 directions in the sent frame (RemapKeys), forward / left then say those keys
        // (a controller's analog value with no key held is rotated as it is), and the steps'
        // analog deltas are rotated, so the command never says "W" while the analog value
        // says "back" (tests/scripts/aa_sweep.txt checks every 7.5 deg of offset). Measured
        // with W held for 0.7 s: Backward, Jitter 40 and 180 and Spin 45 walk 157-169 units
        // straight ahead with sv_quantize_movement_input 1, like anti-aim off. With 0, Spin is still about 10 deg off (the analog value seems to
        // carry over from the previous command's frame); jitter is fine. (tests/run.py
        // antiaim checks this.) The player standing still with yaw Backward was a different
        // bug: fake angles leaking into the camera, see AntiAim::RestoreView.
        //
        // nextSentYaw (finite, anti-aim): the yaw the next command will be sent with, for the
        // same real yaw. The button state and forward / left are then mapped for it, so the
        // next tick starts on the right keys without steps (RemapKeys `next`): the server
        // moves a tick with the previous command's keys and forward / left until a step changes
        // them. NAN (default): the button state is this command's own mapping, as before.
        inline void FixMovement(uintptr_t c, CBaseUserCmdPB* base, float realYaw, float sentYaw, int64_t forced = -1,
                                float nextSentYaw = NAN) {
            float delta = (sentYaw - realYaw) * (3.14159265f / 180.f);
            Rot r{ cosf(delta), sinf(delta) };
            Rot rn{ 1.f, 0.f };
            bool hasNext = std::isfinite(nextSentYaw) && forced < 0;
            if (hasNext) {
                float dn = (nextSentYaw - realYaw) * (3.14159265f / 180.f);
                rn = Rot{ cosf(dn), sinf(dn) };
            }

            uint64_t rawKeys = forced >= 0 ? ((uint64_t)forced & kMoveKeys) : (*Value(c) & kMoveKeys);
            float nf, nl; Rotate(r, base->forwardmove, base->leftmove, nf, nl);
            base->forwardmove = (nf > 1.f) ? 1.f : (nf < -1.f ? -1.f : nf);
            base->leftmove    = (nl > 1.f) ? 1.f : (nl < -1.f ? -1.f : nl);
            base->has_bits |= CBASEUSERCMDPB_BITS_FORWARDMOVE | CBASEUSERCMDPB_BITS_LEFTMOVE;

            RemapKeys(c, base, r, forced, hasNext ? &rn : nullptr);

            // Keyboard movement: forward / left = the sent keys (+-1 / 0 per axis), as the game
            // writes them for held keys. The server moves a tick with the PREVIOUS command's
            // forward / left (plus this command's steps), rounded to -1 / 0 / +1
            // (sv_quantize_movement_input 1). The exact rotated value rounds to a different
            // direction than the keys whenever an axis is near 0.5 (Jitter 40 at +45: B, then L
            // in the next tick's frame = +-65 deg, 40 % speed), so it must say the keys.
            if (rawKeys) {
                uint64_t k = *Value(c) & kMoveKeys;
                base->forwardmove = ((k & IN_FORWARD)  ? 1.f : 0.f) - ((k & IN_BACK)      ? 1.f : 0.f);
                base->leftmove    = ((k & IN_MOVELEFT) ? 1.f : 0.f) - ((k & IN_MOVERIGHT) ? 1.f : 0.f);
            }

            // analog deltas of the remaining steps
            int n = base->subtick_moves.current_size;
            auto* rep = base->subtick_moves.rep;
            if (!rep || n <= 0 || n > kMaxSteps) return;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = rep->elements[i];
                if (!st) continue;
                if (st->has_bits & (CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA)) {
                    float df, dl; Rotate(r, st->analog_forward_delta, st->analog_left_delta, df, dl);
                    // each component within +-2, or the server drops all of the command's steps
                    st->analog_forward_delta = (df > 2.f) ? 2.f : (df < -2.f ? -2.f : df);
                    st->analog_left_delta    = (dl > 2.f) ? 2.f : (dl < -2.f ? -2.f : dl);
                    st->has_bits |= CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA;
                }
            }
        }

        // The command moves with `keys` held for the whole tick (Cmd::SetMoveKeys). What a
        // tick moves with is the previous command's end state plus this command's key steps
        // (the base forward / left only become the next tick's start), so: the player's key
        // steps and analog deltas are dropped, value / changed say `keys` (changed against the
        // keys the previous command left held, read before anything is edited), forward /
        // left match them, and RemapKeys (no rotation, forced) adds the when = 0 steps from the
        // previous keys to `keys`, releases first. A later FixMovement / SyncKeys on the same
        // command keeps them (Cmd::heldKeys).
        inline void ForceKeys(uintptr_t c, CBaseUserCmdPB* base, uint64_t keys, float forward, float left) {
            keys &= kMoveKeys;
            uint64_t prevSent = PrevSentKeys(c);
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (f.rep && n > 0 && n <= kMaxSteps) {
                constexpr uint32_t kAnalog = CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA;
                for (int i = 0; i < n; ++i) {
                    CSubtickMoveStep* st = f.rep->elements[i];
                    if (!st) continue;
                    if (IsKeyStep(st)) {
                        st->has_bits &= ~(CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED);
                        st->button = 0; st->pressed = false;
                    }
                    if (st->has_bits & kAnalog) {
                        st->has_bits &= ~kAnalog;
                        st->analog_forward_delta = st->analog_left_delta = 0.f;
                    }
                }
            }
            // value says `keys`, changed keeps "previous ^ value" so RemapKeys reads prevSent back
            *Value(c)   = (*Value(c)   & ~kMoveKeys) | keys;
            *Changed(c) = (*Changed(c) & ~kMoveKeys) | (prevSent ^ keys);
            base->forwardmove = forward;
            base->leftmove    = left;
            base->has_bits |= CBASEUSERCMDPB_BITS_FORWARDMOVE | CBASEUSERCMDPB_BITS_LEFTMOVE;
            RemapKeys(c, base, Rot{ 1.f, 0.f }, (int64_t)keys);
        }

        // ---- movement yaw per subtick segment (auto-strafe, features/Movement.hpp) ----
        //
        // Server side (static, build 2000951; sv_subtick_movement_view_angles 1, the default):
        // the movement code runs one segment per distinct step time, and each segment moves
        // with the angles of the step that ENDS it. A step's angles are the base view angles
        // plus the running sum of pitch_delta / yaw_delta of every step up to it. The step
        // times are rounded to 1/64 of the tick. After the list, the base angles are back
        // (the pawn's eye / aim never sees the step angles).
        //
        // So the yaw each segment moves with is set without touching the base angles (aim,
        // anti-aim): every live step gets the delta that makes its running yaw the plan's yaw
        // for the segment it ends, and angle-only steps are added at the plan's segment ends.
        inline float QuantWhen(float w) { return roundf(w * 64.f) / 64.f; }

        // The plan's yaw for a step at `when` (rounded as the server does): segment k covers
        // (when[k-1], when[k]].
        inline float PlanYawAt(const YawPlan& p, float when) {
            float q = QuantWhen(when);
            for (int k = 0; k < p.n; ++k) if (q <= p.when[k] + 1e-6f) return p.yaw[k];
            return p.yaw[p.n - 1];
        }

        // An angle-only step: every field written (a reused object still holds the last
        // command's button / analog deltas / angles otherwise).
        inline void SetAngleStep(CSubtickMoveStep* st, float when) {
            st->has_bits = CSUBTICKMOVESTEP_BITS_WHEN | CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA;
            st->button   = 0;
            st->pressed  = false;
            st->when     = when;
            st->analog_forward_delta = st->analog_left_delta = 0.f;
            st->pitch_delta = st->yaw_delta = 0.f;
        }

        // A step that carries nothing but its time and angles (a mouse step): its object can
        // be reused for an angle step.
        inline bool AngleOnly(const CSubtickMoveStep* st) {
            constexpr uint32_t kTimeAngles = CSUBTICKMOVESTEP_BITS_WHEN | CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA;
            return !(st->has_bits & ~kTimeAngles) && !st->button;
        }

        // Step objects for a yaw plan: `kept` live steps that must stay (buttons, analog),
        // `avail` objects that can become angle steps (live angle-only steps + spares), and
        // `moveSteps` of the kept ones that ForceKeys (SetMoveKeys) frees: movement key steps
        // and analog-only steps.
        inline bool YawBudget(CBaseUserCmdPB* base, int& kept, int& avail, int& moveSteps) {
            auto& f = base->subtick_moves;
            auto* rep = f.rep;
            int n = f.current_size;
            kept = avail = moveSteps = 0;
            if (n < 0 || n > kMaxSteps || (n > 0 && !rep)) return false;
            int alloc = rep ? rep->allocated_size : 0;
            if (alloc > f.total_size) alloc = f.total_size;
            if (alloc > kMaxSteps) alloc = kMaxSteps;
            if (alloc < n) alloc = n;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = rep->elements[i];
                if (!st) continue;
                if (AngleOnly(st)) { ++avail; continue; }
                ++kept;
                if (IsKeyStep(st) || !(st->has_bits & CSUBTICKMOVESTEP_BITS_BUTTON) || !st->button) ++moveSteps;
            }
            for (int i = n; i < alloc; ++i) if (rep->elements[i]) ++avail;
            return true;
        }

        // Applies the plan: every step's angle delta (mouse deltas replaced), angle-only steps
        // at the segment ends (none where a kept step already ends a segment), all in time
        // order. Nothing is changed unless the whole plan fits: kept + added <= maxTotal and
        // enough objects. Returns the angle steps added, or -1. refYaw: the yaw the running sum
        // starts from (NaN: this command's base yaw).
        inline int ApplyYawPlan(CBaseUserCmdPB* base, const YawPlan& p, int maxTotal, float refYaw = NAN) {
            auto& f = base->subtick_moves;
            auto* rep = f.rep;
            int n = f.current_size;
            if (p.n < 1 || p.n > kMaxYawSegs || !base->viewangles) return -1;
            if (n < 0 || n > kMaxSteps || (n > 0 && !rep) || !rep) return -1;
            int alloc = rep->allocated_size;
            if (alloc > f.total_size) alloc = f.total_size;
            if (alloc > kMaxSteps) alloc = kMaxSteps;
            if (alloc < n) alloc = n;

            CSubtickMoveStep* keep[kMaxSteps]; int nk = 0;
            CSubtickMoveStep* pool[kMaxSteps]; int np = 0;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = rep->elements[i];
                if (!st) continue;
                if (AngleOnly(st)) pool[np++] = st; else keep[nk++] = st;
            }
            for (int i = n; i < alloc && np < kMaxSteps; ++i)
                if (CSubtickMoveStep* st = rep->elements[i]) pool[np++] = st;

            // segment ends that need a step of their own
            float ends[kMaxYawSegs]; int ne = 0;
            for (int k = 0; k < p.n; ++k) {
                bool have = false;
                for (int i = 0; i < nk && !have; ++i) have = QuantWhen(keep[i]->when) == p.when[k];
                if (!have) ends[ne++] = p.when[k];
            }
            if (ne > np || nk + ne > maxTotal || nk + ne > kMaxSteps) return -1;

            // merge by time (an angle step after the kept steps at the same time); the unused
            // objects go behind the live ones
            CSubtickMoveStep* out[kMaxSteps]; int no = 0, ik = 0, ie = 0;
            while (ik < nk || ie < ne) {
                if (ie < ne && (ik >= nk || ends[ie] < keep[ik]->when)) {
                    CSubtickMoveStep* st = pool[ie];
                    SetAngleStep(st, ends[ie]);
                    out[no++] = st; ++ie;
                } else {
                    out[no++] = keep[ik++];
                }
            }
            int live = no;
            for (int i = ne; i < np && no < kMaxSteps; ++i) { ClearStep(pool[i]); out[no++] = pool[i]; }
            for (int i = 0; i < no; ++i) rep->elements[i] = out[i];
            f.current_size = live;

            // running yaw: base + the deltas so far; each step's delta makes it the plan's yaw
            float cur = std::isfinite(refYaw) ? refYaw : base->viewangles->y;
            for (int i = 0; i < live; ++i) {
                CSubtickMoveStep* st = out[i];
                float want = PlanYawAt(p, st->when);
                float d = fmodf(want - cur + 540.f, 360.f) - 180.f;   // [-180, 180): the same turn, never the long way round
                st->pitch_delta = 0.f;
                st->yaw_delta   = d;
                st->has_bits |= CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA;
                cur = want;
            }
            return ne;
        }

        // A local copy of the server's step check (static, server 0xC7D840; a failure drops
        // every step of the command): at most 32 steps, `when` non-decreasing in [0, 1],
        // a button step one bit of 0xE1F. (The running forward / left <= 2 needs the previous
        // command's values and is not checked here.)
        inline bool GateOk(CBaseUserCmdPB* base, int& count) {
            auto& f = base->subtick_moves;
            int n = f.current_size;
            count = n;
            if (n < 0 || n > 32) return false;
            if (n > 0 && !f.rep) return false;
            float prev = 0.f;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = f.rep->elements[i];
                if (!st) return false;
                if (!(st->when >= prev) || st->when > 1.f) return false;
                prev = st->when;
                if ((st->has_bits & CSUBTICKMOVESTEP_BITS_BUTTON) && st->button) {
                    uint64_t b = st->button;
                    if ((b & (b - 1)) || (b & ~0xE1Full)) return false;
                }
            }
            return true;
        }

        // Makes the list pass GateOk by dropping steps the SDK added (not in `game`, the live
        // steps the game's CreateMove left): ours that are out of time order against the
        // steps kept before them or the game's after them, outside [0, 1] or with a button
        // the server refuses; then, over 32, ours from the end, angle-only ones first. The
        // game's steps are never touched. Dropped objects are emptied and stay behind the
        // live ones (Commit). Returns the steps dropped (0 = nothing to do), -1 if the list
        // still fails (the game's own steps do: nothing more is dropped).
        inline int EnforceGate(CBaseUserCmdPB* base, CSubtickMoveStep* const* game, int ng) {
            int count = 0;
            if (GateOk(base, count)) return 0;
            auto& f = base->subtick_moves;
            auto* rep = f.rep;
            int n = f.current_size;
            if (!rep || n <= 0 || n > kMaxSteps) return -1;
            auto isGame = [&](const CSubtickMoveStep* st) {
                for (int j = 0; j < ng; ++j) if (game[j] == st) return true;
                return false;
            };
            auto badButton = [](const CSubtickMoveStep* st) {
                if (!(st->has_bits & CSUBTICKMOVESTEP_BITS_BUTTON) || !st->button) return false;
                uint64_t b = st->button;
                return (b & (b - 1)) != 0 || (b & ~0xE1Full) != 0;
            };
            bool mine[kMaxSteps];
            float sufMin[kMaxSteps + 1];                       // earliest game step at or after i
            sufMin[n] = 1.f;
            for (int i = n - 1; i >= 0; --i) {
                CSubtickMoveStep* st = rep->elements[i];
                mine[i] = st && !isGame(st);
                float w = (st && !mine[i]) ? st->when : 1.f;
                sufMin[i] = w < sufMin[i + 1] ? w : sufMin[i + 1];
            }
            CSubtickMoveStep* keep[kMaxSteps]; bool keepMine[kMaxSteps]; int nk = 0;
            CSubtickMoveStep* drop[kMaxSteps]; int nd = 0;
            float last = 0.f;
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* st = rep->elements[i];
                if (!st) continue;                             // no object: nothing to keep or lose
                if (!mine[i]) { keep[nk] = st; keepMine[nk++] = false; if (st->when > last) last = st->when; continue; }
                bool ok = st->when >= last && st->when <= 1.f && st->when <= sufMin[i + 1] && !badButton(st);
                if (ok) { keep[nk] = st; keepMine[nk++] = true; last = st->when; }
                else drop[nd++] = st;
            }
            for (int pass = 0; pass < 2 && nk > 32; ++pass) {   // 0: our angle-only steps, 1: any of ours
                for (int i = nk - 1; i >= 0 && nk > 32; --i) {
                    if (!keepMine[i] || (pass == 0 && !AngleOnly(keep[i]))) continue;
                    drop[nd++] = keep[i];
                    for (int j = i; j + 1 < nk; ++j) { keep[j] = keep[j + 1]; keepMine[j] = keepMine[j + 1]; }
                    --nk;
                }
            }
            if (!nd) return -1;
            CSubtickMoveStep* out[kMaxSteps]; int no = 0;
            for (int i = 0; i < nk; ++i) out[no++] = keep[i];
            for (int i = 0; i < nd; ++i) { ClearStep(drop[i]); out[no++] = drop[i]; }
            Commit(f, out, no, nk);
            return GateOk(base, count) ? nd : -1;
        }
    }

    namespace Raw {
        inline bool SaveSteps(uintptr_t c, CBaseUserCmdPB* base, StepSnap& s) {
            s.ok = false;
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (n < 0 || n > kMaxSteps || (n > 0 && !f.rep)) return false;
            s.n = n;
            s.alloc = f.rep ? AllocOf(f) : 0;
            for (int i = 0; i < s.alloc; ++i) {
                CSubtickMoveStep* st = f.rep->elements[i];
                s.el[i] = st;
                if (st) s.f[i] = { st->has_bits, st->button, st->pressed, st->when, st->analog_forward_delta, st->analog_left_delta, st->pitch_delta, st->yaw_delta };
            }
            s.value = *Value(c); s.changed = *Changed(c);
            s.pb = base->buttons_pb != nullptr;
            if (s.pb) { s.pb1 = base->buttons_pb->buttonstate1; s.pb2 = base->buttons_pb->buttonstate2; }
            s.forward = base->forwardmove; s.left = base->leftmove; s.baseBits = base->has_bits;
            s.ok = true;
            return true;
        }
        inline void RestoreSteps(uintptr_t c, CBaseUserCmdPB* base, const StepSnap& s) {
            if (!s.ok) return;
            auto& f = base->subtick_moves;
            if (f.rep) {
                // objects made since the snapshot (engine/StepAlloc.hpp) may sit in slots the
                // snapshot names: they go behind its objects, so none is lost or listed twice
                int now = AllocOf(f);
                CSubtickMoveStep* cur[kMaxSteps];
                for (int i = 0; i < now; ++i) cur[i] = f.rep->elements[i];
                int w = s.alloc;
                for (int i = 0; i < now && w < now; ++i) {
                    bool in = false;
                    for (int j = 0; j < s.alloc && !in; ++j) in = s.el[j] == cur[i];
                    if (!in) { ClearStep(cur[i]); f.rep->elements[w++] = cur[i]; }
                }
                for (int i = 0; i < s.alloc; ++i) {
                    CSubtickMoveStep* st = s.el[i];
                    f.rep->elements[i] = st;
                    if (!st) continue;
                    const StepSnap::Fields& x = s.f[i];
                    st->has_bits = x.has_bits; st->button = x.button; st->pressed = x.pressed; st->when = x.when;
                    st->analog_forward_delta = x.af; st->analog_left_delta = x.al; st->pitch_delta = x.pd; st->yaw_delta = x.yd;
                }
                f.current_size = s.n;
            }
            *Value(c) = s.value; *Changed(c) = s.changed;
            if (s.pb && base->buttons_pb) { base->buttons_pb->buttonstate1 = s.pb1; base->buttons_pb->buttonstate2 = s.pb2; }
            base->forwardmove = s.forward; base->leftmove = s.left; base->has_bits = s.baseBits;
        }
        // Times (rounded to 1/64 as the server does) of the live steps an angle plan keeps (not
        // angle-only: buttons, analog), in list order. Returns how many (at most `max`).
        inline int KeptStepTimes(CBaseUserCmdPB* base, float* out, int max) {
            auto& f = base->subtick_moves;
            int n = f.current_size, k = 0;
            if (!f.rep || n <= 0 || n > kMaxSteps) return 0;
            for (int i = 0; i < n && k < max; ++i) {
                CSubtickMoveStep* st = f.rep->elements[i];
                if (st && !AngleOnly(st)) out[k++] = QuantWhen(st->when);
            }
            return k;
        }
    }

    // SetViewAngles flags
    enum ViewFlags : int {
        ViewBase    = 0,
        ViewHistory = 1,   // every input history entry too: the server uses those for subtick shots
        ViewStrip   = 2,   // strip the subtick mouse deltas (StripViewDeltas)
    };

    // The command of one CreateMove call. Built by TickContext; features use the methods.
    struct Cmd {
        void* input = nullptr;          // CCSGOInput
        void* cmd   = nullptr;          // CUserCmd
        volatile bool dirty = false;    // edited since the last CRC refresh (set before the first write)
        int64_t heldKeys = -1;          // SetMoveKeys on this call: the movement keys held all tick (-1 = the player's)
        CSubtickMoveStep* gameSteps[kMaxSteps] = {};   // the live steps the game's CreateMove left (NoteGameSteps)
        int nGameSteps = -1;            // -1: not noted (Finish then leaves the list alone)

        bool Ok() const { return input && cmd; }
        uintptr_t C() const { return reinterpret_cast<uintptr_t>(cmd); }
        void Touch() { dirty = true; }

        // ---- reads ----
        // The command's tick number (client_tick), or -1 if it can't be read.
        int Tick() const {
            if (!cmd) return -1;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                return base ? base->client_tick : -1;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
        }
        // Buttons held at the end of the tick (0 if unreadable).
        uint64_t Buttons() const {
            if (!cmd) return 0;
            __try { return *Raw::Value(C()); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
        }
        uint64_t ChangedMask() const {
            if (!cmd) return 0;
            __try { return *Raw::Changed(C()); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
        }
        // True if the command presses any of `mask`: held at the end of the tick, or pressed
        // by a subtick step. A click pressed and released inside one tick (short tap at high
        // fps) is only in the steps; the server still fires it, so it counts. Unreadable:
        // true (unknown counts as pressed: anti-aim then leaves the command alone).
        bool Presses(uint64_t mask) const {
            if (!cmd) return false;
            __try {
                uintptr_t c = C();
                if (*Raw::Value(c) & mask) return true;
                CBaseUserCmdPB* base = Raw::Base(c);
                if (!base) return false;
                auto& f = base->subtick_moves;
                int n = f.current_size;
                if (!f.rep || n <= 0 || n > kMaxSteps) return false;
                for (int i = 0; i < n; ++i) {
                    CSubtickMoveStep* st = f.rep->elements[i];
                    if (st && st->pressed && (st->button & mask)) return true;
                }
                return false;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return true; }
        }
        // A step for exactly `button` in that direction.
        bool HasStep(uint64_t button, bool pressed) const {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                return base && Raw::HasStep(base, button, pressed);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // The command's view angles (pitch, yaw, 0).
        bool ViewAngles(Vector3& out) const {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base || !base->viewangles) return false;
                out = Vector3(base->viewangles->x, base->viewangles->y, 0.f);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        bool Move(float& forward, float& left) const {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return false;
                forward = base->forwardmove; left = base->leftmove;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // ---- buttons ----
        // The button state bits only: value (held at the end) and changed (vs. the last
        // command). No step: alone, a change acts one tick late (see AddStep).
        bool SetButtonBits(uint64_t button, bool down, bool changed) {
            if (!cmd) return false;
            __try {
                uintptr_t c = C();
                if (!Raw::Base(c)) return false;
                Touch();
                if (down) *Raw::Value(c) |= button; else *Raw::Value(c) &= ~button;
                if (changed) *Raw::Changed(c) |= button; else *Raw::Changed(c) &= ~button;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // A button step at `when`, see Raw::AddStep and StepFlags.
        bool AddStep(uint64_t button, bool pressed, float when, int flags = StepPlain) {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return false;
                Touch();
                return Raw::AddStep(base, button, pressed, when, flags);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        bool RemoveSteps(uint64_t button) {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return false;
                Touch();
                Raw::RemoveSteps(base, button);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // Press: value + changed bit and a press step at when = 0. Release: value bit off,
        // changed bit on (the last command held it) and a release step at 0. Steps are
        // deduplicated and fall back onto a button-less step (StepOntoFree). A press of
        // IN_ATTACK also sets the shot's history entry (SetAttack1StartRaw).
        bool Button(uint64_t button, bool press) {
            if (!cmd) return false;
            __try {
                uintptr_t c = C();
                CBaseUserCmdPB* base = Raw::Base(c);
                if (!base) return false;
                Touch();
                if (press) *Raw::Value(c) |= button; else *Raw::Value(c) &= ~button;
                *Raw::Changed(c) |= button;
                Raw::AddStep(base, button, press, 0.f, StepDedupe | StepOntoFree);
                if (press && button == IN_ATTACK) SetAttack1StartRaw(c);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        bool Press(uint64_t button)   { return Button(button, true); }
        bool Release(uint64_t button) { return Button(button, false); }

        // A key the player holds (or lets go of), the way the game itself writes it: value
        // bit; when the last sent command differed, the changed bit and a step at when = 0,
        // else the changed bit cleared. For commands the game built without the key (the
        // tests drive an unfocused game; later Lua). Only valid before anything else edited
        // value / changed on this command (the last sent buttons are read back from them).
        //
        // The step falls back onto a button-less step (StepOntoFree: the game's mouse step,
        // moved to when = 0, StepRetime, so the key counts from the start of the tick like a
        // spare's step would) when the command has no spare object. The game allocates objects
        // for the keys it writes itself, but not for ours. Seen in the tests after a long session:
        // held keys moved nothing for over a minute while anti-aim's walked, the signature of
        // commands whose only object is a live mouse step (reproduced with the tests' switch
        // dbg.no_spares). The press got no step; the server only changes movement keys at
        // steps (the button state alone moved the player 0-1 units in 0.7 s), and SyncKeys
        // then took the key back out of the button state each tick as nothing had pressed it:
        // antiaim "off" walked 0.0 units, stop_phys never got up to speed. (Anti-aim walked:
        // its ViewStrip empties the mouse step, which its key remap then reuses.)
        bool SetHeld(uint64_t button, bool held) {
            if (!cmd) return false;
            __try {
                uintptr_t c = C();
                CBaseUserCmdPB* base = Raw::Base(c);
                if (!base) return false;
                bool was = (Raw::PrevSent(c) & button) != 0;
                Touch();
                if (held) *Raw::Value(c) |= button; else *Raw::Value(c) &= ~button;
                if (was == held) { *Raw::Changed(c) &= ~button; return true; }
                *Raw::Changed(c) |= button;
                Raw::AddStep(base, button, held, 0.f, StepDedupe | StepOntoFree | StepRetime);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // The shot's input history entry: the game sets this when the player clicks.
        static void SetAttack1StartRaw(uintptr_t c) {
            CSGOUserCmdPB* pb = Raw::Pb(c);
            if (pb->attack1_start_history_index < 0 && pb->input_history.current_size > 0) {
                pb->attack1_start_history_index = 0;
                pb->has_bits |= CSGOUSERCMDPB_BITS_ATTACK1_START_HISTORY_INDEX;
            }
        }

        // The time a shot of this command is fired at (AimPunch::At): the player tick + fraction
        // of the input history entry the attack starts on (attack1_start_history_index; not set
        // yet: entry 0, what Press / SetAttack1StartRaw put there). False without that entry.
        bool AttackTime(int& tick, float& frac) const {
            if (!cmd) return false;
            __try {
                CSGOUserCmdPB* pb = Raw::Pb(C());
                int n = pb->input_history.current_size;
                auto* rep = pb->input_history.rep;
                int i = pb->attack1_start_history_index >= 0 ? pb->attack1_start_history_index : 0;
                if (!rep || n <= 0 || n > kMaxSteps || i >= n) return false;
                CSGOInputHistoryEntryPB* e = rep->elements[i];
                if (!e || e->player_tick_count <= 0) return false;
                tick = e->player_tick_count; frac = e->player_tick_fraction;
                return std::isfinite(frac) && frac >= 0.f && frac < 1.f;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // ---- angles ----
        // Writes pitch (NaN = keep the command's) and yaw into the base command's angles
        // (+ has_bits); ViewHistory: every input history entry too; ViewStrip: strips the
        // subtick mouse deltas. prev = the angles before (the real view). False (nothing
        // written) if the command has no angles.
        bool SetViewAngles(float pitch, float yaw, int flags, Vector3* prev = nullptr) {
            if (!cmd) return false;
            __try {
                CSGOUserCmdPB* pb = Raw::Pb(C());
                CBaseUserCmdPB* base = pb->base;
                if (!base || !base->viewangles) return false;
                Touch();
                if (prev) *prev = Vector3(base->viewangles->x, base->viewangles->y, 0.f);
                if (std::isfinite(pitch)) base->viewangles->x = pitch;
                base->viewangles->y = yaw;
                base->viewangles->has_bits |= CMSGQANGLE_BITS_X | CMSGQANGLE_BITS_Y;
                base->has_bits |= CBASEUSERCMDPB_BITS_VIEWANGLES;
                if (flags & ViewHistory) {
                    int n = pb->input_history.current_size;
                    auto* rep = pb->input_history.rep;
                    if (rep && n > 0 && n <= kMaxSteps) {
                        for (int i = 0; i < n; ++i) {
                            CSGOInputHistoryEntryPB* e = rep->elements[i];
                            if (!e || !e->view_angles) continue;
                            if (std::isfinite(pitch)) e->view_angles->x = pitch;
                            e->view_angles->y = yaw;
                            e->view_angles->has_bits |= CMSGQANGLE_BITS_X | CMSGQANGLE_BITS_Y;
                            e->has_bits |= CSGOINPUTHISTORYENTRYPB_BITS_VIEW_ANGLES;
                        }
                    }
                }
                if (flags & ViewStrip) Raw::StripViewDeltas(base);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // If the base angles are (fromX, fromY): puts (toX, toY) there and into every input
        // history entry that also holds them. True if it replaced them.
        bool ReplaceViewAngles(float fromX, float fromY, float toX, float toY) {
            if (!cmd) return false;
            __try {
                CSGOUserCmdPB* pb = Raw::Pb(C());
                CBaseUserCmdPB* base = pb->base;
                if (!base || !base->viewangles) return false;
                if (!SameAngles(base->viewangles->x, base->viewangles->y, fromX, fromY)) return false;
                Touch();
                base->viewangles->x = toX;
                base->viewangles->y = toY;
                int n = pb->input_history.current_size;
                auto* rep = pb->input_history.rep;
                if (rep && n > 0 && n <= kMaxSteps) {
                    for (int i = 0; i < n; ++i) {
                        CSGOInputHistoryEntryPB* e = rep->elements[i];
                        if (!e || !e->view_angles) continue;
                        if (!SameAngles(e->view_angles->x, e->view_angles->y, fromX, fromY)) continue;
                        e->view_angles->x = toX;
                        e->view_angles->y = toY;
                    }
                }
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        bool StripViewDeltas() {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return false;
                Touch();
                Raw::StripViewDeltas(base);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // ---- movement ----
        // Analog forward / left (-1..1), as the player's keys would set them.
        bool SetMove(float forward, float left) {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return false;
                Touch();
                base->forwardmove = forward;
                base->leftmove    = left;
                base->has_bits |= CBASEUSERCMDPB_BITS_FORWARDMOVE | CBASEUSERCMDPB_BITS_LEFTMOVE;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // The command is sent with yaw sentYaw but must move like realYaw: Raw::FixMovement.
        // nextSentYaw: the yaw the next command will be sent with, if known (anti-aim), so the
        // button state already holds the keys of the next tick's frame.
        bool FixMovement(float realYaw, float sentYaw, float nextSentYaw = NAN) {
            if (!cmd) return false;
            __try {
                uintptr_t c = C();
                CBaseUserCmdPB* base = Raw::Base(c);
                if (!base) return false;
                Touch();
                Raw::FixMovement(c, base, realYaw, sentYaw, heldKeys, nextSentYaw);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // Replaces the player's movement for this tick: `keys` (movement key bits) held from
        // the start of the tick, forward / left (-1..1) to match, relative to the command's
        // current view yaw (Raw::ForceKeys). Call before anything else edits value / changed
        // of the movement keys; FixMovement / SyncKeys afterwards keep the keys. The next
        // command nobody forces gets the player's own keys back through SyncKeys. (Also valid
        // after FixMovement / SyncKeys / another SetMoveKeys on this command: they all keep
        // changed = previous keys ^ value, which is what ForceKeys reads back; the auto-strafe
        // calls it last.)
        bool SetMoveKeys(uint64_t keys, float forward, float left) {
            if (!cmd) return false;
            __try {
                uintptr_t c = C();
                CBaseUserCmdPB* base = Raw::Base(c);
                if (!base) return false;
                Touch();
                heldKeys = (int64_t)(keys & kMoveKeys);
                Raw::ForceKeys(c, base, keys, forward, left);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // For a command nobody rotated (anti-aim off or skipped this tick, menu open, eject):
        // if the previous command was rotated, the server still holds its keys, so steps at
        // when = 0 put the player's own keys back. Without this the first tick after anti-aim
        // (or a shot with it on) ran on the rotated keys. A no-op when nothing was rotated.
        bool SyncKeys() {
            if (!cmd) return false;
            __try {
                uintptr_t c = C();
                CBaseUserCmdPB* base = Raw::Base(c);
                if (!base) return false;
                uint64_t raw = *Raw::Value(c) & kMoveKeys;
                if (Raw::PrevSentKeys(c) == Raw::RawStartKeys(base, raw)) return false;
                Touch();
                Raw::RemapKeys(c, base, Raw::Rot{ 1.f, 0.f });
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // The movement keys the previous command left held (Raw::PrevSentKeys). Stays valid
        // after FixMovement / SetMoveKeys / SyncKeys: they keep changed = previous ^ value.
        uint64_t PrevSentKeys() const {
            if (!cmd) return 0;
            __try { return Raw::PrevSentKeys(C()); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
        }

        // ---- movement yaw per subtick segment (auto-strafe) ----
        // Objects for Raw::ApplyYawPlan: live steps that stay / objects free for angle steps /
        // kept steps SetMoveKeys would free (Raw::YawBudget).
        bool YawBudget(int& kept, int& avail, int& moveSteps) const {
            kept = avail = moveSteps = 0;
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                return base && Raw::YawBudget(base, kept, avail, moveSteps);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        // Raw::ApplyYawPlan: angle steps added, -1 if the plan did not fit (nothing changed).
        int ApplyYawPlan(const YawPlan& p, int maxTotal, float refYaw = NAN) {
            if (!cmd) return -1;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return -1;
                Touch();
                return Raw::ApplyYawPlan(base, p, maxTotal, refYaw);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
        }
        // Live steps now, and whether they pass the local copy of the server's check.
        bool GateOk(int& count) const {
            count = -1;
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                return base && Raw::GateOk(base, count);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // Snapshot / restore of what the auto-strafe edits (StepSnap): it edits only once a plan
        // is known to fit, and puts the command back as it was when the plan does not.
        bool SaveSteps(StepSnap& s) const {
            s.ok = false;
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base || !Raw::SaveSteps(C(), base, s)) return false;
                s.heldKeys = heldKeys;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { s.ok = false; return false; }
        }
        bool RestoreSteps(const StepSnap& s) {
            if (!cmd || !s.ok) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return false;
                Touch();
                Raw::RestoreSteps(C(), base, s);
                heldKeys = s.heldKeys;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        int KeptStepTimes(float* out, int max) const {
            if (!cmd) return 0;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                return base ? Raw::KeptStepTimes(base, out, max) : 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
        }

        // ---- other fields ----
        // Weapon switch by entity index (what "slot1" / "use" end up sending).
        bool SetWeaponSelect(int index) {
            if (!cmd) return false;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return false;
                Touch();
                base->weaponselect = index;
                base->has_bits |= CBASEUSERCMDPB_BITS_WEAPONSELECT;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // ---- CRC ----
        // Refresh the move CRC: CCSGOInput vtable[6](input, cmd), which re-serialises the
        // base command (verified: it reads cmd+0x40 -> base -> viewangles).
        void RefreshCrc() {
            if (!Ok()) return;
            __try {
                void** vt = *reinterpret_cast<void***>(input);
                using fn_t = void(__fastcall*)(void*, void*);
                reinterpret_cast<fn_t>(vt[6])(input, cmd);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        // Right after the original CreateMove (TickContext::Build): which live steps are the
        // game's, so Finish can tell ours apart.
        void NoteGameSteps() {
            nGameSteps = -1;
            if (!cmd) return;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return;
                auto& f = base->subtick_moves;
                int n = f.current_size;
                if (n < 0 || n > kMaxSteps || (n > 0 && !f.rep)) return;
                for (int i = 0; i < n; ++i) gameSteps[i] = f.rep->elements[i];
                nGameSteps = n;
            } __except (EXCEPTION_EXECUTE_HANDLER) { nGameSteps = -1; }
        }
        // The server drops every step of a command that fails its step check (Raw::GateOk):
        // our added steps that break it are dropped instead (Raw::EnforceGate), the game's kept.
        void EnforceGate() {
            if (!cmd || nGameSteps < 0) return;
            int r = 0;
            __try {
                CBaseUserCmdPB* base = Raw::Base(C());
                if (!base) return;
                r = Raw::EnforceGate(base, gameSteps, nGameSteps);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
            if (r > 0) {
                InterlockedIncrement(&g_gateFixed);
                InterlockedAdd(&g_gateDropped, r);
            } else if (r < 0) {
                InterlockedIncrement(&g_gateUnfixable);
            }
        }
        // End of hkCreateMove: one refresh covers every edit of this call (after the step check).
        void Finish() {
            if (dirty) { EnforceGate(); RefreshCrc(); dirty = false; }
        }
    };
}
