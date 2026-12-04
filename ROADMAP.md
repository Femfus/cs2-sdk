# Roadmap

Status: `[ ]` planned · `[~]` partly done · `[x]` done. Order within a section is rough priority.

Last checked against the source at commit `5d56818` (2026-12-04) and against the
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
- **5. Optimisation and robustness**
- **6. LuaJIT scripting**

---

## Where the code is today

| Area | Files | State |
|---|---|---|
| Hooks: Present / ResizeBuffers / WndProc / SDL mouse / raw input | `hooks/Hooks.hpp` | Working (menu drawn in game) |
| CreateMove (per-tick, game thread) | `hooks/CreateMove.hpp` | Hooked. Bhop, aimbot, ragebot, anti-aim and visibility run here |
| Per-tick context + usercmd helper | `engine/TickContext.hpp`, `engine/UserCmd.hpp` | Built once per CreateMove call; every command edit goes through it, one CRC refresh (O3) |
| OverrideView, third person with collision | `features/ThirdPerson.hpp` | Working |
| Offsets by signature | `offsets/Runtime.hpp`, `offsets/offsets.hpp` | Checked offline, 5/5 |
| Schema field offsets | `interfaces/Schema.hpp`, `offsets/SchemaTable.hpp` | Checked offline, 30/30 |
| Engine trace + line of sight | `engine/Trace.hpp`, `engine/Visibility.hpp` | Trace shared with third person. Visibility by hit entity, per body part (R5) |
| Entity cache (players) | `features/EntityCache.hpp` | One walk per frame |
| Config profiles (JSON) | `config/ConfigIO.hpp` | Tested natively |
| ESP: box / health / armor / skeleton / names | `features/ESP.hpp`, `render/Draw.hpp` | Working. Bones by name (R2) |
| Bones + hitboxes | `features/Skeleton.hpp` | Names, parents and hitbox capsules read from the model (R2) |
| Glow | `features/Glow.hpp` | Working (written from the render thread, see R4) |
| Legit aimbot + FOV circle | `features/Aimbot.hpp`, `features/Visuals.hpp` | Per tick in CreateMove, normal or silent (R1) |
| Ragebot core | `features/Ragebot.hpp` | Hitscan + multipoint, autofire, auto-scope, hit chance, recoil compensation, auto-stop. Measured in game by `tests/` |
| Aim punch (recoil) | `features/AimPunch.hpp` | The game's own GetAimPunch, found by signature and checked against the schema at load |
| Console commands | `engine/Console.hpp` | `ExecuteClientCmd` through the engine interface, checked at load |
| Shot log (hit / miss + reason) | `features/ShotLog.hpp` | Server hit counter per shot; used by the tests |
| In-game tests | `tests/` (`Tests.hpp`, `Scenarios.hpp`, `run.py`, `README.md`) | `python tests/run.py <scenario>`; see "Testing" |
| Bhop | `features/Movement.hpp` | Per tick, edits `IN_JUMP` in the usercmd (R3) |
| Anti-aim (pitch / yaw / jitter / spin) | `features/AntiAim.hpp` | Edits the usercmd (movement fix in `UserCmd`). Tested on `-insecure` and by `tests/` |
| Clan tag animations | `features/ClanTag.hpp` | Preview only: no way to send it yet |
| Input layer | `input/Input.hpp` | Keys from WndProc / raw input (R6) |
| Menu (6 tabs, stock ImGui widgets) | `menu/Menu.hpp` | World and Lua tabs are placeholders |
| Debug console, self-test, profiler | `debug/Log.hpp`, `debug/Debug.hpp`, `debug/SelfTest.hpp`, `debug/Profile.hpp` | Working |

---

## Phase 0: Verify in game

Blocks the rest. Inject, join a match with bots, and wait 10 seconds: the **self-test**
(`debug/SelfTest.hpp`) prints one PASS / FAIL / WAIT / CHECK line per item below. Press
**HOME** to run it again (e.g. after turning glow or visibility on). `EXPECTATIONS.md` has
the rest of the console checklist.

- [x] Self-test in the console: one line per Phase 0 item, auto once per match + HOME
- [x] Entity iteration finds other players. Confirmed in game (first run, 2026-12-03): the bot
  showed up as `alive_others=1`, with its head bone found.
  - The first run also showed that the main menu's background scene fills slots 2–12 with
    non-player entities whose pawn handle is 0. Handles are now validated like the game does
    (identity `+0x10` must hold the same handle, index 0 rejected), so those no longer count
    as players.
- [x] Bone array and bone indices. Confirmed in game (2026-12-03): self-test 4/4 plausible skeletons, aimbot lands on the head.
  - Array: the game's own bone lookup (`client+0xAAA035`) reads `[node+0x1C0]`
    (`m_modelState 0x140 + 0x80`) with 32-byte entries (position, then rotation). Same as the SDK.
  - Indices: read from the skeleton of every agent model in `pak01`. All 78 player agents
    share the same first 23 bones. 17 of the 18 SDK constants were right; `CHEST` was 23
    (`wpnPivot`, the weapon pivot) and is now 5 (`spine_3`). That fixes the skeleton's
    chest/shoulder lines and the box bounds that used it.
- [x] Glow writes stick. Confirmed in game (2026-12-03): 98% of values kept between frames and enemies visibly glow.
  Glow counts, each frame, whether last frame's values were
  still there. The self-test reports kept vs reset; then look whether enemies glow.
- [x] Player names (`m_iszPlayerName` via the entity cache): confirmed in game, 4/4 readable and drawn by ESP.
- [x] Startup lines: `[offsets] 5/5` (6/6 before R3 dropped the jump button), `[schema] 30/30`, `[trace]` OK. Confirmed in game.
- [x] CreateMove ticking, per-tick bhop jumping, third person with collision: confirmed in game.
- [x] Visibility: confirmed in game, a bot behind a wall gets the hidden colour while the one in front does not.
- [x] Anti-aim on an `-insecure` server: confirmed in game (2026-12-03, offline Dust II).
  - Found and fixed: the game copies the finished command's angles back into the camera at
    each tick boundary, so the fake yaw fed into the next call (camera stared at the floor,
    the sent yaw flipped every tick and W did not move the player). `AntiAim::RestoreView`
    puts the camera back on the real angles before the original CreateMove.
  - After the fix: W with pitch Down + yaw Backward walks the same 150 units as with
    anti-aim off, mouse look turns normally, and silent aim + anti-aim kill a bot without
    the camera moving. Movement keys and subtick steps are rotated with the analog values.
  - Second leak (camera stuck looking down after `bot_place` / map reload): the first
    CreateMove call of a tick gets a new command that still holds the last command's fake
    angles (the original does not refresh them on that call; later frame calls do). A tick
    with a single call (hitch, or always below 64 fps: `fps_max 30` reproduced it at once)
    sent "fake of the fake" and the restore then left the camera on pitch 89, yaw turned.
    Fixed: the restore runs once per new command (not on every frame call), and
    `AntiAim::FixStaleCmd` puts the camera angles into a command started from the fake
    ones. Eject stops fake angles 100 ms before unhooking. Checked at 30 and ~300 fps:
    `bot_place`, `setang`, `map de_inferno`, `kill` + respawn, mouse look, W 0.7 s =
    166 units with anti-aim on and off.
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

### R1. Aimbot through the usercmd `[x]` (highest priority)
- **Status (2026-12-03):** done and tested in game: silent aim kills without moving the camera; normal mode glides onto the head at the same speed at 60 fps and uncapped. `Aimbot::OnCreateMove` runs after
  the original, writes the base command and every input-history entry's angles, strips subtick
  mouse deltas and refreshes the CRC. Normal mode also writes `dwViewAngles`; smoothing is scaled by
  real time because CreateMove fires every frame plus every tick (measured: calls/s = fps + 64); "Silent aim" only aims ticks with attack held and fixes movement. Present keeps the
  old per-frame path only when the CreateMove hook is missing. The debug line shows
  `aimbot=on aimed_ticks=N target=slot`.
- **Now:** `Aimbot::Run` runs in Present and writes `dwViewAngles`. That ties smoothing to the
  frame rate, competes with subtick input (EXPECTATIONS item 3), and can't do silent aim.
- **Better:** run in CreateMove after the original, edit `base->viewangles`, then
  `RefreshCrc`, the same path anti-aim already used and verified. Make the
  smoothing per tick. A silent-aim option comes nearly for free.
- **Note for RCS:** `m_aimPunchAngle` no longer exists in the schema. Punch now lives
  behind `C_CSPlayerPawn::m_pAimPunchServices` (0x1598), and
  `CPlayer_CameraServices::m_vecCsViewPunchAngle` is the view-punch side. **Answered
  2026-12-04:** `features/AimPunch.hpp` calls the game's own GetAimPunch (see Ragebot,
  recoil compensation); the legit RCS can use the same call.
- **Unblocks:** per-weapon settings, hitbox selection, RCS, triggerbot, ragebot.

### R2. Bones and hitboxes by name `[x]`
- **Status (2026-12-03):** done and tested in game (Inferno, offline with bots).
  `features/Skeleton.hpp` reads each player model's bone names once per model and maps
  name -> index (`head_0`, `neck_0`, `spine_3`..`spine_1`, `pelvis`, arms, legs, ankles;
  case-insensitive). Path: node -> `CModelState::m_hModel` (schema, node+0x1E0) -> CModel;
  names `+0x168`, count `+0x178`, parents `+0x180`. `Skeleton::Init` re-reads those
  displacements from the game's GetBoneName / GetBoneParent at injection and checks the
  handle offset against LookupBone (client+0xAB4E70); if any check fails it logs a warning
  and falls back to the old indices. Cache: 16 models keyed by CModel* (re-checked against
  name array + bone count), cleared when the local pawn changes (map load), shared by the
  render and game threads under an SRW lock. Logged in game: two agent models (94 and 86
  bones), 18/18 names found, head_0=7 neck_0=6 spine_3=5 pelvis=1 ankle_R=22,
  parent(head_0)=neck_0; self-test `skeleton: models=2 all named bones found`. Skeleton ESP
  lines follow the bodies; the silent aimbot still lands headshots.
  Hitboxes: CModel +0x70/+0x78 meshes, per mesh the sets at +0x168 (0x48 stride), set
  "cstrike" (same in every mesh/LOD) with 19 CHitBox (0x70 stride): head_0, neck_0, pelvis,
  spine_0..3, legs, ankles, hands, arms. All shape type 2 (capsule); min/max are the two
  capsule end points in bone space (rotated by the bone quaternion they wrap the body,
  checked with the PAGE UP debug draw); groups 1 head, 2 chest, 3 stomach, 4/5 left/right
  arm, 6/7 left/right leg, 8 neck. `m_nHitboxSet` (node+0x3FC) was 0.
  `Skeleton::HitboxPoints(pawn, ...)` returns world-space capsules for multipoint later.
- **Now:** hardcoded bone indices ("HEAD was 6, it is 7 now") and a bone array offset
  from community posts. One model change breaks the skeleton, the aim point and the box
  fallback together.
- **Better:** one `Skeleton` module that reads the model's bone names once per model
  and maps name → index. Verify the bone array from the game code
  (`CALCULATEWORLDSPACEBONES_PATTERN` still matches). Later, hitboxes (with radii) for
  multipoint come from the same place.
- **Unblocks:** reliable skeleton ESP, aimbot hitbox choice, ragebot multipoint, better visibility points.

### R3. Bhop through the usercmd buttons `[x]` (replaces "sub-tick bhop")
- **Was:** wrote `65537/256` into the global `jump` button object, with a `Release()`
  dance on menu open, alt-tab and eject, a per-frame fallback and its own signature.
- **Now (2026-12-03):** `Movement::OnCreateMove` runs after the original CreateMove and
  edits only the command being sent: on the ground it sets `IN_JUMP` in the button value
  (`cmd+0x60`) and changed mask (`cmd+0x68`) and adds a subtick step "jump pressed at
  0.0"; in the air it clears both bits and drops any jump steps. The CRC is refreshed
  afterwards. The release logic, the per-frame fallback and the `buttons::jump`
  offset/signature are gone (offsets are now 5/5).
  - Findings: the movement code starts each tick with the previous command's buttons and
    only changes them at subtick steps, so the button bits alone jumped one tick late
    (2 grounded ticks every landing). The press step is needed for the landing-tick jump.
    `buttons_pb` is still empty after the original: the game fills it from `cmd+0x58`
    when it serialises. CreateMove runs several times per tick (per frame) and the
    partial-tick prediction flips the ground flag inside a tick, so the decision is made
    once per `client_tick`. Pressing in the last air tick instead (on the predicted
    landing) consumed the press in the air and stopped the bhop for good.
  - Spare step objects are reused (protobuf keeps cleared elements, `allocated_size`);
    when there is none, only the bits are set and that jump is one tick late.
  - Tested offline (Inferno, `sv_autobunnyhopping 0`, `sv_enablebunnyhopping 1`), space
    held standing still: 9 jumps in 6 s, z oscillating 87.3 -> 143.1 continuously.
    Per-tick log: about 2/3 of landings have 1 grounded tick (jump on the landing tick,
    same as the game's own `sv_autobunnyhopping 1`, which gave 1 every time); about 1/3
    have 2. The 2-tick ones are landings that touch down at the very end of a tick
    (vertical speed still -280 in the partial prediction); a press step at 0.0, 0.05 or
    0.5 did not fix them, the next tick's press does. Not understood yet; would need the
    jump code of the movement services. Bhop off: one jump, then stays on the ground.
    Menu open, alt-tab and eject while holding space all stop it; nothing stays pressed.
  - **Follow-up (2026-12-03), strafing above max speed.** Static analysis of the modern
    jump code (`sv_legacy_jump 0`): after landing at time L (tick + 1/64-quantized
    fraction) a jump is allowed at L + 1 tick, or at L with the velocity kept when the
    press lies in [L - 0.25 tick, L + 0.25 tick) and the landing speed is high enough
    (seen at 208 u/s and up; the exact threshold was not pinned down).
    `sv_autobunnyhopping` skips all of this. Logged per `client_tick` from the movement
    services (`*(pawn+0x1330)`: LastLanded +0x6E8/+0x6EC, LastUsable +0x6E0/+0x6E4,
    LastJump +0x700/+0x704) while strafing on Inferno's middle street:
    - Landings at a tick boundary (fraction 0, the move ends within the ground distance):
      1 grounded tick, LastJump == LastLanded, speed kept.
    - Landings in the last quarter of a tick (fraction >= 0.75): the grounded-tick press
      is inside the window, 1 grounded tick, jump at L + 0.08..0.23, speed kept.
    - Landings earlier in a tick (6 of 22 landings above 245 u/s): jump at L + 1 tick,
      1 grounded tick, 66.6% of the speed kept (258 -> 177).
    - Standing still (speed below the threshold) every landing jumps at L + 1 tick, so
      boundary landings show 2 grounded ticks: the "1/3 of landings" above, by design.
  - **Kept:** press on the predicted landing tick. `Movement::PredictLandFrac` sweeps
    the hull along this tick's velocity (vz - g*dt/2) with the engine trace; when the
    landing is inside the coming tick (fraction f < 0.9) the command presses at
    `when = clamp(f - 0.1, 0, 0.99)` and the grounded-tick press is skipped. If the
    pawn is still on the ground on the next tick, that tick releases and re-presses at
    0, which jumps at L + 1 tick as before (checked standing still). The prediction came
    out about 0.1 tick after the game's L; a straight-down trace missed rising ground
    and the camera mask missed some player-clip surfaces by up to 0.36 tick (mask now
    camera | 0x10). Result above 245 u/s: 11 of 11 mid-tick landings jumped at L with
    no grounded tick and kept 99.6% of their speed; late and boundary landings
    unchanged. Also works with anti-aim on.
- **Unblocks:** auto-strafe, edge jump and long jump use the same button and move path.

### R4. Glow from the game thread, or replaced by chams `[ ]`
- **Now:** `CGlowProperty` is written every frame from the render thread while the game
  thread updates the same entities.
- **Better:** apply it on the game thread (CreateMove now; FrameStageNotify once hooked,
  its signature matches). If Phase 0 shows glow doesn't stick, skip it and invest in
  chams (Phase 3) instead.

### R5. Visibility with the hit entity `[x]`
- **Done (2026-12-04):** tested in game (Nuke, offline with bots).
  - **Hit entity at trace + 0x08** (fraction at +0xAC). Found from another TraceShape
    caller (client+0x82211B, build 2000951, mask 0xC3011) that right after the call does
    `movss xmm0,[rbp+0x7C]` (fraction), compares it to 1.0, then `mov rcx,[rbp-0x28]`,
    null-checks it and makes a virtual call on it: same rbp base, so entity = 0xAC - (0x7C
    + 0x28) = 0x08. Two more callers (client+0x99C8B0, +0x9C6C1D) read
    `[trace+8]->[+0x10]->[+0x10]` (entity -> identity -> handle). `Trace::Resolve` finds
    that call site by pattern, checks it calls the same TraceShape, and derives the offset
    from the two displacements; if anything fails it logs a warning and visibility falls
    back to the 24-unit rule. Log: `[trace] ... fraction@+0xAC hit_entity@+0x8`.
  - **Checked in game:** traces at a bot return the bot's own pawn pointer (fraction
    ~0.99: the bullet mask stops on player hitboxes, a few units before the centre);
    at a wall the world entity (non-null, the same pointer for every wall); at a bot
    behind another bot, the front bot's pawn.
  - **Rule:** a point is visible when the trace stops on the target pawn or hits nothing.
    Points: the centre of the thickest hitbox capsule per body part (R2 hitbox groups:
    head_0, spine_1, pelvis, leg_upper, arm_upper), traced in the order head, chest,
    stomach, legs, arms; the first visible part ends it. `Visibility::Mask(slot, pawn)`
    gives Bit(part) of that part, 0 if all hidden, -1 if no fresh result; `Get()` is
    Visible / Hidden / Unknown as before. Debug line: `vis parts (slot:part) 17:01 18:00`.
  - **Cost bound:** 1 trace for a player whose head is visible, up to 7 for a hidden one.
    Each player is re-traced at most every 30 ms and one CreateMove call starts no new
    player after 6 traces (round robin, carries on next call). Profiler "visibility":
    10 enemies, 8 visible: avg 20 us / call, max 100-250 (one 341); 10 enemies all hidden:
    avg 25 us, max 56-212 (~1,650 traces/s). Before (2 points every other call): avg ~12 us
    with 1-2 enemies.
  - **Aimbot:** `AimPoint` aims at the head unless the head is hidden and another part is
    visible, then at that part's hitbox centre. Fully hidden players are skipped (vis only).
  - **Scenarios:** open: head part; behind a pillar/wall: hidden (world hit); head over
    the edge of a box, body behind it: head only; on a container with a lamp post in
    front: head/chest/stomach hidden, left leg visible -> aimbot aimed at leg_l and hit
    (100 -> 36 hp); bot behind a bot: back one hidden (front pawn hit); fully hidden in
    the FOV: aimed_ticks stayed 0; moving bots: parts change as they walk behind cover
    (01 -> 10 -> 00 -> 01 -> 02). ESP colour follows (hidden colour vs enemy colour).
  - **Limits:** smoke does not block (a smoke check is separate); chain-link fences
    block (the bullet trace stops on them: no penetration, see autowall); parts after the
    first visible one are not traced, so the mask is "best part", not every part.
- **Before:** "visible" meant nothing was hit more than 24 units before the target point.
  That's a guess that covers both possible mask behaviours.
- **Better:** read the hit entity from the trace result (find its offset the same way the
  fraction was found, from the game's own code) and compare it to the target pawn. Trace
  to hitboxes from R2 instead of eye and mid-body.

### R6. One input layer instead of `GetAsyncKeyState` everywhere `[~]`
- **Status (2026-12-03):** `input/Input.hpp` done and tested in game. Keys and buttons are
  recorded from `hkWndProc` and `hkGetRawInputData` (press counters, so 5 ms taps are never
  missed: 20/20 menu toggles vs. missed taps before), everything reads "up" without focus,
  and polling is the fallback until the first message arrives. All `GetAsyncKeyState`
  call sites (menu, aimbot, bhop, third person, HOME/END, INSERT eject) use it.
  Still open: bindings as data (hold / toggle / always) for the keybind widget.
- **Now:** the menu toggle, aimbot, bhop, third person and debug keys each poll
  `GetAsyncKeyState`. Only some check game focus; the aimbot key works while alt-tabbed.
- **Better:** track key and mouse state in the WndProc / raw-input hooks that already
  exist, and expose `Input::Down / Pressed / Released` gated on focus and menu state.
  Bindings become data (`hold / toggle / always`) stored in configs.
- **Unblocks:** the keybind widget (Phase 4); per-feature hotkeys in profiles.

### R7. Clean unload with in-flight counters `[x]`
- **Done (2026-12-03):** every hook body holds an `InFlight::Guard`; `Shutdown` disables
  the hooks, waits (up to 10 s) until no call is inside one, and only then uninitialises
  MinHook and frees the DLL. If a call is still running it logs which hook and stays
  loaded instead of crashing. A named mutex per process makes a second injection back out
  (stacked hooks were the other unload crash). Tested: inject/eject x3, double inject.
- **Known limit:** an INSERT pressed in the first ~1 s, before the WndProc hook exists, is
  not seen; press it again.
- **Now:** `Shutdown()` disables hooks and then `Sleep(200)`s, hoping no hook is still running.
- **Better:** each hook increments an atomic on entry and decrements on exit. Unload
  disables the hooks, then waits for the counter to reach zero before `FreeLibrary`.

### R8. Entity cache v2: non-player entities `[ ]`
- **Now:** the cache walks controller slots 1..64, which is only good for players.
- **Better:** hook `OnAddEntity` / `OnRemoveEntity` (both signatures still match) and keep
  a typed list of weapons, grenades, bomb and chickens. That avoids scanning 32k slots
  every frame.
- **Unblocks:** everything on the World tab.

### R9. Signature and dead-code cleanup `[~]`
- `offsets/patterns.hpp` has 155 signatures from cspatterns.dev. All still match exactly
  once (checked offline); the one that matched nothing (`CALCVIEWMODEL_PATTERN`) is deleted.
  "Matches once" doesn't prove it's the named function: only CreateMove, OverrideView,
  TraceShape and the trace manager are actually verified and used. Move a signature into
  a verified resolver (as `offsets/Runtime.hpp` does) when a feature first needs it.
- [x] Unused globals `dwViewRender`, `dwGlowManager` removed.
- [x] `features/ThirdPerson.hpp` comments said "build 14201"; that's the same build written
  as a patch number (1.42.0.1). Re-worded to "build 2000951" like everywhere else.
- [ ] Dead files: `memory/PatternScan.hpp` (replaced by `memory/Pattern.hpp`) and `sdk.hpp`
  (included by nothing). Deleting files is blocked for Claude here: delete them yourself.

### R10. Menu on the menu SDK `[ ]` (your call)
- **Now:** stock ImGui widgets with a custom theme and hand-set widths. Every Phase 4
  item (sidebar, keybind widget, animations, search) would be built ad hoc on top.
- **Option:** move the menu onto your own ImGui widget SDK (DESIGN.md + theme). Phase 4
  then becomes "add widgets" instead of "patch stock ImGui". Decide before Phase 4 starts.

---

## Phase 3: Features

Grouped by menu tab. Dependencies are in brackets; `research` means it isn't yet known
whether CS2 (subtick, server-side checks) allows it at all. Do a short research spike
before planning those. Signatures named below all still match the current build.

### Legitbot (Legit tab)
- [x] Aimbot: FOV, smoothing, team check, grenade hold-fire, visible-only, FOV circle
- [ ] Per-weapon-group settings (pistol / rifle / SMG / sniper / shotgun / heavy) [R1]
- [ ] Hitbox choice and priority list (head / neck / chest / stomach / nearest) [R1, R2]
- [ ] Standalone RCS with separate X / Y strength [R1, aim-punch service]
- [ ] Triggerbot: delay, burst, hit chance, only-scoped for snipers [R1, R5]
- [ ] Target switch delay, first-shot delay, "aim after N shots"
- [ ] Smoke check and flash check (skip targets behind smoke / while flashed) [R5, `m_flFlashDuration`]
- [ ] Humanised smoothing curves (ease-in/out, random per-shot target point) [R1]
- [ ] Legit backtrack [research: how CS2 lag compensation uses subtick history]

### Ragebot (Rage tab)
- [~] **Core**: hitscan + multipoint, target selection (FOV / distance / health / cycle) [R1, R2, R5]. Largest item.
  - **Written (2026-12-04, `features/Ragebot.hpp`), not tested in game yet.** Once per
    `client_tick`, after the original CreateMove and before anti-aim: candidates are alive
    enemies in the max FOV, not spawn-protected (`m_bGunGameImmunity`), ordered by the
    selection mode with players the visibility check saw fully hidden last. Points per
    selected hitbox (head, neck, chest, stomach, pelvis, arms, legs): the capsule centres
    and, with multipoint, two side points (radius x scale, across the line of sight) plus the
    top of the head. A point counts when the bullet trace stops on the target pawn; the
    first visible point wins.
  - **Cost (2026-12-04, second pass, estimated, not measured):** the first version traced
    up to 28 points per tick (~280 us at ~10 us a trace) on top of the visibility traces,
    against a 100 us budget for all of our tick work. Now:
    - One "pass" goes over the centres of every candidate first, then (multipoint) the
      surface points of every candidate. At most 6 traces per tick; when they run out, the
      next tick carries on from the same place. A point is only used on the tick it was
      traced, so nothing stale is shot at; the price is that a point deep in the pass is
      found a few ticks later.
    - Centres the visibility check traced moments ago are not traced again: a part it saw
      visible within ~20 ms counts as visible, parts it saw hidden within 100 ms are
      skipped (the visibility check stops at the first visible part, so the parts before it
      are known hidden). The other capsules and surface points are always traced. Risk: a
      centre that got covered in the last tick or two can draw one shot into the cover.
    - The last point used is re-traced once on ticks where the pass finds nothing (budget
      out mid-pass), so a target that stays in view costs 1 trace per tick.
    - Estimate: enemy in the open 0-1 trace (0-10 us), worst case 7 traces (~70 us) per
      tick. The `ragebot` profiler zone and the debug line (`traces`, `reused`) show it.
  - Autofire presses `IN_ATTACK` (button bits, changed mask, a press step at 0, the shot's
    history index) when the weapon can fire: `m_nNextPrimaryAttackTick` <= the controller's
    `m_nTickBase`, clip > 0, not reloading. The shot is aimed through the silent path; the
    next tick releases so semi-automatic weapons fire again. Auto-scope presses `IN_ATTACK2`
    with an unscoped sniper. The player's own clicks are aimed too while a target is found.
  - Replaces the legit aimbot while enabled. Menu, config and the `ragebot ...` debug line
    are in; a magenta dot shows the last aim point (debug builds).
  - Done since: the `TEMPLOG` shot line is gone; a profile key that isn't one of the menu's
    6 choices is reset to "Always" on load.
  - **First look in game (2026-12-04, Nuke, offline bots, a few minutes only):** the
    budget holds (`traces` never above 6), centres are reused from the visibility check
    (`reused=1 traces=0` on a bot in the open), a close bot died to a silent headshot with
    the AK. Profiler `ragebot`: avg 12-16 us, max 118-134 us per tick (more than the
    estimate: the traces cost more than 10 us there, plus the hit chance on firing ticks).
    **Found:** at ~1,200 units the AK sprayed 126 shots at a bot's head without a hit: the
    ragebot had no recoil compensation, so after the first shot of a spray the bullets
    climbed above the head.
  - [x] **Recoil compensation (2026-12-04).** Aim = target angle - aim punch; the hit
    chance is evaluated along sent angles + punch (the bullet's real direction). Menu:
    "Recoil compensation" in the Ragebot group (config `rage_rcs`, default on).
    - **The punch:** `C_CSPlayerPawn::m_pAimPunchServices` (schema, 0x1598) ->
      `CCSPlayer_AimPunchServices` (size 0xE8: `m_predictableBaseTick` 0x48,
      `..TickInterpAmount` 0x4C, `m_predictableBaseAngle` 0x50, `..AngleVel` 0x5C,
      `m_unpredictableBaseTick` 0xA0, `m_unpredictableBaseAngle` 0xA4). The value is
      interpolated between ticks, so instead of re-implementing that the SDK calls the
      game's own pawn wrapper `GetAimPunch(pawn, QAngle* out, bool)` (client+0x8CCEB0,
      build 2000951, pattern matches once). It is the function the shot-info builder
      (client+0x80D450) uses for `angles += punch` before FX_FireBullets.
    - **Checked at load, fails closed** (RCS off, one warning, `rcs=UNAVAILABLE` on the
      `ragebot` line): the pattern matches once, its `mov rcx,[rcx+disp32]` equals the
      schema's `m_pAimPunchServices`, and the service function it calls reads the schema's
      tick / interp / angle / velocity fields. Calls are SEH-guarded, |angle| > 90 rejected.
    - **`weapon_recoil_scale`:** the cvar is gone from CS2 (the string is in no module);
      the returned punch already has the scale in it (a full AK spray peaks at ~-10 deg
      pitch). No x2.
    - **Measured** with `tests/run.py rage` (de_nuke, standing bot, head only, hit chance 0
      for AK / Deagle and 60 for snipers, 20 / 10 / 5 shots), hit rate rcs off -> on:

      | Case | spread on | `weapon_accuracy_nospread 1` |
      |---|---|---|
      | AK 300 units (full auto) | 10 % -> 80-90 % | 10 % -> 90-100 % |
      | AK 800 | 5-10 % -> 55 % | 10 % -> 90-100 % |
      | AK 1,500 | 0-5 % -> 30-55 % | 5 % -> 90-100 % |
      | Deagle 800 (as fast as it fires) | 10 % -> 40-50 % | 10-20 % -> 100 % |
      | AWP 1,500 scoped | 40-80 % -> 40-80 % | 80-100 % -> 80-100 % |
      | SSG 08 1,500 scoped | 40-80 % -> 60 % | 80-100 % -> 80-100 % |

      Ranges are over 2-3 runs. With nospread every remaining AK / Deagle miss was gone
      once the bot was given time to settle after a respawn (the 90 % runs had 2
      "occlusion" misses from that). With spread on, every miss with RCS is "spread"
      (the centre line was on the head). Snipers fire one shot with no punch, so RCS
      changes nothing for them; their misses are scoped inaccuracy at 1,500 units.
      Ragebot cost during the runs: 1-5 us average, max 14-197 us per tick.
  - **Still to test in game:** release on semi-autos, partly covered players, FOV 180
    behind you, menu open, bhop together, multipoint. (Moving targets and anti-aim
    together: `rage_moving`, `rage_move`.)
  - **Open (2026-12-04):**
    - The shot log calls nearly every miss against a moving bot `lagcomp/moved` (a miss
      resolves 16 ticks after the press, by then a walking bot has always moved), so it
      can't tell lag compensation from spread there. Being fixed (`features/ShotLog.hpp`).
    - The ragebot can press with the speed it judged slightly over the accuracy line (the
      first Deagle press of a `rage_move` run: 82.8 u/s against 78.2). Being fixed.
    - The `rage` deagle800 floor (20 %) is flaky.
- [ ] Autowall / penetration (`HANDLEBULLETPENETRATION_PATTERN`) and minimum damage, with an override key [R2, R6]. Not started.
- [~] **Hit chance** (spread simulation from the weapon's inaccuracy). Written 2026-12-04, not tested in game.
  - **Design:** before autofire presses attack, simulate 128 bullets around the aim angle
    and count the ones that pass through one of the target's hitbox capsules (exact
    ray-capsule distance test against `Skeleton::HitboxPoints`, no engine traces). Hit
    chance = hits / 128; below the menu's "Hit chance" % the shot waits (the aim and the
    player's own clicks are not affected). 0 % = off. Default 60 %.
  - **How CS2 spreads a bullet** (read from client.dll build 2000951, same shape as CS:GO):
    the fire code calls two weapon virtuals, `GetSpread()` (vtable +0xBD0, just
    `vdata->m_flSpread[m_weaponMode]`) and `GetInaccuracy(0, 0)` (vtable +0xCF8), and hands
    them to FX_FireBullets (client+0xD20EE0), which clamps the inaccuracy to 1. The spread
    function (client+0xD216F0) then draws r1, a1, r2, a2 from a per-shot seed and offsets
    the bullet by `cos/sin(a1) * r1 * inaccuracy + cos/sin(a2) * r2 * spread` across the aim
    (revolver alt-fire and the Negev's first shots reshape r1/r2). We don't predict the
    seed: the 128 samples are fixed, evenly spread (Halton) values of r1, a1, r2, a2.
  - **Found / checked:** the two vtable offsets come from the fire code's call pair
    (pattern, must match once), checked at load to be plausible, and the first time a weapon
    vtable is seen its GetSpread must start by reading `m_weaponMode` (schema offset) or hit
    chance stays off for that weapon. The same offsets were checked offline in the vtables
    of C_CSWeaponBase, C_CSWeaponBaseGun and several guns. If anything is missing it fails
    open (shots allowed, one warning in the log).
  - **Seen in game (short):** the offsets resolved at load (`GetSpread vtable+0xBD0
    GetInaccuracy vtable+0xCF8`), the vtable check passed for the AK, USP-S and Deagle (no
    warning), and the AK standing at a head ~1,200 units away gave 55-61 %, the Deagle 82 %:
    plausible numbers. Shots were held back as expected around the 60 % line.
  - **Checked with the tests (2026-12-04):** the % matches what lands. The shot log takes
    the exact hit chance of each shot's real direction; over the `rage` cases the average
    is within ~10 points of the measured hit rate (AK 300: 93 % vs 80-90 %, AK 800: 59 %
    vs 55 %, AK 1,500: 40 % vs 30-55 %, nospread: 100 % vs 100 %). Snipers at 1,500 units:
    ~50-57 % predicted, 60-80 % landed (5 shots each, noisy).
  - **Unverified:** the getters' values while moving / crouched, the revolver and Negev
    special cases (which item each check is for was inferred from CS:GO's source). Not
    modelled: shotgun pellet patterns, walls between the eye and the other capsules.
  - While moving, the moving inaccuracy keeps the chance low: auto-stop (below) handles it.
- [x] **Auto-stop (2026-12-04).** Menu: "Auto-stop" combo in the Ragebot group (config
  `rage_autostop`: Off / Quick / Full, default Quick).
  - Only when the hit chance holds the shot because of movement (it would pass at the
    standing inaccuracy); on the ground only, a jump on the same command wins (bhop).
    Quick counter-strafes to just under 0.34 x the weapon's max speed (where the moving
    inaccuracy starts), Full to ~0. The keys are forced as `when = 0` subtick steps
    (`UserCmd::Cmd::SetMoveKeys`); the player's WASD comes back on the next tick.
  - Max speed: `CCSWeaponBaseVData::m_flMaxSpeed` and the weapon's GetMaxSpeed virtual,
    checked at load and on the first weapon. If either can't be verified, auto-stop is
    off with one log line (fails closed). The `ragebot` debug line shows `stop=` (idle /
    counter / hold), `speed=`, `thr=`.
  - **Measured** (`stop_phys`, `rage_move`): the AK is under the line in 5 ticks
    (friction alone: 13). With auto-stop off the ragebot never pressed while strafing;
    hits on the AK at 800 units Quick 10/10, Full 8-10/10, Deagle 4-5/8, Quick with anti-aim
    6-8/8.
- [ ] Auto-revolver-style cocking where it applies (auto-scope is in the core) [R3]
- [ ] Body-aim conditions (lethal, in air, after N misses) and safe point [R2]
- [ ] Knifebot and zeusbot (range check, best stab) [R1]
- [ ] Auto peek (quick-peek assist: peek, shoot, return to start) [R3, movement path]
- [ ] Resolver [research: what CS2 networks of other players' real angles]
- [ ] Double tap / hide shots [research: likely not possible with subtick]

### Anti-aim (Rage tab)
- [x] Base anti-aim: pitch down/up/zero; yaw backward/jitter/spin with offset; off while shooting / using / grenade / ladder / noclip; movement fix + CRC refresh
- [ ] Manual yaw (left / right / back keys) and freestanding (yaw away from the nearest threat) [R6, trace]
- [ ] Show the sent angles on the third-person model (`ThirdPerson::ApplyModelAngles` is a stub)
- [ ] Exact movement fix with `sv_quantize_movement_input 1` (port the button logic, shared with auto-strafe) [R3]
- [ ] Fake lag / desync [research: how CS2 subtick validates angles and choked commands]

### Movement (Misc tab, or its own tab once the sidebar exists)
- [x] Bhop (reworked by R3: usercmd buttons, landing-tick press)
- [ ] Auto-strafe: legit (mouse-driven) and directional (WASD-driven) [R3]
- [ ] Edge jump, long jump, mini jump [R3]
- [ ] Quick stop (counter-strafe on key release) and slow walk [R3]
- [ ] Auto duck in air for longer jumps [R3]
- [ ] Movement recorder / playback (record a route or a jump line, replay it) [R3]
- [ ] Velocity / stamina graph and key-strokes overlay (Visuals; render only)

#### Movement prediction and tricks
Edge bugs, pixel surfs and head surfs all depend on one thing: knowing where you'll be in
the next few ticks. Build that once (M0) and every trick below becomes "predict, then pick
the input that works".
- [ ] **M0. Movement prediction**
  - Predict your own position, velocity and on-ground state N ticks ahead (8–32 ticks is
    enough for every trick here).
  - Preferred: run the game's own movement code on a copy of your state
    (`RUNCOMMAND_PATTERN` matches) and restore it afterwards, so the prediction matches the
    server exactly.
  - Fallback: our own CS2 movement simulation (gravity, air acceleration, friction, step
    size, hull traces with `Trace`). Needs a hull trace, not only the line ray
    `Trace.hpp` builds today (`InitRay` with mins ≠ maxs) [trace].
  - Research: how subtick moves (`CSubtickMoveStep`) change the result. Predictions may need
    to run per subtick step, not per tick.
  - [R3, O3 `TickContext`]
- [ ] **Jump bug**: crouch / un-crouch in the tick you'd hit the ground and jump instead
  to keep speed and avoid fall damage [M0; research: whether CS2 still allows it]
- [ ] **Edge bug**
  - Assist: on a key, predict ahead and pick the combination (duck / no duck, a small strafe
    change) that lands you exactly on the edge of a surface, so the fall turns into
    horizontal speed.
  - Show "edge bug possible" and a hit indicator, plus a counter / sound when one lands.
  - Auto mode (fully automatic) and assist mode (only fixes the last tick).
  - [M0; research: whether CS2's movement still produces edge bugs]
- [ ] **Pixel surf**
  - Detect a pixel-surf spot: a surface edge where your hull can stay in the air while
    sliding (the prediction shows zero vertical speed over several ticks).
  - Assist: hold the inputs that keep you on it; release when you choose.
  - Finder overlay: mark pixel-surf spots near you on screen (scan edges with hull traces,
    cache per map).
  - [M0, hull trace; research: whether CS2's collision still has them]
- [ ] **Head surf**: stay on top of a moving player's head.
  - Each tick, aim the move inputs at their predicted head position and match their speed
    so you don't slide off.
  - Same steering as the block-bot / head-stand bot in Exploits; build it once and share it.
  - [M0, R3]
- [ ] **Ladder glide / ladder jump** helpers [M0]
- [ ] **Trick overlay**: predicted path line, landing point, "possible" indicators for each
  trick, and a session counter (edge bugs, pixel surfs, jump bugs hit).

### Visuals (Visuals tab)
- [x] Box ESP (full / cornered, borders), health + armor bars, skeleton, names, visible-check colour
- [x] Third person with wall collision (game camera via OverrideView)
- [ ] ESP flags: distance, ammo (`C_BasePlayerWeapon::m_iClip1`), helmet / defuser (`CCSPlayer_ItemServices`), scoped (`m_bIsScoped`), flashed (`m_flFlashDuration`). Fields confirmed in the schema; add them to `SchemaTable.hpp`.
- [ ] Weapon name + icon (needs an icon-font atlas)
- [ ] **Chams**: material override (visible / through-wall, flat / glow / wireframe) via `DRAWAGGREGATESCENEOBJECT` + `CREATEMATERIAL`. The better replacement for glow. Also for your own arms / weapon.
- [ ] Offscreen arrows
- [ ] Radar reveal (enemies shown on the in-game radar)
- [ ] **Sound indicator circles**: first check whether game events carry footsteps, which is far cheaper than hooking the sound system (`PLAYVSND_PATTERN` matches as the fallback).
- [ ] Removals: flash, smoke, scope overlay, visual recoil / view punch, post-processing
- [ ] Field of view and viewmodel FOV / offset (OverrideView, already hooked)
- [ ] Penetration crosshair (shows if the crosshair spot can be shot through) [autowall]
- [ ] Bullet tracers and impacts (game event)

### World (World tab, a placeholder today)
- [ ] Dropped weapon, grenade and bomb ESP; planted C4 with timer and site [R8]
- [ ] Grenade trajectory prediction for your own throw [trace]
- [ ] Grenade warning: where a thrown enemy grenade will land, with a timer [R8, trace]
- [ ] Molotov / smoke radius and remaining time [R8]
- [ ] World modulation: night mode, world / prop / sky colour, prop transparency [materials, as chams]
- [ ] Skybox changer and fog control
- [ ] Hostage and chicken ESP (cheap once R8 exists) [R8]

### Misc (Misc tab)
- [~] Clan tag: animations + menu preview done. Sending is not possible yet: CS2 has no
  SetClanTag export and the networked fields only change your own scoreboard. Needs the
  function the game uses to send the tag.
- [ ] Spectator list: `C_BasePlayerPawn::m_pObserverServices` → `CPlayer_ObserverServices::m_hObserverTarget` (both in the schema)
- [ ] Keybind list overlay (which binds are active) [R6]
- [ ] Bomb timer and damage indicator [R8 for the planted C4]
- [ ] Hit sound, hit markers and a hit / damage log (game event)
- [ ] Auto-accept matchmaking, rank reveal on the scoreboard
- [ ] Auto pistol (fire semi-automatic weapons while holding the button) [R1 / usercmd buttons]
- [ ] Skin changer: moved to its own section, **Skins** (below).
- [ ] Config: autoload a chosen profile on inject; save keybinds with profiles [R6]

### Skins (own "Skins" tab)
Everything here is **client-side only**: you see the items, the server and other players
don't. The game's item coordinator (GC) owns the real inventory, so nothing is actually
added to the Steam account, and nothing can be traded, sold or kept after a restart
unless the SDK re-applies it.

**Approach:** add fake items to the local inventory, then let the game's own loadout and
rendering code do the rest. That's one mechanism for every item type, instead of patching
models, materials and the HUD per type.
- [ ] **S0. Research spike: inventory internals** (do this first; everything below uses it)
  - Find the local inventory (`CCSPlayerInventory`) and its shared-object cache (`GETSOCACHE_PATTERN` matches).
  - Learn how a `CEconItem` is created and added to that cache, and how the game equips one
    (`EQUIPITEMINLOADOUT_PATTERN` matches).
  - Confirm `REGENERATEWEAPONSKINS_PATTERN` refreshes the weapons you hold after a change.
  - Item definitions: read the game's `items_game.txt` data (through the game's item schema in
    memory, not a bundled copy) so every name, paint kit, rarity and icon is always current.
- [ ] **S1. Item database and picker**
  - Search box + filters (type, weapon, rarity, collection), icons from the game's own item images.
  - Per-item options where they apply: wear (float), seed (pattern), StatTrak™ + count,
    name tag, souvenir.
  - Favourites and "recently added".
- [ ] **S2. Weapon skins**
  - Any paint kit on any weapon, per team (T / CT loadouts can differ).
  - Stickers (up to 5 slots, with wear / position where CS2 allows) and keychains / charms.
  - Applied via `FRAMESTAGENOTIFY` + `REGENERATEWEAPONSKINS` so the change shows on the
    first frame and survives weapon drops / pickups and round restarts.
- [ ] **S3. Knives**
  - Any knife model + its paint kit. Needs the model swap (`CHANGEMODEL_PATTERN`,
    `SETMESHGROUPMASK_PATTERN`) on both the viewmodel and the world model.
  - Correct inspect / draw animations per knife (each model has its own sequences).
- [ ] **S4. Gloves**: glove model + paint kit, applied to the arms model.
- [ ] **S5. Player models (agents)**: any agent per team (`GETPLAYERMODEL_PATTERN` matches),
  with patches.
- [ ] **S6. Profile items**: medals, coins and pins (shown on your scoreboard / profile
  card), music kits, graffiti, profile flair.
- [ ] **S7. Cases (local unbox)**
  - Every case and capsule appears in the inventory and can be "opened" **without a key**.
  - It plays the game's own unbox animation and the result is picked with the case's real
    drop odds, then added as a local item (S1).
  - It's a simulation: no key is used, nothing is bought, nothing is sent to the GC, and the
    item disappears on restart like every other local item.
  - Out of scope: announcing a local unbox in chat or any other way that makes other players
    think it's real.
- [ ] **S8. Persistence**
  - The local inventory is saved as its own file (`%APPDATA%\MollySDK\inventory.json`),
    separate from config profiles, and re-applied on inject and on map change.
  - Export / import, so a loadout can be shared.

### Exploits (mostly troll)
For community and `-insecure` servers. All of these change what you send to the server, so
they're the easiest to spot; several need research before they're planned.
- [ ] **Block-bot**: steer movement in CreateMove to stay in front of a chosen player.
  - Body-block (match their path and speed, stand in their way).
  - Head-block (stay on top of their head; auto-adjusts as they move).
  - Target picker: nearest teammate / enemy, or the one under the crosshair. [R3 move path, R6]
- [ ] **Follow-bot**: walk after a chosen player at a set distance (uses the same steering
  as block-bot).
- [ ] **Head-stand bot**: jump onto a player's head and ride it (uses head surf from Movement).
- [ ] Teabag / crouch spam and spin while dead or idle [R3]
- [ ] Moonwalk / slide walk (leg animation trick) [research: animation is server-driven in CS2]
- [ ] Kill-say and chat spam with templates (`{name}`, `{weapon}`) (game event + chat command)
- [ ] Radio command spam (with a rate limit so it doesn't hit the server's own flood kick)
- [ ] Door spam (open / close doors you look at, on maps that have them) [research]
- [ ] Name changer / name stealer [research: CS2 limits name changes per match]
- [ ] Airstuck / freeze [research: probably impossible with subtick; check before planning]
- Out of scope: server crashers, lag machines and anything aimed at other players' PCs.

### Lua
- [ ] Scripting has its own phase now: see Phase 6.

---

## Phase 4: UI/UX

Decide R10 first.

- [x] Tab layout: Rage / Legit / Visuals / World / Misc / Lua
- [ ] Skins tab (item picker with icons, search and filters; see Skins in Phase 3)
- [x] Config profile list (Misc tab)
- [ ] Keybind widget (hold / toggle / always) for every feature [R6]
- [ ] Sidebar navigation with icons once tabs outgrow the top bar
- [ ] Watermark + FPS / ping overlay
- [ ] Search box for settings
- [ ] Open / close animation and hover transitions
- [~] Colour pickers: enemy, team, hidden, glow and FOV have pickers; alpha, presets and per-element coverage are missing
- [ ] DPI / resolution scaling

## Phase 5: Optimisation and robustness

Nothing is measured yet, so O1 comes first. The other items come from reading the hot
paths: Present every frame (render thread), CreateMove every tick and OverrideView every
frame (game thread). Costs below are estimates until O1 exists; order them by what the
profiler shows, not by this list.

**Budget:** under 0.3 ms per frame in Present with every visual on and 10 players on
screen. Under 0.1 ms per tick of our own work in CreateMove, not counting the game's own
CreateMove.

### Measure
- [x] **O1. Built-in profiler.** Done: `debug/Profile.hpp`, zones in Present, CreateMove and OverrideView, one `prof <thread>:` line per second (tested natively; not yet run in game). A scoped QPC timer (`PROFILE_ZONE("esp")`) with rolling
  avg / max per zone and per thread. Print it in the once-a-second console report and,
  later, in an overlay.
  - Zones: entity cache, ESP, glow, aimbot, menu, ImGui render, CreateMove (bhop, AA,
    visibility), OverrideView (third person), plus one zone per Lua callback (Phase 6).
  - The overhead is two QPC calls per zone. Compile it out with `SDK_PROFILE 0`.

### Game thread (CreateMove / OverrideView): the main cost
- [~] **O2. Visibility traces only what's used.** `Visibility::Update` currently traces
  every alive player, teammates included, with up to 2 TraceShape calls each, every tick.
  That's about 1,300 traces/s with 10 players at 64 tick.
  - Skip teammates unless a consumer wants them.
  - Skip players outside the aimbot FOV when only the aimbot asks.
  - Round-robin half the players per tick (results are valid for 250 ms anyway).
  - Done: teammates are skipped unless the aimbot needs them. Since R5 each player is
    re-traced at most every 30 ms with a 6-trace budget per call (round robin) and the
    trace stops at the first visible part; measured in game (see R5). Not done: the
    aimbot-FOV filter.
  - Should cut traces by 3–6x.
- [x] **O3. One per-tick context.** Movement, anti-aim and visibility each call
  `GetModuleHandleA("client.dll")` and `GetLocalPawn()` (controller → handle → entity,
  about 7 reads) every tick. `hkCreateMove` should resolve these once and pass a
  `TickContext { client, localPawn, eye, cmd }` to every per-tick feature. Lua's
  `on_createmove` (Phase 6) gets the same context.
  - **Done (2026-12-04)** with a usercmd helper (rework note below). `engine/TickContext.hpp`
    is built once per call right after the original: client base, local controller / pawn,
    alive, eye, camera angles, active weapon + definition index, the command's tick, a
    new-tick flag, active (focused + menu closed, or a test run) and the command
    (`ctx.cmd`). Movement, Ragebot, Aimbot, AntiAim (incl. `FixStaleCmd`), Visibility,
    ShotLog and the test runner take it; none of them reads the local player itself any
    more. Features that reset their own tick memory (bhop, ragebot, anti-aim's jitter /
    spin step) keep it: `ctx.newTick` is only "first call of this tick", and a feature
    switched on mid-tick must still decide on that call.
  - Measured (`prof game`, `tick` zone, two A/B runs of `rage nospread=1` against the
    build before): 8.6 / 8.1 us before, 7.7 / 7.2 us after during the run (the per-feature
    CRC refreshes became one); idle 7.5 / 7.5 before, 7.6 / 7.3 after.
  - **Rework note: one usercmd helper (`engine/UserCmd.hpp`).** Bhop, ragebot, aimbot,
    anti-aim and the tests each had their own copy of "add a subtick step from a spare
    object", their own `__try` frames for the same fields, the button / layout constants,
    and each refreshed the CRC itself. Now `UserCmd::Cmd` (one per call, in the context)
    has the reads (tick, buttons, changed, presses incl. steps, view angles, move), the
    button edits (bits, `AddStep` with dedupe / front / onto-a-button-less-step flags,
    `RemoveSteps`, `Press` / `Release` incl. the attack1 history index, `SetHeld` for a
    key the game didn't see), angles (`SetViewAngles` base + history + strip deltas,
    `ReplaceViewAngles` for the stale-command fix), movement (`SetMove`, `FixMovement`
    with the key remap, `SyncKeys`), `SetWeaponSelect`, and a `dirty` flag: the CRC is
    refreshed once by `Finish()` at the end of `hkCreateMove`. `dirty` is set before the
    first write of each edit, so an edit a fault cut short still gets the refresh (the
    old per-feature `touched` flag). Every method is one SEH frame; the `Raw` helpers have
    none and only run inside one. The measured reasons (press timing, the step fallback,
    the key remap) moved with the code. This is the API `on_createmove` (L3) wraps.
- [x] **O4. Cache `client.dll`'s base once.** It never moves while the game runs, yet Done: `Offsets::ClientBase()` (not yet run in game).
  `GetModuleHandleA` is called from Present, CreateMove and OverrideView. Store it in
  `Offsets::Resolve()`.

### Render thread (Present)
- [x] **O5. Bone reads in one block.** Done with R2: `Skeleton::ReadBones` copies the bone array up to the highest named bone (23 x 0x20 bytes) in one read per player. `GetBonePos` re-reads the scene node and the
  bone-array pointer for every bone and reads x/y/z separately: 5 reads per bone, 18
  bones per player, plus the aimbot's head read.
  - Read the array pointer once per player and copy bones 0..23 (768 bytes) with one
    read. That's about 90 reads per player down to 3.
  - Reads aren't the bottleneck, though: `Read<T>` is a real call (MSVC keeps functions
    with `__try` out of line; about 130 call sites) at roughly nanoseconds each. Do this
    with R2, not as a separate project.
- [ ] **O6. Cull before bone reads.** Project the collision box first. If it's fully
  off screen, skip bones, skeleton and text for that player.
- [ ] **O7. ImGui draw volume.**
  - A cornered box with both borders is 24 anti-aliased thick lines. With 10 players plus
    skeletons (17 lines) that's several thousand vertices a frame.
  - Draw borders as filled rects (2 triangles each), not AA lines.
  - Turn off `AntiAliasedLines` for the ESP draw list.
  - Check whether the game's own Present is already the bottleneck before going further.
- [x] **O8. Swap-chain size only on resize.** Present calls `GetDesc` every frame just to Done: cached at init and in `hkResizeBuffers` (not yet run in game).
  get the screen size. Cache it at init and in `hkResizeBuffers`.
- [x] **O9. Clan tag allocations.** `ClanTag::Tick` rebuilds the frame `std::string` Done (not yet run in game).
  every frame while enabled. Only rebuild when the step, text or animation changes.
- [ ] **O10. Glow writes only on change.** It writes 5 fields per enemy every frame.
  Keep the last written colour / range per slot and skip unchanged ones (and do it on the
  game thread, R4).

### Logging and threads
- [x] **O11. Non-blocking log.** Done: `Log::Write` only formats the line and appends it
  to a queue (short critical section); a writer thread does the console + file I/O and
  flushes once per batch.
  - Measured before: the once-a-second status block made the profiler's `debug` zone
    peak at 1-7 ms (`debug 77 (3010)`), while all real features stayed under 50 us.
  - The queue is capped at 4096 lines; if the writer stalls, new lines are dropped
    instead of growing memory. `Shutdown` writes everything still queued.
  - Lua's `print` (Phase 6) uses the same path.
- [ ] **O12. Input syscalls.** About 6 `GetAsyncKeyState` calls per frame and 2 per tick
  (each one is a syscall). R6 did not remove them: `Input::Down` still calls
  `GetAsyncKeyState` on every check (for the polling fallback and mouse buttons). Only
  poll when `Fallback()` is true or the key is a mouse button.

### Robustness
- [x] SEH-guarded reads and writes
- [x] Offsets and field offsets re-resolved at injection (Phase 1)
- [x] Clean unload [R7]
- [ ] **Render-target state.** Present binds our RTV before ImGui renders, then unbinds
  everything (`OMSetRenderTargets(0, nullptr, nullptr)`) instead of restoring what the game
  had bound. Save it with `OMGetRenderTargets` and put it back after `RenderDrawData`.
- [ ] **Config across threads.** Loading a profile copies all of `g_cfg` while the game
  thread reads it. That's benign for single fields, but a half-applied profile is visible
  for a tick. Publish profiles by pointer swap (double buffer) instead.
- [ ] Release build: `SDK_DEBUG_CONSOLE 0`, `SDK_PROFILE 0`, no debug strings, no console.

### Build
- [ ] Everything is one translation unit (`dllmain.cpp` includes every header), so any
  edit recompiles all of it, including the 27k-line `InterFont.hpp`.
  - Move the font into its own `.cpp` (or load it from a resource).
  - Split the hooks and engine into a few `.cpp` files.
  - This matters more once Lua bindings arrive (Phase 6).

---

## Phase 6: LuaJIT scripting

Goal: users write features in Lua (visuals, movement, misc) without rebuilding the DLL, at
close to native speed. The Lua tab (`menu/Menu.hpp` `TabLua`) is a placeholder today.

**Start after:**
- R1 (aimbot via usercmd), R3 (bhop via buttons) and O3 (`TickContext`): the command API is
  built on those.
- R6 (input layer): the key API.
- O1 (profiler): per-script cost.
- R10 (menu decision): script-made widgets.

The API exposes what those produce. Building it earlier means rewriting it, and every
script written against it, after each rework.

### L0. Build and embed `[ ]`
- [ ] Vendor LuaJIT 2.1 (rolling `v2.1` branch) in `libs/luajit`. Build it static with its
  `msvcbuild.bat static` for x64 and link `lua51.lib` from `CMakeLists.txt` next to MinHook
  and ImGui. Record the commit hash in `libs/luajit/VERSION`.
- [ ] Check LuaJIT's GC64 mode is on (the default for x64 on 2.1). Without it the VM can
  only allocate in the low 2 GB, which a 64-bit game process may already be using.
- [ ] Give the VM its own allocator (`lua_newstate` with a custom `lua_Alloc`), so script
  memory is counted and capped per state. Show it in the Lua tab.
- [ ] Startup line: `OK [lua] LuaJIT 2.1.x (GC64, JIT on) state=0x...`.

### L1. Runtime core `[ ]`
- [ ] **One VM, one lock.** A `lua_State` isn't thread-safe, and scripts get called from two
  threads: Present (render) and CreateMove / OverrideView (game). Every entry into Lua takes
  one mutex.
  - Keep callbacks short so the game thread never waits long on a render-thread script.
  - O1 zones per callback show when it does.
  - Rejected alternative: two VMs (one per thread). Scripts would have to share state
    through C++, which makes simple scripts awkward.
- [ ] **Every call protected.**
  - `lua_pcall` with a traceback handler on every callback.
  - A script that errors is disabled and its error shown in the console and the Lua tab,
    with file:line.
  - Bindings that read game memory use the SEH-guarded `Read<T>`. A bad pointer from a
    script returns `nil` instead of crashing the game.
- [ ] **Runaway scripts.** A count hook (`lua_sethook`) aborts a callback that exceeds its
  budget.
  - Catch: LuaJIT doesn't run hooks inside JIT-compiled traces, so a tight compiled
    `while true do end` can't be interrupted.
  - Decide between: (a) accept it (scripts are your own), or (b) a watchdog that turns JIT
    off for that script after it gets killed once. Note the choice here.
- [ ] **Script loader.**
  - Scripts live in `%APPDATA%\MollySDK\scripts` (next to `configs`, same `ValidName` rules).
  - Each script gets its own environment table, so globals don't leak between scripts.
  - `require` only resolves inside the scripts folder.
  - The standard library is limited: no `os.execute`, `io.popen`, `loadlib` or `package.cpath`.
- [ ] **Hot reload.** Watch the folder (mtime poll once a second is enough). Reloading
  calls the script's `on_unload`, drops its callbacks, menu items and draw state, then runs
  it again.
- [ ] **Clean shutdown.** `lua_close` happens before the hooks are freed, and only once no
  callback is running (uses the R7 in-flight counters).

### L2. API v1: read and draw (render thread) `[ ]`
A versioned table, `sdk.api_version = 1`. Names below are proposals.
- [ ] `client.log / warn / error`: into the console through the O11 ring buffer, prefixed
  with the script name. `print` is redirected to the same place.
- [ ] `entities.players()`: iterates `EntityCache` and returns plain tables (slot, name, team,
  health, armor, alive, dormant, enemy, origin, visible).
  - Reads come from the per-frame cache, never from game memory directly, so a script can't
    stall the frame with random reads.
  - `entities.local_player()` works the same way.
- [ ] `render.line / rect / filled_rect / circle / text / text_size` on the ESP draw list, and
  `render.world_to_screen(vec)`: thin wrappers over `render/Draw.hpp`, the exact same code
  the ESP uses.
- [ ] `vector` / `angle` types with operators. Implement them as FFI `cdata` structs with
  metamethods, not tables: the JIT compiles them to plain floats with no allocation.
- [ ] `globals.realtime / frametime / tickcount / tickinterval / screen_size`.
- [ ] Callbacks: `on_paint` (Present, every frame) and `on_unload`.

### L3. API v1: game thread `[ ]`
- [ ] `on_createmove(cmd, ctx)`: runs after the built-in features. `cmd` wraps the
  `CUserCmd`.
  - Read/write `viewangles`, `forwardmove`, `sidemove` and buttons (`IN_JUMP` and so on,
    from R3).
  - `ctx` is the O3 `TickContext`.
  - The binding refreshes the CRC once after all scripts run, the same way
    `UserCmd::Cmd::Finish` does for the built-in features since O3, so scripts can't forget to.
- [ ] `on_override_view(view)`: FOV and camera origin/angles (the same hook as third person).
- [ ] `trace.line(from, to, mask)`: wraps `Trace::Fraction`. Game thread only; calling it
  from `on_paint` returns an error.
- [ ] `engine.schema_offset(class, field)`: `Schema::Offset`, so scripts can read fields the
  SDK doesn't use, through `memory.read_*` (L5).
- [ ] Game events (`on_event("player_death", fn)`, ...) once a game-event listener exists.
  This is the same hook hit markers and the sound indicator need (Phase 3); share it.

### L4. Menu and config integration `[ ]`
- [ ] **Lua tab:**
  - script list with load / unload / reload
  - autoload toggle per script
  - last error with file:line
  - memory and per-callback time (O1)
  - an "open scripts folder" button
- [ ] **Script UI:** `ui.checkbox / slider / combo / color / keybind / button` create
  widgets in the script's own group on the Lua tab (or the tab it asks for). The handle
  returned has `:get()` / `:set()`.
  - Build on the same widgets as the built-in menu (R10 decides which).
- [ ] **Config:** script widget values and the autoload list are saved in the active profile
  (a `scripts` object in the profile JSON).
  - `ConfigIO` already ignores unknown keys, so old profiles still load.
  - Bump `kVersion` to 2.
- [ ] **Keybinds:** `input.down / pressed / released(key)` through R6, gated on focus and
  menu state like the built-in features.

### L5. Unsafe tier `[ ]`
- [ ] Opt-in per script (a header line `--@unsafe`, plus a confirmation in the Lua tab
  before it loads):
  - `memory.read_* / write_*` through the SEH-guarded helpers
  - `memory.find_pattern(module, sig)` through `Pattern::Find`
  - raw `ffi` (C declarations, casts, calling game functions)
- [ ] Safe scripts get neither `ffi` nor `memory`. A script you download can then only draw,
  read the cache and edit the usercmd.

### L6. Tooling and docs `[ ]`
- [ ] `docs/lua/api.md`: every function, its thread (render / game) and an example.
- [ ] `docs/lua/sdk.d.lua`: LuaLS annotations (`---@class`, `---@param`), so VS Code
  autocompletes and type-checks scripts.
- [ ] `scripts/examples/`: watermark, spectator list, hit log, custom crosshair, auto-strafe
  (also exercises L3).
- [ ] A small desktop host (`tools/luahost`) that loads the same binding code against a fake
  game state. It lets scripts and the API be tested without CS2, the same way the config
  round-trip test works today.

### L7. Later
- [ ] Move suitable built-in features to Lua once the API covers them (watermark, clan tag,
  hit markers). Fewer C++ features means a smaller DLL to maintain.
- [ ] Script-to-script messaging (`sdk.shared` table) if more than one script needs the same
  state.
- [ ] Script marketplace / sharing: out of scope until the safe tier (L5) has been tested.

## Testing

In-game checks instead of testing by hand: `tests/` (compiled with `SDK_TESTS`, on in
debug-console builds). The loop is **edit -> `cmake --build build` -> `python
tests/run.py <scenario>`**: the script checks CS2 runs with `-insecure`, injects the new
build (ejecting the old one), runs the scenario through
`%APPDATA%\MollySDK\tests\run.txt` and exits non-zero on any `[FAIL]`. Results go to
`%APPDATA%\MollySDK\tests\results\`. In game: F6 runs `rage`, F7 aborts.
`tests/README.md` has the scenarios, parameters, thresholds and how to add one.

- [x] Runner: named scenarios as step lists, one step per game tick from CreateMove (never
  blocks), condition waits with timeouts, the player's config restored in memory at the
  end, cleanup console lines, `DONE <scenario> pass=N fail=M` in `log.txt`.
- [x] Console commands: `Source2EngineToClient001` vtable[51] = `ExecuteClientCmd`
  (engine2+0x738D0, build 2000951); checked at load that it reaches tier0's
  `CCommandBuffer::AddText` (else the tests are off, one log line).
- [x] Shot log (`features/ShotLog.hpp`): hit = the server's
  `CCSPlayer_BulletServices::m_totalHitsOnServer` going up (1 tick after the shot,
  offline), miss reasons occlusion / moved / recoil / spread / resolver / unknown.
- [x] `rage`: AK 300 / 800 / 1,500, Deagle 800, AWP and SSG 1,500 against a standing bot on
  de_nuke, ~35 s; `smoke` (< 1 s), `rage_quick` (~4 s), `probe`, `cmd`. Also checks that
  the camera does not move while the ragebot fires (silent aim).
- [x] `bhop` (~7 s): jump held through the command (`Tests::Hold`, the game runs unfocused),
  bhop off must jump once, bhop on: takeoffs and grounded ticks per landing from
  `m_fFlags` / the vertical speed. Standing jumps: 6 takeoffs in 4 s, grounded 1,1,1,2,2
  ticks, every run, before and after O3.
- [x] `antiaim` (~8 s): W held through the command for 0.7 s with anti-aim off / Backward /
  Jitter 180 / Spin 45: walk distance within 15 units of anti-aim off, direction within
  10 deg, sent yaw differs from the view, camera stays on the real angles. Same numbers
  before and after O3 (AK: 115.4 units x3, Spin 106.1).
- [x] `stop_phys` (~5 s): auto-stop physics without a bot, speed per tick for off / Quick
  / Full. `rage_move` (~45 s): shooting while strafing (off / Quick / Full, Deagle, Quick
  with anti-aim). `rage_moving` (~12 s): a walking bot, AK 50-75 %, Deagle 40-60 %.
- [x] Overlay: a panel top-right and markers in the world while a test runs; F8 hides it,
  `overlay=0` for one run. Every run logs `[test] overlay: N panel frames at x,y wxh` and
  checks the panel was drawn (or not, when hidden).
- [ ] Game events (`player_hurt`, `bullet_impact`): exact damage, hitgroup and impact
  points, to tell spread from unknown misses for sure.
- [ ] Scenarios for anti-aim targets (resolver), the legit aimbot (none yet), bhop with
  strafing (speed kept at mid-tick landings).
- `host_timescale 2` was tried and broke the hit rate (client and server disagree); the
  tests run at 1.

## Notes

- Test offline or with `-insecure`. Ragebot, anti-aim, the skin changer and anything that
  writes game state are the most detectable.
- Offsets come from signatures and the schema at injection. The cs2-dumper values in
  `offsets/offsets.hpp` and `features/EntityList.hpp` are only fallbacks. After a game
  update, the `[offsets]` / `[schema]` console lines show what changed.
- Most signatures in `offsets/patterns.hpp` come from cspatterns.dev and are unverified
  (see R9).
