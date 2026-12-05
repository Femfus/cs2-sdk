#pragma once
#include <Windows.h>
#include <cstdint>
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "../offsets/offsets.hpp"
#include "../features/EntityList.hpp"
#include "UserCmd.hpp"
#include "../interfaces/ShootPos.hpp"

// Per-tick context (ROADMAP O3): what every per-tick feature needs, read once per
// CreateMove call right after the original has built the command, instead of each
// feature calling ClientBase / GetLocalPawn / GetActiveWeapon / dwViewAngles itself.
// Passed by reference to Movement, Ragebot, Aimbot, AntiAim, Visibility, ShotLog and the
// test runner; Lua's on_createmove (Phase 6) gets the same.
//
// Game thread only, valid for the call that built it. Nothing here changes during the
// call: the features edit the command, not the pawn, and the only camera write (legit
// aimbot, non-silent) comes after everything that reads `view`.
struct TickContext {
    uintptr_t    client     = 0;      // client.dll base
    uintptr_t    controller = 0;      // local player controller
    uintptr_t    pawn       = 0;      // local pawn (0 = none)
    bool         alive      = false;  // pawn alive
    Vector3      eye{};               // pawn origin + view offset
    // Where the server fires this command's shot from (interfaces/ShootPos.hpp: the weapon
    // services' shoot-position history at the shot's player time - interp). shootOk false:
    // unavailable / outside the history, shootPos = eye then.
    Vector3      shootPos{};
    bool         shootOk    = false;
    Vector3      view{};              // camera angles (dwViewAngles): the real view
    uintptr_t    weapon     = 0;      // active weapon
    int          weaponDef  = -1;     // its item definition index, -1 none
    int          tick       = -1;     // the command's client_tick, -1 unreadable
    bool         newTick    = false;  // first call of this client_tick (CreateMove runs per frame too)
    bool         active     = false;  // features may act: focused and menu closed, or a test run
    UserCmd::Cmd cmd;                 // the command being built (edits + the one CRC refresh)

    TickContext() = default;
    TickContext(const TickContext&) = delete;
    TickContext& operator=(const TickContext&) = delete;

    // After the original CreateMove. `lastTick`: the tick of the previous call (updated).
    void Build(void* input, void* usercmd, bool isActive, int& lastTick) {
        cmd.input = input;
        cmd.cmd   = usercmd;
        cmd.dirty = false;
        active    = isActive;
        client     = Offsets::ClientBase();
        controller = GetLocalController(client);
        pawn       = GetLocalPawn(client, controller);
        alive      = pawn && IsAlive(pawn);
        if (pawn) {
            eye       = GetAbsOrigin(pawn) + Read<Vector3>(pawn + EO::m_vecViewOffset);
            weapon    = GetActiveWeapon(client, pawn);
            weaponDef = GetWeaponDefIndex(weapon);
        }
        shootPos = eye;
        shootOk  = alive && controller && ShootPos::Compute(pawn, controller, usercmd, eye, shootPos);
        view    = client ? Read<Vector3>(client + offsets::client::dwViewAngles) : Vector3{};
        tick    = cmd.Tick();
        newTick = tick != lastTick;
        lastTick = tick;
    }
};
