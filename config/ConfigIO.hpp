#pragma once
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <climits>
#include <cctype>
#include <utility>
#include <type_traits>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../features/Ragebot.hpp"   // Ragebot::IsKeyCode (the menu's key list)
#include "../features/SkinTable.hpp" // skin lists + the per-weapon skin text

// JSON config profiles: %APPDATA%\MollySDK\configs\<name>.json
//
// One flat object, one key per Config field. Loading starts from the defaults and
// applies every key it recognises with the right type, so a profile saved by an older
// build still loads (new fields get their defaults) and unknown keys are ignored.
// A file that doesn't parse leaves the current settings untouched.
namespace ConfigIO {

    // Every Config field, in menu order. Add new fields here.
#define CFG_FIELDS(X)                                                                         \
    X(esp_enabled) X(esp_boxes) X(esp_box_style) X(esp_box_corner) X(esp_box_outline)          \
    X(esp_box_inline) X(esp_skeleton) X(esp_health_bar) X(esp_armor_bar) X(esp_name) X(esp_team)\
    X(esp_col_enemy) X(esp_col_team) X(esp_vis_check) X(esp_col_hidden)                         \
    X(glow_enabled) X(glow_team) X(glow_col_enemy) X(glow_col_team) X(glow_range)               \
    X(chams_enabled) X(chams_xqz) X(chams_material) X(chams_col_vis) X(chams_col_xqz) X(chams_team) \
    X(chams_col_sec) X(chams_anim_speed) X(chams_anim_scale) X(chams_rim_width) X(chams_rainbow_sat) X(chams_brightness) \
    X(chams_ov_enabled) X(chams_ov_type) X(chams_ov_col) X(chams_ov_col2) X(chams_ov_intensity) X(chams_ov_speed) X(chams_ov_xqz) \
    X(aimbot_enabled) X(aimbot_team_check) X(aimbot_no_nade) X(aimbot_fov) X(aimbot_smooth)     \
    X(aimbot_key) X(aimbot_vis_only) X(aimbot_silent) X(aimbot_draw_fov) X(aimbot_fov_col)                       \
    X(bhop_enabled) X(bhop_key) X(strafe_mode) X(strafe_steps) X(strafe_follow)                \
    X(velgraph_enabled) X(velgraph_seconds)                                                     \
    X(thirdperson_enabled) X(thirdperson_key) X(thirdperson_dist) X(thirdperson_anim)           \
    X(thirdperson_anim_speed)                                                                   \
    X(hitfx_marker) X(hitfx_numbers) X(hitfx_stack) X(hitfx_col_normal) X(hitfx_col_head)       \
    X(hitfx_col_kill) X(hitfx_duration) X(hitfx_size) X(pen_enabled) X(pen_show_dmg)            \
    X(world_night) X(world_night_strength) X(world_tint) X(world_tint_col) X(world_fullbright)  \
    X(world_exposure) X(world_exposure_ev)                                                      \
    X(aa_enabled) X(aa_pitch) X(aa_yaw) X(aa_yaw_offset) X(aa_jitter) X(aa_spin_speed)          \
    X(rage_enabled) X(rage_key) X(rage_target) X(rage_fov) X(rage_hitboxes) X(rage_multipoint)  \
    X(rage_head_scale) X(rage_body_scale) X(rage_autofire) X(rage_autoscope) X(rage_team_check) \
    X(rage_hitchance) X(rage_rcs) X(rage_autostop) X(rage_autowall) X(rage_mindmg) X(rage_slowwalk) \
    X(rage_seedhc) X(rage_seedwait)                                                             \
    X(rage_backtrack) X(rage_bt_ms) X(rage_tickpose) X(rage_tp_timing) X(online_log)           \
    X(clantag_enabled) X(clantag_text) X(clantag_anim) X(clantag_speed)                          \
    X(skins_enabled) X(skin_weapons) X(skin_knife) X(skin_knife_kit) X(skin_knife_wear) X(skin_knife_seed) \
    X(skin_glove) X(skin_glove_kit) X(skin_glove_wear) X(skin_glove_seed)

    // Guard: CFG_FIELDS lists every Config field. Config is an aggregate, so the largest number
    // of initializers Config{ ... } accepts is its field count, with each array field taking one
    // per element (brace elision). The macro's count, counted the same way, must match: a field
    // added to Config but not to CFG_FIELDS stops the build here instead of silently not being
    // saved (the tests' CfgDiff walks the same macro and could not notice).
    namespace check {
        struct AnyInit { template<class T> operator T() const; };   // converts to any field / element type
        template<class T, size_t... I>
        constexpr bool InitsWith(std::index_sequence<I...>) { return requires { T{ ((void)I, AnyInit{})... }; }; }
        template<class T, size_t Lo, size_t Hi>
        constexpr size_t MaxInits() {   // largest N in [Lo, Hi] with T{ N initializers } valid (valid N form a prefix)
            if constexpr (Lo == Hi) return Lo;
            else {
                constexpr size_t Mid = (Lo + Hi + 1) / 2;
                if constexpr (InitsWith<T>(std::make_index_sequence<Mid>{})) return MaxInits<T, Mid, Hi>();
                else return MaxInits<T, Lo, Mid - 1>();
            }
        }
        template<class F> constexpr size_t Inits() { if constexpr (std::is_array_v<F>) return std::extent_v<F>; else return 1; }
#define CFG_COUNT(f) + check::Inits<decltype(Config::f)>()
        constexpr size_t kListed = 0 CFG_FIELDS(CFG_COUNT);
#undef CFG_COUNT
        // Upper bound 4096: char arrays count per element (skin_weapons alone is 1024).
        static_assert(MaxInits<Config, 0, 4096>() == kListed,
                      "Config and CFG_FIELDS differ: add the new Config field to CFG_FIELDS (config/ConfigIO.hpp)");
    }

    constexpr int kVersion = 1;
    constexpr size_t kMaxName = 32;

    // Whole-config swaps vs. menu edits (tests/Tests.hpp Start / Finish copy g_cfg whole on the
    // game / render / unload thread while the menu writes single fields on the render thread):
    // the menu holds this while it draws (menu/Menu.hpp Render), the test harness while it
    // copies. Never taken by the per-tick features (they only read). Not reentrant.
    inline SRWLOCK g_cfgLock = SRWLOCK_INIT;
    // A test run owns g_cfg (tests/Tests.hpp Start .. Finish): the menu's profile Save / Load
    // are disabled meanwhile, so the run's config never lands in a profile (autoload included)
    // and a loaded profile is never thrown away at the run's end.
    inline volatile bool g_testRunActive = false;

    // ---------------------------------------------------------------- JSON value
    struct Value {
        enum Type { Null, Bool, Number, String, Array } type = Null;
        bool b = false;
        double num = 0.0;
        std::string str;
        std::vector<double> arr;
    };
    using Object = std::map<std::string, Value>;

    namespace detail {
        // ---- writer ----
        inline void Esc(std::string& o, const char* s) {
            o += '"';
            for (; *s; ++s) {
                unsigned char c = (unsigned char)*s;
                if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
                else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
                else o += (char)c;
            }
            o += '"';
        }
        // shortest text that reads back to the exact same value
        inline void Num(std::string& o, int v)   { o += std::to_string(v); }
        inline void Num(std::string& o, float v) {
            if (!(v == v) || v > 3.4e38f || v < -3.4e38f) v = 0.f;   // JSON has no NaN/inf
            char b[32];
            auto r = std::to_chars(b, b + sizeof(b), v);
            o.append(b, r.ptr);
        }
        inline void Put(std::string& o, const bool& v)  { o += v ? "true" : "false"; }
        inline void Put(std::string& o, const int& v)   { Num(o, v); }
        inline void Put(std::string& o, const float& v) { Num(o, v); }
        inline void Put(std::string& o, const float (&v)[4]) {
            o += '[';
            for (int i = 0; i < 4; ++i) { if (i) o += ", "; Num(o, v[i]); }
            o += ']';
        }
        template<size_t N> inline void Put(std::string& o, const char (&v)[N]) { Esc(o, v); }

        // ---- reader (recursive descent, flat object only) ----
        struct Parser {
            const char* p; const char* end;
            void Ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
            bool Eat(char c) { Ws(); if (p < end && *p == c) { ++p; return true; } return false; }
            bool Str(std::string& out) {
                if (!Eat('"')) return false;
                while (p < end && *p != '"') {
                    if (*p == '\\') {
                        if (++p >= end) return false;
                        char c = *p++;
                        switch (c) {
                            case 'n': out += '\n'; break; case 't': out += '\t'; break;
                            case 'r': out += '\r'; break; case 'b': out += '\b'; break;
                            case 'f': out += '\f'; break;
                            case 'u': {
                                if (end - p < 4) return false;
                                char h[5] = { p[0], p[1], p[2], p[3], 0 }; p += 4;
                                unsigned v = (unsigned)strtoul(h, nullptr, 16);
                                if (v < 0x80) out += (char)v; else out += '?';
                                break;
                            }
                            default: out += c; break;   // \" \\ \/
                        }
                    } else out += *p++;
                }
                return Eat('"');
            }
            // from_chars, not strtod: strtod follows the CRT locale (a ',' decimal point after
            // a setlocale anywhere in the process), the writer's to_chars never does. Same
            // accepted forms as before except hex ("0x..."), which the writer never produces.
            bool Number(double& v) {
                Ws();
                const char* s = p;
                if (s < end && *s == '+') {                    // strtod took a leading '+'
                    ++s;
                    if (s < end && (*s == '+' || *s == '-')) return false;
                }
                auto r = std::from_chars(s, end, v, std::chars_format::general);
                if (r.ptr == s) return false;
                if (r.ec == std::errc::result_out_of_range) {
                    // strtod: overflow -> inf (refused below), underflow -> 0 (kept)
                    if (Magnitude(s, r.ptr) > 0) return false;
                    v = *s == '-' ? -0.0 : 0.0;
                } else if (r.ec != std::errc{}) return false;
                if (!std::isfinite(v)) return false;   // also reads "inf", "nan"
                p = r.ptr; return true;
            }
            // rough decimal exponent of a number text: > 0 for huge, <= 0 for tiny
            static long Magnitude(const char* s, const char* e) {
                if (s < e && *s == '-') ++s;
                long mag = 0; bool lead = true, frac = false;
                for (; s < e && *s != 'e' && *s != 'E'; ++s) {
                    if (*s == '.') { frac = true; continue; }
                    if (lead && *s == '0') { if (frac) --mag; continue; }
                    if (lead) { lead = false; if (frac) break; }
                    if (!frac) ++mag;
                }
                if (lead) return 0;                            // all zeros
                while (s < e && *s != 'e' && *s != 'E') ++s;
                if (s < e) {
                    long x = 0; const char* q = s + 1;
                    if (q < e && *q == '+') ++q;
                    if (std::from_chars(q, e, x).ec == std::errc::result_out_of_range)
                        x = (q < e && *q == '-') ? -1000000 : 1000000;
                    mag += x;
                }
                return mag;
            }
            bool Lit(const char* w) {
                size_t n = strlen(w);
                if ((size_t)(end - p) < n || strncmp(p, w, n)) return false;
                p += n; return true;
            }
            bool Val(Value& v) {
                Ws();
                if (p >= end) return false;
                if (*p == '"') { v.type = Value::String; return Str(v.str); }
                if (*p == '[') {
                    ++p; v.type = Value::Array;
                    if (Eat(']')) return true;
                    do { double d; if (!Number(d)) return false; v.arr.push_back(d); } while (Eat(','));
                    return Eat(']');
                }
                if (Lit("true"))  { v.type = Value::Bool; v.b = true;  return true; }
                if (Lit("false")) { v.type = Value::Bool; v.b = false; return true; }
                if (Lit("null"))  { v.type = Value::Null; return true; }
                v.type = Value::Number; return Number(v.num);
            }
            bool Obj(Object& o) {
                if (!Eat('{')) return false;
                if (Eat('}')) return true;
                do {
                    std::string k; Value v;
                    if (!Str(k) || !Eat(':') || !Val(v)) return false;
                    o[k] = std::move(v);
                } while (Eat(','));
                if (!Eat('}')) return false;
                Ws();
                return p == end;
            }
        };

        // ---- typed getters: only apply a key whose type fits ----
        inline void Get(const Object& o, const char* k, bool& v) {
            auto it = o.find(k); if (it != o.end() && it->second.type == Value::Bool) v = it->second.b;
        }
        // clamped before the cast: an out-of-range double -> int/float cast is undefined
        inline int   ToInt(double d)   { return d < -2147483648.0 ? INT_MIN : d > 2147483647.0 ? INT_MAX : (int)d; }
        inline float ToFloat(double d) { return d < -3.4e38 ? -3.4e38f : d > 3.4e38 ? 3.4e38f : (float)d; }
        inline void Get(const Object& o, const char* k, int& v) {
            auto it = o.find(k); if (it != o.end() && it->second.type == Value::Number) v = ToInt(it->second.num);
        }
        inline void Get(const Object& o, const char* k, float& v) {
            auto it = o.find(k); if (it != o.end() && it->second.type == Value::Number) v = ToFloat(it->second.num);
        }
        inline void Get(const Object& o, const char* k, float (&v)[4]) {
            auto it = o.find(k);
            if (it == o.end() || it->second.type != Value::Array || it->second.arr.size() != 4) return;
            for (int i = 0; i < 4; ++i) v[i] = ToFloat(it->second.arr[i]);
        }
        template<size_t N> inline void Get(const Object& o, const char* k, char (&v)[N]) {
            auto it = o.find(k);
            if (it == o.end() || it->second.type != Value::String) return;
            strncpy_s(v, N, it->second.str.c_str(), _TRUNCATE);
        }

        inline std::string ReadFile(const std::string& path, bool& ok) {
            ok = false;
            FILE* f = nullptr;
            if (fopen_s(&f, path.c_str(), "rb") || !f) return {};
            std::string s;
            char buf[4096]; size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
                s.append(buf, n);
                if (s.size() > (1u << 20)) { fclose(f); return {}; }   // 1 MB: not a config
            }
            fclose(f);
            ok = true;
            return s;
        }
    }

    // ---------------------------------------------------------------- API

    // %APPDATA%\MollySDK\configs (created on demand). Empty if APPDATA is missing.
    inline std::string Dir() {
        char app[MAX_PATH] = {};
        DWORD n = GetEnvironmentVariableA("APPDATA", app, MAX_PATH);
        if (!n || n >= MAX_PATH) return {};
        std::string root = std::string(app) + "\\MollySDK";
        CreateDirectoryA(root.c_str(), nullptr);
        std::string dir = root + "\\configs";
        CreateDirectoryA(dir.c_str(), nullptr);
        return dir;
    }

    // Windows device names: "<dir>\\con.json" still opens the console (Load would block on
    // console input in the render thread), "com1.json" a serial port. Case-insensitive, with
    // or without trailing text after a dot (the name has no dots anyway).
    inline bool DeviceName(const char* name) {
        static const char* kDev[] = { "con", "prn", "aux", "nul" };
        char low[8] = {};
        size_t n = strlen(name);
        if (n < 3 || n > 4) return false;
        for (size_t i = 0; i < n; ++i) low[i] = (char)tolower((unsigned char)name[i]);
        if (n == 3) { for (const char* d : kDev) if (!strcmp(low, d)) return true; return false; }
        return (!strncmp(low, "com", 3) || !strncmp(low, "lpt", 3)) && low[3] >= '0' && low[3] <= '9';
    }

    // Letters, digits, space, '-' and '_' only, 1..32 chars, not just spaces, not a device name.
    inline bool ValidName(const char* name) {
        size_t n = strlen(name);
        if (n == 0 || n > kMaxName || DeviceName(name)) return false;
        bool any = false;
        for (size_t i = 0; i < n; ++i) {
            char c = name[i];
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '-' || c == '_' || c == ' ';
            if (!ok) return false;
            if (c != ' ') any = true;
        }
        return any && name[0] != ' ' && name[n - 1] != ' ';
    }

    // Empty when the config folder is unknown (callers fail then: never a path at the drive root).
    inline std::string PathFor(const char* name) {
        std::string dir = Dir();
        return dir.empty() ? std::string() : dir + "\\" + name + ".json";
    }

    inline std::string Serialize(const Config& c) {
        std::string o = "{\n  \"version\": ";
        detail::Num(o, kVersion);
#define CFG_PUT(f) o += ",\n  \"" #f "\": "; detail::Put(o, c.f);
        CFG_FIELDS(CFG_PUT)
#undef CFG_PUT
        o += "\n}\n";
        return o;
    }

    // Puts every field back into the range its menu control allows (menu/Menu.hpp), so a
    // hand-edited or corrupt file can't feed features values they never see from the menu
    // (an enum index past its name list, a 0 smooth factor, a key code past 255).
    inline void Sanitize(Config& c) {
        const Config def{};
        auto clampF = [](float& v, float lo, float hi) { if (!(v >= lo)) v = lo; if (v > hi) v = hi; };
        auto clampI = [](int& v, int lo, int hi) { if (v < lo) v = lo; if (v > hi) v = hi; };
        auto col    = [&](float (&v)[4]) { for (float& x : v) clampF(x, 0.f, 1.f); };
        auto key    = [](int& v, int d) { if (v < 1 || v > 255) v = d; };
        clampI(c.esp_box_style, 0, 1);
        clampF(c.esp_box_corner, 0.05f, 0.5f);
        col(c.esp_col_enemy); col(c.esp_col_team); col(c.esp_col_hidden);
        col(c.glow_col_enemy); col(c.glow_col_team); col(c.aimbot_fov_col);
        clampI(c.glow_range, 0, 1000);   // 0 = unlimited (m_nGlowRange 0)
        clampI(c.chams_material, 0, 8);           // Chams::StyleCount - 1
        col(c.chams_col_vis); col(c.chams_col_xqz); col(c.chams_col_sec);
        clampF(c.chams_anim_speed, 0.f, 5.f);
        clampF(c.chams_anim_scale, 0.25f, 4.f);
        clampF(c.chams_rim_width, 0.5f, 8.f);
        clampF(c.chams_rainbow_sat, 0.f, 1.f);
        clampF(c.chams_brightness, 0.1f, 1.f);
        clampI(c.chams_ov_type, 0, 5);            // Chams::OverlayCount - 1
        col(c.chams_ov_col); col(c.chams_ov_col2);
        clampF(c.chams_ov_intensity, 0.05f, 1.f);
        clampF(c.chams_ov_speed, 0.f, 5.f);
        clampF(c.aimbot_fov, 1.f, 45.f);
        clampF(c.aimbot_smooth, 1.f, 20.f);
        key(c.aimbot_key, def.aimbot_key);
        key(c.bhop_key, def.bhop_key);
        clampI(c.strafe_mode, 0, 2);              // Movement::StrafeCount - 1
        clampI(c.strafe_steps, 2, 11);
        clampI(c.strafe_follow, 0, 1);            // 0 view + WASD, 1 view only
        clampF(c.velgraph_seconds, 1.f, 4.f);
        key(c.thirdperson_key, def.thirdperson_key);
        clampF(c.thirdperson_dist, 50.f, 300.f);
        clampF(c.thirdperson_anim_speed, 0.25f, 4.f);
        col(c.hitfx_col_normal); col(c.hitfx_col_head); col(c.hitfx_col_kill);
        clampF(c.hitfx_duration, 0.3f, 3.f);
        clampF(c.hitfx_size, 0.5f, 2.f);
        clampF(c.world_night_strength, 0.05f, 1.f);
        col(c.world_tint_col);
        clampF(c.world_exposure_ev, -3.f, 3.f);
        clampI(c.aa_pitch, 0, 3);                 // AntiAim::PitchCount - 1
        clampI(c.aa_yaw, 0, 3);                   // AntiAim::YawCount - 1
        clampF(c.aa_yaw_offset, -180.f, 180.f);
        clampF(c.aa_jitter, 0.f, 180.f);
        clampF(c.aa_spin_speed, 1.f, 60.f);
        if (!Ragebot::IsKeyCode(c.rage_key)) c.rage_key = def.rage_key;   // only the menu's choices (0 = always)
        clampI(c.rage_target, 0, 3);              // Ragebot::SelCount - 1
        clampF(c.rage_fov, 1.f, 180.f);
        c.rage_hitboxes &= 0x7F;                  // Ragebot::kAllHitboxes
        clampF(c.rage_head_scale, 0.f, 100.f);
        clampF(c.rage_body_scale, 0.f, 100.f);
        clampF(c.rage_hitchance, 0.f, 100.f);
        clampI(c.rage_autostop, 0, 2);            // Ragebot::StopCount - 1
        clampI(c.rage_mindmg, 1, 120);
        clampI(c.rage_seedwait, 0, 2);
        clampI(c.rage_bt_ms, 1, 1000);
        clampI(c.rage_tp_timing, 0, 1);
        clampI(c.clantag_anim, 0, 4);             // ClanTag::Count - 1
        clampF(c.clantag_speed, 0.5f, 10.f);
        SkinTable::Normalize(c.skin_weapons, sizeof(c.skin_weapons));
        if (!SkinTable::FindKnife(c.skin_knife)) c.skin_knife = 0;
        if (!SkinTable::FindGlove(c.skin_glove)) c.skin_glove = 0;
        c.skin_knife_kit = SkinTable::ClampKit(c.skin_knife_kit);   c.skin_glove_kit = SkinTable::ClampKit(c.skin_glove_kit);
        c.skin_knife_wear = SkinTable::ClampWear(c.skin_knife_wear); c.skin_glove_wear = SkinTable::ClampWear(c.skin_glove_wear);
        c.skin_knife_seed = SkinTable::ClampSeed(c.skin_knife_seed); c.skin_glove_seed = SkinTable::ClampSeed(c.skin_glove_seed);
    }

    // Parses into `out` (starting from defaults). False, with err set, if the text isn't a
    // JSON object; `out` is then unspecified.
    inline bool Deserialize(const std::string& text, Config& out, std::string& err) {
        Object obj;
        detail::Parser ps{ text.data(), text.data() + text.size() };
        if (!ps.Obj(obj)) { err = "not a valid config file"; return false; }
        out = Config{};
#define CFG_GET(f) detail::Get(obj, #f, out.f);
        CFG_FIELDS(CFG_GET)
#undef CFG_GET
        Sanitize(out);
        return true;
    }

    // Profile names (without .json), sorted.
    inline std::vector<std::string> List() {
        std::vector<std::string> out;
        std::string dir = Dir();
        if (dir.empty()) return out;
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((dir + "\\*.json").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return out;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::string n = fd.cFileName;
            if (n.size() > 5) n.resize(n.size() - 5);
            if (ValidName(n.c_str())) out.push_back(n);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
        std::sort(out.begin(), out.end());
        return out;
    }

    // Save / Load take g_cfgLock for their g_cfg copy; the *Locked variants are for a caller
    // that already holds it (the menu draws under it; SRWLOCK is not reentrant).
    //
    // Write to <name>.json.tmp, then replace, so a crash mid-save never leaves a half file.
    inline bool SaveLocked(const char* name, std::string& err) {
        if (!ValidName(name)) { err = "use letters, digits, space, - or _ (max 32; not con, nul, com1 ...)"; return false; }
        std::string path = PathFor(name);
        if (path.empty())     { err = "APPDATA not set"; return false; }
        Config c = g_cfg;
        Sanitize(c);                                     // the file holds what Load will give back
        std::string tmp = path + ".tmp", text = Serialize(c);
        FILE* f = nullptr;
        if (fopen_s(&f, tmp.c_str(), "wb") || !f) { err = "cannot write " + tmp; return false; }
        bool wrote = fwrite(text.data(), 1, text.size(), f) == text.size();
        wrote = (fclose(f) == 0) && wrote;
        if (!wrote || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileA(tmp.c_str());
            err = "cannot write " + path;
            return false;
        }
        Log::Ok("[config] saved \"%s\" (%s)", name, path.c_str());
        return true;
    }

    // Reads and parses without touching g_cfg (no lock needed); `out` is set on success.
    inline bool ReadProfile(const char* name, Config& out, std::string& err) {
        if (!ValidName(name)) { err = "invalid name"; return false; }
        std::string path = PathFor(name);
        if (path.empty()) { err = "APPDATA not set"; return false; }
        bool ok = false;
        std::string text = detail::ReadFile(path, ok);
        if (!ok) { err = "cannot read " + path; return false; }
        if (!Deserialize(text, out, err)) { Log::Warn("[config] \"%s\": %s", name, err.c_str()); return false; }
        return true;
    }

    inline bool LoadLocked(const char* name, std::string& err) {
        Config tmp;
        if (!ReadProfile(name, tmp, err)) return false;
        g_cfg = tmp;
        Log::Ok("[config] loaded \"%s\"", name);
        return true;
    }

    inline bool Save(const char* name, std::string& err) {
        AcquireSRWLockExclusive(&g_cfgLock);
        bool ok = SaveLocked(name, err);
        ReleaseSRWLockExclusive(&g_cfgLock);
        return ok;
    }

    inline bool Load(const char* name, std::string& err) {
        Config tmp;
        if (!ReadProfile(name, tmp, err)) return false;   // file I/O outside the lock
        AcquireSRWLockExclusive(&g_cfgLock);
        g_cfg = tmp;
        ReleaseSRWLockExclusive(&g_cfgLock);
        Log::Ok("[config] loaded \"%s\"", name);
        return true;
    }

    // Profile "autoload" is applied at injection if it exists, so settings survive
    // re-injecting (save your setup under that name in the Misc tab).
    inline void AutoLoad() {
        std::string path = PathFor("autoload");
        if (path.empty() || GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
        std::string err;
        if (!Load("autoload", err)) Log::Warn("[config] autoload failed: %s", err.c_str());
    }

    inline bool Remove(const char* name, std::string& err) {
        if (!ValidName(name)) { err = "invalid name"; return false; }
        std::string path = PathFor(name);
        if (path.empty()) { err = "APPDATA not set"; return false; }
        if (!DeleteFileA(path.c_str())) { err = "cannot delete"; return false; }
        Log::Info("[config] deleted \"%s\"", name);
        return true;
    }
}
