# Roadmap

Status: `[ ]` planned · `[~]` partly done · `[x]` done. Order within a section is rough priority.

Last checked against the source at commit `3c31f54` (2026-12-03) and against the
on-disk game build 2000951 (1.42.0.1). Anything marked "checked offline" was verified
on the game binaries, not in a running game.

The phases are:
- **0. Verify:** prove that what exists works in game.
- **1. Infrastructure:** done.
- **2. Rework:** things that exist but should be redone, because the current way is a
  dead end or a much better way now exists. Most later features depend on these, so do
  them before adding features on top.
- **3. Features**
- **4. UI/UX**
- **5. Robustness**

---

## Where the code is today

| Area | Files | State |
|---|---|---|
| Hooks: Present / ResizeBuffers / WndProc / SDL mouse / raw input | `hooks/Hooks.hpp` | Working (menu drawn in game) |
| CreateMove (per-tick, game thread) | `hooks/CreateMove.hpp` | Hooked. Bhop, anti-aim and visibility run here |
| OverrideView, third person with collision | `features/ThirdPerson.hpp` | Working |
| Offsets by signature | `offsets/Runtime.hpp`, `offsets/offsets.hpp` | Checked offline, 6/6 |
| Schema field offsets | `interfaces/Schema.hpp`, `offsets/SchemaTable.hpp` | Checked offline, 30/30 |
| Engine trace + line of sight | `engine/Trace.hpp`, `engine/Visibility.hpp` | Trace shared with third person. Visibility unconfirmed in game |
| Entity cache (players) | `features/EntityCache.hpp` | One walk per frame |
| Config profiles (JSON) | `config/ConfigIO.hpp` | Tested natively |
| ESP: box / health / armor / skeleton / names | `features/ESP.hpp`, `render/Draw.hpp` | Skeleton depends on the unverified bone array |
| Glow | `features/Glow.hpp` | Unconfirmed in game |
| Legit aimbot + FOV circle | `features/Aimbot.hpp`, `features/Visuals.hpp` | Writes `dwViewAngles` from Present (see R1) |
| Bhop | `features/Movement.hpp` | Per tick, through the global jump button (see R3) |
| Anti-aim (pitch / yaw / jitter / spin) | `features/AntiAim.hpp` | Edits the usercmd and refreshes the CRC. Not in the old roadmap |
| Clan tag animations | `features/ClanTag.hpp` | Preview only: no way to send it yet |
| Menu (6 tabs, stock ImGui widgets) | `menu/Menu.hpp` | World and Lua tabs are placeholders |
| Debug console | `debug/Log.hpp`, `debug/Debug.hpp` | Working |

---

## Phase 0: Verify in game

Blocks the rest. `EXPECTATIONS.md` has the console checklist.

- [~] Entity iteration finds other players (`alive_others > 0`). Checked offline: the chunk/stride
  formula is exactly the game's own `GetEntityByIndex` (`list+0x10`, `idx>>9`, stride `0x70`).
- [ ] Bone array (`modelState + 0x80`) and bone indices. Neither is a schema field: still a guess.
  Fixed properly by R2.
- [ ] Glow writes stick (game may reset them; may need the game thread, see R4).
- [~] Player names (`m_iszPlayerName` via the entity cache): implemented, confirm in game.
- [ ] Startup lines: `[offsets] 6/6`, `[schema] 30/30`, `[trace]` OK in the live game.
- [ ] Visibility: `vis checked` matches alive players; walls flip `visible`.
- [ ] Anti-aim on an `-insecure` server: the sent angles are accepted and movement still follows the camera.
- [x] Debug console with per-layer diagnostics
- [x] Menu releases / restores the SDL3 mouse correctly

## Phase 1: Core infrastructure (done)

- [x] CreateMove hook with `CUserCmd` / `CSubtickMoveStep` access, layout `static_assert`ed
- [x] Runtime signature scan for the client globals; local pawn via the local controller like the game
- [x] Schema walker for every field offset in use (built-in values are fallbacks)
- [x] JSON config profiles (save / load / delete; tolerant of old files)
- [x] Engine trace (shared) + per-player visibility on the game thread
- [x] Entity cache shared by ESP, glow and aimbot

---

## Phase 2: Rework

Each item says what's wrong with the current way and what replaces it.

### R1. Aimbot through the usercmd `[ ]` (highest priority)
- **Now:** `Aimbot::Run` runs in Present and writes `dwViewAngles`. That ties smoothing to the
  frame rate, competes with subtick input (EXPECTATIONS item 3), and can't do silent aim.
- **Better:** run in CreateMove after the original, edit `base->viewangles`, then
  `RefreshCrc`, the same path `AntiAim::ApplySeh` already uses and verified. Make the
  smoothing per tick. A silent-aim option comes nearly for free.
- **Note for RCS:** `m_aimPunchAngle` no longer exists in the schema. Punch now lives
  behind `C_CSPlayerPawn::m_pAimPunchServices` (0x1598), and
  `CPlayer_CameraServices::m_vecCsViewPunchAngle` is the view-punch side. Reverse the
  aim-punch service before planning RCS.
- **Unblocks:** per-weapon settings, hitbox selection, RCS, triggerbot, ragebot.

### R2. Bones and hitboxes by name `[ ]`
- **Now:** hardcoded bone indices ("HEAD was 6, it is 7 now") and a bone array offset
  from community posts. One model change breaks the skeleton, the aim point and the box
  fallback together.
- **Better:** one `Skeleton` module that reads the model's bone names once per model
  and maps name → index. Verify the bone array from the game code
  (`CALCULATEWORLDSPACEBONES_PATTERN` still matches). Later, hitboxes (with radii) for
  multipoint come from the same place.
- **Unblocks:** reliable skeleton ESP, aimbot hitbox choice, ragebot multipoint, better visibility points.

### R3. Bhop through the usercmd buttons `[ ]` (replaces "sub-tick bhop")
- **Now:** writes `65537/256` into the global `jump` button object. That needs a
  `Release()` dance on menu open, alt-tab and eject, plus a per-frame fallback and its own
  signature.
- **Better:** set or clear `IN_JUMP` in the command's button state (`CInButtonState` at
  `cmd+0x58`, already mapped in `CreateMove.hpp`). It only affects the one command being
  sent, so the release logic, the fallback and the jump offset can all go. The old
  "jump on the exact landing sub-tick" item is obsolete: the press already happens on
  the landing tick, before the game builds the subtick steps.
- **Unblocks:** auto-strafe, edge jump and long jump use the same button and move path.

### R4. Glow from the game thread, or replaced by chams `[ ]`
- **Now:** `CGlowProperty` is written every frame from the render thread while the game
  thread updates the same entities.
- **Better:** apply it on the game thread (CreateMove now; FrameStageNotify once hooked,
  its signature matches). If Phase 0 shows glow doesn't stick, skip it and invest in
  chams (Phase 3) instead.

### R5. Visibility with the hit entity `[ ]`
- **Now:** "visible" means nothing was hit more than 24 units before the target point.
  That's a guess that covers both possible mask behaviours.
- **Better:** read the hit entity from the trace result (find its offset the same way the
  fraction was found, from the game's own code) and compare it to the target pawn. Trace
  to hitboxes from R2 instead of eye and mid-body.

### R6. One input layer instead of `GetAsyncKeyState` everywhere `[ ]`
- **Now:** the menu toggle, aimbot, bhop, third person and debug keys each poll
  `GetAsyncKeyState`. Only some check game focus; the aimbot key works while alt-tabbed.
- **Better:** track key and mouse state in the WndProc / raw-input hooks that already
  exist, and expose `Input::Down / Pressed / Released` gated on focus and menu state.
  Bindings become data (`hold / toggle / always`) stored in configs.
- **Unblocks:** the keybind widget (Phase 4); per-feature hotkeys in profiles.

### R7. Clean unload with in-flight counters `[ ]`
- **Now:** `Shutdown()` disables hooks and then `Sleep(200)`s, hoping no hook is still running.
- **Better:** each hook increments an atomic on entry and decrements on exit. Unload
  disables the hooks, then waits for the counter to reach zero before `FreeLibrary`.

### R8. Entity cache v2: non-player entities `[ ]`
- **Now:** the cache walks controller slots 1..64, which is only good for players.
- **Better:** hook `OnAddEntity` / `OnRemoveEntity` (both signatures still match) and keep
  a typed list of weapons, grenades, bomb and chickens. That avoids scanning 32k slots
  every frame.
- **Unblocks:** everything on the World tab.

### R9. Signature and dead-code cleanup `[ ]`
- `offsets/patterns.hpp` has 156 signatures from cspatterns.dev. Checked offline: 155
  still match exactly once and `CALCVIEWMODEL_PATTERN` matches nothing (delete it).
  "Matches once" doesn't prove it's the named function: only CreateMove, OverrideView,
  TraceShape and the trace manager are actually verified and used. Move a signature into
  a verified resolver (as `offsets/Runtime.hpp` does) when a feature first needs it.
- Unused globals: `dwViewRender`, `dwGlowManager` (`offsets/offsets.hpp`).
- Dead files: `memory/PatternScan.hpp` (replaced by `memory/Pattern.hpp`) and `sdk.hpp`
  (included by nothing).
- `features/ThirdPerson.hpp` comments still say "build 14201". Re-word them to the build
  scheme used everywhere else.

### R10. Menu on the menu SDK `[ ]` (your call)
- **Now:** stock ImGui widgets with a custom theme and hand-set widths. Every Phase 4
  item (sidebar, keybind widget, animations, search) would be built ad hoc on top.
- **Option:** move the menu onto your own ImGui widget SDK (DESIGN.md + theme). Phase 4
  then becomes "add widgets" instead of "patch stock ImGui". Decide before Phase 4 starts.

---

## Phase 3: Features

Dependencies are in brackets. The signatures they need all still match the current build.

### Combat
- [x] Legit aimbot: FOV, smoothing, team check, grenade hold-fire, visible-only, FOV circle
- [ ] Per-weapon-group settings, hitbox choice, RCS [R1, R2, aim-punch service]
- [ ] Triggerbot [R1, R5]
- [ ] **Ragebot**: hitscan + multipoint, autowall (`HANDLEBULLETPENETRATION_PATTERN`), auto-stop / auto-scope, target selection [R1, R2, R5]. Largest item.
- [ ] **Block-bot**: steer movement in CreateMove to follow / block a player [R3 move path]

### Anti-aim (Rage tab)
- [x] Base anti-aim: pitch down/up/zero; yaw backward/jitter/spin with offset; off while shooting / using / grenade / ladder / noclip; movement fix + CRC refresh
- [ ] Show the sent angles on the third-person model (`ThirdPerson::ApplyModelAngles` is a stub)
- [ ] Exact movement fix with `sv_quantize_movement_input 1` (port the button logic, shared with auto-strafe) [R3]
- [ ] Desync / fake lag (research first: depends on how CS2 subtick validates angles)

### Visuals
- [x] Box ESP (full / cornered, borders), health + armor bars, skeleton, names, visible-check colour
- [x] Third person with wall collision (game camera via OverrideView)
- [ ] ESP flags: distance, ammo (`C_BasePlayerWeapon::m_iClip1`), helmet / defuser (`CCSPlayer_ItemServices`), scoped (`m_bIsScoped`), flashed (`m_flFlashDuration`). Fields confirmed in the schema; add them to `SchemaTable.hpp`.
- [ ] Weapon name + icon (needs an icon-font atlas)
- [ ] **Chams**: material override (visible / through-wall, flat / glow) via `DRAWAGGREGATESCENEOBJECT` + `CREATEMATERIAL`. The better replacement for glow.
- [ ] Offscreen arrows
- [ ] Dropped weapon / grenade / bomb ESP [R8]
- [ ] Grenade trajectory prediction [trace]
- [ ] **Sound indicator circles**: first check whether game events carry footsteps, which is far cheaper than hooking the sound system (`PLAYVSND_PATTERN` matches as the fallback).

### Movement
- [x] Bhop (to be reworked by R3)
- [ ] Auto-strafe [R3]
- [ ] Edge jump / long jump [R3]

### Misc
- [~] Clan tag: animations + menu preview done. Sending is not possible yet: CS2 has no
  SetClanTag export and the networked fields only change your own scoreboard. Needs the
  function the game uses to send the tag.
- [ ] Spectator list: `C_BasePlayerPawn::m_pObserverServices` → `CPlayer_ObserverServices::m_hObserverTarget` (both in the schema)
- [ ] Bomb timer / damage indicator [R8 for the planted C4]
- [ ] Hit sound / hit markers (game event)
- [ ] **Skin changer**: paint kits, knives, gloves (`FRAMESTAGENOTIFY`, `REGENERATEWEAPONSKINS`, `EQUIPITEMINLOADOUT` all match)
- [ ] Config: autoload a chosen profile on inject; save keybinds with profiles [R6]

### Lua
- [ ] LuaJIT scripting (the tab is a placeholder). Do it last, once the feature APIs have
  settled. Otherwise every rework above also breaks the script API.

---

## Phase 4: UI/UX

Decide R10 first.

- [x] Tab layout: Rage / Legit / Visuals / World / Misc / Lua
- [x] Config profile list (Misc tab)
- [ ] Keybind widget (hold / toggle / always) for every feature [R6]
- [ ] Sidebar navigation with icons once tabs outgrow the top bar
- [ ] Watermark + FPS / ping overlay
- [ ] Search box for settings
- [ ] Open / close animation and hover transitions
- [~] Colour pickers: enemy, team, hidden, glow and FOV have pickers; alpha, presets and per-element coverage are missing
- [ ] DPI / resolution scaling

## Phase 5: Optimisation and robustness

- [x] SEH-guarded reads and writes
- [x] Offsets and field offsets re-resolved at injection (Phase 1)
- [ ] Clean unload [R7]
- [ ] Profile the Present hook; target < 0.3 ms per frame with every visual on
- [ ] Skip off-screen players before bone reads; batch draw calls
- [ ] Release build: `SDK_DEBUG_CONSOLE 0`, no debug strings, no console

## Notes

- Test offline or with `-insecure`. Ragebot, anti-aim, the skin changer and anything that
  writes game state are the most detectable.
- Offsets come from signatures and the schema at injection. The cs2-dumper values in
  `offsets/offsets.hpp` and `features/EntityList.hpp` are only fallbacks. After a game
  update, the `[offsets]` / `[schema]` console lines show what changed.
- Most signatures in `offsets/patterns.hpp` come from cspatterns.dev and are unverified
  (see R9).
