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
        else return false;
        return true;
    }
}}
