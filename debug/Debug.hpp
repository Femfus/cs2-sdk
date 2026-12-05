#pragma once
#include <cmath>
#include "Log.hpp"
#include "../menu/Menu.hpp"
#include "../features/Movement.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../math/W2S.hpp"
#include "../features/EntityList.hpp"
#include "../features/Skeleton.hpp"
#include "../hooks/CreateMove.hpp"
#include "../features/Ragebot.hpp"
#include "../features/EntityCache.hpp"
#include "../engine/Trace.hpp"
#include "../engine/Visibility.hpp"
#include "../engine/ServerLog.hpp"
#include "../engine/GameState.hpp"
#include "../offsets/Runtime.hpp"
#include "../offsets/SchemaTable.hpp"
#include "SelfTest.hpp"
#include "Profile.hpp"
#include "../input/Input.hpp"

// Once-per-second health report of every layer the features depend on.
// Read it top to bottom: the first line that looks wrong is the layer that broke.
namespace Debug {

    // One line per occupied entity slot 1..64. Real player controllers have a readable name.
    inline void DumpSlots(uintptr_t client_base, uintptr_t local_pawn) {
#if SDK_DEBUG_CONSOLE
        struct Name { char s[128]; };
        Log::Info("---- slot dump (local_pawn=%p) ----", (void*)local_pawn);
        for (int i = 1; i <= 64; ++i) {
            uintptr_t ctrl = GetEntityByIndex(client_base, i);
            if (!ctrl) continue;
            Name n = Read<Name>(ctrl + EO::m_iszPlayerName);
            n.s[127] = 0;
            for (char* p = n.s; *p; ++p) if (*p < 32 || *p > 126) { *p = '?'; }
            uint32_t handle = Read<uint32_t>(ctrl + EO::m_hPlayerPawn);
            uintptr_t pawn  = GetPawnFromController(client_base, ctrl);
            Log::Info("slot %2d ctrl=%p name=\"%.24s\" handle=0x%08X pawn=%p hp=%d life=%d team=%d%s",
                      i, (void*)ctrl, n.s, handle, (void*)pawn,
                      pawn ? Read<int32_t>(pawn + EO::m_iHealth) : -1,
                      pawn ? Read<uint8_t>(pawn + EO::m_lifeState) : -1,
                      pawn ? Read<uint8_t>(pawn + EO::m_iTeamNum) : -1,
                      pawn && pawn == local_pawn ? "  <- LOCAL" : "");
        }
        Log::Info("---- end dump ----");
#endif
    }

    inline void Tick(uintptr_t client_base, uintptr_t local_pawn,
                     const Matrix4x4& vm, int sw, int sh)
    {
#if SDK_DEBUG_CONSOLE
        static ULONGLONG last = 0;
        static int frames = 0;
        ++frames;

        SelfTest::Tick();   // Phase 0 checklist: auto once in a match, then on HOME

        // END = dump now; also dumps once, 3s after the local pawn first appears
        static bool autoDumped = false;
        static Input::Edge endKey;
        static ULONGLONG pawnSeen = 0;
        if (endKey.Pressed(VK_END) && client_base) DumpSlots(client_base, local_pawn);
        static Input::Edge pgUp;
        if (pgUp.Pressed(VK_PRIOR)) {
            Skeleton::g_drawHitboxes = !Skeleton::g_drawHitboxes;
            Log::Info("hitbox debug draw %s (PAGE UP)", Skeleton::g_drawHitboxes ? "on" : "off");
        }
        if (local_pawn && !pawnSeen) pawnSeen = GetTickCount64();
        if (!local_pawn) { pawnSeen = 0; autoDumped = false; }
        if (pawnSeen && !autoDumped && GetTickCount64() - pawnSeen > 3000) {
            autoDumped = true;
            DumpSlots(client_base, local_pawn);
        }
        ULONGLONG now = GetTickCount64();
        if (now - last < 1000) return;
        int fps = (int)(frames * 1000ULL / (last ? now - last : 1000));
        frames = 0; last = now;

        if (!client_base) { Log::Error("client.dll not found"); return; }

        uintptr_t list = Read<uintptr_t>(client_base + offsets::client::dwEntityList);
        float vm_sum = 0.f;
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) vm_sum += fabsf(vm[r][c]);

        int controllers = 0, pawns = 0, alive = 0, enemies = 0, on_screen = 0, bones_ok = 0;
        int local_team = local_pawn ? Read<uint8_t>(local_pawn + EO::m_iTeamNum) : -1;
        Vector3 sample_origin{};
        bool local_in_list = false;

        for (int i = 1; i <= 64; ++i) {
            uintptr_t ctrl = GetEntityByIndex(client_base, i);
            if (!ctrl) continue;
            ++controllers;
            uintptr_t pawn = GetPawnFromController(client_base, ctrl);
            if (!pawn) continue;
            ++pawns;
            if (pawn == local_pawn) { local_in_list = true; continue; }
            if (!IsAlive(pawn)) continue;
            ++alive;
            if (Read<uint8_t>(pawn + EO::m_iTeamNum) != local_team) ++enemies;

            Vector3 origin = GetAbsOrigin(pawn);
            Vector3 head;
            if (Skeleton::BonePos(pawn, Skeleton::Head, head)) ++bones_ok;
            Vector2 s;
            if (!origin.IsZero() && W2S(origin, s, vm, sw, sh)) {
                ++on_screen;
                if (sample_origin.IsZero()) sample_origin = origin;
            }
        }

        Log::Info("fps=%d  res=%dx%d  menu=%s", fps, sw, sh, Menu::g_open ? "open" : "closed");
        Log::Info("entlist=%p  controllers=%d  pawns=%d  alive_others=%d  enemies=%d",
                  (void*)list, controllers, pawns, alive, enemies);
        {
            char gs[96]; GameState::Summary(gs, sizeof(gs));
            Log::Info("createmove=%s ticks=%ld  game=%s",
                      CreateMove::g_installed ? "hooked" : "NO", (long)CreateMove::g_ticks, gs);
        }
        {
            int alive_cached = 0;
            for (const CachedPlayer& p : EntityCache::Alive()) { (void)p; ++alive_cached; }
            ULONGLONG vis_age = Visibility::g_lastRun.load() ? GetTickCount64() - Visibility::g_lastRun.load() : 0;
            Log::Info("cache players=%d alive=%d  offsets=%d/%d%s schema=%d/%d  trace=%s calls=%ld  vis checked=%d visible=%d age=%llums",
                      EntityCache::g_count, alive_cached,
                      Offsets::g_scanned, Offsets::kEntryCount, Offsets::g_changed ? " (CHANGED)" : "",
                      SchemaTable::g_resolved, SchemaTable::kCount,
                      Trace::Ok() ? "ok" : "OFF", Trace::Calls(),
                      Visibility::g_checked.load(), Visibility::g_visible.load(),
                      Visibility::g_lastRun.load() ? (unsigned long long)vis_age : 0ULL);
            // best visible part per player: head 01, chest 02, stomach 04, legs 08/10, arms 20/40, 00 = hidden
            char vm[256]; int vl = 0; vm[0] = 0;
            for (const CachedPlayer& p : EntityCache::Alive()) {
                if (!Visibility::Needed(p.enemy)) continue;   // never traced
                int m = Visibility::Mask(p.slot, p.pawn);
                if (vl < (int)sizeof(vm) - 16)
                    vl += m < 0 ? snprintf(vm + vl, sizeof(vm) - vl, " %d:?", p.slot)
                                : snprintf(vm + vl, sizeof(vm) - vl, " %d:%02X", p.slot, m);
            }
            Log::Info("vis parts (slot:part, ?=no result):%s  hit_entity=%s", vl ? vm : " none",
                      Trace::HasHitEntity() ? "yes" : "no (distance rule)");
            // what the visibility traces stopped on (cumulative), and the last hidden one
            const Visibility::HitInfo h = Visibility::g_lastHidden;
            Log::Info("vis hits: target=%ld clear=%ld world=%ld local=%ld player=%ld other=%ld (%s) noent=%ld  last hidden: %s idx=%d frac=%.3f at %.0f of %.0fu  bullet_filter=%s compared=%ld seen_only_with_it=%ld",
                      Visibility::g_hitKinds[Visibility::HkTarget].load(), Visibility::g_hitKinds[Visibility::HkClear].load(),
                      Visibility::g_hitKinds[Visibility::HkWorld].load(), Visibility::g_hitKinds[Visibility::HkLocal].load(),
                      Visibility::g_hitKinds[Visibility::HkPlayer].load(), Visibility::g_hitKinds[Visibility::HkOther].load(),
                      Visibility::g_lastOther[0] ? Visibility::g_lastOther : "-",
                      Visibility::g_hitKinds[Visibility::HkNoEnt].load(),
                      h.kind >= 0 && h.kind < Visibility::HkCount ? Visibility::kHitKindNames[h.kind] : "-",
                      h.index, h.frac, h.dist, h.len,
                      Trace::HasShotFilter() ? "on" : "OFF", Visibility::g_cmpN.load(), Visibility::g_cmpSaved.load());
            // the server's line of sight (spotted-by mask) against ours, for the enemies traced now
            int localIdx = 0;
            for (int i = 1; i <= 64; ++i)
                if (local_pawn && EntityCache::g_slotPawn[i].load() == local_pawn) { localIdx = i; break; }
            int sv = 0, sh = 0, nv = 0, nh = 0, unk = 0;
            for (const CachedPlayer& p : EntityCache::Alive()) {
                if (!p.enemy || p.pawn == local_pawn) continue;
                int m = Visibility::Mask(p.slot, p.pawn);
                int s = Visibility::SpottedBy(p.pawn, localIdx);
                if (m < 0 || s < 0) { ++unk; continue; }
                if (s) ++(m ? sv : sh); else ++(m ? nv : nh);
            }
            const Visibility::Sample& q = Visibility::g_sample;
            Log::Info("vis probe: server-spotted & ours visible=%d hidden=%d | not spotted & ours visible=%d hidden=%d | unknown=%d (me idx %d)"
                      "  reverse: reached=%ld world=%ld other=%ld  sample slot %d: eye=(%.0f %.0f %.0f) point=(%.0f %.0f %.0f) origin=(%.0f %.0f %.0f) hit=(%.0f %.0f %.0f) rev=%.3f  camera=(%.0f %.0f %.0f)",
                      sv, sh, nv, nh, unk, localIdx,
                      Visibility::g_revReached.load(), Visibility::g_revWorld.load(), Visibility::g_revOther.load(),
                      q.slot, q.eye.x, q.eye.y, q.eye.z, q.point.x, q.point.y, q.point.z, q.origin.x, q.origin.y, q.origin.z,
                      q.hit.x, q.hit.y, q.hit.z, q.revFrac,
                      AntiAim::g_drawnOrigin.x, AntiAim::g_drawnOrigin.y, AntiAim::g_drawnOrigin.z);
        }
        Log::Info("antiaim=%s  active=%s  sent pitch=%.1f yaw=%.1f  view_restores=%ld stale_cmds=%ld leak_frames=%ld before_draw=%ld same_cmd=%ld tol=%ld drawn fake=%ld real=%ld other=%ld  |  aimbot=%s%s aimed_ticks=%ld target=%d",
                  g_cfg.aa_enabled ? "on" : "off", AntiAim::g_active ? "yes" : "no",
                  AntiAim::g_sentPitch, AntiAim::g_sentYaw, (long)AntiAim::g_restores, (long)AntiAim::g_staleFixes,
                  (long)AntiAim::g_leakFrames, (long)AntiAim::g_viewFixes, (long)AntiAim::g_camLeaks, (long)AntiAim::g_tolRestores,
                  (long)AntiAim::g_drawnLeaks, (long)AntiAim::g_drawnReal, (long)AntiAim::g_drawnOther,
                  g_cfg.aimbot_enabled ? "on" : "off", g_cfg.aimbot_silent ? " (silent)" : "",
                  (long)Aimbot::g_aimTicks, Aimbot::g_target);
        float awAvg = 0.f, awMax = 0.f; long awN = 0;
        Autowall::TakeCost(awAvg, awMax, awN);
        if (g_cfg.rage_enabled)
            Log::Info("ragebot target=%d hitbox=%s point=%d traces=%d (max %d) reused=%d hc=%d%% held=%ld scans=%ld shots=%ld scopes=%ld punch=(%.2f %.2f) rcs=%s stop=%s speed=%.0f thr=%.0f stopticks=%ld"
                      "  autowall=%s mindmg=%d dmg=%.1f%s last=%.1f walls=%d calls=%ld (scan %d) us avg=%.1f max=%.1f n=%ld",
                      Ragebot::g_target,
                      Ragebot::g_hitbox >= 0 && Ragebot::g_hitbox < Ragebot::HbCount ? Ragebot::kHitboxNames[Ragebot::g_hitbox] : "-",
                      Ragebot::g_point, Ragebot::g_traces, Ragebot::g_maxTraces, Ragebot::g_reused,
                      Ragebot::g_hc, (long)Ragebot::g_hcHeld,
                      (long)Ragebot::g_scans, (long)Ragebot::g_shots, (long)Ragebot::g_scopes,
                      Ragebot::g_punch.x, Ragebot::g_punch.y,
                      !g_cfg.rage_rcs ? "off" : (AimPunch::Ok() ? "on" : "UNAVAILABLE"),
                      Ragebot::g_stopState >= 0 && Ragebot::g_stopState < 3 ? Ragebot::kStopStateNames[Ragebot::g_stopState] : "-",
                      Ragebot::g_speed2D, Ragebot::g_stopThr, (long)Ragebot::g_stopTicks,
                      !g_cfg.rage_autowall ? "off" : (Autowall::Ok() ? "on" : "UNAVAILABLE"), g_cfg.rage_mindmg,
                      Ragebot::g_dmg, Ragebot::g_wall ? " (wall)" : "", Autowall::LastDamage(), Autowall::LastWalls(),
                      Autowall::Calls(), Ragebot::g_awCalls, awAvg, awMax, awN);
        if (g_cfg.rage_enabled)
            Log::Info("ragebot acc: %s pred=%.4f base=%.4f pen=%.4f move=%.4f->%.4f air=%.4f->%.4f model_err=%.4f vz=%.1f->%.1f speed=%.0f->%.0f window=%s  plan=%s walk=%s slowwalk=%s  held: jump/land=%ld air=%ld  fallbacks=%ld airstop_ticks=%ld slow_ticks=%ld",
                      Ragebot::g_predFail ? "UNAVAILABLE" : (Ragebot::g_acc.ok ? "on" : "-"),
                      Ragebot::g_acc.pred, Ragebot::g_acc.base, Ragebot::g_acc.pen,
                      Ragebot::g_acc.move, Ragebot::g_acc.pmove, Ragebot::g_acc.air, Ragebot::g_acc.pair, Ragebot::g_acc.modelErr,
                      Ragebot::g_acc.vz, Ragebot::g_acc.pvz, Ragebot::g_acc.speed, Ragebot::g_acc.pspeed,
                      Ragebot::g_acc.window ? "yes" : "no",
                      Ragebot::g_plan >= 0 && Ragebot::g_plan < 3 ? Ragebot::kPlanNames[Ragebot::g_plan] : "-",
                      Ragebot::g_walkNow ? "held" : "-", g_cfg.rage_slowwalk ? "on" : "off",
                      (long)Ragebot::g_tickHeld, (long)Ragebot::g_airHeld, (long)Ragebot::g_fallbacks,
                      (long)Ragebot::g_airStopTicks, (long)Ragebot::g_slowTicks);
        if (g_cfg.rage_enabled)
            Log::Info("ragebot rejects (cumulative): dead=%ld dormant=%ld team=%ld immune=%ld fov=%ld  candidates=%ld no_point=%ld  aw_skip dmg=%ld hc=%ld",
                      Ragebot::g_rejects[Ragebot::RjDead].load(), Ragebot::g_rejects[Ragebot::RjDormant].load(),
                      Ragebot::g_rejects[Ragebot::RjTeam].load(), Ragebot::g_rejects[Ragebot::RjImmune].load(),
                      Ragebot::g_rejects[Ragebot::RjFov].load(), Ragebot::g_rejects[Ragebot::RjCand].load(),
                      Ragebot::g_rejects[Ragebot::RjNoPoint].load(), (long)Ragebot::g_awSkipDmg, (long)Ragebot::g_awSkipHc);
        if (g_cfg.rage_enabled)
            Log::Info("ragebot seed hc=%s hits=%ld held=%ld fallback=%ld last=%d  teleport guard: held=%ld jumps=%ld",
                      g_cfg.rage_seedhc ? "on" : "off", (long)Ragebot::g_seedHits, (long)Ragebot::g_seedHeld,
                      (long)Ragebot::g_seedFallback, (int)Ragebot::g_seedLast, (long)Ragebot::g_tpHeld, (long)Ragebot::g_tpJumps);
        if (ServerLog::Get() != ServerLog::Off)
            Log::Info("server truth=%s%s%s lines=%ld fire=%ld client=%ld head=%ld shootpos=%ld target=%ld clamp=%ld gunfire=%ld orphan=%ld parse_fail=%ld drops=%ld calls=%ld",
                      ServerLog::StateName(), ServerLog::Why()[0] ? ": " : "", ServerLog::Why(),
                      ServerLog::g_lines, ServerLog::g_nFire, ServerLog::g_nClient, ServerLog::g_nHead, ServerLog::g_nShoot,
                      ServerLog::g_nTarget, ServerLog::g_nClamp, ServerLog::g_nGunFire, ServerLog::g_nOrphan,
                      ServerLog::g_nParseFail, ServerLog::Drops(), ServerLog::g_calls.load());
        Ragebot::g_maxTraces = 0;
        Log::Info("input: %s  focused=%s  lmb=%s (msg presses %u)  delete presses %u",
                  Input::Fallback() ? "polling (no messages yet)" : "messages",
                  Input::Focused() ? "yes" : "no", Input::Down(VK_LBUTTON) ? "down" : "up",
                  Input::Presses(VK_LBUTTON), Input::Presses(VK_DELETE));
        Log::Info("bhop=%s  on_ground=%s  key=%s  pressing_jump=%s  jumps=%d",
                  g_cfg.bhop_enabled ? "on" : "off",
                  Movement::OnGround(local_pawn) ? "yes" : "no",
                  Input::Down(g_cfg.bhop_key) ? "down" : "up",
                  Movement::g_press ? "yes" : "no", Movement::g_jumps);
        if (g_cfg.strafe_mode)
            Log::Info("strafe=%s (%s) segs=%d/%d steps sent=%d total=%d (max %d) gain=%.0f pred=%.0f model_err=%.2f fric=%.2f"
                      "  ticks=%ld yields=%ld starved=%ld gate_fail=%ld cvar=%d  classic ticks=%ld turns=%ld held_key=%ld last_turn=%.1f airaccel=%.0f cap=%.0f",
                      g_cfg.strafe_mode > 0 && g_cfg.strafe_mode < Movement::StrafeCount
                          ? (Movement::g_sClassic ? "classic" : g_cfg.strafe_mode == Movement::StrafeDirectional ? "directional" : "subtick") : "-",
                      Movement::g_strafeWhy, Movement::g_strafeSegs,
                      g_cfg.strafe_mode == Movement::StrafeDirectional ? 1 : g_cfg.strafe_steps,
                      Movement::g_strafeAdded, Movement::g_strafeTotal, Movement::g_strafeTotalMax,
                      Movement::g_strafeGain, Movement::g_strafePredGain, Movement::g_strafeModelErr, Movement::g_sFric,
                      (long)Movement::g_strafeTicks, (long)Movement::g_strafeYields, (long)Movement::g_strafeStarved,
                      (long)Movement::g_strafeGateFails, Movement::g_cvLast,
                      (long)Movement::g_strafeClassicTicks, (long)Movement::g_strafeClassicTurns, (long)Movement::g_strafeClassicHeld, Movement::g_strafeClassicTurn,
                      Movement::g_sAccel, Movement::g_sCap);
        Movement::g_strafeTotalMax = 0;
        Log::Info("local_pawn=%p  hp=%d  life=%d  team=%d  in_ctrl_list=%s  origin=(%.0f %.0f %.0f)",
                  (void*)local_pawn,
                  local_pawn ? Read<int32_t>(local_pawn + EO::m_iHealth) : 0,
                  local_pawn ? Read<uint8_t>(local_pawn + EO::m_lifeState) : 0, local_team,
                  local_in_list ? "yes" : "NO",
                  local_pawn ? GetAbsOrigin(local_pawn).x : 0.f,
                  local_pawn ? GetAbsOrigin(local_pawn).y : 0.f,
                  local_pawn ? GetAbsOrigin(local_pawn).z : 0.f);
        Log::Info("viewmatrix_abs_sum=%.1f  on_screen=%d  head_bones_ok=%d/%d  skeleton=%s models=%ld missing_names=%ld",
                  vm_sum, on_screen, bones_ok, alive, Skeleton::g_ok ? "by name" : "BUILT-IN INDICES",
                  Skeleton::g_models, Skeleton::g_missing);
        Profile::Report();   // one "prof <thread>:" line per thread (ROADMAP O1)

        if (!list)                 Log::Warn("entity list pointer is null: dwEntityList is stale or you are not in a map");
        else if (!local_pawn)      Log::Warn("no local pawn: expected in the main menu, not in a match; otherwise dwLocalPlayerController or m_hPlayerPawn is stale");
        else if (controllers == 0) Log::Warn("entity list non-null but 0 controllers: the chunk/stride formula in GetEntityByIndex is probably wrong");
        else if (pawns == 0)       Log::Warn("controllers found but 0 pawns: m_hPlayerPawn (0x92C) is stale or pawn handle decode is wrong");
        else if (alive > 0 && vm_sum < 1.f) Log::Warn("view matrix is all zeros: dwViewMatrix is stale");
        else if (alive > 0 && bones_ok == 0) Log::Warn("alive players but no head bones: modelState/bone array offsets are wrong (boxes will still work)");
        else if (alive > 0 && on_screen == 0) Log::Warn("alive players but none project on screen: ok if nobody is in view, else check view matrix / m_vecAbsOrigin");
#endif
    }
}
