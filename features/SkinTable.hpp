#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

// Skin changer tables and the per-weapon settings text (no game access here, so Config,
// ConfigIO, the menu and the tests can all include it).
//
// Per-weapon skins live in one Config text field, g_cfg.skin_weapons, as
//   "<def>:<paint kit>:<wear>:<seed>;"  per weapon, e.g. "7:180:0.01:0;61:653:0.05:12;"
// so profiles, the test "set" verb and the menu need no array support. Parse() reads it
// into a Table (unknown weapons / bad entries dropped, values clamped), Format() writes it back.
namespace SkinTable {

    struct Weapon { int def; const char* name; };
    // Guns that take paint kits (item definition indices). Knives / gloves have their own lists.
    inline constexpr Weapon kWeapons[] = {
        { 1, "Desert Eagle" }, { 2, "Dual Berettas" }, { 3, "Five-SeveN" }, { 4, "Glock-18" },
        { 7, "AK-47" }, { 8, "AUG" }, { 9, "AWP" }, { 10, "FAMAS" }, { 11, "G3SG1" }, { 13, "Galil AR" },
        { 14, "M249" }, { 16, "M4A4" }, { 17, "MAC-10" }, { 19, "P90" }, { 23, "MP5-SD" }, { 24, "UMP-45" },
        { 25, "XM1014" }, { 26, "PP-Bizon" }, { 27, "MAG-7" }, { 28, "Negev" }, { 29, "Sawed-Off" },
        { 30, "Tec-9" }, { 32, "P2000" }, { 33, "MP7" }, { 34, "MP9" }, { 35, "Nova" }, { 36, "P250" },
        { 38, "SCAR-20" }, { 39, "SG 553" }, { 40, "SSG 08" }, { 60, "M4A1-S" }, { 61, "USP-S" },
        { 63, "CZ75-Auto" }, { 64, "R8 Revolver" },
    };
    inline constexpr int kWeaponCount = (int)(sizeof(kWeapons) / sizeof(kWeapons[0]));

    // Knives: def index + model folder. Model = weapons/models/knife/<dir>/weapon_<dir>.vmdl
    // (every folder checked against pak01_dir.vpk of build 2000951).
    struct Knife { int def; const char* name; const char* dir; };
    inline constexpr Knife kKnives[] = {
        { 500, "Bayonet", "knife_bayonet" },        { 503, "Classic Knife", "knife_css" },
        { 505, "Flip Knife", "knife_flip" },        { 506, "Gut Knife", "knife_gut" },
        { 507, "Karambit", "knife_karambit" },      { 508, "M9 Bayonet", "knife_m9" },
        { 509, "Huntsman Knife", "knife_tactical" },{ 512, "Falchion Knife", "knife_falchion" },
        { 514, "Bowie Knife", "knife_bowie" },      { 515, "Butterfly Knife", "knife_butterfly" },
        { 516, "Shadow Daggers", "knife_push" },    { 517, "Paracord Knife", "knife_cord" },
        { 518, "Survival Knife", "knife_canis" },   { 519, "Ursus Knife", "knife_ursus" },
        { 520, "Navaja Knife", "knife_navaja" },    { 521, "Nomad Knife", "knife_outdoor" },
        { 522, "Stiletto Knife", "knife_stiletto" },{ 523, "Talon Knife", "knife_talon" },
        { 525, "Skeleton Knife", "knife_skeleton" },{ 526, "Kukri Knife", "knife_kukri" },
    };
    inline constexpr int kKnifeCount = (int)(sizeof(kKnives) / sizeof(kKnives[0]));

    // Gloves: def index; the game takes the model from the item definition. The paint kit has
    // to be one made for that glove type, or the game draws the default gloves.
    struct Glove { int def; const char* name; const char* kitPrefix; };   // kitPrefix: menu filter hint
    inline constexpr Glove kGloves[] = {
        { 5027, "Bloodhound Gloves", "bloodhound" }, { 5030, "Sport Gloves", "sporty" },
        { 5031, "Driver Gloves", "slick" },          { 5032, "Hand Wraps", "handwrap" },
        { 5033, "Moto Gloves", "motorcycle" },       { 5034, "Specialist Gloves", "specialist" },
        { 5035, "Hydra Gloves", "bloodhound_hydra" },{ 4725, "Broken Fang Gloves", "operation10" },
    };
    inline constexpr int kGloveCount = (int)(sizeof(kGloves) / sizeof(kGloves[0]));

    inline bool IsKnifeDef(int def) { return def == 42 || def == 59 || (def >= 500 && def <= 526); }
    inline int  WeaponSlot(int def) { for (int i = 0; i < kWeaponCount; ++i) if (kWeapons[i].def == def) return i; return -1; }
    inline const Knife* FindKnife(int def) { for (auto& k : kKnives) if (k.def == def) return &k; return nullptr; }
    inline const Glove* FindGlove(int def) { for (auto& g : kGloves) if (g.def == def) return &g; return nullptr; }

    // Ranges the menu allows (also what Sanitize clamps to).
    constexpr int   kMaxKit  = 99999;
    constexpr float kMinWear = 0.00001f, kMaxWear = 1.f;
    constexpr int   kMaxSeed = 1000;
    inline int   ClampKit(int k)    { return k < 0 ? 0 : k > kMaxKit ? kMaxKit : k; }
    inline float ClampWear(float w) { return !(w >= kMinWear) ? kMinWear : w > kMaxWear ? kMaxWear : w; }
    inline int   ClampSeed(int s)   { return s < 0 ? 0 : s > kMaxSeed ? kMaxSeed : s; }

    struct Entry { int kit = 0; float wear = 0.01f; int seed = 0; };   // kit 0 = no skin for that gun
    struct Table { Entry e[kWeaponCount]; };

    // Never fails: anything it can't read is skipped.
    inline void Parse(const char* s, Table& t) {
        t = Table{};
        if (!s) return;
        while (*s) {
            char* end = nullptr;
            long def = strtol(s, &end, 10);
            int fields = 0; long kit = 0, seed = 0; double wear = 0.01;
            if (end != s && *end == ':') {
                s = end + 1; kit = strtol(s, &end, 10);
                if (end != s && *end == ':') {
                    s = end + 1; wear = strtod(s, &end);
                    if (end != s && *end == ':') {
                        s = end + 1; seed = strtol(s, &end, 10);
                        if (end != s) fields = 4;
                    }
                }
            }
            if (fields == 4) {
                int slot = WeaponSlot((int)def);
                if (slot >= 0 && std::isfinite(wear)) {
                    t.e[slot].kit  = ClampKit((int)(kit > kMaxKit ? kMaxKit : kit < 0 ? 0 : kit));
                    t.e[slot].wear = ClampWear((float)wear);
                    t.e[slot].seed = ClampSeed((int)(seed > kMaxSeed ? kMaxSeed : seed < 0 ? 0 : seed));
                }
            }
            // on to the next ';'
            const char* semi = strchr(end && end > s ? end : s, ';');
            if (!semi) break;
            s = semi + 1;
        }
    }

    // Only guns with a paint kit are written. False if it didn't fit (out cut at the last whole entry).
    inline bool Format(const Table& t, char* out, size_t n) {
        if (!n) return false;
        out[0] = 0;
        size_t o = 0;
        for (int i = 0; i < kWeaponCount; ++i) {
            if (t.e[i].kit <= 0) continue;
            char b[64];
            int w = snprintf(b, sizeof(b), "%d:%d:%g:%d;", kWeapons[i].def, t.e[i].kit, t.e[i].wear, t.e[i].seed);
            if (w <= 0 || o + (size_t)w + 1 > n) return false;
            memcpy(out + o, b, (size_t)w + 1);
            o += (size_t)w;
        }
        return true;
    }

    // Parse + Format: a text that only holds valid, clamped entries.
    inline void Normalize(char* s, size_t n) {
        Table t; Parse(s, t);
        Format(t, s, n);
    }
}
