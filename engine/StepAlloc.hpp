#pragma once
#include <Windows.h>
#include <cstdint>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../interfaces/CUserCMD.hpp"

// New subtick step objects for a user command, made by the game's own protobuf code
// (engine/UserCmd.hpp uses them when a command has no spare object for a key step).
//
// The command's step list (CBaseUserCmdPB::subtick_moves) is a protobuf RepeatedPtrField.
// The game adds a step with the inlined add_subtick_moves(), found in client.dll (build of
// 2026-12, client+0xB58C5B, and the same code at +0xB60D9B):
//     field = base + 0x18
//     if (field->rep && field->current_size < field->rep->allocated_size)
//         step = field->rep->elements[field->current_size++];          // a spare object
//     else
//         step = AddOutOfLineHelper(field, CreateMaybeMessage<CSubtickMoveStep>(field->arena));
//   CreateMaybeMessage<CSubtickMoveStep>(Arena*)  client+0x4F8D00: arena null -> the game's
//       operator new(0x38) + the constructor (client+0x4F9DE0, writes the CSubtickMoveStep
//       vtable, client+0x1B2EC18 by RTTI); else allocated on the arena.
//   RepeatedPtrFieldBase::AddOutOfLineHelper(field, obj)  client+0x12345E0: grows the rep
//       when allocated_size == total_size (InternalExtend, on the field's arena), then
//       ++allocated_size and elements[current_size++] = obj. It assumes current_size ==
//       allocated_size (only called when no spare object is left).
// So a new object is the game's in every way: made by its allocator (or its arena), owned by
// the field (the field's destructor / the arena frees it, as it frees the objects the game
// added itself; Clear() keeps it as a spare). Nothing of ours is ever freed by the game and
// we never free anything: after an eject the objects stay with their commands.
//
// NewSpare appends one object as a SPARE (behind the live steps): current_size is set to
// allocated_size for the helper's call and put back after, so the objects in between keep
// their slots and the new one lands at index allocated_size.
//
// Fails closed: no match for the signature, a prologue that is not the expected one, or a
// new object whose vtable is not the one of the command's other step objects turns the
// allocator off (one log line) and the callers keep reusing spare objects only, as before.
// Game thread only (CreateMove), like every other edit of the command.
namespace StepAlloc {

    using tCreate = void*(__fastcall*)(void* arena);
    using tAdd    = void*(__fastcall*)(void* field, void* obj);

    // Objects a command may get in all (the server takes at most 32 steps per command).
    constexpr int kCap = 32;

    inline tCreate g_create = nullptr;
    inline tAdd    g_add    = nullptr;
    inline bool    g_tried  = false;          // Resolve ran (once, at the first need)
    inline bool    g_off    = false;          // failed closed
    inline void*   g_vtable = nullptr;        // CSubtickMoveStep vtable, from the first check
    inline volatile LONG g_made  = 0;         // objects made (tests: KsLine, scenario "steps")
    inline volatile LONG g_short = 0;         // a new object was wanted and none could be made

    // the add site: the spare check, then CreateMaybeMessage + AddOutOfLineHelper
    inline const char* kSiteSigs[] = {
        "48 8D 78 18 48 85 D2 74 ? 48 63 4F 08 3B 0A 7D ? 48 8B 54 CA 08 8D 41 01 89 47 08 EB ? 48 8B 0F E8 ? ? ? ? 48 8B D0 48 8B CF E8",
        "48 8D 70 18 48 85 C9 74 ? 48 63 56 08 3B 11 7D ? 48 8B 4C D1 08 8D 42 01 89 46 08 EB ? 48 8B 0E E8 ? ? ? ? 48 8B D0 48 8B CE E8",
    };
    constexpr int kSiteCreate = 0x21;         // E8 of CreateMaybeMessage in both
    constexpr int kSiteAdd    = 0x2C;         // E8 of AddOutOfLineHelper in both
    // prologues: CreateMaybeMessage of a 0x38-byte message; AddOutOfLineHelper
    inline const char* kCreateSig = "48 89 5C 24 10 57 48 83 EC 20 33 DB 48 8B F9 48 85 C9 75 ? B9 38 00 00 00 E8";
    inline const char* kAddSig    = "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 48 8B FA 48 8B 49 10 48 85 C9 74 ? 8B 01 3B 43 0C";

    inline bool Ok() { return g_create && g_add && !g_off; }

    inline void Off(const char* why) {
        if (g_off) return;
        g_off = true;
        Log::Warn("[usercmd] step allocator off (%s): commands only reuse their spare step objects", why);
    }

    inline bool Resolve() {
        if (g_tried) return Ok();
        g_tried = true;
        ULONGLONG t0 = GetTickCount64();
        uintptr_t mod = reinterpret_cast<uintptr_t>(GetModuleHandleA("client.dll"));
        uintptr_t site = 0;
        for (const char* s : kSiteSigs) if ((site = Pattern::Find("client.dll", s)) != 0) break;
        if (!mod || !site) { Off("add_subtick_moves site not found"); return false; }
        uintptr_t create = Pattern::Rel(site + kSiteCreate, 1, 5);
        uintptr_t add    = Pattern::Rel(site + kSiteAdd, 1, 5);
        if (!Pattern::InCode("client.dll", create) || !Pattern::InCode("client.dll", add) ||
            Pattern::FindIn(create, 0x40, kCreateSig) != create || Pattern::FindIn(add, 0x40, kAddSig) != add) {
            Off("CreateMaybeMessage / AddOutOfLineHelper prologue mismatch");
            return false;
        }
        g_create = reinterpret_cast<tCreate>(create);
        g_add    = reinterpret_cast<tAdd>(add);
        Log::Ok("[usercmd] step allocator: CreateMaybeMessage<CSubtickMoveStep> client+0x%llX, AddOutOfLineHelper client+0x%llX (%llu ms)",
                (unsigned long long)(create - mod), (unsigned long long)(add - mod), (unsigned long long)(GetTickCount64() - t0));
        return true;
    }

    // ---- the objects we made (dbg.no_spares: only these count as spares) ----
    // A pointer set without removal (an object lives as long as its command); full: no more
    // entries, which only affects the test switch. Cleared (ClearOurs) at every test run's
    // Start and on every map change (tests/Tests.hpp RunTick), so a freed object whose
    // address the game reuses for something else is not "ours" for long, and the set never
    // fills up over a session (T44 #12). After a clear, objects made earlier count as the
    // game's spares again (dbg.no_spares hides them): the allocator makes new ones as needed.
    constexpr int kSetSize = 8192;
    inline uintptr_t g_set[kSetSize] = {};
    inline int       g_setCount = 0;
    inline size_t SetSlot(uintptr_t p) { return (size_t)((p >> 4) * 0x9E3779B97F4A7C15ull >> 51) & (kSetSize - 1); }
    inline void Track(const void* o) {
        uintptr_t p = (uintptr_t)o;
        if (!p || g_setCount >= kSetSize / 2) return;
        for (size_t i = SetSlot(p), k = 0; k < (size_t)kSetSize; ++k, i = (i + 1) & (kSetSize - 1)) {
            if (g_set[i] == p) return;
            if (!g_set[i]) { g_set[i] = p; ++g_setCount; return; }
        }
    }
    inline void ClearOurs() {
        for (int i = 0; i < kSetSize; ++i) g_set[i] = 0;
        g_setCount = 0;
    }
    inline bool Ours(const void* o) {
        uintptr_t p = (uintptr_t)o;
        if (!p) return false;
        for (size_t i = SetSlot(p), k = 0; k < (size_t)kSetSize; ++k, i = (i + 1) & (kSetSize - 1)) {
            if (g_set[i] == p) return true;
            if (!g_set[i]) return false;
        }
        return false;
    }

    namespace detail {
        // A fault inside AddOutOfLineHelper after its ++allocated_size but before it stored the
        // object leaves slot [alloc] garbage behind a count that claims it (T44 #15): the next
        // spare reuse would hand the game a wild pointer. Roll the count back unless the slot
        // holds exactly our object (then the field owns it, a valid spare). Any fault reading
        // the field: nothing more can be done (the allocator is off after this anyway).
        inline void RollBack(RepeatedPtrField_t<CSubtickMoveStep>* f, int alloc, void* obj) {
            __try {
                auto* rep = f->rep;
                if (!rep || rep->allocated_size != alloc + 1) return;
                if (obj && rep->elements[alloc] == obj) return;
                rep->allocated_size = alloc;
                Log::Warn("[usercmd] step allocator: fault after the count went up, slot %d was not ours: count rolled back to %d", alloc, alloc);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        // the game's calls, with current_size put back whatever happens
        inline void* MakeSeh(RepeatedPtrField_t<CSubtickMoveStep>* f, int alloc, int n, bool& faulted) {
            faulted = false;
            void* obj = nullptr;
            __try {
                obj = g_create(f->arena);
                if (!obj) return nullptr;
                // the same class as the objects the command has (vtable of the first one)
                void* vt = *reinterpret_cast<void**>(obj);
                if (!g_vtable) {
                    void* ref = nullptr;
                    for (int i = 0; i < alloc && !ref; ++i) if (f->rep->elements[i]) ref = *reinterpret_cast<void**>(f->rep->elements[i]);
                    if (vt != ref) { Off(ref ? "new object's vtable differs from the command's steps" : "no step object to check against"); return nullptr; }
                    g_vtable = vt;
                } else if (vt != g_vtable) {
                    Off("new object's vtable changed");
                    return nullptr;
                }
                f->current_size = alloc;
                g_add(f, obj);
                f->current_size = n;
                return obj;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                f->current_size = n;
                faulted = true;
                RollBack(f, alloc, obj);
                return nullptr;
            }
        }
    }

    // How many more objects the field may get (0 with the allocator off).
    inline int Headroom(const RepeatedPtrField_t<CSubtickMoveStep>& f) {
        if (g_off || (g_tried && !Ok())) return 0;
        int alloc = f.rep ? f.rep->allocated_size : 0;
        return alloc < kCap ? kCap - alloc : 0;
    }

    // One new object behind the field's others, as a spare (cleared, current_size unchanged).
    // The rep may move (the helper grows it): re-read field.rep after. Null: none made.
    inline CSubtickMoveStep* NewSpare(RepeatedPtrField_t<CSubtickMoveStep>& f) {
        if (!Resolve()) { InterlockedIncrement(&g_short); return nullptr; }
        int n = f.current_size;
        int alloc = f.rep ? f.rep->allocated_size : 0;
        if (n < 0 || alloc < n || alloc >= kCap || (f.rep && f.total_size < alloc)) { InterlockedIncrement(&g_short); return nullptr; }
        // the first object is only made once its class can be checked against an existing one
        if (!g_vtable && !alloc) { InterlockedIncrement(&g_short); return nullptr; }
        bool faulted = false;
        void* obj = detail::MakeSeh(&f, alloc, n, faulted);
        if (faulted) { Off("fault in the game's allocator"); }
        if (!obj || !f.rep || f.rep->allocated_size != alloc + 1 || f.rep->elements[alloc] != obj) {
            InterlockedIncrement(&g_short);
            if (obj) Off("the helper did not append the object where expected");
            return nullptr;
        }
        Track(obj);
        InterlockedIncrement(&g_made);
        return reinterpret_cast<CSubtickMoveStep*>(obj);
    }
}
