#pragma once
// Included by tests/Scenarios.hpp (SDK_TESTS only), before BuildScenario. T52: the "env"
// scenario, a self-check of the pinned environment (tests/Tests.hpp kPinned, sent by Start for
// every run, this one too). tests/README.md "Pinned environment".
// The SDK has no convar reader, so the pinned values are read back through what they do:
//   timescale   game ticks per wall-clock second == 64 (host_timescale 1)          54..74
//   gravity     the local player's vertical speed change per air tick of a jump in place:
//               sv_gravity 800 = -12.5 per tick                                   760..840 u/s^2
//   jump        the first air tick's vertical speed (sv_jump_impulse 301.99, less up to a tick
//               of gravity)                                                        270..310
//   bot_join    an enemy bot is there or joins within 10 s of bot_add
//   bot_move    told to walk (bot_ignore_players 1; bot_stop 0, the script verb "botmove on"),
//               the bot reaches 80 u/s within 8 s (bot_stop / bot_freeze / bot_zombie, game mode)
// A mismatch is [ENV] (the environment is not what the suite was written for), never PASS and
// never a project FAIL: it says which value looks wrong, so a frozen-bots session shows up first.
// Limits provisional (not measured in game yet).
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace Tests {
namespace Env {

    struct EnvState {
        // timescale
        ULONGLONG t0 = 0;
        int       tick0 = -1, lastTick = -1, ticks = 0;
        // gravity / jump
        bool      jumped = false, air = false;
        int       airTick = -1, prevTick = -1;
        float     prevVz = 0.f, firstVz = 0.f;
        std::vector<float> dvz;
        ULONGLONG jumpAt = 0;
        // bots
        ULONGLONG lastAdd = 0;
        int       botSlot = 0, botTick = -1, sampled = 0, dormant = 0;
        Vector3   botPrev{};
        bool      botHave = false, botJoined = false;
        float     botSpMax = 0.f;
    };

    inline uintptr_t EnemyBot(uintptr_t local, int& slot) {
        int team = Read<uint8_t>(local + EO::m_iTeamNum);
        for (int i = 1; i <= 64; ++i) {
            uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (p && p != local && Read<uint8_t>(p + EO::m_iTeamNum) != team && IsAlive(p)) { slot = i; return p; }
        }
        slot = 0;
        return 0;
    }

    inline void BuildEnv(Run& r) {
        auto st = std::make_shared<EnvState>();
        r.cleanup = { "bot_ignore_players 0; bot_stop 1" };   // bot_move walks the bot: the pin's still bots again
        // 0 ready: alive, the freeze time over (the pin's mp_freezetime 0 counts from the next round)
        r.steps.push_back({ "ready", [](Run& r) -> Res {
            if (!Console::Ok()) return r.Failf("console commands unavailable (see the [console] line at injection)");
            // bots that are already there do not come at us during the jump (the pin has them still
            // and not shooting; bot_move below walks one with bot_ignore_players 1)
            if (r.First()) r.Cmd("bot_ignore_players 1");
            RoundState rs = ReadRound(r.client);
            if (r.local && IsAlive(r.local) && rs.ok && !rs.freeze) return Next;
            if (r.StepMs() > 25000) {
                r.envFail = true;
                return r.Failf("no live local player out of the freeze time after 25 s (alive %d, rules %s, freeze %d)",
                               r.local && IsAlive(r.local), rs.ok ? "ok" : "unreadable", rs.freeze);
            }
            return Wait;
        }, 30000 });
        // 1 timescale: game ticks over 2 s of wall clock
        r.steps.push_back({ "timescale", [st](Run& r) -> Res {
            if (r.First()) { st->t0 = GetTickCount64(); st->tick0 = r.tick; st->lastTick = r.tick; st->ticks = 0; return Wait; }
            if (r.tick != st->lastTick) { ++st->ticks; st->lastTick = r.tick; }
            ULONGLONG ms = GetTickCount64() - st->t0;
            if (ms < 2000) return Wait;
            double rate = st->ticks * 1000.0 / ms;
            if (rate >= 54.0 && rate <= 74.0)
                r.AddCheck(true, "env: timescale: %.1f game ticks per wall second (54..74: host_timescale 1)", rate);
            else
                r.Env("env: timescale: %.1f game ticks per wall second, want 64 (54..74): host_timescale not 1, or the game is starved", rate);
            return Next;
        }, 5000 });
        // 2 gravity / jump: one jump in place, the vertical speed per air tick
        r.steps.push_back({ "jump", [st](Run& r) -> Res {
            if (r.First()) {
                Hold(0);
                st->jumped = st->air = false; st->dvz.clear(); st->prevTick = -1; st->airTick = -1;
                return Wait;
            }
            if (!r.local || !IsAlive(r.local)) { r.Env("env: gravity: no live local player"); Hold(0); return Next; }
            ULONGLONG now = GetTickCount64();
            bool ground = Grounded(r.local);
            if (!st->jumped) {
                if (!ground || Speed2D(Velocity(r.local)) > 5.f) {
                    if (r.StepMs() > 4000) { r.Env("env: gravity: not standing still on the ground within 4 s (jump not tried)"); return Next; }
                    return Wait;
                }
                Hold(UserCmd::IN_JUMP);
                st->jumped = true; st->jumpAt = now;
                return Wait;
            }
            if (!ground) {
                if (!st->air) { Hold(0); st->air = true; }   // let go once up: one jump
                if (r.tick != st->prevTick) {
                    float vz = Velocity(r.local).z;
                    if (st->airTick < 0) { st->airTick = r.tick; st->firstVz = vz; }
                    else if (r.tick == st->prevTick + 1) st->dvz.push_back(vz - st->prevVz);
                    st->prevTick = r.tick; st->prevVz = vz;
                }
                if (now - st->jumpAt < 2000) return Wait;
            } else if (!st->air) {
                if (now - st->jumpAt < 1000) return Wait;   // the jump not taken yet
            }
            Hold(0);
            if (!st->air) { r.Env("env: gravity: holding jump did not leave the ground within 1 s (stamina / a ceiling?)"); return Next; }
            if (st->dvz.size() < 8) {
                r.Env("env: gravity: only %zu consecutive air ticks sampled (< 8): jump too short (a ceiling?)", st->dvz.size());
                return Next;
            }
            std::vector<float> d = st->dvz;
            std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
            float g = -d[d.size() / 2] * 64.f;
            if (g >= 760.f && g <= 840.f)
                r.AddCheck(true, "env: gravity: %.0f u/s^2 from %zu air ticks (760..840: sv_gravity 800)", g, st->dvz.size());
            else
                r.Env("env: gravity: %.0f u/s^2 from %zu air ticks, want 800 (760..840): sv_gravity not pinned?", g, st->dvz.size());
            if (st->firstVz >= 270.f && st->firstVz <= 310.f)
                r.AddCheck(true, "env: jump: first air tick up speed %.1f (270..310: sv_jump_impulse 301.99)", st->firstVz);
            else
                r.Env("env: jump: first air tick up speed %.1f, want ~302 (270..310): sv_jump_impulse / gravity not pinned?", st->firstVz);
            return Next;
        }, 8000 });
        // 3 bot_join: an enemy bot there, or added
        r.steps.push_back({ "bot_join", [st](Run& r) -> Res {
            int slot = 0;
            if (EnemyBot(r.local, slot)) {
                st->botSlot = slot;
                r.AddCheck(true, "env: bot_join: an enemy bot is in the game (slot %d)%s", slot, st->lastAdd ? " after bot_add" : "");
                st->botJoined = true;
                return Next;
            }
            ULONGLONG now = GetTickCount64();
            if (now - st->lastAdd > 2000) {
                int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
                st->lastAdd = now;
                r.Cmd(team == 2 ? "bot_add_ct" : "bot_add_t");
            }
            if (r.StepMs() < 10000) return Wait;
            r.Env("env: bot_join: no enemy bot 10 s after bot_add (bot_quota / bot_join_team / game mode; bots stuck out of the game?)");
            return Next;
        }, 12000 });
        // 4 bot_move: the bot walks its route when told to
        r.steps.push_back({ "bot_move", [st](Run& r) -> Res {
            if (!st->botJoined) { r.Env("env: bot_move: no bot to check (bot_join above)"); return Next; }
            if (r.First()) {
                r.Cmd("bot_ignore_players 1; bot_stop 0");
                st->botHave = false; st->botSpMax = 0.f; st->sampled = st->dormant = 0; st->botTick = -1;
                return Wait;
            }
            int slot = 0;
            uintptr_t p = EnemyBot(r.local, slot);
            if (p && r.tick != st->botTick) {
                if (IsDormant(p)) { ++st->dormant; st->botHave = false; }
                else {
                    Vector3 o = GetAbsOrigin(p);
                    if (st->botHave && slot == st->botSlot && r.tick == st->botTick + 1) {
                        float s = Dist2D(o, st->botPrev) * 64.f;
                        if (s < 400.f) st->botSpMax = fmaxf(st->botSpMax, s);   // not a teleport / respawn
                        ++st->sampled;
                    }
                    st->botPrev = o; st->botHave = true; st->botSlot = slot;
                }
                st->botTick = r.tick;
            }
            if (st->botSpMax >= 80.f) {
                r.AddCheck(true, "env: bot_move: the bot walks when told to (%.0f u/s >= 80 after %.1f s)", st->botSpMax, r.StepMs() / 1000.0);
                return Next;
            }
            if (r.StepMs() < 8000) return Wait;
            if (st->sampled < 32)
                r.Env("env: bot_move: the bot was not visible long enough to tell (%d ticks sampled, %d dormant)", st->sampled, st->dormant);
            else
                r.Env("env: bot_move: BOTS FROZEN: told to walk (bot_ignore_players 1; bot_stop 0), the bot made %.0f u/s max in 8 s (< 80; "
                      "bot_stop / bot_freeze / bot_zombie, or the game mode: restart CS2 if the pin does not help)", st->botSpMax);
            return Next;
        }, 10000 });
    }

}   // namespace Env
}   // namespace Tests
