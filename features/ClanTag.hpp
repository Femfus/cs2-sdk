#pragma once
#include <Windows.h>
#include <cstring>
#include <string>
#include "../Config.hpp"
#include "../debug/Log.hpp"

// Custom + animated clan tags.
//
// Frame generation (the animations) is complete and previewed live in the menu.
// Sending the tag to the game is NOT wired up yet:
//   * CS2 has no SetClanTag export in engine2.dll (the CS:GO method is gone), and
//     cspatterns.dev has no clan tag signature.
//   * client.dll only has the networked fields (CCSPlayerController::m_szClan 0x868,
//     m_sSanitizedClanTag 0x880). Writing those changes only your local scoreboard;
//     other players never see it, so it is not done here.
// Once the function the game uses to send the tag is found, implement Send() below.
// Everything else already calls it at the right rate.
namespace ClanTag {

    enum Anim : int { Static = 0, Scroll, Typewriter, Blink, Bounce, Count };
    inline const char* kAnimNames = "Static\0Scroll (marquee)\0Typewriter\0Blink\0Bounce\0";

    constexpr size_t kMaxLen = 15; // CS2 clan tags are truncated around this length

    // Builds frame `step` of the animation for `text`.
    inline std::string Frame(const char* text, int anim, unsigned step) {
        std::string t = text;
        if (t.size() > kMaxLen) t.resize(kMaxLen);
        size_t n = t.size();
        if (n == 0) return {};

        switch (anim) {
        default:
        case Static:
            return t;

        case Scroll: { // rotate the text with a gap so it reads as a marquee
            std::string loop = t + "   ";
            size_t off = step % loop.size();
            std::string out = loop.substr(off) + loop.substr(0, off);
            out.resize(n);
            return out;
        }
        case Typewriter: { // type in, hold, erase, pause
            size_t cycle = n * 2 + 6;
            size_t s = step % cycle;
            if (s <= n)          return t.substr(0, s);
            if (s <= n + 3)      return t;                       // hold
            if (s <= n * 2 + 3)  return t.substr(0, n * 2 + 3 - s);
            return {};                                           // pause empty
        }
        case Blink:
            return (step % 2) ? std::string() : t;

        case Bounce: { // slide the text left/right inside a fixed-width field
            size_t pad = kMaxLen > n ? kMaxLen - n : 0;
            if (pad == 0) return t;
            size_t period = pad * 2;
            size_t p = step % period;
            size_t left = p <= pad ? p : period - p;
            return std::string(left, ' ') + t;
        }
        }
    }

    // ---- game side (TODO) ----
    inline bool Send(const char* /*tag*/) {
        return false; // not implemented: see the header comment
    }

    inline std::string g_current;      // last frame produced (shown in the menu preview)
    inline bool        g_warned = false;

    // Called once per frame (Present); does its work at most every kTickMs (the fastest
    // animation is 10 steps/s). Advances the animation at the configured speed and sends a
    // tag only when the frame actually changes.
    constexpr ULONGLONG kTickMs = 25;
    inline void Tick() {
        static ULONGLONG s_ran = 0;
        ULONGLONG now = GetTickCount64();
        if (now - s_ran < kTickMs) return;
        s_ran = now;

        static unsigned  s_step = 0;
        static ULONGLONG s_last = 0;
        static std::string s_sent;
        static bool s_wasOn = false;

        if (!g_cfg.clantag_enabled) {
            if (s_wasOn) { Send(""); s_sent.clear(); }   // clear the tag once on disable
            s_wasOn = false;
            g_current.clear();
            return;
        }
        s_wasOn = true;

        float speed = g_cfg.clantag_speed < 0.1f ? 0.1f : g_cfg.clantag_speed; // steps per second
        if (now - s_last >= (ULONGLONG)(1000.f / speed)) {
            s_last = now;
            ++s_step;
        }

        // rebuild the frame only when something it depends on changed (ROADMAP O9):
        // otherwise this allocated a few std::strings every frame while enabled
        static unsigned s_builtStep = ~0u;
        static int      s_builtAnim = -1;
        static char     s_builtText[sizeof(g_cfg.clantag_text)] = {};
        if (s_step != s_builtStep || g_cfg.clantag_anim != s_builtAnim ||
            strncmp(s_builtText, g_cfg.clantag_text, sizeof(s_builtText)) != 0) {
            s_builtStep = s_step;
            s_builtAnim = g_cfg.clantag_anim;
            memcpy(s_builtText, g_cfg.clantag_text, sizeof(s_builtText));
            g_current = Frame(g_cfg.clantag_text, g_cfg.clantag_anim, s_step);
        }
        if (g_current != s_sent) {
            s_sent = g_current;
            if (!Send(g_current.c_str()) && !g_warned) {
                g_warned = true;
                Log::Warn("[clantag] sending is not implemented yet: preview only");
            }
        }
    }
}
