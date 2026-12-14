#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "Console.hpp"
#include "Seed.hpp"

// Server truth: every line the game logs, read through tier0's logging system. Offline the
// listen server runs in this process, so the server's own per-shot lines arrive here too.
// Used by the tests (tests/Script.hpp "truth on") and features/ShotLog.hpp; off (nothing
// registered, no cost) unless a test turns it on.
//
// Build 2000951 (resolver/NOTES.txt sec. 1a, static):
//   tier0 exports LoggingSystem_RegisterLoggingListener / LoggingSystem_UnregisterLoggingListener
//   (max 16 listeners in the current logging state). Dispatch calls listener vtable slot 0 =
//   ILoggingListener::Log(this, const LoggingContext_t*, const char* text); a message may come
//   in pieces (indentation chunks <= 200 chars), so lines are put together up to '\n'.
//   Lines can come from any thread (main / server).
// Fail closed:
//   - an export missing, the console missing (the probe needs it) or the register call
//     faulting: off, one log line; State() == Failed with Why().
//   - the listener's vtable has slot 0 = Handler and slots 1..15 = stubs returning 0, in
//     case the interface grew.
//   - Handler never blocks and never allocates: it copies the text into a fixed lock-free
//     ring (Vyukov bounded MPMC, used single-consumer); a full ring drops (Drops()).
//   - echo probe: Enable sends "echo __sdk_truth_<n>"; the line must come back within
//     kProbeTicks game ticks, else the listener is unregistered and State() == Failed.
//     The echo runs in the CLIENT's command buffer, so it only proves the listener gets the
//     client's lines: State() == Listening. Live (IsLive) needs a line only the server
//     writes: a FireBullets line that is not "[ client ]", or an H / S line. Until then
//     no Rec exists, and the tests see truth_ok 0.
//   - Disable (game thread: "truth off", probe failure, test end) never waits: it stops
//     accepting and unregisters. Shutdown (hooks/Hooks.hpp, on eject) also waits until no
//     thread is inside Handler; false (stay loaded) if that cannot be guaranteed.
//   - the ring is set up once and never reset while a producer may be in Push: a new
//     Enable only drains what is left in it (normal consumption), so a call still inside
//     Handler from before a Disable cannot corrupt a slot.
// Diagnostics (one run shows why the server lines are missing, the log of 12-04 on):
//   - on Listening: the echo's thread, and the client / server.dll values of
//     weapon_accuracy_logging and sv_csgo_shoot_assert_lagcompensation_error (LoggingCvars;
//     both are developmentonly + replicated: the server copy may not follow the client's).
//   - the first line from each new thread (up to 6), the first FireBullets line verbatim,
//     every line naming one of the two cvars (the console's answer to setting them, up to 8),
//     the first line that fails to parse.
//   - once: client FireBullets lines arrive (>= 3) but no server one, with the cvar values.
// Parsing (game thread, Pump): strict formats below; a changed format matches nothing and
// the tests' "truth_missing" / "seed_n" checks fail loudly.
//   F  "FireBullets @ %10f [ %s ]: inaccuracy=%f  spread=%f  max dispersion=%f  mode=%2i  vel=%10f  seed=%3i  %s"
//      (weapon_accuracy_logging 1; one per bullet the server fires, for EVERY player) -> a Rec;
//      the trailing %s goes to Rec::shooter (who fired: ShooterIs pairs a Rec to the local player)
//   H  "Head pos diff: %.4f - abs pos diff: %.4f - abs ang diff: %.4f %.4f %.4f"
//      (sv_csgo_shoot_assert_lagcompensation_error 1, log_verbosity Shooting detailed; only when
//      the client's target check differs by more than sv_csgo_shoot_lagcompensation_max_error)
//   S  "sv: ERROR: Shoot pos for player %s does not match, diff = %.3f. Using server position."
//   T  "Lag comp using target time [ #%d : %.3f ]" (fallback)   C  "Lag comp - clamping to sv_max_unlag"
//   G  "%s: CSBaseGunFire player %s using %s attack time %.4f [ #%d : %.3f ]" (history entry used;
//      its player name fills Rec::shooter when the F line had none)
// H/S/T/C/G lines ("context") belong to the shot whose F line is next to them: a context
// line goes to the newest Rec if that came at most one tick earlier and lacks the field,
// else it waits (up to kPendTicks) for the next F line. Shots of one player are >= 4 ticks
// apart for every gun, so the two cases never mix. A second context line for a field the
// waiting context already has (its F line was lost) counts an orphan and starts over.
namespace ServerLog {

    enum State : int { Off = 0, Probing, Live, Failed, Listening };   // Listening: echo back, no server line yet
    enum LcMode : int { LcNone = 0, LcHistory, LcTarget, LcClamped };

    struct Rec {
        int     tick;                    // game tick the F line was read
        double  time;                    // server time printed
        float   inacc, spread, maxDisp, vel;
        int     mode;
        int32_t seed;
        bool    client;                  // the bracket said "client" (not the server's line)
        bool    lc;                      // an H line: the head check differed
        float   lcHead, lcPos, lcAng;    // head / abs origin / largest abs angle difference
        bool    shootErr;                // an S line
        float   shootDiff;
        int     lcMode;                  // LcMode (G line = history, T = target time, C = clamped)
        char    usingTxt[16];            // the G line's "using %s" word
        char    shooter[32];             // who fired: the F line's trailing text, else the G line's player ("" unknown)
    };

    constexpr uint32_t kSlots      = 1024;   // ring slots (power of two)
    constexpr uint32_t kSlotText   = 240;    // text bytes per slot (longer pieces take several)
    constexpr int      kProbeTicks = 64;
    constexpr int      kPendTicks  = 4;
    constexpr int      kRecs       = 128;

    struct Slot { std::atomic<uint32_t> seq; uint32_t tid; uint32_t len; char text[kSlotText]; };

    inline Slot                  g_ring[kSlots];
    inline std::atomic<uint32_t> g_head{ 0 };
    inline uint32_t              g_tail = 0;          // game thread
    inline std::atomic<long>     g_drops{ 0 }, g_inLog{ 0 }, g_calls{ 0 };
    inline std::atomic<bool>     g_accept{ false };

    inline State       g_state = Off;
    inline bool        g_registered = false;
    inline bool        g_ringInit = false;            // slots' seq set up (once: never while a producer may push)
    inline char        g_why[160] = "";
    inline char        g_token[40] = "";
    inline int         g_probeTick = -1;
    inline int         g_lastPump = -1;
    using tListenerFn = void(__cdecl*)(void* listener);
    inline tListenerFn g_unreg = nullptr;

    // counters (since Enable; game thread writes, the debug line reads)
    inline long g_lines = 0, g_nFire = 0, g_nClient = 0, g_nHead = 0, g_nShoot = 0, g_nTarget = 0, g_nClamp = 0,
                g_nGunFire = 0, g_nOrphan = 0, g_nParseFail = 0;

    inline State       Get()  { return g_state; }
    // A server-side line came in (see the top): Recs exist only then.
    inline bool        IsLive() { return g_state == Live; }
    // The listener gets lines (the echo came back): Listening or Live.
    inline bool        IsListening() { return g_state == Listening || g_state == Live; }
    inline const char* Why()  { return g_why; }
    inline long        Drops() { return g_drops.load(std::memory_order_relaxed); }
    inline const char* StateName() {
        switch (g_state) {
            case Probing: return "probing"; case Listening: return "listening (no server line yet)";
            case Live: return "live"; case Failed: return "FAILED"; default: return "off";
        }
    }

    // Who fired a Rec: 1 = `name`, 0 = someone else, -1 unknown (no name in the lines).
    inline int ShooterIs(const Rec& r, const char* name) {
        if (!r.shooter[0] || !name || !name[0]) return -1;
        return _stricmp(r.shooter, name) == 0 ? 1 : 0;
    }

    // ---- cvar read-back (the "truth on" cvars) ----
    // A ConVar's handle is found by its registration, as features/Movement.hpp does for
    // sv_subtick_movement_view_angles: lea rdx,"<name>" with a lea rcx,<handle> within 32
    // bytes after (or before) it; [handle+8] -> data, the value at +0x58 (a bool here). Both
    // copies are read: client.dll and server.dll (the listen server; -1 when not loaded,
    // e.g. online). Found handles are kept per module base.
    struct CvarState { int client = -1, server = -1; };

    namespace cvar {
        struct Slot { char module[16]; char name[64]; uintptr_t base; uintptr_t handle; };
        inline Slot g_slots[8] = {};
        inline int  g_n = 0;

        // Exact "<name>\0" strings (preceded by 0) in the image, up to `max`. SEH: POD only.
        inline int FindStrings(uintptr_t b, uintptr_t e, const char* name, size_t len, uintptr_t* out, int max) {
            int k = 0;
            __try {
                const uint8_t* p = reinterpret_cast<const uint8_t*>(b);
                size_t sz = e - b;
                for (size_t i = 1; i + len <= sz && k < max; ) {
                    const void* hit = memchr(p + i, (uint8_t)name[0], sz - len - i + 1);
                    if (!hit) break;
                    i = (size_t)(reinterpret_cast<const uint8_t*>(hit) - p);
                    if (p[i - 1] == 0 && memcmp(p + i, name, len) == 0) out[k++] = b + i;
                    ++i;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            return k;
        }

        inline uintptr_t Find(const char* module, const char* name) {
            Pattern::Range img = Pattern::Image(module);
            if (!img.begin) return 0;
            uintptr_t strs[4];
            int ns = FindStrings(img.begin, img.end, name, strlen(name) + 1, strs, 4);
            if (!ns) return 0;
            uintptr_t handle = 0;
            // anchored on 8D (rarer than the REX byte 48): lea rdx,[rip+X] = 48 8D 15 X
            Pattern::ForEach(module, "8D 15 ? ? ? ?", [&](uintptr_t m) {
                uintptr_t a = m - 1;
                if (Read<uint8_t>(a) != 0x48) return true;
                uintptr_t t = a + 7 + Read<int32_t>(a + 3);
                bool hit = false;
                for (int i = 0; i < ns && !hit; ++i) hit = t == strs[i];
                if (!hit) return true;
                uintptr_t l = Pattern::FindIn(a + 7, 32, "48 8D 0D");
                if (!l) l = Pattern::FindIn(a - 32, 32, "48 8D 0D");
                uintptr_t h = l ? l + 7 + Read<int32_t>(l + 3) : 0;
                if (h >= img.begin && h < img.end) { handle = h; return false; }
                return true;
            });
            return handle;
        }

        inline int ReadBool(uintptr_t handle) {
            __try {
                uintptr_t d = *reinterpret_cast<uintptr_t*>(handle + 8);
                if (!d) return -1;
                return *reinterpret_cast<uint8_t*>(d + 0x58) ? 1 : 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
        }

        // -1: module not loaded, cvar not found or unreadable.
        inline int Value(const char* module, const char* name) {
            uintptr_t base = (uintptr_t)GetModuleHandleA(module);
            if (!base) return -1;
            Slot* s = nullptr;
            for (int i = 0; i < g_n && !s; ++i)
                if (!_stricmp(g_slots[i].module, module) && !strcmp(g_slots[i].name, name)) s = &g_slots[i];
            if (!s) {
                if (g_n >= (int)(sizeof(g_slots) / sizeof(g_slots[0]))) return -1;
                s = &g_slots[g_n++];
                strncpy_s(s->module, module, _TRUNCATE);
                strncpy_s(s->name, name, _TRUNCATE);
                s->base = 0;
            }
            if (s->base != base) {                       // first time, or the module was reloaded
                s->base = base;
                s->handle = Find(module, name);
                if (!s->handle) Log::Warn("[truth] %s: registration of %s not found (value unknown)", module, name);
            }
            return s->handle ? ReadBool(s->handle) : -1;
        }
    }

    // Game thread (the first call per module scans it once, some ms).
    inline CvarState ReadCvar(const char* name) {
        CvarState v;
        v.client = cvar::Value("client.dll", name);
        v.server = cvar::Value("server.dll", name);
        return v;
    }

    // The two cvars "truth on" sets, as text ("weapon_accuracy_logging client=1 server=0, ...";
    // -1 = unknown). True when both SERVER copies read 1 (what the server's lines need).
    inline bool LoggingCvars(char* out, size_t cap) {
        CvarState a = ReadCvar("weapon_accuracy_logging");
        CvarState b = ReadCvar("sv_csgo_shoot_assert_lagcompensation_error");
        if (out && cap)
            snprintf(out, cap, "weapon_accuracy_logging client=%d server=%d, sv_csgo_shoot_assert_lagcompensation_error client=%d server=%d",
                     a.client, a.server, b.client, b.server);
        return a.server == 1 && b.server == 1;
    }

    namespace detail {
        // ---- producer side (any thread): no locks, no allocation, no C++ objects to unwind ----
        inline void Push(uint32_t tid, const char* s, uint32_t n) {
            uint32_t pos = g_head.load(std::memory_order_relaxed);
            for (;;) {
                Slot& sl = g_ring[pos & (kSlots - 1)];
                uint32_t seq = sl.seq.load(std::memory_order_acquire);
                int32_t dif = (int32_t)(seq - pos);
                if (dif == 0) {
                    if (g_head.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                        sl.tid = tid; sl.len = n;
                        memcpy(sl.text, s, n);
                        sl.seq.store(pos + 1, std::memory_order_release);
                        return;
                    }
                } else if (dif < 0) {
                    g_drops.fetch_add(1, std::memory_order_relaxed);   // full: never wait
                    return;
                } else {
                    pos = g_head.load(std::memory_order_relaxed);
                }
            }
        }
        inline bool CopyText(const char* text, char* out, uint32_t cap, uint32_t& n) {
            __try { n = (uint32_t)strnlen(text, cap); memcpy(out, text, n); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { n = 0; return false; }
        }
        // ILoggingListener::Log (vtable slot 0)
        inline void __fastcall Handler(void* self, const void* ctx, const char* text) {
            (void)self; (void)ctx;
            g_inLog.fetch_add(1, std::memory_order_acq_rel);
            if (text && g_accept.load(std::memory_order_acquire)) {
                g_calls.fetch_add(1, std::memory_order_relaxed);
                uint32_t tid = GetCurrentThreadId();
                char buf[kSlotText];
                uint32_t off = 0;
                bool cut = true;                           // stays true only if all 8 slots were full
                for (int k = 0; k < 8; ++k) {              // at most 8 slots (~1.9 KB) per call
                    uint32_t n = 0;
                    if (!CopyText(text + off, buf, kSlotText, n) || !n) { cut = false; break; }
                    Push(tid, buf, n);
                    if (n < kSlotText) { cut = false; break; }
                    off += n;
                }
                // the rest is dropped: end the line here, or the next message would be glued
                // onto the partial one (an empty line from an exact fit is skipped by Emit)
                if (cut) Push(tid, "\n", 1);
            }
            g_inLog.fetch_sub(1, std::memory_order_acq_rel);
        }
        inline uintptr_t __fastcall Stub(void*, void*, void*, void*) { return 0; }

        struct Listener { void** vt; };
        inline void*    g_vtable[16] = {};
        inline Listener g_listener{ nullptr };

        inline bool CallSeh(tListenerFn f, void* l) {
            __try { f(l); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // ---- consumer side (game thread) ----
        struct Part { uint32_t tid; int len; int tick; char buf[1024]; };
        inline Part g_parts[8];

        inline Rec  g_recs[kRecs];
        inline int  g_recHead = 0, g_recTail = 0;    // [tail, head) not taken yet
        inline int  g_lastRec = -1;                  // index of the newest Rec (context after F)
        inline Rec  g_pend{};                        // context waiting for its F line
        inline bool g_pendAny = false;
        inline int  g_pendTick = -1;

        inline float AngAbs(float a) { return fabsf(Seed::AngleNormalize(a)); }
        inline bool After(const char* s, const char* key, float& v) {
            const char* p = strstr(s, key);
            if (!p) return false;
            char* e = nullptr;
            v = strtof(p + strlen(key), &e);
            return e && e != p + strlen(key) && std::isfinite(v);
        }
        inline bool AfterI(const char* s, const char* key, long& v) {
            const char* p = strstr(s, key);
            if (!p) return false;
            char* e = nullptr;
            v = strtol(p + strlen(key), &e, 10);
            return e && e != p + strlen(key);
        }

        // Where a context line's field goes: the newest Rec (F came first, <= 1 tick ago,
        // field still empty) or the pending context.
        // The waiting context for a new field: a fresh one if none waits or the waiting one
        // already has that field (its F line never came: an orphan).
        inline Rec& Pending(int tick, bool taken) {
            if (g_pendAny && taken) { ++g_nOrphan; g_pendAny = false; }
            if (!g_pendAny) { g_pend = Rec{}; g_pendAny = true; g_pendTick = tick; }
            return g_pend;
        }
        inline Rec& Target(int tick, bool Rec::* has) {
            if (g_lastRec >= 0) {
                Rec& r = g_recs[g_lastRec];
                if (tick - r.tick <= 1 && tick >= r.tick && !(r.*has)) return r;
            }
            return Pending(tick, g_pendAny && (g_pend.*has));
        }
        inline Rec& TargetMode(int tick) {
            if (g_lastRec >= 0) {
                Rec& r = g_recs[g_lastRec];
                if (tick - r.tick <= 1 && tick >= r.tick && r.lcMode == LcNone) return r;
            }
            return Pending(tick, g_pendAny && g_pend.lcMode != LcNone);
        }

        // ---- diagnostics (per Enable; see the top) ----
        inline bool     g_loggedFire = false, g_loggedFail = false, g_warnedClientOnly = false;
        inline int      g_cvarLines = 0;
        inline uint32_t g_tids[6] = {};
        inline int      g_nTids = 0;
        inline uint32_t g_lineTid = 0;                   // thread of the line being handled (Emit)

        inline void ParseFail(const char* s) {
            ++g_nParseFail;
            if (!g_loggedFail) { g_loggedFail = true; Log::Warn("[truth] first line that failed to parse: \"%.200s\"", s); }
        }
        // A server-only line arrived: Listening -> Live.
        inline void ServerSeen(const char* what) {
            if (g_state != Listening) return;
            g_state = Live;
            Log::Ok("[truth] first server-side line (%s, thread %lu): server truth live", what, (unsigned long)g_lineTid);
        }
        inline void CopyWord(char* out, size_t cap, const char* s, const char* stop) {
            while (*s == ' ' || *s == '\t') ++s;
            size_t i = 0;
            while (s[i] && i + 1 < cap && (!stop || strncmp(s + i, stop, strlen(stop)))) { out[i] = s[i]; ++i; }
            while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\t' || out[i - 1] == '\r')) --i;
            out[i] = 0;
        }

        inline void ParseLine(const char* s, int tick) {
            ++g_lines;
            if (const char* p = strstr(s, "FireBullets @")) {
                if (!g_loggedFire) { g_loggedFire = true; Log::Info("[truth] first FireBullets line (thread %lu): \"%.220s\"", (unsigned long)g_lineTid, s); }
                Rec r{};
                r.tick = tick;
                long mode = 0, seed = 0;
                bool ok = sscanf_s(p, "FireBullets @ %lf", &r.time) == 1 &&
                          After(p, "inaccuracy=", r.inacc) && After(p, "spread=", r.spread) &&
                          After(p, "max dispersion=", r.maxDisp) && AfterI(p, "mode=", mode) &&
                          After(p, "vel=", r.vel) && AfterI(p, "seed=", seed);
                if (!ok) { ParseFail(s); return; }
                r.mode = (int)mode; r.seed = (int32_t)seed;
                if (const char* q = strstr(p, "seed=")) {          // the trailing %s: who fired
                    char* e = nullptr;
                    strtol(q + 5, &e, 10);
                    if (e) CopyWord(r.shooter, sizeof(r.shooter), e, nullptr);
                }
                if (const char* b = strchr(p, '[')) {
                    while (*++b == ' ') {}
                    r.client = !strncmp(b, "client", 6);
                }
                if (r.client) { ++g_nClient; return; }
                ++g_nFire;
                ServerSeen("FireBullets");
                if (g_pendAny && tick - g_pendTick <= kPendTicks) {
                    r.lc = g_pend.lc; r.lcHead = g_pend.lcHead; r.lcPos = g_pend.lcPos; r.lcAng = g_pend.lcAng;
                    r.shootErr = g_pend.shootErr; r.shootDiff = g_pend.shootDiff;
                    r.lcMode = g_pend.lcMode; memcpy(r.usingTxt, g_pend.usingTxt, sizeof(r.usingTxt));
                    if (!r.shooter[0]) memcpy(r.shooter, g_pend.shooter, sizeof(r.shooter));
                }
                g_pendAny = false;
                if (g_recHead - g_recTail >= kRecs) ++g_recTail;          // nobody took them: drop the oldest
                int idx = g_recHead % kRecs;
                g_recs[idx] = r;
                g_lastRec = idx;
                ++g_recHead;
                return;
            }
            if (const char* p = strstr(s, "Head pos diff:")) {
                float h = 0.f, po = 0.f, a0 = 0.f, a1 = 0.f, a2 = 0.f;
                if (sscanf_s(p, "Head pos diff: %f - abs pos diff: %f - abs ang diff: %f %f %f", &h, &po, &a0, &a1, &a2) != 5) {
                    ParseFail(s); return;
                }
                ++g_nHead;
                ServerSeen("Head pos diff");
                Rec& r = Target(tick, &Rec::lc);
                r.lc = true; r.lcHead = fabsf(h); r.lcPos = fabsf(po);
                float a = AngAbs(a0); if (AngAbs(a1) > a) a = AngAbs(a1); if (AngAbs(a2) > a) a = AngAbs(a2);
                r.lcAng = a;
                return;
            }
            if (strstr(s, "Shoot pos for player") && strstr(s, "does not match")) {
                float d = 0.f;
                if (!After(s, "diff =", d)) { ParseFail(s); return; }
                ++g_nShoot;
                ServerSeen("Shoot pos");
                Rec& r = Target(tick, &Rec::shootErr);
                r.shootErr = true; r.shootDiff = d;
                return;
            }
            if (strstr(s, "Lag comp using target time")) {
                ++g_nTarget;
                Rec& r = TargetMode(tick);
                r.lcMode = LcTarget;
                return;
            }
            if (strstr(s, "Lag comp - clamping to sv_max_unlag")) {
                ++g_nClamp;
                Rec& r = TargetMode(tick);
                r.lcMode = LcClamped;
                return;
            }
            if (const char* p = strstr(s, "CSBaseGunFire player")) {
                const char* u = strstr(p, " using ");
                if (!u) { ParseFail(s); return; }
                ++g_nGunFire;
                Rec& r = TargetMode(tick);
                r.lcMode = LcHistory;
                if (!r.shooter[0]) CopyWord(r.shooter, sizeof(r.shooter), p + 20, " using ");   // "CSBaseGunFire player" = 20
                u += 7;
                int i = 0;
                while (u[i] && u[i] != ' ' && i < (int)sizeof(r.usingTxt) - 1) { r.usingTxt[i] = u[i]; ++i; }
                r.usingTxt[i] = 0;
                return;
            }
        }

        inline void Line(const char* s, int tick);

        inline void Emit(Part& p, int n) {           // the first n chars of p are a line
            char line[1024];
            int m = n < (int)sizeof(line) - 1 ? n : (int)sizeof(line) - 1;
            memcpy(line, p.buf, m);
            line[m] = 0;
            if (m && line[m - 1] == '\r') line[m - 1] = 0;
            int rest = p.len - n;
            if (rest > 0 && p.buf[n] == '\n') { ++n; --rest; }
            if (rest > 0) memmove(p.buf, p.buf + n, rest);
            p.len = rest > 0 ? rest : 0;
            g_lineTid = p.tid;
            if (line[0]) Line(line, p.tick);
        }
        inline void Piece(uint32_t tid, const char* s, int n, int tick) {
            Part* p = nullptr;
            for (auto& q : g_parts) if (q.len > 0 && q.tid == tid) { p = &q; break; }
            if (!p) for (auto& q : g_parts) if (q.len == 0) { p = &q; break; }
            if (!p) {                                   // 8 threads mid-line: flush the oldest
                p = &g_parts[0];
                for (auto& q : g_parts) if (q.tick < p->tick) p = &q;
                Emit(*p, p->len);
            }
            if (p->len == 0) p->tick = tick;
            p->tid = tid;
            for (int i = 0; i < n; ++i) {
                if (p->len >= (int)sizeof(p->buf) - 1) Emit(*p, p->len);
                p->buf[p->len++] = s[i];
                if (s[i] == '\n') { Emit(*p, p->len - 1); p->tick = tick; }
            }
        }
    }

    // Stops taking lines and unregisters. Never waits (game thread: "truth off", probe
    // failure, test end); a call still inside Handler finishes its Push into the ring, which
    // the next Enable drains. False if the unregister faulted (the listener stays registered).
    inline bool Disable() {
        using namespace detail;
        g_accept.store(false, std::memory_order_release);
        bool ok = true;
        if (g_registered) {
            if (!g_unreg || !CallSeh(g_unreg, &g_listener)) {
                Log::Error("[truth] LoggingSystem_UnregisterLoggingListener faulted");
                ok = false;
            } else g_registered = false;
        }
        if (g_state == Live || g_state == Probing || g_state == Listening) g_state = Off;
        return ok;
    }

    // Waits (up to waitMs) until nobody was inside Handler for 20 ms in a row (like
    // InFlight::WaitIdle). Only for Shutdown: it sleeps.
    inline bool WaitIdle(DWORD waitMs) {
        ULONGLONG start = GetTickCount64(), quiet = 0;
        while (GetTickCount64() - start < waitMs) {
            if (g_inLog.load(std::memory_order_acquire) == 0) {
                if (!quiet) quiet = GetTickCount64();
                if (GetTickCount64() - quiet >= 20) return true;
            } else quiet = 0;
            Sleep(1);
        }
        return false;
    }

    inline void FailWith(const char* why) {
        strncpy_s(g_why, why, _TRUNCATE);
        Log::Warn("[truth] server truth off: %s", why);
        g_state = Failed;
    }

    // Register (if not yet) and start the echo probe. Game thread. False = failed at once.
    inline bool Enable() {
        using namespace detail;
        if (g_state == Live || g_state == Probing || g_state == Listening) return true;
        g_why[0] = 0;
        HMODULE t0 = GetModuleHandleA("tier0.dll");
        auto reg = t0 ? reinterpret_cast<tListenerFn>(GetProcAddress(t0, "LoggingSystem_RegisterLoggingListener")) : nullptr;
        auto unreg = t0 ? reinterpret_cast<tListenerFn>(GetProcAddress(t0, "LoggingSystem_UnregisterLoggingListener")) : nullptr;
        if (!reg || !unreg) { FailWith("tier0 LoggingSystem_(Un)RegisterLoggingListener export missing"); return false; }
        if (!Console::Ok()) { FailWith("console commands unavailable (the echo probe needs them)"); return false; }
        if (!g_registered) {
            if (!g_ringInit) {
                // never registered before: no producer exists, the ring can be set up
                for (uint32_t i = 0; i < kSlots; ++i) g_ring[i].seq.store(i, std::memory_order_relaxed);
                g_head.store(0, std::memory_order_relaxed);
                g_tail = 0;
                g_ringInit = true;
            } else {
                // a call from before the last Disable may still be pushing: never reset the
                // slots, only drain what is ready (normal consumption)
                for (int k = 0; k < (int)kSlots; ++k) {
                    Slot& sl = g_ring[g_tail & (kSlots - 1)];
                    if (sl.seq.load(std::memory_order_acquire) != g_tail + 1) break;
                    sl.seq.store(g_tail + kSlots, std::memory_order_release);
                    ++g_tail;
                }
            }
            for (auto& q : g_parts) q.len = 0;
            g_recHead = g_recTail = 0; g_lastRec = -1; g_pendAny = false;
            g_vtable[0] = reinterpret_cast<void*>(&Handler);
            for (int i = 1; i < 16; ++i) g_vtable[i] = reinterpret_cast<void*>(&Stub);
            g_listener.vt = g_vtable;
            g_unreg = unreg;
            g_accept.store(true, std::memory_order_release);
            if (!CallSeh(reg, &g_listener)) {
                g_accept.store(false, std::memory_order_release);
                FailWith("LoggingSystem_RegisterLoggingListener faulted");
                return false;
            }
            g_registered = true;
        }
        g_accept.store(true, std::memory_order_release);
        g_lines = g_nFire = g_nClient = g_nHead = g_nShoot = g_nTarget = g_nClamp = g_nGunFire = g_nOrphan = g_nParseFail = 0;
        g_drops.store(0); g_calls.store(0);
        g_loggedFire = g_loggedFail = g_warnedClientOnly = false;
        g_cvarLines = 0; g_nTids = 0;
        snprintf(g_token, sizeof(g_token), "__sdk_truth_%08lX", (unsigned long)(GetTickCount() ^ (GetCurrentProcessId() << 12)));
        g_state = Probing;
        g_probeTick = -1;
        Console::ExecF("echo %s", g_token);
        Log::Info("[truth] listener registered (game thread %lu), probe \"%s\" sent", GetCurrentThreadId(), g_token);
        return true;
    }

    inline void detail::Line(const char* s, int tick) {
        // diagnostics: the first line of each thread, the console's answers about the cvars
        bool newTid = true;
        for (int i = 0; i < g_nTids && newTid; ++i) newTid = g_tids[i] != g_lineTid;
        if (newTid && g_nTids < (int)(sizeof(g_tids) / sizeof(g_tids[0]))) {
            g_tids[g_nTids++] = g_lineTid;
            Log::Info("[truth] first line from thread %lu: \"%.160s\"", (unsigned long)g_lineTid, s);
        }
        if (g_cvarLines < 8 && (strstr(s, "weapon_accuracy_logging") || strstr(s, "sv_csgo_shoot_assert_lagcompensation_error"))) {
            ++g_cvarLines;
            Log::Info("[truth] cvar line (thread %lu): \"%.200s\"", (unsigned long)g_lineTid, s);
        }
        if (g_state == Probing && strstr(s, g_token)) {
            g_state = Listening;
            char cv[200];
            bool svOk = LoggingCvars(cv, sizeof(cv));
            Log::Ok("[truth] echo probe came back after %d tick(s) on thread %lu: listening, waiting for a server-side line",
                    g_probeTick >= 0 ? tick - g_probeTick : 0, (unsigned long)g_lineTid);
            if (svOk) Log::Info("[truth] %s", cv);
            else      Log::Warn("[truth] %s (the server's lines need both server copies = 1)", cv);
            return;
        }
        if (g_state == Listening || g_state == Live) ParseLine(s, tick);
    }

    // Once per game tick (features/ShotLog.hpp Tick): drain the ring, put lines together,
    // parse them, run the probe's clock.
    inline void Pump(int tick) {
        using namespace detail;
        if (!g_registered || tick == g_lastPump) return;
        g_lastPump = tick;
        for (int k = 0; k < (int)kSlots; ++k) {
            Slot& sl = g_ring[g_tail & (kSlots - 1)];
            if (sl.seq.load(std::memory_order_acquire) != g_tail + 1) break;
            char tmp[kSlotText];
            uint32_t n = sl.len <= kSlotText ? sl.len : kSlotText, tid = sl.tid;
            memcpy(tmp, sl.text, n);
            sl.seq.store(g_tail + kSlots, std::memory_order_release);
            ++g_tail;
            Piece(tid, tmp, (int)n, tick);
        }
        // a piece with no '\n' for 2 ticks is a line of its own
        for (auto& q : g_parts) if (q.len > 0 && tick - q.tick >= 2) Emit(q, q.len);
        if (g_pendAny && tick - g_pendTick > kPendTicks) { ++g_nOrphan; g_pendAny = false; }
        // the 12-04 signature: the client's FireBullets lines come, the server's never do
        if (!g_warnedClientOnly && g_nClient >= 3 && g_nFire == 0) {
            g_warnedClientOnly = true;
            char cv[200];
            LoggingCvars(cv, sizeof(cv));
            Log::Warn("[truth] %ld client FireBullets lines but no server one (state %s, %ld lines, %ld parse fails): %s",
                      g_nClient, StateName(), g_lines, g_nParseFail, cv);
        }
        if (g_state == Probing) {
            if (g_probeTick < 0 || tick < g_probeTick) g_probeTick = tick;   // also: the tick restarted (map change)
            else if (tick - g_probeTick > kProbeTicks) {
                Disable();
                char why[120];
                snprintf(why, sizeof(why), "the echo probe did not come back within %d ticks (listener not called)", kProbeTicks);
                FailWith(why);
            }
        }
    }

    // The oldest Rec read at least one tick ago (so context lines after its F line are in).
    inline bool Pop(int tick, Rec& out) {
        using namespace detail;
        if (g_recTail >= g_recHead) return false;
        const Rec& r = g_recs[g_recTail % kRecs];
        if (tick - r.tick < 1 && tick >= r.tick) return false;
        out = r;
        if (g_lastRec == g_recTail % kRecs) g_lastRec = -1;
        ++g_recTail;
        return true;
    }

    // Eject (hooks/Hooks.hpp Shutdown): must run before the DLL is freed.
    inline bool Shutdown() {
        if (!g_ringInit) return true;                      // never registered
        bool ok = Disable();
        if (!WaitIdle(1000)) ok = false;
        if (ok) Log::Ok("[truth] listener unregistered");
        else    Log::Error("[truth] listener could not be removed safely");
        return ok;
    }
}
