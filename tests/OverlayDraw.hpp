#pragma once
// Test overlay, the drawing half (render thread): the panel and the in-world shot markers
// drawn from a Snap. tests/Overlay.hpp fills the Snap on the game thread and hands the
// render thread a copy; nothing here reads game memory, so a scratch preview can draw it
// with made-up data. The look is the menu's (menu/Menu.hpp): its theme colours, the Inter
// font and the gradient title.
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <cfloat>
#include <imgui.h>
#include "../math/Vector.hpp"
#include "../menu/Menu.hpp"

namespace TestOverlay {

    // ShotLog::State / ShotLog::Reason, copied so this header needs no game code
    // (tests/Overlay.hpp static_asserts that they still match).
    enum ShotState : uint8_t { SPending = 0, SHit, SMiss, SNoFire };
    inline const char* kReasonNames[] = { "-", "occlusion", "lagcomp/moved", "recoil", "spread", "resolver", "unknown" };
    constexpr int kReasonCount = 7;

    constexpr int       kChecks    = 24;     // check lines kept (the latest)
    constexpr int       kRows      = 5;      // "last shots" rows
    constexpr int       kMarks     = 48;     // in-world markers
    constexpr int       kCaseShots = 64;     // per-shot squares of the current case
    constexpr ULONGLONG kLingerMs  = 10000;  // the panel stays this long after a run (last second fades)
    constexpr ULONGLONG kMarkMs    = 1000;   // a resolved marker fades out over this
    constexpr ULONGLONG kPendingMs = 600;    // an unresolved press is shown this long at most

    struct ShotRow  { int n; uint8_t state, reason; bool head, killed; int dmg, lat, hc; };
    struct Mark     { Vector3 point; uint8_t state, reason; bool head; ULONGLONG pressMs, doneMs; };
    struct CheckRow { bool pass; char text[124]; };

    struct Snap {
        // run
        bool      enabled = true;            // overlay=0 in the request hides it for that run
        bool      done = false;
        ULONGLONG runStart = 0, endMs = 0;   // GetTickCount64
        float     secs = 0.f;                // the run's length (done)
        char      scenario[32] = {}, params[96] = {};
        int       step = 0, steps = 0;       // 0-based step index, step count
        char      stepName[32] = {};
        ULONGLONG stepStart = 0;
        unsigned  stepTimeout = 0;           // ms, 0 = none
        // case (scenarios that call SetCase)
        int       caseIdx = -1, caseCount = 0, want = 0;
        char      caseName[24] = {}, caseDesc[64] = {}, caseParams[80] = {};
        int       presses = 0, fired = 0, hits = 0, head = 0, killed = 0, nofire = 0, misses = 0, pending = 0;
        int       nCase = 0;
        uint8_t   caseShots[kCaseShots] = {};   // ShotState | 0x80 head
        int       nRows = 0;
        ShotRow   rows[kRows] = {};             // newest first
        // checks and result
        int       pass = 0, fail = 0, nChecks = 0;
        CheckRow  checks[kChecks] = {};
        char      summary[128] = {}, failLine[200] = {};
        char      game[48] = {};             // game state (engine/GameState.hpp Summary): "InMap de_nuke"
        // world
        bool      bot = false;
        Vector3   botOrigin{};
        float     botDist = 0.f;
        int       nMarks = 0;
        Mark      marks[kMarks] = {};
    };

    // ---- colours: the menu's theme (Menu::ApplyTheme) plus a pass green ----
    namespace Col {
        inline const ImVec4 Accent  = { 0.56f, 0.48f, 1.00f, 1.f };    // theme accent
        inline const ImVec4 Text    = { 0.90f, 0.91f, 0.94f, 1.f };    // ImGuiCol_Text
        inline const ImVec4 Grey    = { 0.42f, 0.43f, 0.48f, 1.f };    // ImGuiCol_TextDisabled
        inline const ImVec4 Frame   = { 0.118f, 0.118f, 0.133f, 1.f }; // ImGuiCol_FrameBg
        inline const ImVec4 Empty   = { 0.180f, 0.180f, 0.200f, 1.f }; // ImGuiCol_FrameBgActive: a shot not fired yet
        inline const ImVec4 Red     = { 1.00f, 0.45f, 0.45f, 1.f };    // the menu's error text
        inline const ImVec4 Green   = { 0.42f, 0.86f, 0.56f, 1.f };
        inline const ImVec4 GreenLo = { 0.25f, 0.52f, 0.36f, 1.f };    // body hit (head hits are Green)
    }
    // Colour with the current style alpha (the panel fades out through it)
    inline ImU32 U32(ImVec4 c, float a = 1.f) {
        c.w *= a * ImGui::GetStyle().Alpha;
        return ImGui::ColorConvertFloat4ToU32(c);
    }
    inline const ImVec4& StateCol(int state, bool head) {
        switch (state) {
            case SHit:    return head ? Col::Green : Col::GreenLo;
            case SMiss:   return Col::Red;
            case SNoFire: return Col::Grey;
            default:      return Col::Accent;
        }
    }

    // ---- panel pieces ----
    // Small rounded tag ending at x = `right` (window coordinates) on the current line.
    inline void Pill(const char* text, const ImVec4& col, float right, float lineH) {
        ImGui::PushFont(nullptr, 12.f);
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 sz = { ts.x + 14.f, ts.y + 6.f };
        ImGui::SameLine(right - sz.x);
        ImVec2 p = ImGui::GetCursorScreenPos();
        p.y += (lineH - sz.y) * 0.5f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, { p.x + sz.x, p.y + sz.y }, U32(col, 0.18f), sz.y * 0.5f);
        dl->AddText({ p.x + 7.f, p.y + 3.f }, U32(col), text);
        ImGui::Dummy({ sz.x, lineH });
        ImGui::PopFont();
    }

    // Text right-aligned to x = `right` on the current line.
    inline void RightText(float right, const ImVec4& col, const char* text) {
        ImGui::SameLine(right - ImGui::CalcTextSize(text).x);
        ImGui::TextColored(col, "%s", text);
    }

    inline void Bar(float frac, const ImVec4& col, float h = 5.f) {
        frac = frac < 0.f ? 0.f : frac > 1.f ? 1.f : frac;
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, { p.x + w, p.y + h }, U32(Col::Frame), h * 0.5f);
        if (frac > 0.f) dl->AddRectFilled(p, { p.x + w * frac, p.y + h }, U32(col), h * 0.5f);
        ImGui::Dummy({ w, h });
    }

    // One square per shot of the case: head hit / body hit / miss / no fire / pending / not yet.
    inline void ShotSquares(const Snap& s, ULONGLONG now) {
        int n = s.want > s.nCase ? s.want : s.nCase;
        if (n > kCaseShots) n = kCaseShots;
        if (n <= 0) return;
        float w = ImGui::GetContentRegionAvail().x, gap = 3.f;
        float sq = (w - gap * (n - 1)) / n;
        if (sq > 13.f) sq = 13.f;
        if (sq < 3.f) { sq = 3.f; gap = 1.f; }
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float pulse = 0.55f + 0.45f * sinf((float)(now % 100000) * 0.012f);
        for (int i = 0; i < n; ++i) {
            ImVec2 a = { p.x + i * (sq + gap), p.y }, b = { a.x + sq, a.y + sq };
            if (i >= s.nCase) { dl->AddRectFilled(a, b, U32(Col::Empty), 3.f); continue; }
            int st = s.caseShots[i] & 0x7F;
            bool head = (s.caseShots[i] & 0x80) != 0;
            dl->AddRectFilled(a, b, U32(StateCol(st, head), st == SPending ? pulse : 1.f), 3.f);
        }
        ImGui::Dummy({ w, sq });
    }

    // Stat column: big value over a small grey label, at x = `x` (window coordinates).
    inline void Stat(float x, const char* value, const ImVec4& col, const char* label, bool first) {
        if (!first) ImGui::SameLine(x); else ImGui::SetCursorPosX(x);
        ImGui::BeginGroup();
        ImGui::PushFont(nullptr, 18.f);
        ImGui::TextColored(col, "%s", value);
        ImGui::PopFont();
        ImGui::PushFont(nullptr, 11.f);
        ImGui::TextColored(Col::Grey, "%s", label);
        ImGui::PopFont();
        ImGui::EndGroup();
    }

    inline void CheckLine(const CheckRow& c) {
        ImGui::TextColored(c.pass ? Col::Green : Col::Red, c.pass ? "PASS" : "FAIL");
        ImGui::SameLine(52.f);
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextUnformatted(c.text);
        ImGui::PopTextWrapPos();
    }

    // ---- the panel (top-right, the menu's look) ----
    // Returns true when the panel window was drawn (ImGui::Begin open); rect = its position
    // and size (x, y, w, h) in that frame (tests/Overlay.hpp counts them for the run's check).
    inline bool DrawPanel(const Snap& s, float sw, ULONGLONG now, float alpha, float* rect = nullptr) {
        bool drawn = false;
        constexpr float kW = 360.f;
        ImGui::SetNextWindowPos({ sw - 20.f, 20.f }, ImGuiCond_Always, { 1.f, 0.f });
        ImGui::SetNextWindowSize({ kW, 0.f }, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.86f);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 14.f, 12.f });
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 8.f, 5.f });
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
            ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("##sdk_test_overlay", nullptr, flags)) {
            drawn = true;
            if (rect) {
                ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
                rect[0] = p.x; rect[1] = p.y; rect[2] = z.x; rect[3] = z.y;
            }
            ImGui::PushFont(nullptr, 13.f);
            const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            char buf[160];

            // title + state
            Menu::GradientTitle("Test runner", 20.f);
            float titleH = ImGui::GetItemRectSize().y;
            const ImVec4& stc = !s.done ? Col::Accent : s.fail ? Col::Red : Col::Green;
            Pill(!s.done ? "RUNNING" : s.fail ? "FAILED" : "PASSED", stc, right, titleH);

            // scenario + parameters
            ImGui::TextUnformatted(s.scenario);
            if (s.params[0]) { ImGui::SameLine(); ImGui::TextColored(Col::Grey, "%s", s.params); }

            // step + elapsed, overall progress
            float elapsed = s.done ? s.secs : (float)(now - s.runStart) / 1000.f;
            if (s.done) snprintf(buf, sizeof(buf), "Finished");
            else if (!s.steps) snprintf(buf, sizeof(buf), "%s", s.stepName);   // waiting for a map (no run yet)
            else snprintf(buf, sizeof(buf), "Step %d/%d  %s", s.step + 1, s.steps, s.stepName);
            ImGui::TextColored(Col::Text, "%s", buf);
            if (!s.done && s.steps) {
                char t[48];
                float stepS = (float)(now - s.stepStart) / 1000.f;
                if (s.stepTimeout) snprintf(t, sizeof(t), "%.1f / %.0f s", stepS, s.stepTimeout / 1000.f);
                else snprintf(t, sizeof(t), "%.1f s", stepS);
                ImGui::SameLine(); ImGui::TextColored(Col::Grey, "%s", t);
            }
            snprintf(buf, sizeof(buf), "%.1f s", elapsed);
            RightText(right, Col::Text, buf);
            float frac;
            if (s.done) frac = 1.f;
            else if (s.caseIdx >= 0 && s.caseCount > 0) {
                float c = s.want > 0 ? (float)s.fired / (float)s.want : 0.f;
                frac = ((float)s.caseIdx + (c > 1.f ? 1.f : c)) / (float)s.caseCount;
            } else frac = s.steps ? (float)s.step / (float)s.steps : 0.f;
            Bar(frac, s.done ? stc : Col::Accent);

            // current case
            if (s.caseIdx >= 0) {
                ImGui::Spacing();
                snprintf(buf, sizeof(buf), "CASE %d/%d", s.caseIdx + 1, s.caseCount);
                ImGui::TextColored(Col::Grey, "%s", buf);
                if (s.caseParams[0]) RightText(right, Col::Grey, s.caseParams);
                ImGui::PushFont(nullptr, 15.f);
                ImGui::TextUnformatted(s.caseName);
                ImGui::PopFont();
                if (s.caseDesc[0]) { ImGui::SameLine(); ImGui::TextColored(Col::Grey, "%s", s.caseDesc); }
                ShotSquares(s, now);

                float x0 = ImGui::GetCursorPosX(), cw = (right - x0) / 4.f;
                char v[32], l[32];
                snprintf(v, sizeof(v), "%d/%d", s.fired, s.want);
                if (s.nofire) snprintf(l, sizeof(l), "shots  %d nofire", s.nofire); else snprintf(l, sizeof(l), "shots");
                Stat(x0, v, Col::Text, l, true);
                snprintf(v, sizeof(v), "%d", s.hits);
                Stat(x0 + cw, v, s.hits ? Col::Green : Col::Text, "hits", false);
                if (s.fired) snprintf(v, sizeof(v), "%.0f%%", 100.f * s.hits / s.fired); else snprintf(v, sizeof(v), "-");
                Stat(x0 + cw * 2, v, Col::Text, "hit rate", false);
                snprintf(v, sizeof(v), "%d", s.head);
                Stat(x0 + cw * 3, v, s.head ? Col::Green : Col::Text, "head", false);

                // last shots
                if (s.nRows) {
                    ImGui::Spacing();
                    for (int i = 0; i < s.nRows; ++i) {
                        const ShotRow& r = s.rows[i];
                        const ImVec4& c = StateCol(r.state, r.head);
                        ImGui::TextColored(Col::Grey, "#%d", r.n);
                        ImGui::SameLine(44.f);
                        static const char* kWord[] = { "...", "HIT", "MISS", "NO FIRE" };
                        ImGui::TextColored(r.state == SHit ? Col::Green : c, "%s", kWord[r.state & 3]);
                        ImGui::SameLine(108.f);
                        if (r.state == SHit) {
                            if (r.killed) snprintf(buf, sizeof(buf), "kill  \xC2\xB7  %d t", r.lat);
                            else snprintf(buf, sizeof(buf), "%s  \xC2\xB7  dmg %d  \xC2\xB7  %d t", r.head ? "head" : "body", r.dmg, r.lat);
                        } else if (r.state == SMiss)
                            snprintf(buf, sizeof(buf), "%s", r.reason < kReasonCount ? kReasonNames[r.reason] : "?");
                        else if (r.state == SNoFire) snprintf(buf, sizeof(buf), "weapon not ready");
                        else snprintf(buf, sizeof(buf), "waiting for the server");
                        ImGui::TextColored(r.state == SMiss ? Col::Text : Col::Grey, "%s", buf);
                        if (r.hc >= 0) { snprintf(buf, sizeof(buf), "hc %d", r.hc); RightText(right, Col::Grey, buf); }
                    }
                }
            }

            // checks: in order while running; failures first once done
            if (s.nChecks) {
                ImGui::Spacing();
                ImGui::TextColored(Col::Grey, "CHECKS");
                snprintf(buf, sizeof(buf), "%d passed  \xC2\xB7  %d failed", s.pass, s.fail);
                RightText(right, s.fail ? Col::Red : Col::Grey, buf);
                constexpr int kShow = 10;
                int shown = 0;
                if (s.done) {
                    for (int i = 0; i < s.nChecks && shown < kShow; ++i) if (!s.checks[i].pass) { CheckLine(s.checks[i]); ++shown; }
                    for (int i = 0; i < s.nChecks && shown < kShow; ++i) if (s.checks[i].pass)  { CheckLine(s.checks[i]); ++shown; }
                } else {
                    for (int i = s.nChecks > kShow ? s.nChecks - kShow : 0; i < s.nChecks; ++i) { CheckLine(s.checks[i]); ++shown; }
                }
                if (shown < s.nChecks) ImGui::TextColored(Col::Grey, "+ %d more in the result file", s.nChecks - shown);
            }

            // result
            if (s.done) {
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::PushFont(nullptr, 15.f);
                ImGui::PushTextWrapPos(0.f);
                ImGui::TextColored(stc, "%s", s.summary);
                ImGui::PopTextWrapPos();
                ImGui::PopFont();
                if (s.failLine[0]) {
                    ImGui::PushTextWrapPos(0.f);
                    ImGui::TextColored(Col::Red, "%s", s.failLine);
                    ImGui::PopTextWrapPos();
                }
            }

            // keys
            ImGui::PushFont(nullptr, 11.f);
            if (s.done) {
                ULONGLONG left = now - s.endMs < kLingerMs ? (kLingerMs - (now - s.endMs)) / 1000 + 1 : 0;
                snprintf(buf, sizeof(buf), "F8  hide        closes in %llu s", (unsigned long long)left);
            } else snprintf(buf, sizeof(buf), "F8  hide        F7  abort");
            ImGui::TextColored(Col::Grey, "%s", buf);
            if (s.game[0]) RightText(right, Col::Grey, s.game);
            ImGui::PopFont();
            ImGui::PopFont();
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        return drawn;
    }

    // ---- in-world: the test bot, the aimed point of each shot, its result ----
    // project(world, screen) -> false if behind the camera (W2S with the frame's matrix).
    template <class Project>
    inline void DrawWorld(const Snap& s, Project&& project, ImDrawList* dl, float sw, float sh, ULONGLONG now) {
        ImFont* font = ImGui::GetFont();
        auto label = [&](float x, float y, ImU32 col, const char* text, float size) {
            dl->AddText(font, size, { x + 1.f, y + 1.f }, IM_COL32(0, 0, 0, (int)((col >> IM_COL32_A_SHIFT) & 0xFF) * 3 / 4), text);
            dl->AddText(font, size, { x, y }, col, text);
        };

        // the test bot: accent corner box + label with its distance
        if (s.bot && !s.done) {
            Vector2 feet, top;
            if (project(s.botOrigin, feet) && project(s.botOrigin + Vector3(0.f, 0.f, 72.f), top)) {
                float h = feet.y - top.y;
                if (h > 4.f && h < sh * 2.f) {
                    float w = h * 0.45f, x = feet.x - w * 0.5f, y = top.y;
                    float c = w * 0.25f;
                    ImU32 col = U32(Col::Accent, 0.9f), sh2 = IM_COL32(0, 0, 0, 160);
                    auto corner = [&](float ax, float ay, float dx, float dy) {
                        dl->AddLine({ ax, ay }, { ax + dx, ay }, sh2, 3.f); dl->AddLine({ ax, ay }, { ax, ay + dy }, sh2, 3.f);
                        dl->AddLine({ ax, ay }, { ax + dx, ay }, col, 1.5f); dl->AddLine({ ax, ay }, { ax, ay + dy }, col, 1.5f);
                    };
                    corner(x, y, c, c); corner(x + w, y, -c, c); corner(x, y + h, c, -c); corner(x + w, y + h, -c, -c);
                    char t[48]; snprintf(t, sizeof(t), "test bot  %.0f u", s.botDist);
                    ImVec2 ts = font->CalcTextSizeA(12.f, FLT_MAX, 0.f, t);
                    // under the feet: the shot markers sit on the head
                    label(feet.x - ts.x * 0.5f, feet.y + 4.f, U32(Col::Accent), t, 12.f);
                }
            }
        }

        // shot markers: a pending press is a pulsing accent dot; once resolved it turns
        // green (hit, ring for a head hit) or red (miss + reason) and fades out over kMarkMs
        int newest = -1;
        for (int i = 0; i < s.nMarks; ++i) {
            const Mark& m = s.marks[i];
            if (newest < 0 || m.pressMs >= s.marks[newest].pressMs) newest = i;
            float a;
            if (m.state == SPending) {
                if (now - m.pressMs > kPendingMs) continue;
                a = 0.75f + 0.25f * sinf((float)(now - m.pressMs) * 0.03f);
            } else {
                ULONGLONG age = now - m.doneMs;
                if (age > kMarkMs) continue;
                float t = (float)age / (float)kMarkMs;
                a = 1.f - t * t;
            }
            Vector2 p;
            if (!project(m.point, p)) continue;
            const ImVec4& c = StateCol(m.state, m.head);
            dl->AddCircleFilled({ p.x, p.y }, 5.f, IM_COL32(0, 0, 0, (int)(150 * a)), 12);
            dl->AddCircleFilled({ p.x, p.y }, 3.5f, U32(c, a), 12);
            if (m.state == SHit && m.head) {
                float r = 6.f + 8.f * (1.f - a);
                dl->AddCircle({ p.x, p.y }, r, U32(Col::Green, a), 20, 1.5f);
            }
            const char* text = nullptr;
            if (m.state == SMiss) text = m.reason < kReasonCount ? kReasonNames[m.reason] : "miss";
            else if (m.state == SHit) text = m.head ? "head" : "hit";
            else if (m.state == SNoFire) text = "no fire";
            if (text) label(p.x + 8.f, p.y - 7.f, U32(m.state == SHit ? Col::Green : m.state == SMiss ? Col::Red : Col::Grey, a), text, 11.f);
        }

        // line from the crosshair to the newest aimed point (silent aim: the view does not move)
        if (newest >= 0 && now - s.marks[newest].pressMs < 400) {
            Vector2 p;
            if (project(s.marks[newest].point, p)) {
                float a = 1.f - (float)(now - s.marks[newest].pressMs) / 400.f;
                dl->AddLine({ sw * 0.5f, sh * 0.5f }, { p.x, p.y }, U32(Col::Accent, 0.6f * a), 1.f);
            }
        }
    }
}
