#pragma once
// Included by tests/Script.hpp (SDK_TESTS only). Skin changer metrics (features/Skins.hpp;
// tests/scripts/skins.txt), in their own file: Script.hpp's Metric chain is at MSVC's
// nesting limit (C1061).
//   skins_ready         1 = the feature resolved (schema fields, signatures, game attribute setter + layout check, hook)
//   skins_sigs          signatures resolved (each must match exactly once); skins_sigs_total: how many it needs
//   skins_knife_ok / skins_gloves_ok / skins_mask_ok   the knife / glove / mesh-mask parts resolved
//   skins_econ_ok       the econ schema's paint kits were read; skins_kits: how many
//   skins_active_def    item definition index of the active weapon (-1 none)
//   skins_active_kit    paint kit attribute (6) read back from the active weapon's item view (-1 none)
//   skins_active_fallback  its m_nFallbackPaintKit (-1 none)
//   skins_knife_def     def index of the knife we carry (-1 none); skins_knife_kit: its paint kit attribute
//   skins_glove_def     the pawn's glove item def index; skins_glove_kit: its paint kit attribute
//   skins_applies / skins_knife_applies / skins_glove_applies   applies since the injection
//   skins_faults        exceptions caught in game calls, plus attribute sets whose paint kit did not read back
//   skins_runs          FrameStageNotify calls at our stage since the injection
//   skins_build_ok      1 = the game's weapon skin refresh resolved (WEAPONSKINREFRESH_PATTERN)
//   skins_builds        paint rebuilds (RegenerateWeaponSkin + composite build) without a fault
//   skins_type_skips    game calls refused because the object's RTTI type was wrong
//   skins_glove_reapply m_bNeedToReApplyGloves right now (1 = set and not taken by the game yet)
//   skins_glove_world   1 = the pawn has its world gloves entity (what the HUD arms copy), 0 none, -1 unknown
//   skins_want_kit      paint kit the parsed settings text wants for the active gun (-1 none)
//   skins_parses        settings-text re-parses; skins_parse_waits: frames skipped (text changed while copied)
//   skins_glove_consumed   m_bNeedToReApplyGloves requests the game took (flag back to 0)
//   skins_glove_respawns   requests made again because the world gloves were gone
//   skins_glove_pending    world gloves' pending composite count (HUD arms wait for <= 0), -1 no world gloves
//   skins_glove_built_kit  paint kit of the glove manager's last composite path (-1 none)
//   skins_glove_default    last DefaultGlovesShown(pawn): 1 the model's default gloves show, 0 hidden, -1 not read
//   skins_glove_hides      default-glove hides done (SetGloveBodygroup(pawn, false))
//   skins_body_ok          1 = the bodygroup pair resolved and is called by the glove manager
//   skins_glove_hud        C_CS2HudModelAddon children of the HUD arms (first-person glove copy, assumed class)
//   skins_hud_children     all children of the HUD arms' scene node (-1 no arms)
//   skins_fault_<site>         exceptions in that wrapper; site: regen build flag setmodel subclass mask attr shown body
//   skins_fault_<site>_code    first exception code (0 none)
//   skins_fault_<site>_addr    first faulting address as a client.dll offset (-1 none / outside client.dll)
//   skins_fault_<site>_obj     object of the first fault: 0 none, 1 world weapon, 2 HUD copy, 3 glove item, 4 pawn
#include "../features/Skins.hpp"

namespace Tests { namespace Script {

    inline bool MetricSkins(uintptr_t client, uintptr_t local, const std::string& m, double& v) {
        if (m.compare(0, 6, "skins_") != 0) return false;
        uintptr_t active = local ? GetActiveWeapon(client, local) : 0;
        if (m == "skins_ready") v = Skins::g_ready.load() ? 1.0 : 0.0;
        else if (m == "skins_sigs") v = Skins::g_sigOk.load();
        else if (m == "skins_sigs_total") v = Skins::g_sigTotal.load();
        else if (m == "skins_knife_ok") v = Skins::g_knifeOk.load() ? 1.0 : 0.0;
        else if (m == "skins_gloves_ok") v = Skins::g_glovesOk.load() ? 1.0 : 0.0;
        else if (m == "skins_mask_ok") v = Skins::g_maskOk.load() ? 1.0 : 0.0;
        else if (m == "skins_econ_ok") v = Skins::g_econOk.load() ? 1.0 : 0.0;
        else if (m == "skins_kits") v = Skins::g_kitCount.load();
        else if (m == "skins_active_def") v = active ? GetWeaponDefIndex(active) : -1;
        else if (m == "skins_active_kit") v = Skins::WeaponKitAttr(active);
        else if (m == "skins_active_fallback") v = active ? Skins::WeaponFallbackKit(active) : -1;
        else if (m == "skins_knife_def") v = Skins::KnifeDef(client, local);
        else if (m == "skins_knife_kit") v = Skins::WeaponKitAttr(Skins::KnifeEntity(client, local));
        else if (m == "skins_glove_def") v = Skins::GloveDef(local);
        else if (m == "skins_glove_kit") v = Skins::GloveKitAttr(local);
        else if (m == "skins_applies") v = Skins::g_applies.load();
        else if (m == "skins_knife_applies") v = Skins::g_knifeApplies.load();
        else if (m == "skins_glove_applies") v = Skins::g_gloveApplies.load();
        else if (m == "skins_faults") v = Skins::g_faults.load();
        else if (m == "skins_runs") v = Skins::g_runs.load();
        else if (m == "skins_build_ok") v = Skins::g_buildOk.load() ? 1.0 : 0.0;
        else if (m == "skins_builds") v = Skins::g_builds.load();
        else if (m == "skins_type_skips") v = Skins::g_typeSkips.load();
        else if (m == "skins_glove_reapply") v = Skins::GloveReapplyPending(local);
        else if (m == "skins_glove_world") v = Skins::WorldGloves(client, local);
        else if (m == "skins_want_kit") v = active ? Skins::WantKit(GetWeaponDefIndex(active)) : -1;
        else if (m == "skins_parses") v = Skins::g_parses.load();
        else if (m == "skins_parse_waits") v = Skins::g_parseWaits.load();
        else if (m == "skins_glove_consumed") v = Skins::g_gloveConsumed.load();
        else if (m == "skins_glove_respawns") v = Skins::g_gloveRespawns.load();
        else if (m == "skins_glove_pending") v = local ? Skins::WorldGlovesPending(local) : -1;
        else if (m == "skins_glove_built_kit") v = Skins::g_builtKit.load();
        else if (m == "skins_glove_default") v = Skins::g_defaultShown.load();
        else if (m == "skins_glove_hides") v = Skins::g_bodyHides.load();
        else if (m == "skins_body_ok") v = Skins::g_bodyOk.load() ? 1.0 : 0.0;
        else if (m == "skins_glove_hud") v = Skins::HudArmsChildren(client, local, false);
        else if (m == "skins_hud_children") v = Skins::HudArmsChildren(client, local, true);
        else if (m.compare(0, 12, "skins_fault_") == 0) {
            std::string rest = m.substr(12), field;
            size_t us = rest.find('_');
            if (us != std::string::npos) { field = rest.substr(us + 1); rest.resize(us); }
            int site = -1;
            for (int i = 0; i < Skins::F_Count; ++i) if (rest == Skins::kFaultSite[i]) site = i;
            if (site < 0) return false;
            const Skins::FaultRec& f = Skins::g_fault[site];
            if (field.empty()) v = f.count.load();
            else if (field == "code") v = f.code.load();
            else if (field == "addr") v = (double)f.addr.load();
            else if (field == "obj") v = f.obj.load();
            else return false;
        }
        else return false;
        return true;
    }
}}
