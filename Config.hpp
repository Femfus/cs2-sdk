#pragma once
#include <cstdint>

// Forward-declared here so Menu.hpp and feature headers share one config instance.
// Every field is saved and loaded by config/ConfigIO.hpp; add new fields to its
// CFG_FIELDS list too, or they won't be part of profiles.
struct Config {
    // ---- ESP ----
    bool  esp_enabled       = false;
    bool  esp_boxes         = true;
    int   esp_box_style     = 1;      // 0 = full, 1 = cornered
    float esp_box_corner    = 0.25f;  // corner length as fraction of side (cornered only)
    bool  esp_box_outline   = true;   // outer black border
    bool  esp_box_inline    = true;   // inner black border
    bool  esp_skeleton      = true;
    bool  esp_health_bar    = true;
    bool  esp_armor_bar     = true;
    bool  esp_name          = false;
    bool  esp_team          = true;   // draw teammates too (false: enemies only; FFA: everyone is an enemy)
    float esp_col_enemy[4]  = { 1.f, 0.20f, 0.20f, 1.f };
    float esp_col_team[4]   = { 0.20f, 0.60f, 1.f,  1.f };
    bool  esp_vis_check     = false;  // colour enemies behind walls with esp_col_hidden
    float esp_col_hidden[4] = { 1.f, 0.70f, 0.20f, 1.f };

    // ---- Glow ----
    bool  glow_enabled      = false;
    bool  glow_team         = false;
    float glow_col_enemy[4] = { 1.f, 0.20f, 0.20f, 0.80f };
    float glow_col_team[4]  = { 0.20f, 0.60f, 1.f,  0.80f };
    int   glow_range        = 300;

    // ---- Chams (features/Chams.hpp) ----
    bool  chams_enabled     = false;
    bool  chams_xqz         = false;  // also draw through walls, in chams_col_xqz
    int   chams_material    = 0;      // Chams::Style (flat, shaded, glow, pulse, rainbow, galaxy, energy, rim, crystal)
    float chams_col_vis[4]  = { 0.60f, 0.25f, 1.f, 1.f };
    float chams_col_xqz[4]  = { 1.f, 0.75f, 0.20f, 1.f };
    bool  chams_team        = false;  // teammates too
    float chams_col_sec[4]  = { 0.05f, 0.02f, 0.20f, 1.f };   // second colour: pulse target, galaxy / energy base, rim
    float chams_anim_speed  = 1.f;    // 0..5: pulse / rainbow / rim pulse rate, galaxy / energy scroll speed
    float chams_anim_scale  = 1.f;    // 0.25..4: galaxy / energy texture scale
    float chams_rim_width   = 2.f;    // 0.5..8: rim / crystal fresnel width
    float chams_rainbow_sat = 1.f;    // 0..1
    float chams_brightness  = 1.f;    // 0.1..1: rainbow brightness
    bool  chams_ov_enabled  = false;  // overlay layer over the chams style, or over the normal model with chams off
    int   chams_ov_type     = 0;      // Chams::Overlay (glow, pulse glow, rim, rainbow glow, galaxy, energy)
    float chams_ov_col[4]   = { 0.30f, 0.85f, 1.f, 1.f };
    float chams_ov_col2[4]  = { 1.f, 1.f, 1.f, 1.f };   // galaxy overlay sparkles
    float chams_ov_intensity = 1.f;   // 0.05..1: overlay brightness
    float chams_ov_speed    = 1.f;    // 0..5: pulse / rainbow rate, galaxy / energy scroll speed
    bool  chams_ov_xqz      = false;  // overlay also through walls

    // ---- Aimbot ----
    bool  aimbot_enabled    = false;
    bool  aimbot_team_check = true;
    bool  aimbot_no_nade    = true;   // don't aim while holding a grenade
    float aimbot_fov        = 5.f;    // degrees from crosshair
    float aimbot_smooth     = 8.f;    // higher = slower/smoother
    int   aimbot_key        = 0x01;   // VK_LBUTTON
    bool  aimbot_vis_only   = true;   // skip targets behind walls (needs the engine trace)
    bool  aimbot_silent     = false;  // aim only the sent shot, camera stays (CreateMove only)

    // ---- Misc / Movement ----
    bool  bhop_enabled      = false;
    int   bhop_key          = 0x20;   // VK_SPACE (hold)
    int   strafe_mode       = 0;      // Movement::StrafeMode (0 off, 1 directional, 2 subtick), in the air with bhop / jump
    int   strafe_steps      = 8;      // subtick: segments per tick (2-11, capped by the spare step objects)
    int   strafe_follow     = 0;      // the direction it speeds up toward: 0 view + WASD (none: the view), 1 the view only
    bool  velgraph_enabled  = false;  // velocity graph at the bottom (features/VelocityGraph.hpp)
    float velgraph_seconds  = 3.f;    // seconds of history it shows (1-4)
    bool  aimbot_draw_fov   = true;   // FOV circle at crosshair
    float aimbot_fov_col[4] = { 1.f, 1.f, 1.f, 0.35f };

    // ---- Third person ----
    bool  thirdperson_enabled = false;
    int   thirdperson_key     = 0x56;   // 'V' toggles while enabled
    float thirdperson_dist    = 120.f;  // camera distance in units
    bool  thirdperson_anim    = true;   // ease the camera distance in / out instead of snapping
    float thirdperson_anim_speed = 1.f; // x: 1 = 250 ms per zoom, 2 = 125 ms

    // ---- Hit feedback (features/HitFx.hpp) ----
    bool  hitfx_marker         = false;  // hitmarker at the crosshair on every hit
    bool  hitfx_numbers        = false;  // floating damage numbers at the hit
    bool  hitfx_stack          = true;   // quick hits on one target add up into one number
    float hitfx_col_normal[4]  = { 1.f, 1.f, 1.f, 1.f };
    float hitfx_col_head[4]    = { 1.f, 0.78f, 0.22f, 1.f };
    float hitfx_col_kill[4]    = { 1.f, 0.27f, 0.32f, 1.f };
    float hitfx_duration       = 1.f;    // seconds a damage number lives (hitmarker: 45% of it)
    float hitfx_size           = 1.f;    // scale of the hitmarker and the numbers

    // ---- Penetration crosshair (features/PenCrosshair.hpp) ----
    bool  pen_enabled          = false;  // dot at the crosshair: can the wall in front be shot through
    bool  pen_show_dmg         = true;   // predicted damage next to the dot

    // ---- World (features/World.hpp) ----
    bool  world_night          = false;  // night mode: darker exposure and scene lights
    float world_night_strength = 0.6f;   // 0.05..1: how dark (1 = darkest)
    bool  world_tint           = false;  // multiply the scene lights by world_tint_col
    float world_tint_col[4]    = { 0.55f, 0.65f, 1.f, 1.f };   // alpha unused
    bool  world_fullbright     = false;  // flat bright look: fixed bright exposure, boosted lights
    bool  world_exposure       = false;  // fixed exposure (no eye adaptation) at world_exposure_ev
    float world_exposure_ev    = 0.f;    // -3..+3 stops

    // ---- Anti-aim ----
    bool  aa_enabled        = false;
    int   aa_pitch          = 1;      // AntiAim::Pitch (0 off, 1 down, 2 up, 3 zero)
    int   aa_yaw            = 1;      // AntiAim::Yaw   (0 off, 1 backward, 2 jitter, 3 spin)
    float aa_yaw_offset     = 0.f;    // added to the base yaw, degrees
    float aa_jitter         = 40.f;   // total jitter range, degrees
    float aa_spin_speed     = 20.f;   // degrees per tick

    // ---- Ragebot (features/Ragebot.hpp) ----
    bool  rage_enabled      = false;  // replaces the legit aimbot while on
    int   rage_key          = 0;      // 0 = always, else a VK code (Ragebot::kKeyCodes)
    int   rage_target       = 0;      // Ragebot::Select (0 FOV, 1 distance, 2 health, 3 cycle)
    float rage_fov          = 180.f;  // degrees from the crosshair
    int   rage_hitboxes     = 0x1D;   // Ragebot::Hitbox bits: head, chest, stomach, pelvis
    bool  rage_multipoint   = true;
    float rage_head_scale   = 70.f;   // % of the capsule radius
    float rage_body_scale   = 60.f;
    bool  rage_autofire     = true;
    bool  rage_autoscope    = true;
    bool  rage_team_check   = true;
    float rage_hitchance    = 60.f;   // % of simulated bullets that must hit the target, 0 = off
    bool  rage_rcs          = true;   // aim minus the aim punch (recoil compensation)
    int   rage_autostop     = 1;      // Ragebot::Stop (0 off, 1 quick, 2 full)
    bool  rage_autowall     = false;  // also shoot through walls (engine/Autowall.hpp)
    int   rage_mindmg       = 20;     // least predicted damage per shot (visible or through walls), 1-120
    bool  rage_slowwalk     = false;  // with a target: keep under 0.30 x max speed while moving, to shoot without stopping
    bool  rage_seedhc       = false;  // hit chance from the shot's exact spread seed (engine/Seed.hpp) instead of 128 samples
    int   rage_seedwait     = 0;      // with rage_seedhc: wait up to this many ticks (0-2) for a tick whose seed hits

    // ---- Ragebot backtrack (features/Records.hpp) ----
    bool  rage_backtrack    = true;   // shoot older records of a target (server lag compensation)
    int   rage_bt_ms        = 1000;   // how far back, ms (1-1000; the server's sv_maxunlag also limits it)
    bool  rage_tickpose     = false;  // aim at the game's per-tick hitbox poses (features/TickPose.hpp) instead of the rendered bones
    int   rage_tp_timing    = 0;      // with rage_tickpose: shot timing 0 = the frame's captured history timing, 1 = render tick sim tick + 1, fraction 0

    // ---- Online log (features/OnlineLog.hpp) ----
    bool  online_log        = true;   // [olog] lines in log.txt: every ragebot shot + outcome, summaries, camera under anti-aim, bhop

    // ---- Clan tag ----
    bool  clantag_enabled   = false;
    char  clantag_text[16]  = "molly";
    int   clantag_anim      = 1;      // ClanTag::Anim (0 static, 1 scroll, 2 typewriter, 3 blink, 4 bounce)
    float clantag_speed     = 3.f;    // animation steps per second

    // ---- Skins (features/Skins.hpp; tables in features/SkinTable.hpp) ----
    bool  skins_enabled     = false;
    char  skin_weapons[1024] = "";    // per gun "<def>:<paint kit>:<wear>:<seed>;" (SkinTable::Parse)
    int   skin_knife        = 0;      // knife def index (SkinTable::kKnives), 0 = keep the game's knife
    int   skin_knife_kit    = 0;      // paint kit id, 0 = vanilla
    float skin_knife_wear   = 0.01f;
    int   skin_knife_seed   = 0;
    int   skin_glove        = 0;      // glove def index (SkinTable::kGloves), 0 = keep the game's gloves
    int   skin_glove_kit    = 0;      // paint kit id (must be one made for that glove type)
    float skin_glove_wear   = 0.01f;
    int   skin_glove_seed   = 0;

};

inline Config g_cfg;
