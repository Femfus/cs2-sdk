#pragma once
#include <cstdio>
#include <cstdarg>
#include <imgui.h>
#include "../math/Vector.hpp"

// Thin wrappers around ImGui's background draw list (under the menu) so feature code stays clean.
namespace Draw {

    inline ImDrawList* DL() { return ImGui::GetBackgroundDrawList(); }

    inline ImColor Col(const float c[4]) {
        return ImColor(c[0], c[1], c[2], c[3]);
    }

    constexpr ImU32 kBlack = IM_COL32(0, 0, 0, 200);

    // Full box with optional inner/outer black borders (border sandwiches the color line)
    inline void BoxFull(float x, float y, float w, float h, ImColor col, bool outline, bool inl) {
        auto L = DL();
        if (outline) L->AddRect({ x-1, y-1 }, { x+w+1, y+h+1 }, kBlack, 0.f, 0, 1.f);
        L->AddRect({ x, y }, { x+w, y+h }, col, 0.f, 0, 1.f);
        if (inl)     L->AddRect({ x+1, y+1 }, { x+w-1, y+h-1 }, kBlack, 0.f, 0, 1.f);
    }

    // Corner box; seg is the corner length as a fraction of each side (0..0.5)
    inline void BoxCorner(float x, float y, float w, float h, ImColor col,
                          float seg, bool outline, bool inl) {
        float sx = w * seg, sy = h * seg;
        auto L = DL();
        // 8 corner segments: optional black underlay (outline) then color, optional inner black
        // line 1.5 px toward the box centre (beside the color line, not on top of it)
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        auto seg2 = [&](ImVec2 a, ImVec2 b) {
            if (outline) L->AddLine({a.x, a.y}, {b.x, b.y}, kBlack, 3.f);
            L->AddLine(a, b, col, 1.5f);
            if (inl) {
                float dx = 0.f, dy = 0.f;
                if (a.y == b.y) dy = a.y < cy ? 1.5f : -1.5f;   // horizontal segment: move down / up
                else            dx = a.x < cx ? 1.5f : -1.5f;   // vertical segment: move right / left
                L->AddLine({a.x + dx, a.y + dy}, {b.x + dx, b.y + dy}, kBlack, 0.5f);
            }
        };
        seg2({x, y},     {x+sx, y});     seg2({x, y},     {x, y+sy});       // TL
        seg2({x+w, y},   {x+w-sx, y});   seg2({x+w, y},   {x+w, y+sy});     // TR
        seg2({x, y+h},   {x+sx, y+h});   seg2({x, y+h},   {x, y+h-sy});     // BL
        seg2({x+w, y+h}, {x+w-sx, y+h}); seg2({x+w, y+h}, {x+w, y+h-sy});   // BR
    }

    // Dispatch based on config style
    inline void BoxStyled(float x, float y, float w, float h, ImColor col,
                          int style, float corner, bool outline, bool inl) {
        if (style == 0) BoxFull(x, y, w, h, col, outline, inl);
        else            BoxCorner(x, y, w, h, col, corner, outline, inl);
    }

    inline void Line(Vector2 a, Vector2 b, ImColor col, float thickness = 1.f) {
        DL()->AddLine({a.x, a.y}, {b.x, b.y}, col, thickness);
    }

    // Health bar on the left side of a box (green->red by hp)
    inline void HealthBar(float x, float y, float h, int hp) {
        hp = hp < 0 ? 0 : hp > 100 ? 100 : hp;
        float filled = h * (hp / 100.f);
        float r = 1.f - hp / 100.f, g = hp / 100.f;
        ImColor bar(r, g, 0.f, 1.f);
        DL()->AddRectFilled({x-6, y-1},            {x-2, y+h+1}, IM_COL32(0,0,0,180));
        DL()->AddRectFilled({x-5, y+(h-filled)},   {x-3, y+h},   bar);
    }

    // Armor bar on the right side of a box (blue)
    inline void ArmorBar(float x, float y, float w, float h, int armor) {
        armor = armor < 0 ? 0 : armor > 100 ? 100 : armor;
        float filled = h * (armor / 100.f);
        ImColor bar(0.30f, 0.60f, 1.f, 1.f);
        DL()->AddRectFilled({x+w+2, y-1},          {x+w+6, y+h+1}, IM_COL32(0,0,0,180));
        DL()->AddRectFilled({x+w+3, y+(h-filled)}, {x+w+5, y+h},   bar);
    }

    inline void Text(float x, float y, ImColor col, const char* fmt, ...) {
        char buf[256];
        va_list args; va_start(args, fmt); vsnprintf(buf, sizeof(buf), fmt, args); va_end(args);
        DL()->AddText({x, y}, col, buf);
    }
}
