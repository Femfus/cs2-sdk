#pragma once
#include <cstdio>
#include <cstdarg>
#include <imgui.h>
#include "../math/Vector.hpp"

// Thin wrappers around ImGui's foreground draw list so feature code stays clean.
namespace Draw {

    inline ImDrawList* DL() { return ImGui::GetBackgroundDrawList(); }

    inline ImColor Col(const float c[4]) {
        return ImColor(c[0], c[1], c[2], c[3]);
    }

    // 2-pixel box with 1-pixel black outline
    inline void Box(float x, float y, float w, float h, ImColor col) {
        DL()->AddRect({ x-1, y-1 }, { x+w+1, y+h+1 }, IM_COL32(0,0,0,180), 0.f, 0, 3.f);
        DL()->AddRect({ x,   y   }, { x+w,   y+h   }, col,                 0.f, 0, 1.5f);
    }

    // Corner-box (CS-style)
    inline void BoxCorner(float x, float y, float w, float h, ImColor col, float seg = 0.25f) {
        float sx = w * seg, sy = h * seg;
        auto L = DL();
        // top-left
        L->AddLine({x, y},      {x+sx, y},      col, 1.5f);
        L->AddLine({x, y},      {x, y+sy},      col, 1.5f);
        // top-right
        L->AddLine({x+w, y},    {x+w-sx, y},    col, 1.5f);
        L->AddLine({x+w, y},    {x+w, y+sy},    col, 1.5f);
        // bottom-left
        L->AddLine({x, y+h},    {x+sx, y+h},    col, 1.5f);
        L->AddLine({x, y+h},    {x, y+h-sy},    col, 1.5f);
        // bottom-right
        L->AddLine({x+w, y+h},  {x+w-sx, y+h},  col, 1.5f);
        L->AddLine({x+w, y+h},  {x+w, y+h-sy},  col, 1.5f);
    }

    inline void Line(Vector2 a, Vector2 b, ImColor col, float thickness = 1.f) {
        DL()->AddLine({a.x, a.y}, {b.x, b.y}, col, thickness);
    }

    // Health bar on the left side of a box
    inline void HealthBar(float x, float y, float h, int hp) {
        hp = hp < 0 ? 0 : hp > 100 ? 100 : hp;
        float filled = h * (hp / 100.f);
        float r = 1.f - hp / 100.f, g = hp / 100.f;
        ImColor bar(r, g, 0.f, 1.f);
        DL()->AddRectFilled({x-6, y},         {x-3, y+h},          IM_COL32(0,0,0,150));
        DL()->AddRectFilled({x-6, y+(h-filled)}, {x-3, y+h},       bar);
    }

    inline void Text(float x, float y, ImColor col, const char* fmt, ...) {
        char buf[256];
        va_list args; va_start(args, fmt); vsnprintf(buf, sizeof(buf), fmt, args); va_end(args);
        DL()->AddText({x, y}, col, buf);
    }
}
