#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "Log.hpp"

// Built-in profiler (ROADMAP O1).
//
//   PROFILE_ZONE("esp", "render");          // times the rest of the enclosing scope
//
// Each zone keeps a lock-free sum / max / call count. Report() prints, once a second,
// one line per thread with every zone's average and worst time in microseconds:
//
//   prof render: frame 140us (max 410) | cache 12 (31) esp 85 (210) menu 30 (95) ...
//
// "frame" / "tick" are the totals of our own work per Present / per CreateMove; the
// budget is 300us per frame and 100us per tick (ROADMAP Phase 5). Compiled out with
// SDK_PROFILE 0 (defaults to the debug console setting).
//
// A zone can be averaged per call of another zone instead of its own (PROFILE_ZONE_PER):
// "rage hc 12/dec" is the hit chance's time per ragebot decision, however many times it
// ran in one. Such a zone prints as "name avg/<per zone> (max of one call)".
#ifndef SDK_PROFILE
#define SDK_PROFILE SDK_DEBUG_CONSOLE
#endif

namespace Profile {

    struct Zone {
        const char* name   = nullptr;
        const char* thread = nullptr;
        std::atomic<int64_t> sum{ 0 };     // QPC ticks
        std::atomic<int64_t> max{ 0 };
        std::atomic<int32_t> calls{ 0 };
        Zone* per = nullptr;               // average per call of this zone instead (set once)

        void Add(int64_t t, bool countCall) {
            sum.fetch_add(t, std::memory_order_relaxed);
            int64_t m = max.load(std::memory_order_relaxed);
            while (t > m && !max.compare_exchange_weak(m, t, std::memory_order_relaxed)) {}
            if (countCall) calls.fetch_add(1, std::memory_order_relaxed);
        }
    };

    constexpr int kMaxZones = 32;
    inline Zone             g_zones[kMaxZones];
    inline std::atomic<int> g_count{ 0 };

    inline int64_t Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
    inline double  UsPerTick() {
        static const double us = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1e6 / (double)f.QuadPart; }();
        return us;
    }

    // Called once per call site (function-local static), so registration is not hot.
    inline Zone* Register(const char* name, const char* thread) {
        int i = g_count.fetch_add(1);
        if (i >= kMaxZones) return nullptr;
        g_zones[i].name = name;
        g_zones[i].thread = thread;
        return &g_zones[i];
    }
    // Register, averaged per call of `per` (Zone::per).
    inline Zone* RegisterPer(const char* name, const char* thread, Zone* per) {
        Zone* z = Register(name, thread);
        if (z) z->per = per;
        return z;
    }

    // Times from construction to End() / destruction. countCall=false adds time without
    // counting a call; note that max is then per piece. For work split around the game's
    // own code, time the pieces yourself and call Zone::Add once (see hkCreateMove).
    class Scope {
    public:
        explicit Scope(Zone* z, bool countCall = true) : z_(z), count_(countCall), t0_(z ? Now() : 0) {}
        ~Scope() { End(); }
        void End() { if (z_) { z_->Add(Now() - t0_, count_); z_ = nullptr; } }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    private:
        Zone* z_; bool count_; int64_t t0_;
    };

    // One line per thread, then reset. Call once a second (Debug::Tick does).
    inline void Report() {
#if SDK_PROFILE
        int n = g_count.load();
        if (n > kMaxZones) n = kMaxZones;
        const char* done[8] = {}; int nd = 0;
        for (int i = 0; i < n; ++i) {
            const char* th = g_zones[i].thread;
            if (!th) continue;
            bool seen = false;
            for (int k = 0; k < nd; ++k) if (!strcmp(done[k], th)) seen = true;
            if (seen || nd >= 8) continue;
            done[nd++] = th;

            // this thread's zones, taken (and reset) first: a "per" zone divides by
            // another zone's calls of the same second
            int32_t c[kMaxZones] = {}; int64_t s[kMaxZones] = {}, mx[kMaxZones] = {};
            for (int j = i; j < n; ++j) {
                Zone& z = g_zones[j];
                if (!z.thread || strcmp(z.thread, th)) continue;
                c[j] = z.calls.exchange(0); s[j] = z.sum.exchange(0); mx[j] = z.max.exchange(0);
            }
            char line[700]; int o = snprintf(line, sizeof(line), "prof %s:", th);
            bool first = true, any = false;
            for (int j = i; j < n && o < (int)sizeof(line) - 48; ++j) {
                Zone& z = g_zones[j];
                if (!z.thread || strcmp(z.thread, th) || !c[j]) continue;
                any = true;
                int pj = z.per ? (int)(z.per - g_zones) : -1;
                int32_t div = (pj >= 0 && pj < n && c[pj]) ? c[pj] : c[j];
                double avg = s[j] * UsPerTick() / div, worst = mx[j] * UsPerTick();
                if (pj >= 0 && pj < n && c[pj])
                    o += snprintf(line + o, sizeof(line) - o, " %s %.0f/%s (%.0f)", z.name, avg, g_zones[pj].name, worst);
                else
                    o += snprintf(line + o, sizeof(line) - o, first ? " %s %.0fus (max %.0f) |" : " %s %.0f (%.0f)",
                                  z.name, avg, worst);
                first = false;
            }
            if (any) Log::Info("%s", line);
        }
#endif
    }
}

#if SDK_PROFILE
#define PROFILE_CAT2(a, b) a##b
#define PROFILE_CAT(a, b) PROFILE_CAT2(a, b)
// The first zone registered for a thread is printed first: make it that thread's total.
#define PROFILE_ZONE(name, thread)                                                            \
    static Profile::Zone* PROFILE_CAT(_pz, __LINE__) = Profile::Register(name, thread);       \
    Profile::Scope PROFILE_CAT(_ps, __LINE__)(PROFILE_CAT(_pz, __LINE__))
#define PROFILE_ZONE_PTR(var, name, thread) static Profile::Zone* var = Profile::Register(name, thread)
// A zone averaged per call of the zone `perZone` (a Zone*, e.g. from PROFILE_ZONE_PTR).
#define PROFILE_ZONE_PER(name, thread, perZone)                                               \
    static Profile::Zone* PROFILE_CAT(_pz, __LINE__) = Profile::RegisterPer(name, thread, perZone); \
    Profile::Scope PROFILE_CAT(_ps, __LINE__)(PROFILE_CAT(_pz, __LINE__))
#else
#define PROFILE_ZONE(name, thread) ((void)0)
#define PROFILE_ZONE_PTR(var, name, thread) static Profile::Zone* var = nullptr
#define PROFILE_ZONE_PER(name, thread, perZone) ((void)0)
#endif
