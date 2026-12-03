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
    bool  aimbot_draw_fov   = true;   // FOV circle at crosshair
    float aimbot_fov_col[4] = { 1.f, 1.f, 1.f, 0.35f };

    // ---- Third person ----
    bool  thirdperson_enabled = false;
    int   thirdperson_key     = 0x56;   // 'V' toggles while enabled
    float thirdperson_dist    = 120.f;  // camera distance in units

    // ---- Anti-aim ----
    bool  aa_enabled        = false;
    int   aa_pitch          = 1;      // AntiAim::Pitch (0 off, 1 down, 2 up, 3 zero)
    int   aa_yaw            = 1;      // AntiAim::Yaw   (0 off, 1 backward, 2 jitter, 3 spin)
    float aa_yaw_offset     = 0.f;    // added to the base yaw, degrees
    float aa_jitter         = 40.f;   // total jitter range, degrees
    float aa_spin_speed     = 20.f;   // degrees per tick

    // ---- Clan tag ----
    bool  clantag_enabled   = false;
    char  clantag_text[16]  = "molly";
    int   clantag_anim      = 1;      // ClanTag::Anim (0 static, 1 scroll, 2 typewriter, 3 blink, 4 bounce)
    float clantag_speed     = 3.f;    // animation steps per second

};

inline Config g_cfg;
