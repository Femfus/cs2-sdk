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
        ImGui::BeginDisabled(!g_cfg.rage_autowall);
        ImGui::SetNextItemWidth(220.f);
        ImGui::SliderInt("Minimum damage", &g_cfg.rage_mindmg, 1, 120, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Least predicted damage for a shot (visible or through walls). A target with less health left is shot anyway.");
        ImGui::EndDisabled();
        if (g_cfg.rage_autowall && !Autowall::Ok())
            ImGui::TextDisabled("Autowall unavailable in this build: visible points only.");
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
        if (g_cfg.aimbot_vis_only && !Trace::Ok()) {
            ImGui::SameLine(); ImGui::TextDisabled("(trace unavailable: off)");
        }
        ImGui::Checkbox("Draw FOV circle", &g_cfg.aimbot_draw_fov);
        ImGui::SameLine(0.f, 16.f);
        ImGui::ColorEdit4("##fovcol", g_cfg.aimbot_fov_col,
                          ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
        SectionLabel("Hold left mouse button to aim");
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
        if (g_cfg.esp_vis_check && !Trace::Ok())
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
        ImGui::SliderInt("Range", &g_cfg.glow_range, 50, 1000, "%d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::ColorEdit4("Enemy##g", g_cfg.glow_col_enemy, ImGuiColorEditFlags_NoInputs);
        ImGui::SameLine(0.f, 24.f);
        ImGui::ColorEdit4("Team##g",  g_cfg.glow_col_team,  ImGuiColorEditFlags_NoInputs);
        ImGui::EndDisabled();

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
        SectionLabel("Press V to toggle in game");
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
            ImGui::SetTooltip("Green: a shot goes through the wall in front with at least the minimum damage (Rage tab).\nYellow: goes through with less. Red: stops in the wall.");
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
        ImGui::Spacing();
        const bool cols = BeginColumns();
        SectionLabel("Items");
        ImGui::Checkbox("Dropped weapons", &g_cfg.world_weapons);
        ImGui::Checkbox("Grenades", &g_cfg.world_nades);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Grenades on the ground and thrown ones in flight.");
        ImGui::Checkbox("Bomb", &g_cfg.world_bomb);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Dropped or planted C4. Planted: time left, and the defuse time while it is defused.");
        ImGui::BeginDisabled(!g_cfg.world_weapons && !g_cfg.world_nades && !g_cfg.world_bomb);
        ImGui::Checkbox("Box##w", &g_cfg.world_box);
        ImGui::SameLine(0.f, 16.f);
        ImGui::Checkbox("Ammo", &g_cfg.world_ammo);
        ImGui::SameLine(0.f, 16.f);
        ImGui::Checkbox("Distance##w", &g_cfg.world_dist);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Max distance", &g_cfg.world_max_dist, 250.f, 8000.f, "%.0f u", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Items farther away are not drawn. The planted bomb is always drawn.");

        ImGui::Spacing();
        SectionLabel("Colors");
        ImGui::ColorEdit4("Weapons##w", g_cfg.world_col_weapon, ImGuiColorEditFlags_NoInputs);
        ImGui::SameLine(0.f, 24.f);
        ImGui::ColorEdit4("Grenades##w", g_cfg.world_col_nade, ImGuiColorEditFlags_NoInputs);
        ImGui::SameLine(0.f, 24.f);
        ImGui::ColorEdit4("Bomb##w", g_cfg.world_col_bomb, ImGuiColorEditFlags_NoInputs);
        ImGui::EndDisabled();
        if (World::Unavailable())
            ImGui::TextDisabled("Entity names unreadable in this build: item ESP is off.");

        NextColumn(cols);
        SectionLabel("Grenade trajectory");
        ImGui::Checkbox("Predict held grenade", &g_cfg.world_traj);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("While the pin is pulled: the path the grenade will fly, its bounces and where it ends.");
        ImGui::Checkbox("Thrown grenade paths", &g_cfg.world_traj_live);
        ImGui::BeginDisabled(!g_cfg.world_traj && !g_cfg.world_traj_live);
        ImGui::ColorEdit4("Path##w", g_cfg.world_col_traj, ImGuiColorEditFlags_NoInputs);
        ImGui::EndDisabled();
        if (g_cfg.world_traj && !World::PredOk())
            ImGui::TextDisabled("Engine trace unavailable: prediction is off.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        SectionLabel("Sound");
        ImGui::Checkbox("Footstep rings", &g_cfg.world_sound);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A ring at an enemy's feet for each step it runs (faster than walking, on the ground).");
        ImGui::SameLine(0.f, 16.f);
        ImGui::BeginDisabled(!g_cfg.world_sound);
        ImGui::ColorEdit4("Ring##w", g_cfg.world_col_sound, ImGuiColorEditFlags_NoInputs);
        ImGui::SetNextItemWidth(200.f);
        ImGui::SliderFloat("Ring size", &g_cfg.world_sound_radius, 10.f, 120.f, "%.0f u", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        EndColumns(cols);
        ImGui::Spacing();
    }

    // ---- Configs (JSON profiles, config/ConfigIO.hpp) ----
    inline void ConfigSection() {
        static std::vector<std::string> s_list;
        static std::string s_dir, s_status;
        static bool  s_scanned = false, s_statusOk = true;
        static int   s_sel = -1;
        static char  s_name[ConfigIO::kMaxName + 1] = "";
        static double s_armDelete = -1.0;   // time the Delete button was armed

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
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
                    std::string err;
                    if (ConfigIO::Load(s_name, err)) status(true, std::string("Loaded ") + s_name);
                    else status(false, err);
                }
            }
            ImGui::EndListBox();
        }
        ImGui::SetNextItemWidth(w);
        ImGui::InputTextWithHint("##cfgname", "Profile name", s_name, sizeof(s_name));

        bool haveName = s_name[0] != 0;
        std::string err;
        ImGui::BeginDisabled(!haveName);
        if (ImGui::Button("Save")) {
            if (ConfigIO::Save(s_name, err)) { refresh(); status(true, std::string("Saved ") + s_name); }
            else status(false, err);
        }
        ImGui::SameLine();
        if (ImGui::Button("Load")) {
            if (ConfigIO::Load(s_name, err)) status(true, std::string("Loaded ") + s_name);
            else status(false, err);
        }
        ImGui::SameLine();
        bool armed = s_armDelete >= 0.0 && ImGui::GetTime() - s_armDelete < 3.0;
        if (ImGui::Button(armed ? "Confirm delete" : "Delete")) {
            if (!armed) s_armDelete = ImGui::GetTime();
            else {
                s_armDelete = -1.0;
                if (ConfigIO::Remove(s_name, err)) { status(true, std::string("Deleted ") + s_name); s_name[0] = 0; refresh(); }
                else status(false, err);
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Refresh")) { refresh(); status(true, ""); }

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
        ImGui::Checkbox("Bunny hop (hold space)", &g_cfg.bhop_enabled);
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

        SectionLabel("Clan tag");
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
        ImGui::TextDisabled("Preview only: sending to the game is not wired up yet.");
        ImGui::EndDisabled();

        NextColumn(cols);
        ConfigSection();

        ImGui::Spacing();
        ImGui::Separator();
        ComingSoon("Planned");
        ImGui::BulletText("Watermark, FPS/ping");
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
            if (ImGui::BeginTabItem("Misc"))    { TabMisc();   ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Lua"))     { TabLua();    ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }

        ImGui::Separator();
        SectionLabel("DELETE  toggle menu      INSERT  eject");

        ImGui::End();
    }
}
