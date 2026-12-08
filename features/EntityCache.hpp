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
    bool      enemy;       // team differs from the local player (true when there is no local pawn;
                           // spectating: differs from the observed player's, false with none)
    bool      observed;    // the player the local player spectates (ESP draws no box on it)
    Vector3   origin;
    char      name[32];    // m_iszPlayerName, truncated, always 0-terminated
};

namespace EntityCache {

    inline CachedPlayer g_players[64];
    inline int          g_count           = 0;   // other players that have a pawn
    inline uintptr_t    g_localPawn       = 0;
    inline int          g_localTeam       = -1;

    inline std::atomic<uintptr_t> g_slotPawn[65] = {};

    // Spectating (dead or on the spectator team). Schema offsets resolved by Ragebot::Resolve (0 =
    // not in the schema: no observed player, the old behaviour):
    //   CCSPlayerController::m_hObserverPawn  -> the observer pawn (C_CSObserverPawn)
    //   C_BasePlayerPawn::m_pObserverServices -> CPlayer_ObserverServices::m_hObserverTarget
    inline uintptr_t m_hObserverPawn = 0, m_pObserverServices = 0, m_hObserverTarget = 0;
    inline uintptr_t g_observedPawn  = 0;   // the pawn the local player spectates, 0 none
    inline int       g_refTeam       = -1;  // the team "enemy" is measured against (-1: no local player)
    inline bool      g_spectator     = false;   // local team spectator / unassigned

    // The observer target of a pawn's observer services (0 none).
    inline uintptr_t ObserverTarget(uintptr_t client_base, uintptr_t pawn) {
        if (!pawn || !m_pObserverServices || !m_hObserverTarget) return 0;
        uintptr_t os = Read<uintptr_t>(pawn + m_pObserverServices);
        return os ? GetEntityFromHandle(client_base, Read<uint32_t>(os + m_hObserverTarget)) : 0;
    }

    inline void Update(uintptr_t client_base) {
        g_count = 0;
        uintptr_t localCtrl = GetLocalController(client_base);
        g_localPawn       = GetLocalPawn(client_base, localCtrl);
        g_localTeam       = g_localPawn ? Read<uint8_t>(g_localPawn + EO::m_iTeamNum) : -1;
        // the controller's team (the pawn's can lag a team switch / be gone on the spectator team)
        if (localCtrl) {
            int ct = Read<uint8_t>(localCtrl + EO::m_iTeamNum);
            if (ct >= 1 && ct <= 3) g_localTeam = ct;
        }
        // spectating: the observer pawn's target, else (dead, first frames) the local pawn's own
        g_observedPawn = 0;
        if (localCtrl && (!g_localPawn || !IsAlive(g_localPawn))) {
            uintptr_t obs = m_hObserverPawn ? GetEntityFromHandle(client_base, Read<uint32_t>(localCtrl + m_hObserverPawn)) : 0;
            g_observedPawn = ObserverTarget(client_base, obs);
            if (!g_observedPawn) g_observedPawn = ObserverTarget(client_base, g_localPawn);
            if (g_observedPawn == g_localPawn) g_observedPawn = 0;
        }
        // on the spectator team (1) / unassigned (0) nobody is "our" enemy: enemy relative to the
        // observed player's team; with no observed player, nobody is an enemy (team colours).
        // Before, every player counted as an enemy there (no team of ours to match).
        g_spectator = g_localTeam == 0 || g_localTeam == 1;
        g_refTeam = g_localTeam;
        if (g_spectator) {
            int ot = g_observedPawn ? Read<uint8_t>(g_observedPawn + EO::m_iTeamNum) : -1;
            g_refTeam = (ot == 2 || ot == 3) ? ot : -2;   // -2: nobody is an enemy
        }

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
                p.enemy      = g_refTeam == -1 || (g_refTeam != -2 && GameState::IsEnemyTeam(p.team, g_refTeam));
                p.observed   = g_observedPawn && pawn == g_observedPawn;
                p.origin     = GetAbsOrigin(pawn);

                struct Name { char s[32]; };
                Name n = Read<Name>(ctrl + EO::m_iszPlayerName);
                n.s[31] = 0;
                for (int k = 0; k < 32; ++k) p.name[k] = n.s[k];

                usable = p.alive && !p.dormant;
            }
            g_slotPawn[i].store(usable ? pawn : 0, std::memory_order_relaxed);
        }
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
