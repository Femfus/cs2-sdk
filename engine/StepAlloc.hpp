#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>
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
// The class check. Every new object's vtable must be the CSubtickMoveStep one, learned once:
//   - from the command's own step objects (the game's), when the field has any; or
//   - from the RTTI, when it has none (a CS2 that has had no keyboard / mouse input since it
//     started sends commands with no step object at all: before this, held keys of the tests
//     got no step and walked 0.0 units until someone pressed a key in CS2). Resolve looks up
//     the type descriptor ".?AVCSubtickMoveStep@@" in client.dll's data sections, the one
//     complete object locator naming it (signature 1, offset 0, its own RVA right) and the
//     one vtable whose slot -1 points at that locator, its first slots in client.dll's code.
//     Not found / not unique: no RTTI vtable, and the first object waits for a game one (the
//     old behaviour; tests/Tests.hpp reports that as ENV). A new object made with no game
//     object to compare must have exactly that vtable. When the field does have game objects,
//     they decide as before, and an RTTI vtable that differs from theirs is dropped (logged).
//
// Fails closed: no match for the signature, a prologue that is not the expected one, or a
// new object whose vtable is not the one of the command's other step objects (or, with none,
// the RTTI one) turns the allocator off (one log line) and the callers keep reusing spare
// objects only, as before. Game thread only (CreateMove), like every other edit of the command.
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
    inline void*   g_rttiVt = nullptr;        // the same, found by RTTI at Resolve (null: not found)
    inline volatile LONG g_made  = 0;         // objects made (tests: KsLine, scenario "steps")
    inline volatile LONG g_short = 0;         // a new object was wanted and none could be made
    inline volatile LONG g_noClass = 0;       // ... because the field had none and there is no RTTI vtable (tests: ENV)
    inline volatile LONG g_byRtti = 0;        // g_vtable learned from the RTTI one (no game object to compare)
    // Test-only (scenario "steps", case fresh): the command's own objects are not used to learn
    // the vtable, as in a CS2 that has never had input (tests/Tests.hpp DbgReset clears it).
    inline bool    g_dbgNoRef = false;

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

    constexpr const char* kRttiName = ".?AVCSubtickMoveStep@@";

    namespace detail {
        struct Sec { uintptr_t b, e; bool x; };
        // client.dll's sections (x: executable), into a fixed array (no C++ objects: SEH below)
        inline int Sections(uintptr_t mod, Sec* out, int max) {
            auto* nt  = Pattern::Nt(mod);
            auto* sec = IMAGE_FIRST_SECTION(nt);
            int k = 0;
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections && k < max; ++i, ++sec) {
                if (!(sec->Characteristics & IMAGE_SCN_MEM_READ) || !sec->Misc.VirtualSize) continue;
                out[k++] = { mod + sec->VirtualAddress, mod + sec->VirtualAddress + sec->Misc.VirtualSize,
                             (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 };
            }
            return k;
        }
        inline bool InSec(const Sec* s, int n, uintptr_t p, bool exec) {
            for (int i = 0; i < n; ++i) if (s[i].x == exec && p >= s[i].b && p < s[i].e) return true;
            return false;
        }
        // The vtable of the class with this RTTI name (MSVC x64 layout), or null when there is
        // not exactly one: type descriptor (name at +0x10) in a data section; complete object
        // locator {1, 0, cd, td RVA, hierarchy RVA, own RVA} in a data section; vtable = the slot
        // after a pointer to that locator, its first four slots in a code section.
        inline void* RttiVtableRaw(uintptr_t mod, const char* name, int& cands) {
            cands = 0;
            Sec s[32];
            int ns = Sections(mod, s, 32);
            size_t nl = strlen(name);
            uintptr_t td = 0;
            for (int i = 0; i < ns && !td; ++i) {
                if (s[i].x) continue;
                for (uintptr_t p = s[i].b; p + nl + 1 <= s[i].e; ++p) {
                    p = (uintptr_t)memchr((const void*)p, name[0], s[i].e - p);
                    if (!p || p + nl + 1 > s[i].e) break;
                    if (!memcmp((const void*)p, name, nl + 1) && p - 0x10 >= s[i].b) { td = p - 0x10; break; }
                }
            }
            if (!td) return nullptr;
            uint32_t tdRva = (uint32_t)(td - mod);
            void* vt = nullptr;
            for (int i = 0; i < ns; ++i) {
                if (s[i].x) continue;
                for (uintptr_t p = (s[i].b + 3) & ~(uintptr_t)3; p + 24 <= s[i].e; p += 4) {
                    const uint32_t* c = (const uint32_t*)p;
                    if (c[3] != tdRva || c[0] != 1 || c[1] != 0 || c[5] != (uint32_t)(p - mod)) continue;
                    for (int j = 0; j < ns; ++j) {
                        if (s[j].x) continue;
                        for (uintptr_t q = (s[j].b + 7) & ~(uintptr_t)7; q + 8 + 32 <= s[j].e; q += 8) {
                            if (*(const uintptr_t*)q != p) continue;
                            const uintptr_t* v = (const uintptr_t*)(q + 8);
                            bool code = true;
                            for (int k = 0; k < 4 && code; ++k) code = InSec(s, ns, v[k], true);
                            if (!code) continue;
                            if (++cands == 1) vt = (void*)v;
                        }
                    }
                }
            }
            return cands == 1 ? vt : nullptr;
        }
        inline void* RttiVtable(uintptr_t mod, const char* name, int& cands) {
            __try { return RttiVtableRaw(mod, name, cands); }
            __except (EXCEPTION_EXECUTE_HANDLER) { cands = -1; return nullptr; }
        }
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
        int cands = 0;
        g_rttiVt = detail::RttiVtable(mod, kRttiName, cands);
        if (g_rttiVt) Log::Ok("[usercmd] step allocator: CSubtickMoveStep vtable client+0x%llX by RTTI",
                              (unsigned long long)((uintptr_t)g_rttiVt - mod));
        else Log::Warn("[usercmd] step allocator: CSubtickMoveStep vtable not found by RTTI (%d candidates): a command's first step object waits for one of the game's", cands);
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
                // (or, with none, the RTTI one: NewSpare only gets here then if there is one)
                void* vt = *reinterpret_cast<void**>(obj);
                if (!g_vtable) {
                    void* ref = nullptr;
                    if (!g_dbgNoRef)
                        for (int i = 0; i < alloc && !ref; ++i) if (f->rep->elements[i]) ref = *reinterpret_cast<void**>(f->rep->elements[i]);
                    if (ref) {
                        if (vt != ref) { Off("new object's vtable differs from the command's steps"); return nullptr; }
                        if (g_rttiVt && g_rttiVt != ref) {
                            Log::Warn("[usercmd] step allocator: RTTI vtable %p differs from the game's step objects' %p: not used", g_rttiVt, ref);
                            g_rttiVt = nullptr;
                        }
                    } else {
                        if (!g_rttiVt || vt != g_rttiVt) { Off(g_rttiVt ? "new object's vtable is not CSubtickMoveStep's (RTTI)" : "no step object to check against"); return nullptr; }
                        InterlockedIncrement(&g_byRtti);
                    }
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
        // the first object is only made once its class can be checked: against an existing one,
        // or the RTTI vtable when the field has none (or dbg: its own are not to be used)
        if (!g_vtable && (!alloc || g_dbgNoRef) && !g_rttiVt) {
            InterlockedIncrement(&g_short); InterlockedIncrement(&g_noClass); return nullptr;
        }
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
