# Roadmap

Status: `[ ]` planned · `[~]` partly done · `[x]` done. Order within a section is priority.

Checked against branch `integrate` at `f63ab57` (2026-12-04), game build 2000951
(1.42.0.1). `main` is behind `integrate` (it ends at the auto-stop / binomial-floor work
at `c7c38f4`). "Tested" means an automated in-game scenario covers it (`tests/`,
see Testing); the measured numbers and thresholds live in `tests/README.md`.

Phases: **0** verify in game (done) · **1** infrastructure (done) · **2** rework of things
that exist · **3** features · **4** UI/UX · **5** optimisation and robustness · **6** LuaJIT.

---

## Now

### In progress (fix builder on `integrate`)
- [ ] **Anti-aim movement fix is wrong at some yaw offsets.** `aa_sweep.txt` (every 7.5 deg
  x Backward / Jitter / Spin) finds up to 32 deg direction error and 45 % speed lost at some
  offsets. The `antiaim` scenario only covers four cases and passes.
- [ ] **3 tests regressed after the `truth` merge** (`eb745ae`): `rage_move`,
  `rage_settings`, `rage_jump` (`model_stand`).
- [ ] **Misses after a bot mimics jitter / spin anti-aim** (`truth.txt` `aa_2` / `aa_3`,
  `bot_mimic`): the effect carries over into the following cases.

### Blocked / waiting on a decision
- [ ] **Server truth per shot** (`truth on`, `engine/ServerLog.hpp`): the per-shot server
  lines need developer-only cvars that retail CS2 does not have. Needs a cvar unhide: your call.
  Until then `truth.txt` cannot run its `expect_agree` checks.
- [ ] **Auto-strafer** (directional + subtick omnidirectional): paused. The builder was
  stopped by a safety check before making changes; not retried. Scout notes: per-step
  subtick yaw gives ~3x air gain; needs a step allocator for more than 2 steps.
- [ ] **AK spray seed prediction** agrees with the server only ~50 % (the SSG agrees 12/12).

### Ideas queued (from GitHub + HvH source reviews)
1. Server shoot-position history (keep subtick steps at most ~11 per tick).
2. Landing inside the shot tick (2-tick fall trace).
3. Spread-seed oracle hooks (GetSpreadSeed / CalculateSpread) for the tests.
4. Stale fields in reused spare subtick steps (`UserCmd`).
5. Spread-aware multipoint scale.
6. Backtrack through the input history (write the test first).
7. Cheap hit chance before autowall.
8. Auto-revolver.

---

## Where the code is today

| Area | Files | State |
|---|---|---|
| Hooks: Present / ResizeBuffers / WndProc / SDL mouse / raw input | `hooks/Hooks.hpp` | Working |
| CreateMove (per tick, game thread) | `hooks/CreateMove.hpp` | Bhop, aimbot, ragebot, anti-aim, visibility, shot log, tests |
| Per-tick context + usercmd helper | `engine/TickContext.hpp`, `engine/UserCmd.hpp` | Every command edit goes through it; one CRC refresh per call (O3). Tested |
| OverrideView, third person with collision + zoom animation | `features/ThirdPerson.hpp` | Working; zoom tested (`vis.txt`) |
| Offsets by signature / schema field offsets | `offsets/Runtime.hpp`, `interfaces/Schema.hpp` | 5/5, 30/30 at load |
| Engine trace + line of sight | `engine/Trace.hpp`, `engine/Visibility.hpp` | Visibility by hit entity, per body part (R5) |
| Autowall + minimum damage | `engine/Autowall.hpp` | The game's own penetration; damage within 1 HP of the server. Tested |
| Spread seed | `engine/Seed.hpp` | Server draws with seed + 1; SSG 12/12 predicted hits |
| Server log listener | `engine/ServerLog.hpp` | Built; blocked on retail cvars (above) |
| Entity cache (players) | `features/EntityCache.hpp` | One walk per frame |
| Config profiles (JSON) | `config/ConfigIO.hpp` | Every field settable from the tests (`cfg.` / `pin.` / `set`) |
| ESP, glow, bones + hitboxes | `features/ESP.hpp`, `Glow.hpp`, `Skeleton.hpp` | Bones and hitbox capsules by name (R2); glow from the render thread (R4) |
| Legit aimbot + FOV circle | `features/Aimbot.hpp`, `features/Visuals.hpp` | Per tick, normal or silent (R1). **No scenario** |
| Ragebot | `features/Ragebot.hpp` | See Ragebot below. Tested |
| Aim punch | `features/AimPunch.hpp` | The game's own GetAimPunch, checked against the schema |
| Shot log (hit / miss + reason) | `features/ShotLog.hpp` | Server hit counter per shot |
| Hitmarkers + damage numbers, penetration crosshair | `features/HitFx.hpp`, `features/PenCrosshair.hpp` | Tested (`vis.txt`) |
| Bhop | `features/Movement.hpp` | Per tick, landing-tick press (R3). Tested |
| Anti-aim (pitch / yaw / jitter / spin) | `features/AntiAim.hpp` | Tested; movement bug at some offsets (in progress) |
| Clan tag | `features/ClanTag.hpp` | Preview only: no way to send it yet |
| Input layer | `input/Input.hpp` | Keys from WndProc / raw input (R6) |
| Menu (6 tabs, stock ImGui) | `menu/Menu.hpp` | World and Lua tabs are placeholders |
| Debug console, self-test, profiler | `debug/` | Working |
| In-game tests | `tests/` | `python tests/run.py <scenario>`; see Testing |

---

## Phase 0 + 1: Verify and infrastructure (done)

- [x] Self-test in the console (`debug/SelfTest.hpp`, auto once per match + HOME): entity
  iteration, bones, glow, names, offsets / schema / trace, visibility, all confirmed in game.
- [x] Anti-aim on `-insecure`: camera restore and stale-command fixes, checked at 30 and ~300 fps.
- [x] CreateMove hook with `CUserCmd` / `CSubtickMoveStep` access (layout `static_assert`ed),
  signature scan for the client globals, schema walker, JSON profiles, shared engine trace,
  entity cache, debug console, SDL3 mouse release.

## Phase 2: Rework

- [x] **R1. Aimbot through the usercmd.** Normal and silent; smoothing scaled by real time
  (CreateMove fires fps + 64 times a second).
- [x] **R2. Bones and hitboxes by name** from the model (18/18 names; 19 hitbox capsules,
  set "cstrike"), checked at load with a fallback to fixed indices.
- [x] **R3. Bhop through the usercmd buttons**, pressing on the predicted landing tick:
  above 245 u/s, 11 of 11 mid-tick landings jumped with no grounded tick and kept 99.6 % of
  their speed.
- [ ] **R4. Glow from the game thread, or replaced by chams.** It is written from the
  render thread today (98 % of values stick).
- [x] **R5. Visibility with the hit entity** (trace + 0x08, derived from the game's code at
  load). 1 trace for a visible head, up to 7 for a hidden player; avg 20-25 us per call with
  10 enemies.
- [~] **R6. One input layer.** Done for every key; still open: bindings as data (hold /
  toggle / always) stored in profiles, for the keybind widget.
- [x] **R7. Clean unload** with in-flight counters and one copy per process. Limit: INSERT
  in the first ~1 s after injection is not seen.
- [ ] **R8. Entity cache v2: non-player entities** via `OnAddEntity` / `OnRemoveEntity`
  (weapons, grenades, bomb, chickens). Unblocks the World tab.
- [~] **R9. Signature and dead-code cleanup.** 155 cspatterns.dev signatures each match once,
  but only the resolvers in `offsets/Runtime.hpp` are verified. Still there: the dead files
  `memory/PatternScan.hpp` and `sdk.hpp` (delete them yourself; deleting is blocked for Claude).
- [ ] **R10. Menu on your ImGui widget SDK** (your call). Decide before Phase 4.

---

## Phase 3: Features

`research` = not yet known whether CS2 (subtick, server checks) allows it; do a short spike first.

### Ragebot (Rage tab)
- [x] Core: hitscan + multipoint, target selection (FOV / distance / health / cycle),
  autofire, auto-scope (waits until the gun can fire). Resumable scan, at most 6 traces per tick.
- [x] Recoil compensation through the game's aim punch (`nospread`: every gun 98-100 % on the head).
- [x] Hit chance: 128 spread samples against the hitbox capsules, within ~10 points of the
  measured hit rate.
- [x] Exact seed hit chance (`rage_seedhc`): the press tick's own bullet, seed + 1 (SSG 12/12).
- [x] Auto-stop Off / Quick / Full, also with hit chance 0, plus the bolt sniper's early
  stop (starts 5 ticks before the bolt is ready). AK under the accuracy line in 5 ticks
  (friction alone 13); Quick 10/10 hits while strafing.
- [x] Autowall + minimum damage: prediction within 1 HP; thin wall passes, thick wall holds.
  No override key yet.
- [x] Shot-tick accuracy prediction + jump shots: SSG fires in the apex window, air stop,
  no takeoff / landing shots; speed prediction error ~0.02 u/s.
- [x] Slow walk; best-hit-chance fallback point (BetterPoint); teleport guard.
- [ ] Fix: anti-aim / jitter-mimic items under "Now".
- [ ] Minimum damage override key [R6]
- [ ] Body-aim conditions (lethal, in air, after N misses) and safe point
- [ ] Knifebot and zeusbot
- [ ] Auto peek (peek, shoot, return)
- [ ] Resolver: the truth scout found no desync body in CS2, so no yaw resolver is needed
  as such; revisit after the mimic misses are understood.
- [ ] Double tap / hide shots [research: likely not possible with subtick]

### Legitbot (Legit tab)
- [x] Aimbot: FOV, smoothing, team check, grenade hold-fire, visible-only, silent, FOV circle
- [ ] **A scenario for the legit aimbot** (none yet)
- [ ] Standalone RCS with X / Y strength (the aim-punch call exists, see `AimPunch.hpp`)
- [ ] Per-weapon-group settings; hitbox choice and priority
- [ ] Triggerbot (delay, burst, hit chance, only scoped)
- [ ] Target switch delay, first-shot delay, humanised smoothing curves
- [ ] Smoke check and flash check (`m_flFlashDuration`)
- [ ] Legit backtrack [research; see idea 6]

### Anti-aim (Rage tab)
- [x] Pitch down / up / zero; yaw backward / jitter / spin with offset; off while shooting,
  using, grenade, ladder, noclip; movement fix + CRC
- [ ] Manual yaw keys and freestanding [R6]
- [ ] Show the sent angles on the third-person model (`ThirdPerson::ApplyModelAngles` is a stub)
- [ ] Exact movement fix with `sv_quantize_movement_input 1` (shared with auto-strafe)
- [ ] Fake lag / desync [research]

### Movement
- [x] Bhop (R3)
- [ ] Auto-strafe: legit and directional (blocked, see "Now")
- [ ] Edge jump, long jump, mini jump; auto duck in air; quick stop on key release
- [ ] Movement recorder / playback; velocity graph and key-strokes overlay
- [ ] **M0. Movement prediction** N ticks ahead: run the game's own movement code on a copy
  (`RUNCOMMAND_PATTERN`) or our own simulation with hull traces; check subtick effects.
- [ ] Tricks on top of M0: jump bug, edge bug (assist + auto, indicator), pixel surf (detect,
  hold, finder overlay), head surf, ladder helpers, trick overlay. Each [research: does CS2
  still allow it].

### Visuals (Visuals tab)
- [x] Box ESP, health / armor bars, skeleton, names, visible-check colour
- [x] Third person with wall collision and zoom animation
- [x] Hitmarkers + floating damage numbers; penetration crosshair
- [ ] ESP flags: distance, ammo, helmet / defuser, scoped, flashed (fields are in the schema)
- [ ] Weapon name + icon (icon-font atlas)
- [ ] Chams via `DRAWAGGREGATESCENEOBJECT` + `CREATEMATERIAL` (replaces glow)
- [ ] Offscreen arrows; radar reveal; sound indicator circles
- [ ] Removals (flash, smoke, scope overlay, visual recoil, post-processing)
- [ ] FOV and viewmodel FOV / offset; bullet tracers and impacts
- Note: the Visuals tab may now be too tall for 1080p.

### World (World tab, placeholder)
- [ ] Dropped weapon / grenade / bomb ESP, planted C4 with timer [R8]
- [ ] Grenade trajectory for your own throw; enemy grenade warning [R8]
- [ ] Molotov / smoke radius and timer; hostage / chicken ESP [R8]
- [ ] World modulation (night mode, colours, prop transparency); skybox and fog

### Misc (Misc tab)
- [~] Clan tag: animations + preview done; sending needs the game's own send function.
- [ ] Spectator list (`m_pObserverServices` -> `m_hObserverTarget`)
- [ ] Keybind list overlay; save keybinds with profiles; autoload a profile on inject [R6]
- [ ] Bomb timer and damage indicator [R8]
- [ ] Hit sound and hit / damage log
- [ ] Auto-accept, rank reveal, auto pistol

### Skins (own tab, client-side only)
Fake items in the local inventory; the game's own loadout and rendering do the rest.
Nothing reaches the item coordinator or the Steam account.
- [ ] **S0. Research spike:** local inventory and its shared-object cache
  (`GETSOCACHE_PATTERN`), creating and equipping a `CEconItem`
  (`EQUIPITEMINLOADOUT_PATTERN`), `REGENERATEWEAPONSKINS_PATTERN`, item definitions from
  the game's item schema in memory.
- [ ] S1 item database and picker · S2 weapon skins (stickers, charms) · S3 knives (model
  swap, animations) · S4 gloves · S5 agents · S6 profile items · S7 local case opening (a
  simulation: no key, nothing sent; never announced as real) · S8 persistence
  (`%APPDATA%\MollySDK\inventory.json`, export / import).

### Exploits (mostly troll; community / `-insecure` servers)
- [ ] Block-bot (body / head block), follow-bot, head-stand bot (share the head-surf steering)
- [ ] Teabag / spin; kill-say and chat spam; radio spam (rate-limited)
- [ ] Moonwalk, door spam, name changer, airstuck [research each]
- Out of scope: server crashers, lag machines, anything aimed at other players' PCs.

---

## Phase 4: UI/UX

Decide R10 first.
- [x] Tabs: Rage / Legit / Visuals / World / Misc / Lua; config profile list
- [~] Colour pickers: most colours have one; alpha, presets and full coverage missing
- [ ] Skins tab; keybind widget (hold / toggle / always) [R6]
- [ ] Sidebar with icons; search box; watermark + FPS / ping overlay
- [ ] Open / close animation and hover transitions; DPI scaling

## Phase 5: Optimisation and robustness

**Budget:** under 0.3 ms per frame in Present (every visual on, 10 players); under 0.1 ms
per tick of our own work in CreateMove. Order by what the profiler shows.

- [x] O1 profiler (`debug/Profile.hpp`, `SDK_PROFILE 0` compiles it out)
- [~] O2 visibility: teammates skipped, 30 ms per player, 6 traces per call. Open: skip
  players outside the aimbot FOV.
- [x] O3 one per-tick context + usercmd helper (tick zone 8.6 -> 7.7 us)
- [x] O4 `client.dll` base cached · O5 bones in one read · O8 swap-chain size on resize
  only · O9 clan tag rebuilds only on change · O11 non-blocking log (queue, writer thread)
- [ ] O6 cull off-screen players before bone reads
- [ ] O7 ImGui draw volume (filled rects for borders, no AA lines for ESP)
- [ ] O10 glow writes only on change (and on the game thread, R4)
- [ ] O12 `Input::Down` still calls `GetAsyncKeyState` on every check: poll only in
  fallback mode or for mouse buttons
- [ ] Restore the game's render targets after ImGui (`OMGetRenderTargets`)
- [ ] Config across threads: publish profiles by pointer swap
- [ ] Release build: no debug console, profiler or debug strings
- [ ] Build: split the single translation unit (font into its own `.cpp`, hooks / engine
  into a few) before Lua bindings arrive

---

## Phase 6: LuaJIT scripting

Users write features in Lua without rebuilding the DLL. **Start after** R6 (bindings as
data), R10 (menu decision); R1, R3, O1 and O3 are done. The command API wraps
`UserCmd::Cmd` and `TickContext`.

- [ ] **L0. Build and embed:** LuaJIT 2.1 static in `libs/luajit` (commit in `VERSION`),
  GC64 on, own allocator with a per-state cap, startup line `OK [lua] ...`.
- [ ] **L1. Runtime core:** one VM behind one mutex (render + game thread callers);
  `lua_pcall` with traceback on every callback, a failing script is disabled with
  file:line; count-hook budget (decide what to do about JIT traces that ignore hooks);
  loader in `%APPDATA%\MollySDK\scripts` with a per-script environment, `require` limited to
  that folder, no `os.execute` / `io.popen` / `loadlib`; hot reload by mtime; `lua_close`
  after the R7 in-flight counters reach zero.
- [ ] **L2. API v1, render thread:** `client.log/warn/error` (and `print`) through the log
  queue; `entities.players()` / `local_player()` from the cache; `render.*` over
  `render/Draw.hpp`; FFI `vector` / `angle`; `globals.*`; `on_paint`, `on_unload`.
- [ ] **L3. API v1, game thread:** `on_createmove(cmd, ctx)` (CRC refreshed once after all
  scripts, as `UserCmd::Cmd::Finish`), `on_override_view`, `trace.line`,
  `engine.schema_offset`, game events once a listener exists.
- [ ] **L4. Menu and config:** Lua tab (list, load / reload, autoload, last error, memory and
  time per callback, open folder); `ui.*` widgets; script values in the profile
  (`scripts` object, `kVersion` 2); `input.*` through R6.
- [ ] **L5. Unsafe tier** (opt-in `--@unsafe` + confirmation): `memory.*`, `find_pattern`,
  raw `ffi`. Safe scripts get neither.
- [ ] **L6. Tooling:** `docs/lua/api.md`, LuaLS annotations, example scripts, a desktop host
  with a fake game state for tests.
- [ ] **L7. Later:** move simple built-ins to Lua, `sdk.shared`, sharing (after L5 is tested).

---

## Testing

The loop is **edit -> `cmake --build build` -> `python tests/run.py <scenario>`**: run.py
injects the new build into a `-insecure` CS2 (and can stay injected), runs the scenario
through `%APPDATA%\MollySDK\tests\run.txt` and exits non-zero on any `[FAIL]`.
`tests/README.md` has every scenario, parameter, threshold and measurement.

- [x] Runner: C++ scenarios (`tests/Scenarios.hpp`) and text scripts (`tests/scripts/*.txt`,
  no rebuild or reinject), `cfg.` / `pin.` overrides, `run.py set` / `get`, movement
  conditions (move, crouch, walk, bhop, jump, strafe, circle), test overlay (F8 hides it).
- [x] Binomial hit-rate floors (false-fail chance ~0.1 % per run) plus a miss-reason check.
- [x] Shot log miss reasons; "moved" judged at the press (`72032c0`).
- [x] Covered: `smoke`, `rage`, `rage_settings`, `rage_move`, `rage_moving`, `stop_phys`,
  `bhop`, `antiaim`; scripts `aw_static`, `aw_fire`, `rage_jump`, `rage_runshoot`,
  `rage_targets`, `vis`, `cond`, `hc_sweep`, `truth`, `aa_sweep`.
- [ ] Scenarios for the legit aimbot and for bhop with strafing (speed kept at mid-tick landings).
- [ ] Game-event listener (`player_hurt`, `bullet_impact`) for exact impacts; also needed
  by Lua events and the sound indicator.
- `host_timescale 2` breaks the hit rate (client and server disagree); the tests run at 1.

## Notes

- Test offline or with `-insecure`. Ragebot, anti-aim, the skin changer and anything that
  writes game state are the most detectable.
- Offsets come from signatures and the schema at injection; the cs2-dumper values in
  `offsets/offsets.hpp` and `features/EntityList.hpp` are fallbacks. After a game update
  the `[offsets]` / `[schema]` console lines show what changed.

## Findings worth keeping

Short versions; the full notes are in this file's git history (before this cleanup) and
in the commit messages.

- **Bones** (R2): bone array at `node+0x1C0`, 32-byte entries; model at `node+0x1E0`, names
  `+0x168`, parents `+0x180`; head_0 = 7, spine_3 = 5 (the old `CHEST` 23 was the weapon pivot).
- **Bhop timing** (R3): after landing at L, a jump is allowed at L + 1 tick, or at L with
  speed kept when the press is within ±0.25 tick and the landing is fast enough. Standing
  jumps show 2 grounded ticks on boundary landings by design.
- **Anti-aim camera** (Phase 0): the game copies the command's angles into the camera each
  tick, and the first call of a tick starts from the last command's fake angles;
  `AntiAim::RestoreView` / `FixStaleCmd` handle both.
- **Trace** (R5): hit entity at trace + 0x08, fraction at + 0xAC.
- **Spread** (hit chance): `GetSpread` vtable + 0xBD0, `GetInaccuracy` + 0xCF8; inaccuracy
  clamped to 1; the server seeds the spread with seed + 1. `weapon_recoil_scale` is gone;
  the aim punch already includes it.
- **Accuracy line**: moving inaccuracy starts at 0.34 x the weapon's max speed.
