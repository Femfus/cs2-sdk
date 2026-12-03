# Roadmap

Status: `[ ]` planned · `[~]` in progress · `[x]` done. Order within a phase is rough priority.

## Phase 0 — Make the current features actually work

Blocking everything else. See `EXPECTATIONS.md` for the debug-console checklist.

- [~] Confirm entity iteration finds other players (`alive_others > 0` in the console)
- [ ] Verify bone array offset and bone indices (skeleton ESP)
- [ ] Verify glow writes stick (may need re-applying every frame or a different glow type)
- [~] Player names from `m_iszPlayerName` instead of the `"player"` placeholder (implemented via the entity cache; confirm in game)
- [x] Debug console with per-layer diagnostics
- [x] Menu releases / restores the SDL3 mouse correctly

## Phase 1 — Core infrastructure

Most combat and movement features depend on these.

- [x] **CreateMove hook** (via `CREATEMOVE_PATTERN` in `offsets/patterns.hpp`) with access to `CUserCmd` / `CSubtickMoveStep` (`interfaces/CUserCMD.hpp`). Required by aimbot rework, bhop, block-bot, ragebot.
- [x] **Runtime pattern scanning** for the `dw*` offsets (`offsets/Runtime.hpp`). Entity list, local controller, view matrix, CSGOInput, view angles and the jump button are found by signature at injection (two independent sigs where possible); the dumper values in `offsets/offsets.hpp` are only a fallback. The local pawn is derived from the local controller, like the game does.
- [x] **Schema system walker** (`interfaces/Schema.hpp` + `offsets/SchemaTable.hpp`): all 30 field offsets are resolved by class/field name at injection; built-in values are the fallback. Vtable indices and class layout checked against schemasystem.dll / client.dll build 2000951.
- [x] **Config save/load** (JSON) with multiple profiles (`config/ConfigIO.hpp`, Misc tab). Files in `%APPDATA%\MollySDK\configs`.
- [x] **Engine trace / visibility check** (`engine/Trace.hpp`, `engine/Visibility.hpp`): shared with third-person collision; runs on the game thread in CreateMove with the game's bullet-trace mask. Used by ESP "Visible check" colours and aimbot "Visible only".
- [x] Entity cache (`features/EntityCache.hpp`): one entity-list walk per frame, shared by ESP, glow and aim; the game thread gets a lock-free pawn-per-slot view.

## Phase 2 — Features

### Visuals
- [x] Box ESP: full / cornered dropdown, corner-length slider, inner + outer borders
- [x] Health bar + armor bar
- [x] Skeleton ESP
- [ ] Weapon icon + name (needs an icon-font atlas)
- [ ] ESP: distance, ammo, helmet, defuser, flashed/scoped/zoomed flags
- [ ] **Chams**: material override on player models (visible / through-wall layers, flat & glow materials)
- [ ] Dropped weapon / grenade / bomb ESP
- [ ] **Sound indicator circles**: expanding rings on footsteps/shots — needs a sound-event hook (reverse the sound system); committed to the proper implementation
- [ ] Offscreen arrows for enemies outside the FOV
- [ ] Grenade trajectory prediction

- [x] Third person (game's own camera mode via OverrideView, with wall collision)

### Movement
- [x] Bhop (client.dll `jump` button gated on `FL_ONGROUND`; runs every tick in CreateMove, per-frame fallback)
- [ ] **Sub-tick bhop**: jump on the exact landing sub-tick via `CSubtickMoveStep` in CreateMove instead of spamming jump input
- [ ] Auto-strafe
- [ ] Edge jump / long jump helpers

### Combat
- [ ] Aimbot rework: aim through the usercmd (not by writing `dwViewAngles`), per-weapon-group settings, hitbox selection, visibility check, RCS
- [ ] Triggerbot
- [ ] **Ragebot**: hitscan + multipoint, autowall/penetration, auto-stop/auto-scope, target selection. Largest item on the list; depends on trace, entity cache and CreateMove.
- [ ] **Block-bot**: follow and block a teammate/enemy by steering movement in CreateMove

### Misc
- [ ] **Skin changer**: weapon paint kits, knives, gloves (client-side only; needs econ item / FrameStageNotify hooks)
- [ ] Spectator list
- [ ] Bomb timer / damage indicator
- [ ] Hit sound / hit markers

## Phase 3 — UI/UX

- [x] Tab layout: Rage / Legit / Visuals / World / Misc / Lua
- [ ] Aimbot QoL: don't aim while holding a grenade (weapon-aware target skip); offsets already gathered (weapon services 0x12F0, active weapon 0x60, item def index via attr manager)
- [ ] Sidebar navigation with icons instead of top tabs once the tab count grows
- [ ] Keybind widget (hold / toggle / always) for every feature
- [ ] Search box for settings
- [ ] Watermark + FPS/ping overlay
- [ ] Smooth open/close animation and hover transitions
- [ ] Per-element colour pickers with alpha + presets
- [ ] DPI / resolution scaling

## Phase 4 — Optimisation & robustness

- [ ] Profile Present-hook cost; target < 0.3 ms per frame with all visuals on
- [ ] Batch draw calls, skip off-screen entities before bone reads
- [x] SEH-guard writes as well as reads
- [ ] Clean unload: guarantee no hook is mid-call before freeing the DLL
- [ ] Release build without the debug console (`SDK_DEBUG_CONSOLE 0`)

## Notes

- Test offline or with `-insecure`. Ragebot, skin changer and anything writing game state are the most detectable.
- Offsets: a2x/cs2-dumper. Patterns: cspatterns.dev.
