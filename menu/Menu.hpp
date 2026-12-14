#pragma once
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <imgui.h>
#include "../Config.hpp"
#include "InterFont.hpp"
#include "../features/ClanTag.hpp"
#include "../features/AntiAim.hpp"
#include "../features/Movement.hpp"
#include "../features/Ragebot.hpp"
#include "../features/Chams.hpp"
#include "../features/World.hpp"
#include "../features/WorldScene.hpp"
#include "../features/Skins.hpp"
#include "../config/ConfigIO.hpp"
#include "../engine/Trace.hpp"
#include "../input/Input.hpp"
#include <string>
#include <vector>

namespace Menu {

    inline bool g_open = false;

    // Call once per frame; Delete toggles the menu (not while typing in a menu text field,
    // where Delete edits the text)
    inline void HandleToggle() {
        static Input::Edge del;
        if (!del.Pressed(VK_DELETE)) return;
        if (g_open && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) return;
        g_open = !g_open;
    }

    // Flat dark theme + embedded Inter font. Call once after ImGui::CreateContext().
    inline void ApplyTheme() {
        ImGuiIO& io = ImGui::GetIO();
        ImFontConfig fc;
        fc.FontDataOwnedByAtlas = false; // data lives in the DLL image
        io.Fonts->AddFontFromMemoryTTF((void*)g_InterTTF, (int)g_InterTTF_size, 15.f, &fc);

        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowPadding     = { 16.f, 14.f };
        s.FramePadding      = { 10.f, 6.f };
        s.ItemSpacing       = { 10.f, 9.f };
        s.ItemInnerSpacing  = { 8.f, 6.f };
        s.IndentSpacing     = 18.f;
        s.ScrollbarSize     = 8.f;
        s.GrabMinSize       = 12.f;
        s.WindowRounding    = 8.f;
        s.ChildRounding     = 6.f;
        s.FrameRounding     = 5.f;
        s.PopupRounding     = 6.f;
        s.GrabRounding      = 5.f;
        s.TabRounding       = 5.f;
        s.WindowBorderSize  = 0.f;
        s.ChildBorderSize   = 0.f;
        s.FrameBorderSize   = 0.f;
        s.PopupBorderSize   = 0.f;
        s.TabBarBorderSize  = 0.f;
        s.WindowTitleAlign  = { 0.5f, 0.5f };

        const ImVec4 accent   = { 0.56f, 0.48f, 1.00f, 1.f };
        const ImVec4 accentHi = { 0.66f, 0.59f, 1.00f, 1.f };

        ImVec4* c = s.Colors;
        c[ImGuiCol_Text]                 = { 0.90f, 0.91f, 0.94f, 1.f };
        c[ImGuiCol_TextDisabled]         = { 0.42f, 0.43f, 0.48f, 1.f };
        c[ImGuiCol_WindowBg]             = { 0.067f, 0.067f, 0.078f, 1.f };
        c[ImGuiCol_ChildBg]              = { 0.082f, 0.082f, 0.094f, 1.f };
        c[ImGuiCol_PopupBg]              = { 0.090f, 0.090f, 0.102f, 1.f };
        c[ImGuiCol_Border]               = { 0.14f, 0.14f, 0.16f, 1.f };
        c[ImGuiCol_FrameBg]              = { 0.118f, 0.118f, 0.133f, 1.f };
        c[ImGuiCol_FrameBgHovered]       = { 0.150f, 0.150f, 0.169f, 1.f };
        c[ImGuiCol_FrameBgActive]        = { 0.180f, 0.180f, 0.200f, 1.f };
        c[ImGuiCol_TitleBg]              = c[ImGuiCol_WindowBg];
        c[ImGuiCol_TitleBgActive]        = c[ImGuiCol_WindowBg];
        c[ImGuiCol_TitleBgCollapsed]     = c[ImGuiCol_WindowBg];
        c[ImGuiCol_ScrollbarBg]          = { 0.f, 0.f, 0.f, 0.f };
        c[ImGuiCol_ScrollbarGrab]        = { 0.20f, 0.20f, 0.23f, 1.f };
        c[ImGuiCol_ScrollbarGrabHovered] = { 0.26f, 0.26f, 0.30f, 1.f };
        c[ImGuiCol_ScrollbarGrabActive]  = accent;
        c[ImGuiCol_CheckMark]            = accent;
        c[ImGuiCol_SliderGrab]           = accent;
        c[ImGuiCol_SliderGrabActive]     = accentHi;
        c[ImGuiCol_Button]               = { 0.118f, 0.118f, 0.133f, 1.f };
        c[ImGuiCol_ButtonHovered]        = { 0.170f, 0.170f, 0.192f, 1.f };
        c[ImGuiCol_ButtonActive]         = accent;
        c[ImGuiCol_Header]               = { 0.118f, 0.118f, 0.133f, 1.f };
        c[ImGuiCol_HeaderHovered]        = { 0.150f, 0.150f, 0.169f, 1.f };
        c[ImGuiCol_HeaderActive]         = { 0.180f, 0.180f, 0.200f, 1.f };
        c[ImGuiCol_Separator]            = { 0.14f, 0.14f, 0.16f, 1.f };
        c[ImGuiCol_Tab]                  = { 0.f, 0.f, 0.f, 0.f };
        c[ImGuiCol_TabHovered]           = { 0.150f, 0.150f, 0.169f, 1.f };
        c[ImGuiCol_TabSelected]          = { 0.118f, 0.118f, 0.133f, 1.f };
        c[ImGuiCol_TabSelectedOverline]  = accent;
        c[ImGuiCol_TabDimmed]            = { 0.f, 0.f, 0.f, 0.f };
        c[ImGuiCol_TabDimmedSelected]    = { 0.118f, 0.118f, 0.133f, 1.f };
        c[ImGuiCol_TabDimmedSelectedOverline] = accent;
        c[ImGuiCol_NavCursor]            = accent;
        c[ImGuiCol_TextSelectedBg]       = { 0.56f, 0.48f, 1.00f, 0.30f };
    }

    // Per-character gradient that slowly scrolls through a violet -> pink -> cyan loop
    inline ImU32 GradientAt(float t) {
        static const ImVec4 stops[] = {
            { 0.56f, 0.48f, 1.00f, 1.f },  // violet
            { 0.95f, 0.45f, 0.78f, 1.f },  // pink
            { 0.38f, 0.82f, 1.00f, 1.f },  // cyan
        };
        t -= floorf(t);
        float f = t * 3.f;
        int   i = (int)f % 3;
        float k = f - floorf(f);
        k = k * k * (3.f - 2.f * k);
        const ImVec4& a = stops[i];
        const ImVec4& b = stops[(i + 1) % 3];
        return ImGui::ColorConvertFloat4ToU32({
            a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, 1.f });
    }

    inline void GradientTitle(const char* text, float size) {
        ImGui::PushFont(nullptr, size);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 pos  = ImGui::GetCursorScreenPos();
        float  time = (float)ImGui::GetTime() * 0.12f;
        int    n    = (int)strlen(text);
        float  x    = pos.x;
        for (int i = 0; i < n; ++i) {
            char ch[2] = { text[i], 0 };
            dl->AddText({ x, pos.y }, GradientAt(time + (float)i / (float)n * 0.7f), ch);
            x += ImGui::CalcTextSize(ch).x;
        }
        ImGui::Dummy({ x - pos.x, ImGui::GetTextLineHeight() });
        ImGui::PopFont();
    }

    inline void SectionLabel(const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
    }

    inline void ComingSoon(const char* what) {
        ImGui::Spacing();
        SectionLabel(what);
        ImGui::Spacing();
        ImGui::TextUnformatted("Planned - see ROADMAP.md");
    }

    // Two side-by-side columns for a tab's sections. If the table can't open, the
    // sections just stack in one column as before.
    inline bool BeginColumns() {
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, { 12.f, 0.f });
        const bool open = ImGui::BeginTable("##cols", 2, ImGuiTableFlags_SizingStretchSame);
        ImGui::PopStyleVar();
        if (open) ImGui::TableNextColumn();
        return open;
    }
    inline void NextColumn(bool open) { if (open) ImGui::TableNextColumn(); }
    inline void EndColumns(bool open) { if (open) ImGui::EndTable(); }

    // ---- key choice (aimbot / bhop / third-person keys) ----
    // A key's display name: mouse buttons and common keys by name, else the keyboard
    // layout's name, else the code.
    inline const char* KeyName(int vk, char* buf, size_t n) {
        switch (vk) {
            case VK_LBUTTON:  return "Mouse 1";  case VK_RBUTTON:  return "Mouse 2";
            case VK_MBUTTON:  return "Mouse 3";  case VK_XBUTTON1: return "Mouse 4";
            case VK_XBUTTON2: return "Mouse 5";  case VK_SPACE:    return "Space";
            case VK_SHIFT:    return "Shift";    case VK_CONTROL:  return "Ctrl";
            case VK_MENU:     return "Alt";      case VK_CAPITAL:  return "Caps Lock";
            case VK_TAB:      return "Tab";
            default: break;
        }
        if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { snprintf(buf, n, "%c", (char)vk); return buf; }
        if (vk >= VK_F1 && vk <= VK_F24) { snprintf(buf, n, "F%d", vk - VK_F1 + 1); return buf; }
        UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
        if (sc && GetKeyNameTextA((LONG)(sc << 16), buf, (int)n) > 0) return buf;
        snprintf(buf, n, "Key 0x%02X", vk & 0xFF);
        return buf;
    }
    // A combo of common keys; a key set in a profile that is not in the list shows by its
    // name (and stays until another is picked).
    inline bool KeyCombo(const char* label, int& vk) {
        static const int kKeys[] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2, VK_SPACE,
                                     VK_SHIFT, VK_CONTROL, VK_MENU, VK_CAPITAL, VK_TAB,
                                     'C', 'E', 'F', 'Q', 'V', 'X', 'Z' };
        char cur[48], item[48];
        bool changed = false;
        ImGui::SetNextItemWidth(160.f);
        if (ImGui::BeginCombo(label, KeyName(vk, cur, sizeof(cur)))) {
            for (int k : kKeys) {
                ImGui::PushID(k);
                if (ImGui::Selectable(KeyName(k, item, sizeof(item)), k == vk)) { vk = k; changed = true; }
                if (k == vk) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        return changed;
    }

    // ---- Rage ----
    inline void TabRage() {
        ImGui::Spacing();
        const bool cols = BeginColumns();
        SectionLabel("Anti-aim");
        ImGui::Checkbox("Enable anti-aim", &g_cfg.aa_enabled);
        ImGui::BeginDisabled(!g_cfg.aa_enabled);
        ImGui::SetNextItemWidth(160.f);
        ImGui::Combo("Pitch", &g_cfg.aa_pitch, AntiAim::kPitchNames);
        ImGui::SetNextItemWidth(160.f);
        ImGui::Combo("Yaw", &g_cfg.aa_yaw, AntiAim::kYawNames);
        if (g_cfg.aa_yaw == AntiAim::YawBackward || g_cfg.aa_yaw == AntiAim::YawJitter) {
            ImGui::SetNextItemWidth(220.f);
            ImGui::SliderFloat("Yaw offset", &g_cfg.aa_yaw_offset, -180.f, 180.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
        }
        if (g_cfg.aa_yaw == AntiAim::YawJitter) {
            ImGui::SetNextItemWidth(220.f);
            ImGui::SliderFloat("Jitter range", &g_cfg.aa_jitter, 0.f, 180.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
        }
        if (g_cfg.aa_yaw == AntiAim::YawSpin) {
            ImGui::SetNextItemWidth(220.f);
            ImGui::SliderFloat("Spin speed", &g_cfg.aa_spin_speed, 1.f, 60.f, "%.0f deg/tick", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::TextDisabled("-insecure / HvH servers only. Off while shooting, using,");
        ImGui::TextDisabled("holding a grenade, on ladders and in noclip.");
        ImGui::EndDisabled();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Ragebot");
        ImGui::Checkbox("Enable ragebot", &g_cfg.rage_enabled);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Silent aim at the first visible point. Replaces the legit aimbot while on.");
        ImGui::BeginDisabled(!g_cfg.rage_enabled);
        int keyIdx = Ragebot::KeyIndex(g_cfg.rage_key);
        ImGui::SetNextItemWidth(160.f);
        if (ImGui::Combo("Key", &keyIdx, Ragebot::kKeyNames)) g_cfg.rage_key = Ragebot::kKeyCodes[keyIdx];
        ImGui::SetNextItemWidth(160.f);
        ImGui::Combo("Target", &g_cfg.rage_target, Ragebot::kSelectNames);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderFloat("Max FOV", &g_cfg.rage_fov, 1.f, 180.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Team check##rage", &g_cfg.rage_team_check);
        ImGui::EndDisabled();

        NextColumn(cols);
        ImGui::BeginDisabled(!g_cfg.rage_enabled);
        SectionLabel("Hitboxes");
        for (int i = 0; i < Ragebot::HbCount; ++i) {
            if (i % 4) ImGui::SameLine(0.f, 16.f);
            ImGui::CheckboxFlags(Ragebot::kHitboxNames[i], &g_cfg.rage_hitboxes, 1 << i);
        }
        ImGui::Checkbox("Multipoint", &g_cfg.rage_multipoint);
        ImGui::BeginDisabled(!g_cfg.rage_multipoint);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderFloat("Head scale", &g_cfg.rage_head_scale, 0.f, 100.f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderFloat("Body scale", &g_cfg.rage_body_scale, 0.f, 100.f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();

        ImGui::Checkbox("Autofire", &g_cfg.rage_autofire);
        ImGui::SameLine(0.f, 16.f);
        ImGui::Checkbox("Auto-scope", &g_cfg.rage_autoscope);
        ImGui::Checkbox("Recoil compensation", &g_cfg.rage_rcs);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Aims against the weapon's recoil (aim punch), so sprays stay on the target.");
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderFloat("Hit chance", &g_cfg.rage_hitchance, 0.f, 100.f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Autofire waits until this share of the weapon's spread hits the target. 0 = off.");
        ImGui::Checkbox("Exact seed hit chance", &g_cfg.rage_seedhc);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Hit chance from the shot's own spread seed: whether this exact bullet hits, instead of the share of all bullets.");
        ImGui::BeginDisabled(!g_cfg.rage_seedhc);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderInt("Seed wait", &g_cfg.rage_seedwait, 0, 2, "%d ticks", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("When this tick's bullet would miss: hold the shot up to this many ticks for a tick whose bullet hits.\n0 = don't wait. If none of them hits, the normal hit chance decides.");
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(160.f);
        ImGui::Combo("Auto-stop", &g_cfg.rage_autostop, Ragebot::kStopNames);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Stops you when running is what holds the shot back. Quick: just slow enough to be accurate. Full: to a standstill.");
        ImGui::Checkbox("Slow walk", &g_cfg.rage_slowwalk);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("While a target is in sight and you hold a movement key, keeps you slow enough to shoot accurately without stopping.");
        ImGui::Checkbox("Autowall", &g_cfg.rage_autowall);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Also shoots through walls when the predicted damage reaches the minimum damage.");
        // also the penetration crosshair's green / yellow threshold (Visuals): usable with the
        // ragebot off too, so it leaves the ragebot's disabled group while drawing
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!(g_cfg.rage_enabled && g_cfg.rage_autowall) && !g_cfg.pen_enabled);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderInt("Minimum damage", &g_cfg.rage_mindmg, 1, 120, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Least predicted damage for a shot (visible or through walls). A target with less health left is shot anyway.\n"
                              "Also the penetration crosshair's threshold (Visuals): green at or above it, yellow below.");
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!g_cfg.rage_enabled);
        if (g_cfg.rage_autowall && !Autowall::Ok())
            ImGui::TextDisabled("Autowall unavailable in this build: visible points only.");
        ImGui::Checkbox("Backtrack", &g_cfg.rage_backtrack);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Also shoots where a target was a few ticks ago (the server rewinds it there): targets that just moved behind cover or out of a shot.");
        ImGui::BeginDisabled(!g_cfg.rage_backtrack);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderInt("Backtrack max", &g_cfg.rage_bt_ms, 1, 200, "%d ms", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How far back records go. The server's own limit (sv_maxunlag) applies on top.");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        EndColumns(cols);
    }

    // ---- Legit (current aimbot) ----
    inline void TabLegit() {
        ImGui::Spacing();
        SectionLabel("Aimbot");
        ImGui::Checkbox("Enable aimbot", &g_cfg.aimbot_enabled);
        ImGui::BeginDisabled(!g_cfg.aimbot_enabled);
        ImGui::Checkbox("Team check", &g_cfg.aimbot_team_check);
        ImGui::Checkbox("Hold-fire with grenade", &g_cfg.aimbot_no_nade);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderFloat("FOV",    &g_cfg.aimbot_fov,    1.f, 45.f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(220.f);
        ImGui::BeginDisabled(g_cfg.aimbot_silent);
        ImGui::SliderFloat("Smooth", &g_cfg.aimbot_smooth, 1.f, 20.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        ImGui::Checkbox("Silent aim", &g_cfg.aimbot_silent);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Only your shots are aimed; your camera does not move. Smoothing is ignored.");
        ImGui::Checkbox("Visible only", &g_cfg.aimbot_vis_only);
        if (g_cfg.aimbot_vis_only && !Trace::Available()) {
            ImGui::SameLine(); ImGui::TextDisabled("(trace unavailable: off)");
        }
        ImGui::Checkbox("Draw FOV circle", &g_cfg.aimbot_draw_fov);
        ImGui::SameLine(0.f, 16.f);
        ImGui::ColorEdit4("##fovcol", g_cfg.aimbot_fov_col,
                          ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
        KeyCombo("Aim key", g_cfg.aimbot_key);
        {
            char kn[48];
            char line[96];
            snprintf(line, sizeof(line), "Hold %s to aim", KeyName(g_cfg.aimbot_key, kn, sizeof(kn)));
            SectionLabel(line);
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
    }

    // ---- Visuals (ESP + Glow) ----
    inline void TabVisuals() {
        ImGui::Spacing();
        const bool cols = BeginColumns();
        SectionLabel("Player ESP");
        ImGui::Checkbox("Enable ESP", &g_cfg.esp_enabled);
        ImGui::BeginDisabled(!g_cfg.esp_enabled);

        ImGui::Checkbox("Boxes", &g_cfg.esp_boxes);
        if (g_cfg.esp_boxes) {
            ImGui::Indent();
            ImGui::SetNextItemWidth(140.f);
            ImGui::Combo("Style", &g_cfg.esp_box_style, "Full\0Cornered\0");
            if (g_cfg.esp_box_style == 1) {
                ImGui::SetNextItemWidth(200.f);
                ImGui::SliderFloat("Corner length", &g_cfg.esp_box_corner, 0.05f, 0.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            }
            ImGui::Checkbox("Outer border", &g_cfg.esp_box_outline);
            ImGui::SameLine(0.f, 16.f);
            ImGui::Checkbox("Inner border", &g_cfg.esp_box_inline);
            ImGui::Unindent();
        }

        ImGui::Checkbox("Skeleton",   &g_cfg.esp_skeleton);
        ImGui::Checkbox("Health bar", &g_cfg.esp_health_bar);
        ImGui::Checkbox("Armor bar",  &g_cfg.esp_armor_bar);
        ImGui::Checkbox("Names",      &g_cfg.esp_name);
        ImGui::Checkbox("Show teammates", &g_cfg.esp_team);

        ImGui::Spacing();
        SectionLabel("Colors");
        ImGui::ColorEdit4("Enemy", g_cfg.esp_col_enemy, ImGuiColorEditFlags_NoInputs);
        ImGui::SameLine(0.f, 24.f);
        ImGui::ColorEdit4("Team",  g_cfg.esp_col_team,  ImGuiColorEditFlags_NoInputs);
        ImGui::Checkbox("Visible check", &g_cfg.esp_vis_check);
        ImGui::SameLine(0.f, 16.f);
        ImGui::BeginDisabled(!g_cfg.esp_vis_check);
        ImGui::ColorEdit4("Hidden", g_cfg.esp_col_hidden, ImGuiColorEditFlags_NoInputs);
        ImGui::EndDisabled();
        if (g_cfg.esp_vis_check && !Trace::Available())
            ImGui::TextDisabled("Engine trace unavailable: visibility is off.");
        ImGui::EndDisabled();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Glow");
        ImGui::Checkbox("Enable glow", &g_cfg.glow_enabled);
        ImGui::BeginDisabled(!g_cfg.glow_enabled);
        ImGui::Checkbox("Include teammates", &g_cfg.glow_team);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderInt("Range", &g_cfg.glow_range, 0, 1000, "%d (0 = unlimited)", ImGuiSliderFlags_AlwaysClamp);
        ImGui::ColorEdit4("Enemy##g", g_cfg.glow_col_enemy, ImGuiColorEditFlags_NoInputs);
        ImGui::SameLine(0.f, 24.f);
        ImGui::ColorEdit4("Team##g",  g_cfg.glow_col_team,  ImGuiColorEditFlags_NoInputs);
        ImGui::EndDisabled();

        // ---- World (features/World.hpp): one block, keep together ----
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("World");
        {
            const bool lightOk = World::g_lightReady, expoOk = World::g_ppReady;
            const bool geoOk = WorldScene::g_aggReady || WorldScene::g_meshReady;
            const bool skyOk = WorldScene::g_skyReady, smokeOk = WorldScene::g_smokeReady;
            ImGui::BeginDisabled(!lightOk && !expoOk && !geoOk);
            ImGui::Checkbox("Night mode", &g_cfg.world_night);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Darker exposure, dimmer scene lights, darker map geometry and sky. Fullbright overrides it.");
            ImGui::SameLine(0.f, 16.f);
            ImGui::Checkbox("Fullbright", &g_cfg.world_fullbright);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Fixed bright exposure (no eye adaptation) and brighter scene lights.");
            ImGui::BeginDisabled(!g_cfg.world_night || g_cfg.world_fullbright);
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat("Darkness##w", &g_cfg.world_night_strength, 0.05f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!lightOk && !geoOk);
            ImGui::Checkbox("World tint", &g_cfg.world_tint);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Multiplies the scene lights and the map's own colour (not the sky).");
            ImGui::SameLine(0.f, 16.f);
            ImGui::BeginDisabled(!g_cfg.world_tint);
            ImGui::ColorEdit4("##wtint", g_cfg.world_tint_col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoAlpha);
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!expoOk);
            ImGui::Checkbox("Fixed exposure", &g_cfg.world_exposure);
            ImGui::BeginDisabled(!g_cfg.world_exposure);
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat("Exposure##w", &g_cfg.world_exposure_ev, -3.f, 3.f, "%+.1f EV", ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!skyOk);
            ImGui::Checkbox("Sky colour", &g_cfg.world_sky);
            ImGui::SameLine(0.f, 16.f);
            ImGui::BeginDisabled(!g_cfg.world_sky);
            ImGui::ColorEdit4("##wsky", g_cfg.world_sky_col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoAlpha);
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!smokeOk);
            ImGui::Checkbox("No smoke", &g_cfg.world_nosmoke);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Smoke grenade clouds are not drawn.");
            ImGui::EndDisabled();
            if (!geoOk && (lightOk || expoOk)) ImGui::TextDisabled("Map colour unavailable: night / tint are lights and exposure only.");
            if (!lightOk && !expoOk && !geoOk) ImGui::TextDisabled("Unavailable in this build.");
            else if (!lightOk)       ImGui::TextDisabled("Scene lights unavailable: exposure only.");
            else if (!expoOk)        ImGui::TextDisabled("Exposure unavailable: scene lights only.");
        }
        // ---- end world ----

        NextColumn(cols);
        SectionLabel("Local player");
        ImGui::Checkbox("Third person", &g_cfg.thirdperson_enabled);
        ImGui::BeginDisabled(!g_cfg.thirdperson_enabled);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Distance", &g_cfg.thirdperson_dist, 50.f, 300.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Zoom animation", &g_cfg.thirdperson_anim);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The camera glides out when third person turns on, back in before it turns off,\nand to a new distance when you move the slider.");
        ImGui::BeginDisabled(!g_cfg.thirdperson_anim);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Zoom speed", &g_cfg.thirdperson_anim_speed, 0.25f, 4.f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        KeyCombo("Toggle key##tp", g_cfg.thirdperson_key);
        {
            char kn[48];
            char line[96];
            snprintf(line, sizeof(line), "Press %s to toggle in game", KeyName(g_cfg.thirdperson_key, kn, sizeof(kn)));
            SectionLabel(line);
        }
        ImGui::EndDisabled();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Hit feedback");
        ImGui::Checkbox("Hitmarker", &g_cfg.hitfx_marker);
        ImGui::SameLine(0.f, 16.f);
        ImGui::Checkbox("Damage numbers", &g_cfg.hitfx_numbers);
        ImGui::BeginDisabled(!g_cfg.hitfx_marker && !g_cfg.hitfx_numbers);
        ImGui::ColorEdit4("Normal##hit", g_cfg.hitfx_col_normal, ImGuiColorEditFlags_NoInputs);
        ImGui::SameLine(0.f, 24.f);
        ImGui::ColorEdit4("Head##hit",   g_cfg.hitfx_col_head,   ImGuiColorEditFlags_NoInputs);
        ImGui::SameLine(0.f, 24.f);
        ImGui::ColorEdit4("Kill##hit",   g_cfg.hitfx_col_kill,   ImGuiColorEditFlags_NoInputs);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Duration", &g_cfg.hitfx_duration, 0.3f, 3.f, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Size##hit", &g_cfg.hitfx_size, 0.5f, 2.f, "%.1fx", ImGuiSliderFlags_AlwaysClamp);
        ImGui::BeginDisabled(!g_cfg.hitfx_numbers);
        ImGui::Checkbox("Stack quick hits", &g_cfg.hitfx_stack);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Hits on the same target in quick succession add up into one rising number.");
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Crosshair");
        ImGui::Checkbox("Penetration crosshair", &g_cfg.pen_enabled);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Green: a shot goes through the wall in front with at least the minimum damage (Rage tab, %d now).\nYellow: goes through with less. Red: stops in the wall.", g_cfg.rage_mindmg);
        ImGui::SameLine(0.f, 16.f);
        ImGui::BeginDisabled(!g_cfg.pen_enabled);
        ImGui::Checkbox("Show damage", &g_cfg.pen_show_dmg);
        ImGui::EndDisabled();
        if (g_cfg.pen_enabled && !Autowall::Ok())
            ImGui::TextDisabled("Autowall unavailable in this build: crosshair hidden.");
        // ---- Chams (features/Chams.hpp): one block, keep together ----
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Chams");
        ImGui::Checkbox("Enable chams", &g_cfg.chams_enabled);
        ImGui::BeginDisabled(!g_cfg.chams_enabled && !g_cfg.chams_ov_enabled);   // the overlay draws on teammates too
        ImGui::Checkbox("Include teammates##c", &g_cfg.chams_team);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!g_cfg.chams_enabled);
        {
            // style names; "(unavailable)" once materials were made and a style's did not
            static char names[512];
            int o = 0;
            for (int i = 0; i < Chams::StyleCount; ++i)
                o += sprintf_s(names + o, sizeof(names) - o - 1, "%s%s", Chams::kStyleNames[i],
                               Chams::g_matTried && !Chams::g_styleOk[i].load() ? " (unavailable)" : "") + 1;
            names[o] = 0;
            ImGui::SetNextItemWidth(160.f);
            ImGui::Combo("Material##c", &g_cfg.chams_material, names);
        }
        const int cm = g_cfg.chams_material;
        const bool cmPulse = cm == Chams::Pulse, cmRainbow = cm == Chams::Rainbow;
        const bool cmLayer = cm == Chams::Galaxy || cm == Chams::Energy, cmRim = cm == Chams::Rim || cm == Chams::Crystal;
        if (!cmRainbow)
            ImGui::ColorEdit4("Visible##c", g_cfg.chams_col_vis, ImGuiColorEditFlags_NoInputs);
        if (cmPulse || cmLayer || cmRim) {
            ImGui::SameLine(0.f, 16.f);
            ImGui::ColorEdit4(cmPulse ? "Pulse to##c" : cmRim ? "Rim##c" : "Base##c", g_cfg.chams_col_sec, ImGuiColorEditFlags_NoInputs);
        }
        if (cmPulse || cmRainbow || cmLayer || cmRim) {
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat(cmRim ? "Rim pulse##c" : "Speed##c", &g_cfg.chams_anim_speed, 0.f, 5.f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        }
        if (cmLayer) {
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat("Scale##c", &g_cfg.chams_anim_scale, 0.25f, 4.f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        }
        if (cmRim) {
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat("Rim width##c", &g_cfg.chams_rim_width, 0.5f, 8.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        }
        if (cmRainbow) {
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat("Saturation##c", &g_cfg.chams_rainbow_sat, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat("Brightness##c", &g_cfg.chams_brightness, 0.1f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::Checkbox("Through walls##c", &g_cfg.chams_xqz);
        ImGui::SameLine(0.f, 16.f);
        ImGui::BeginDisabled(!g_cfg.chams_xqz);
        ImGui::ColorEdit4("Hidden##c", g_cfg.chams_col_xqz, ImGuiColorEditFlags_NoInputs);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        // overlay: its own layer over the chams style, or over the normal model with chams off
        ImGui::Checkbox("Overlay##co", &g_cfg.chams_ov_enabled);
        ImGui::BeginDisabled(!g_cfg.chams_ov_enabled);
        {
            static char names[256];
            int o = 0;
            for (int i = 0; i < Chams::OverlayCount; ++i)
                o += sprintf_s(names + o, sizeof(names) - o - 1, "%s%s", Chams::kOverlayNames[i],
                               Chams::g_matTried && !Chams::g_ovOk[i].load() ? " (unavailable)" : "") + 1;
            names[o] = 0;
            ImGui::SetNextItemWidth(160.f);
            ImGui::Combo("Type##co", &g_cfg.chams_ov_type, names);
        }
        const int ot = g_cfg.chams_ov_type;
        const bool otRainbow = ot == Chams::ORainbow, otGalaxy = ot == Chams::OGalaxy;
        const bool otAnim = ot == Chams::OPulse || otRainbow || otGalaxy || ot == Chams::OEnergy;
        if (!otRainbow)
            ImGui::ColorEdit4("Colour##co", g_cfg.chams_ov_col, ImGuiColorEditFlags_NoInputs);
        if (otGalaxy) {
            ImGui::SameLine(0.f, 16.f);
            ImGui::ColorEdit4("Sparkles##co", g_cfg.chams_ov_col2, ImGuiColorEditFlags_NoInputs);
        }
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Intensity##co", &g_cfg.chams_ov_intensity, 0.05f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (otAnim) {
            ImGui::SetNextItemWidth(200.f);
            ImGui::SliderFloat("Speed##co", &g_cfg.chams_ov_speed, 0.f, 5.f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::Checkbox("Overlay through walls##co", &g_cfg.chams_ov_xqz);
        ImGui::EndDisabled();
        // ---- end chams ----
        EndColumns(cols);
        ImGui::Spacing();
    }

    // ---- World ----
    inline void TabWorld() {
        ComingSoon("World");
        ImGui::BulletText("Dropped weapon / grenade / bomb ESP");
        ImGui::BulletText("Sound indicator circles");
        ImGui::BulletText("Grenade trajectory");
    }

    // ---- Configs (JSON profiles, config/ConfigIO.hpp) ----
    inline void ConfigSection() {
        static std::vector<std::string> s_list;
        static std::string s_dir, s_status;
        static bool  s_scanned = false, s_statusOk = true;
        static int   s_sel = -1;
        static char  s_name[ConfigIO::kMaxName + 1] = "";
        static double s_armDelete = -1.0;   // time the Delete button was armed
        static char  s_armName[ConfigIO::kMaxName + 1] = "";   // the name it was armed for

        auto refresh = [&] {
            s_list = ConfigIO::List();
            s_dir  = ConfigIO::Dir();
            s_scanned = true;
            s_sel = -1;
            for (int i = 0; i < (int)s_list.size(); ++i) if (s_list[i] == s_name) s_sel = i;
        };
        auto status = [&](bool ok, const std::string& msg) { s_statusOk = ok; s_status = msg; };
        if (!s_scanned) refresh();

        SectionLabel("Configs");
        const float w = 260.f;
        if (ImGui::BeginListBox("##cfglist", { w, 5.f * ImGui::GetTextLineHeightWithSpacing() })) {
            if (s_list.empty()) ImGui::TextDisabled("No saved configs");
            for (int i = 0; i < (int)s_list.size(); ++i) {
                if (ImGui::Selectable(s_list[i].c_str(), s_sel == i)) {
                    s_sel = i;
                    strncpy_s(s_name, s_list[i].c_str(), _TRUNCATE);
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0) && !ConfigIO::g_testRunActive) {
                    std::string err;
                    if (ConfigIO::LoadLocked(s_name, err)) status(true, std::string("Loaded ") + s_name);   // Render holds g_cfgLock
                    else status(false, err);
                }
            }
            ImGui::EndListBox();
        }
        ImGui::SetNextItemWidth(w);
        ImGui::InputTextWithHint("##cfgname", "Profile name", s_name, sizeof(s_name));

        bool haveName = s_name[0] != 0;
        bool testRun = ConfigIO::g_testRunActive;   // a test run owns the config (tests/Tests.hpp)
        std::string err;
        ImGui::BeginDisabled(!haveName || testRun);
        if (ImGui::Button("Save")) {
            if (ConfigIO::SaveLocked(s_name, err)) { refresh(); status(true, std::string("Saved ") + s_name); }
            else status(false, err);
        }
        ImGui::SameLine();
        if (ImGui::Button("Load")) {
            if (ConfigIO::LoadLocked(s_name, err)) status(true, std::string("Loaded ") + s_name);
            else status(false, err);
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!haveName);
        ImGui::SameLine();
        // armed for one name: picking or typing another name disarms it
        bool armed = s_armDelete >= 0.0 && ImGui::GetTime() - s_armDelete < 3.0 && !strcmp(s_armName, s_name);
        if (ImGui::Button(armed ? "Confirm delete###del" : "Delete###del")) {
            if (!armed) { s_armDelete = ImGui::GetTime(); strncpy_s(s_armName, s_name, _TRUNCATE); }
            else {
                s_armDelete = -1.0;
                if (ConfigIO::Remove(s_name, err)) { status(true, std::string("Deleted ") + s_name); s_name[0] = 0; refresh(); }
                else status(false, err);
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Refresh")) { refresh(); status(true, ""); }

        if (testRun) ImGui::TextColored({ 1.f, 0.75f, 0.35f, 1.f }, "Test run active: Save / Load are off until it ends");
        if (!s_status.empty()) {
            if (s_statusOk) ImGui::TextDisabled("%s", s_status.c_str());
            else ImGui::TextColored({ 1.f, 0.45f, 0.45f, 1.f }, "%s", s_status.c_str());
        }
        if (!s_dir.empty()) ImGui::TextDisabled("%s", s_dir.c_str());
    }

    // ---- Misc ----
    inline void TabMisc() {
        ImGui::Spacing();
        const bool cols = BeginColumns();
        SectionLabel("Movement");
        {
            char kn[48];
            char label[96];
            snprintf(label, sizeof(label), "Bunny hop (hold %s)###bhop", KeyName(g_cfg.bhop_key, kn, sizeof(kn)));
            ImGui::Checkbox(label, &g_cfg.bhop_enabled);
        }
        ImGui::BeginDisabled(!g_cfg.bhop_enabled);
        KeyCombo("Bhop key", g_cfg.bhop_key);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Presses jump on the tick you land (CreateMove).");
        ImGui::SetNextItemWidth(200.f);
        ImGui::Combo("Auto-strafe", &g_cfg.strafe_mode, Movement::kStrafeNames);
        ImGui::BeginDisabled(g_cfg.strafe_mode != Movement::StrafeSubtick);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderInt("Strafe steps", &g_cfg.strafe_steps, 2, 11, "%d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(g_cfg.strafe_mode == 0);
        ImGui::SetNextItemWidth(200.f);
        ImGui::Combo("Strafe direction", &g_cfg.strafe_follow, "View + WASD\0View only\0");
        ImGui::EndDisabled();
        ImGui::TextDisabled("In the air with bhop / jump: speeds up toward WASD (none: the view).");
        ImGui::Checkbox("Velocity graph", &g_cfg.velgraph_enabled);
        ImGui::BeginDisabled(!g_cfg.velgraph_enabled);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Graph length", &g_cfg.velgraph_seconds, 1.f, 4.f, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Speed per tick, jumps (red: lost bhop), strafe state.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Debug");
#if SDK_DEBUG_CONSOLE
        ImGui::Checkbox("Online log", &g_cfg.online_log);
        ImGui::TextDisabled("log.txt: every ragebot shot + hit / miss, 30 s summaries,");
        ImGui::TextDisabled("camera under anti-aim, bhop per 10 hops ([olog] lines).");
#else
        ImGui::TextDisabled("Online log: debug builds only (this build writes no log).");
#endif
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Clan tag (not working yet)");
        // ClanTag::Send is not wired to the game yet: the controls stay (settings are kept in
        // profiles) but are disabled until it is
        ImGui::BeginDisabled(true);
        ImGui::Checkbox("Enable clan tag", &g_cfg.clantag_enabled);
        ImGui::BeginDisabled(!g_cfg.clantag_enabled);
        ImGui::SetNextItemWidth(200.f);
        ImGui::InputText("Text", g_cfg.clantag_text, sizeof(g_cfg.clantag_text));
        ImGui::SetNextItemWidth(200.f);
        ImGui::Combo("Animation", &g_cfg.clantag_anim, ClanTag::kAnimNames);
        ImGui::BeginDisabled(g_cfg.clantag_anim == ClanTag::Static);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Speed", &g_cfg.clantag_speed, 0.5f, 10.f, "%.1f steps/s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Preview:");
        ImGui::SameLine();
        ImGui::Text("[%s]", ClanTag::g_current.c_str());
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::TextDisabled("Not working yet: sending the tag to the game is not wired up.");

        NextColumn(cols);
        ConfigSection();

        ImGui::Spacing();
        ImGui::Separator();
        ComingSoon("Planned");
        ImGui::BulletText("Watermark, FPS/ping");
        EndColumns(cols);
    }

    // ---- Skins (features/Skins.hpp) ----
    // Paint kit id / wear / seed for one item; the picker on the right writes the id of the
    // section whose "Pick" was pressed last.
    inline int* g_skinPickTarget = nullptr;
    inline bool SkinFields(const char* id, int& kit, float& wear, int& seed) {
        bool ch = false;
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(120.f);
        ch |= ImGui::InputInt("Paint kit", &kit);
        ImGui::SameLine();
        if (ImGui::SmallButton(g_skinPickTarget == &kit ? "Picking" : "Pick")) g_skinPickTarget = &kit;
        ImGui::SetNextItemWidth(200.f);
        ch |= ImGui::SliderFloat("Wear", &wear, SkinTable::kMinWear, SkinTable::kMaxWear, "%.5f",
                                 ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(120.f);
        ch |= ImGui::InputInt("Seed", &seed);
        kit = SkinTable::ClampKit(kit); wear = SkinTable::ClampWear(wear); seed = SkinTable::ClampSeed(seed);
        ImGui::PopID();
        return ch;
    }

    inline void TabSkins() {
        ImGui::Spacing();
        const bool cols = BeginColumns();
        SectionLabel("Skin changer");
        ImGui::BeginDisabled(!Skins::g_ready.load());
        ImGui::Checkbox("Enable skins", &g_cfg.skins_enabled);
        ImGui::EndDisabled();
        if (!Skins::g_ready.load()) ImGui::TextDisabled("Unavailable on this game build (see the log).");
        ImGui::TextDisabled("Only you see them. StatTrak off.");
        ImGui::Spacing();

        // guns: list + the selected one's fields
        static int s_sel = 4;   // AK-47
        SkinTable::Table t; SkinTable::Parse(g_cfg.skin_weapons, t);
        SectionLabel("Guns");
        if (ImGui::BeginListBox("##skinguns", { 200.f, 180.f })) {
            for (int i = 0; i < SkinTable::kWeaponCount; ++i) {
                char label[64];
                snprintf(label, sizeof(label), "%s%s", SkinTable::kWeapons[i].name, t.e[i].kit > 0 ? "  *" : "");
                if (ImGui::Selectable(label, s_sel == i)) s_sel = i;
            }
            ImGui::EndListBox();
        }
        SkinTable::Entry& e = t.e[s_sel];
        bool ch = SkinFields("gun", e.kit, e.wear, e.seed);
        if (ImGui::SmallButton("Clear##gun")) { e = SkinTable::Entry{}; ch = true; }
        // the table is rebuilt every frame, so a pick for the gun is remembered as s_gunPick
        static bool s_gunPick = false;
        if (g_skinPickTarget == &e.kit) { g_skinPickTarget = nullptr; s_gunPick = true; }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Knife");
        {
            int idx = 0;
            for (int i = 0; i < SkinTable::kKnifeCount; ++i) if (SkinTable::kKnives[i].def == g_cfg.skin_knife) idx = i + 1;
            ImGui::BeginDisabled(!Skins::g_knifeOk.load());
            ImGui::SetNextItemWidth(200.f);
            if (ImGui::BeginCombo("Model##knife", idx ? SkinTable::kKnives[idx - 1].name : "Default")) {
                if (ImGui::Selectable("Default", idx == 0)) g_cfg.skin_knife = 0;
                for (int i = 0; i < SkinTable::kKnifeCount; ++i)
                    if (ImGui::Selectable(SkinTable::kKnives[i].name, idx == i + 1)) g_cfg.skin_knife = SkinTable::kKnives[i].def;
                ImGui::EndCombo();
            }
            SkinFields("knife", g_cfg.skin_knife_kit, g_cfg.skin_knife_wear, g_cfg.skin_knife_seed);
            ImGui::EndDisabled();
        }
        ImGui::Spacing();
        SectionLabel("Gloves");
        {
            int idx = 0;
            for (int i = 0; i < SkinTable::kGloveCount; ++i) if (SkinTable::kGloves[i].def == g_cfg.skin_glove) idx = i + 1;
            ImGui::BeginDisabled(!Skins::g_glovesOk.load());
            ImGui::SetNextItemWidth(200.f);
            if (ImGui::BeginCombo("Type##glove", idx ? SkinTable::kGloves[idx - 1].name : "Default")) {
                if (ImGui::Selectable("Default", idx == 0)) g_cfg.skin_glove = 0;
                for (int i = 0; i < SkinTable::kGloveCount; ++i)
                    if (ImGui::Selectable(SkinTable::kGloves[i].name, idx == i + 1)) g_cfg.skin_glove = SkinTable::kGloves[i].def;
                ImGui::EndCombo();
            }
            SkinFields("glove", g_cfg.skin_glove_kit, g_cfg.skin_glove_wear, g_cfg.skin_glove_seed);
            if (idx) ImGui::TextDisabled("Kit must be a %s one (filter: %s).", SkinTable::kGloves[idx - 1].name, SkinTable::kGloves[idx - 1].kitPrefix);
            ImGui::EndDisabled();
        }
        if (g_skinPickTarget) s_gunPick = false;

        NextColumn(cols);
        SectionLabel("Paint kits");
        static char s_filter[48] = "";
        ImGui::SetNextItemWidth(260.f);
        ImGui::InputTextWithHint("##kitfilter", "filter (name or id)", s_filter, sizeof(s_filter));
        ImGui::TextDisabled("Pick target: %s", s_gunPick ? SkinTable::kWeapons[s_sel].name
            : g_skinPickTarget == &g_cfg.skin_knife_kit ? "knife" : g_skinPickTarget == &g_cfg.skin_glove_kit ? "gloves" : "none (press Pick)");
        static std::vector<Skins::MenuKit> s_kits;
        static std::string s_lastFilter = "\x01";
        static bool s_have = false;
        if (s_lastFilter != s_filter || !s_have) { s_have = Skins::KitList(s_filter, s_kits); if (s_have) s_lastFilter = s_filter; }
        if (!s_have) ImGui::TextDisabled("Paint kit list not loaded (econ schema not found yet).");
        else if (ImGui::BeginListBox("##kits", { 360.f, 420.f })) {
            for (const auto& k : s_kits) {
                char label[128];
                snprintf(label, sizeof(label), "%5d  %s", k.id, k.name.c_str());
                if (ImGui::Selectable(label, false)) {
                    if (s_gunPick) { e.kit = k.id; ch = true; }
                    else if (g_skinPickTarget) *g_skinPickTarget = k.id;
                }
            }
            ImGui::EndListBox();
        }
        if (ch) SkinTable::Format(t, g_cfg.skin_weapons, sizeof(g_cfg.skin_weapons));
        ImGui::Spacing();
        ImGui::TextDisabled("Not in v1: agents, custom colours, StatTrak,");
        ImGui::TextDisabled("name tags, kill-feed icons.");
        EndColumns(cols);
    }

    // ---- Lua ----
    inline void TabLua() {
        ComingSoon("Lua (LuaJIT)");
        ImGui::BulletText("Script list + reload");
        ImGui::BulletText("Render / event API bindings");
    }

    inline void Render() {
        if (!g_open) return;
        // the widgets below write g_cfg: hold the config lock while drawing, so a test run's
        // whole-config copy (tests/Tests.hpp Start / Finish) never interleaves with an edit
        AcquireSRWLockExclusive(&ConfigIO::g_cfgLock);
        struct Unlock { ~Unlock() { ReleaseSRWLockExclusive(&ConfigIO::g_cfgLock); } } unlock;

        // Two columns of ~408 px each (the old single-column content width) plus a 24 px gap.
        ImGui::SetNextWindowSize({ 880.f, 0.f }, ImGuiCond_Always);
        ImGui::SetNextWindowPos({ 80.f, 80.f }, ImGuiCond_FirstUseEver);
        ImGui::Begin("##molly_sdk", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_AlwaysAutoResize);

        GradientTitle("Molly's SDK", 24.f);
        SectionLabel("counter-strike 2  /  internal");
        ImGui::Spacing();

        if (ImGui::BeginTabBar("##tabs")) {
            if (ImGui::BeginTabItem("Rage"))    { TabRage();   ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Legit"))   { TabLegit();  ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Visuals")) { TabVisuals();ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("World"))   { TabWorld();  ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Skins"))   { TabSkins();  ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Misc"))    { TabMisc();   ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Lua"))     { TabLua();    ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }

        ImGui::Separator();
        SectionLabel("DELETE  toggle menu      INSERT  eject");

        ImGui::End();
    }
}
