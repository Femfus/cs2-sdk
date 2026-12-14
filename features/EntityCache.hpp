#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "EntityList.hpp"
#include "../engine/GameState.hpp"

// One walk of the entity list per frame, shared by ESP, glow and the aimbot.
//
// Update() runs at the top of Present (render thread). Everything in g_players is only
// valid for the rest of that frame and only on that thread. The game thread (CreateMove)
// gets a lock-free view through g_slotPawn: the pawn of every alive, non-dormant other
// player by controller slot, or 0.
struct CachedPlayer {
    int       slot;        // controller index 1..64
    uintptr_t controller;
    uintptr_t pawn;
    int       team;
    int       health;
    int       armor;
    bool      alive;
    bool      dormant;
    bool      enemy;       // team differs from the local player (true when there is no local pawn)
    Vector3   origin;
    char      name[32];    // m_iszPlayerName, truncated, always 0-terminated
};

namespace EntityCache {

    inline CachedPlayer g_players[64];
    inline int          g_count           = 0;   // other players that have a pawn
    inline uintptr_t    g_localPawn       = 0;
    inline int          g_localTeam       = -1;

    inline std::atomic<uintptr_t> g_slotPawn[65] = {};
    inline std::atomic<ULONGLONG> g_updatedMs{ 0 };   // last Update (GetTickCount64)

    // The game thread must not use g_slotPawn once Present stopped refreshing it (minimized,
    // ejecting): the raw pointers may have been freed since.
    inline bool Fresh(ULONGLONG maxAgeMs = 500) {
        ULONGLONG t = g_updatedMs.load(std::memory_order_acquire);
        return t && GetTickCount64() - t <= maxAgeMs;
    }
    inline void ClearSlots() {
        for (auto& s : g_slotPawn) s.store(0, std::memory_order_relaxed);
        g_updatedMs.store(0, std::memory_order_release);
    }

    inline void Update(uintptr_t client_base) {
        g_count = 0;
        g_localPawn       = GetLocalPawn(client_base);
        g_localTeam       = g_localPawn ? Read<uint8_t>(g_localPawn + EO::m_iTeamNum) : -1;

        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = 0;
            bool usable = false;
            uintptr_t ctrl = client_base ? GetEntityByIndex(client_base, i) : 0;
            if (ctrl) pawn = GetPawnFromController(client_base, ctrl);

            if (pawn && pawn != g_localPawn) {
                CachedPlayer& p = g_players[g_count++];
                p.slot       = i;
                p.controller = ctrl;
                p.pawn       = pawn;
                p.team       = Read<uint8_t>(pawn + EO::m_iTeamNum);
                p.health     = Read<int32_t>(pawn + EO::m_iHealth);
                p.armor      = Read<int32_t>(pawn + EO::m_ArmorValue);
                p.alive      = IsAlive(pawn);
                p.dormant    = IsDormant(pawn);
                // deathmatch / FFA (mp_teammates_are_enemies 1): everyone is an enemy
                p.enemy      = g_localTeam < 0 || GameState::IsEnemyTeam(p.team, g_localTeam);
                p.origin     = GetAbsOrigin(pawn);

                struct Name { char s[32]; };
                Name n = Read<Name>(ctrl + EO::m_iszPlayerName);
                n.s[31] = 0;
                for (int k = 0; k < 32; ++k) p.name[k] = n.s[k];

                usable = p.alive && !p.dormant;
            }
            g_slotPawn[i].store(usable ? pawn : 0, std::memory_order_relaxed);
        }
        g_updatedMs.store(GetTickCount64(), std::memory_order_release);
    }

    // Alive, non-dormant players other than the local one. Usage:
    //   for (const CachedPlayer& p : EntityCache::Alive()) ...
    struct AliveRange {
        struct It {
            int i;
            bool operator!=(const It& o) const { return i != o.i; }
            const CachedPlayer& operator*() const { return g_players[i]; }
            It& operator++() { ++i; Skip(); return *this; }
            void Skip() { while (i < g_count && (!g_players[i].alive || g_players[i].dormant)) ++i; }
        };
        It begin() const { It it{ 0 }; it.Skip(); return it; }
        It end()   const { return It{ g_count }; }
    };
    inline AliveRange Alive() { return {}; }
}
