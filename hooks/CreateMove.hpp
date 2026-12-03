#pragma once
#include <Windows.h>
#include <MinHook.h>
#include <cstddef>
#include "../debug/Log.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/patterns.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "../features/Movement.hpp"
#include "../features/AntiAim.hpp"
#include "../engine/Visibility.hpp"

// CCSGOInput::CreateMove (client.dll, verified on the 2026-11 build):
//   void* CreateMove(CCSGOInput* input, int slot, CUserCmd* cmd)
// Runs once per game tick on the game thread. Features that must act per tick
// (bhop, later aim/strafe) hook in here instead of Present.
//
// CUserCmd layout (checked against the binary's own field accesses):
//   +0x10 CSGOUserCmdPB  (has_bits @+0x20, input_history @+0x28, base @+0x40)
//   +0x58 CInButtonState (value @+0x60, changed @+0x68, scroll @+0x70)
namespace CUserCmdLayout {
    constexpr size_t kCsgoCmd       = 0x10;
    constexpr size_t kButtonValue   = 0x60;
    constexpr size_t kButtonChanged = 0x68;
    constexpr size_t kButtonScroll  = 0x70;
}
static_assert(offsetof(CSGOUserCmdPB, has_bits) == 0x10, "CSGOUserCmdPB layout changed");
static_assert(offsetof(CSGOUserCmdPB, base) == 0x30, "CSGOUserCmdPB layout changed");
static_assert(offsetof(CSGOUserCmdPB, attack1_start_history_index) == 0x3C, "CSGOUserCmdPB layout changed");
static_assert(offsetof(CBaseUserCmdPB, buttons_pb) == 0x38, "CBaseUserCmdPB layout changed");
static_assert(offsetof(CBaseUserCmdPB, viewangles) == 0x40, "CBaseUserCmdPB layout changed");

namespace CreateMove {

    using tCreateMove = void*(__fastcall*)(void* input, int slot, void* cmd);
    inline tCreateMove oCreateMove = nullptr;
    inline bool        g_installed = false;
    inline volatile LONG g_ticks   = 0;   // debug: ticks seen

    inline void* __fastcall hkCreateMove(void* input, int slot, void* cmd) {
        InterlockedIncrement(&g_ticks);
        // Pre-original: set inputs the game turns into a valid command itself.
        Movement::OnCreateMove();
        void* ret = oCreateMove(input, slot, cmd);
        // Post-original: edit the finished command (angles, movement), then refresh CRC.
        if (Movement::g_active) AntiAim::Run(input, cmd);   // g_active = focused + menu closed
        else AntiAim::g_active = false;
        // Line-of-sight for ESP / aimbot: the engine trace must run on the game thread.
        Visibility::Update();
        return ret;
    }

    // Creates the hook (enabled later by MH_EnableHook(MH_ALL_HOOKS)).
    inline bool Install() {
        uintptr_t fn = Pattern::Find("client.dll", CREATEMOVE_PATTERN);
        if (!fn) { Log::Warn("[createmove] pattern not found: per-tick features fall back to per-frame"); return false; }
        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(fn), reinterpret_cast<void*>(&hkCreateMove),
                                     reinterpret_cast<void**>(&oCreateMove));
        if (st != MH_OK) { Log::Error("[createmove] MH_CreateHook: %s", MH_StatusToString(st)); return false; }
        g_installed = true;
        Log::Ok("[createmove] hooked @ client+0x%llX",
                (unsigned long long)(fn - (uintptr_t)GetModuleHandleA("client.dll")));
        return true;
    }
}
