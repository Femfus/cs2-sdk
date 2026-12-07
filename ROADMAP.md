# Roadmap

Status: `[ ]` planned · `[~]` partly done · `[x]` done. Order within a section is priority.

Checked against branch `integrate` at `27f12c3` (2026-12-07), game build 2000951
(1.42.0.1); `main` is behind (at `c7c38f4`, 73 commits). "Tested" means an automated in-game
scenario covers it (`tests/`, see Testing); measured numbers and thresholds live in
`tests/README.md`.

Phases: **0** verify in game (done) · **1** infrastructure (done) · **2** rework of things
that exist · **3** features · **4** UI/UX · **5** optimisation and robustness · **6** LuaJIT.

---

## Now

### Not done / needs a look
- [ ] **Held keys dead after a map reload** for ~40-50 s: the first press is dropped and the
  held key is never re-sent (T37; started, uncommitted, stopped by you).
- [ ] **Head-only (`box_head`) hits the body**: recoil compensation overcorrects, maybe because
  `AimPunch` uses the render-interpolated punch (T33; partial, uncommitted).
- [ ] **Spin anti-aim lowers takeoff speed**: `stability_spin.txt` fails (known, left open).
- [ ] **Moving targets are the weakest case** (AK 50-75 %). Needs the server shoot position
  (`ws+0xE8` history, not verified) and backtrack through the input history.
- [ ] **Chams look untuned** (colours, strength), and materials leak a little per reinject.
- [ ] **Split bhop and auto-strafe into two toggles** (asked via an agent; not confirmed by you).
- [ ] Flakes: "camera moved" (`rage` 0.4-7°, maybe the mouse; seen 16° in deagle800, also in
  `antiaim` spin45); `ssg_jump` pspeed after the arena re-centres.
- [ ] `rage` `dec_cap` / `camMove` checks depend on the environment: make them INFO?
- [ ] Overlay frame floor during map-load steps counts wall-clock time.
- [ ] Auto-revolver: the postpone fields are not verified, so the revolver is skipped for now.
- [ ] A scenario for the legit aimbot. World and Lua tabs not started.
- [ ] Harness idea: `host_timescale` speed-up only for counting tests (breaks hit rates).

### Blocked / waiting on a decision
- [ ] **Server truth per shot** (`truth on`, `engine/ServerLog.hpp`): needs developer-only cvars
  that retail CS2 does not have. Needs a cvar unhide: your call. Until then `truth.txt` cannot
  run its `expect_agree` checks.
- [ ] **AK spray seed prediction** agrees with the server only ~50 % (the SSG agrees 12/12).
- [ ] **Dead files to delete yourself** (deleting is blocked for Claude): `sdk.hpp`,
  `memory/PatternScan.hpp`, `offsets/declarations.hpp`, `offsets/patterns.json`.

### Done since the last roadmap (2026-12-07)
- [x] Tests: overlay warm-up, so instant runs no longer fail; `cmd` and `probe` have real
  checks (`3b51d3c`, merged).
- [x] Tests: every run starts from the default config; live settings are restored after (`6b1c588`).
- [x] Ragebot: `rage_move` start positions (left runs ended behind cover); the press is held
  when the stop keys don't fit the command (`6cb0fab`).
- [x] Anti-aim: keys mapped for the next tick's yaw, so jitter 180 walks at full speed (`28e3c7f`).
- [x] UserCmd: held keys borrow a buttonless step when there is no spare. Tests: spawn wait
  after a map load, key-step stats, bhop `trace=1` (`bb87853`).
- [x] UserCmd: subtick step objects allocated through the game's protobuf
  (`engine/StepAlloc.hpp`), fails closed; new `steps` scenario; `stop_phys` 5/5 (`27f12c3`).

### Ideas queued (from GitHub + HvH source reviews)
1. Server shoot-position history (keep subtick steps at most ~11 per tick).
2. Spread-seed oracle hooks (GetSpreadSeed / CalculateSpread) for the tests.
3. Backtrack through the input history (write the test first).
4. Auto-revolver.

---

## Where the code is today

| Area | Files | State |
|---|---|---|
| Hooks: Present / ResizeBuffers / WndProc / SDL mouse / raw input | `hooks/Hooks.hpp` | Working |
| CreateMove (per tick, game thread) | `hooks/CreateMove.hpp` | Bhop, aimbot, ragebot, anti-aim, visibility, shot log, tests |
| Per-tick context + usercmd helper | `engine/TickContext.hpp`, `engine/UserCmd.hpp`, `engine/StepAlloc.hpp` | Every command edit goes through it; one CRC refresh per call (O3); new step objects from the game's protobuf. Tested |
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
| Bhop + auto-strafe (directional / subtick) | `features/Movement.hpp` | Tested; stability checks all STABLE (spin open, see Now) |
| Velocity graph | `features/VelocityGraph.hpp` | Tested (`velgraph.txt`) |
| Chams (9 styles + overlay layer) | `features/Chams.hpp` | Tested; colour pass only; look not tuned |
| Game state (menu / loading / map) | `engine/GameState.hpp` | Used by the tests' map load |
| Anti-aim (pitch / yaw / jitter / spin) | `features/AntiAim.hpp` | Tested (`aa_sweep` 325/0); jitter 180 walks at full speed |
| Clan tag | `features/ClanTag.hpp` | Preview only: no way to send it yet |
| Input layer | `input/Input.hpp` | Keys from WndProc / raw input (R6) |
| Menu (6 tabs, two columns, stock ImGui) | `menu/Menu.hpp` | World and Lua tabs are placeholders |
| Debug console, self-test, profiler | `debug/` | Working |
| In-game tests | `tests/` | `python tests/run.py <scenario>`; see Testing |

---

## Phase 0 + 1: Verify and infrastructure (done)

- [x] Self-test (`debug/SelfTest.hpp`, HOME), anti-aim camera fixes, CreateMove with
  `CUserCmd` / subtick steps, signature scan, schema walker, JSON profiles, trace, entity cache.

## Phase 2: Rework

- [x] **R1** aimbot through the usercmd (normal / silent) · **R2** bones + hitboxes by name
  (18/18, 19 capsules) · **R3** bhop on the predicted landing tick (11/11, 99.6 % speed kept)
  · **R5** visibility with the hit entity (1-7 traces, 20-25 us a call).
- [~] **R4. Glow from the game thread, or replaced by chams.** Chams exist now; glow is still
  written from the render thread (98 % of values stick).
- [~] **R6. One input layer.** Done for every key; still open: bindings as data (hold /
  toggle / always) stored in profiles, for the keybind widget.
- [x] **R7. Clean unload** (in-flight counters, waits for the real view). INSERT in the
  first ~1 s is missed.
- [ ] **R8. Entity cache v2: non-player entities** via `OnAddEntity` / `OnRemoveEntity`
  (weapons, grenades, bomb, chickens). Unblocks the World tab.
- [~] **R9. Signature and dead-code cleanup.** 155 cspatterns.dev signatures each match once,
  but only the resolvers in `offsets/Runtime.hpp` are verified. Dead code removed (-94 lines);
  four dead files are left for you to delete (see Now).
- [ ] **R10. Menu on your ImGui widget SDK** (your call). Decide before Phase 4.

---

## Phase 3: Features

`research` = not yet known whether CS2 (subtick, server checks) allows it; do a short spike first.

### Ragebot (Rage tab)
- [x] Core: hitscan + multipoint, target modes, autofire, auto-scope; recoil via aim punch.
- [x] Hit chance: 128 spread samples (within ~10 points); exact seed mode (SSG 12/12).
- [x] Auto-stop Off / Quick / Full (also hit chance 0, bolt early stop): AK under the line in
  5 ticks.
- [x] Autowall + minimum damage: within 1 HP; thin wall passes, thick wall holds.
- [x] Jump shots: SSG in the apex window, air stop, speed prediction ~0.02 u/s off.
- [x] Slow walk; best-hit-chance fallback point (BetterPoint); teleport guard.
- [x] Speed and reliability: ~24-32 us per decision (per-tick capsule cache, visibility reused,
  autowall skips by damage bound / hit chance); presses not cancelled on the press tick; press
  at the ready ratio, held when the stop keys don't fit the command; 2D hit chance past 200 u;
  spread-aware multipoint; 2-tick landing check; shotgun pellets; target modes follow their rule.
- [ ] Moving targets (AK 50-75 %): server shoot position + input-history backtrack (see Now).
- [ ] Auto-revolver (postpone fields unverified; the revolver is skipped now).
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
- [ ] Legit backtrack [research; see idea 3]

### Anti-aim (Rage tab)
- [x] Pitch down / up / zero; yaw backward / jitter / spin with offset; off while shooting,
  using, grenade, ladder, noclip; movement fix + CRC (keys mapped for the next tick's yaw)
- [ ] Manual yaw keys and freestanding [R6]
- [ ] Show the sent angles on the third-person model (`ThirdPerson::ApplyModelAngles` is a stub)
- [ ] Exact movement fix with `sv_quantize_movement_input 1` (shared with auto-strafe)
- [ ] Fake lag / desync [research]

### Movement
- [x] Bhop (R3); auto-strafe directional + subtick; velocity graph
- [x] Strafer rework: landing cut, exact-turn directional (no zigzag), one plan per tick,
  `strafe_follow` (menu "Strafe direction"); yaw reference checked; stability tests all STABLE
- [ ] Spin anti-aim takeoff speed (see Now); bhop / strafe as separate toggles
- [ ] Edge jump, long jump, mini jump; auto duck in air; quick stop on key release
- [ ] Movement recorder / playback; key-strokes overlay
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
- [x] Chams: visible / through walls, 9 styles, overlay layer (without Flat), texture roles
  and fallbacks, bounded remakes, colour pass only, `+0x18` / `+0x50` verified
- [ ] Chams: tune by eye; fix the per-reinject material leak; Energy texture for every map
- [ ] Offscreen arrows; radar reveal; sound indicator circles
- [ ] Removals (flash, smoke, scope overlay, visual recoil, post-processing)
- [ ] FOV and viewmodel FOV / offset; bullet tracers and impacts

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
- [x] Tabs: Rage / Legit / Visuals / World / Misc / Lua; two columns; config profile list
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
  `rage_targets`, `rage_quick`, `vis`, `cond`, `hc_sweep`, `truth`, `aa_sweep`, `strafe`,
  `velgraph`, `arena`, `fixes`, `setpos`, `gamestate`, `chams`, `chams_mats`, `chams_overlay`,
  `chams_disc`, `rage_fast`, `stability`, `stability_spin`, `yawref`.
- [x] Game state + automatic map load (then wait for spawn), open arena with `ENV` results,
  safe abort on eject / stall, run lock, stall watchdog and map wait.
- [x] Every run starts from the default config; live settings restored after. Overlay warm-up
  before step 1. Movement stability checks (`[stab]`, STABLE / UNSTABLE).
- [x] `steps`: key steps added with the spare step objects hidden (new ones from `StepAlloc`).
- [x] Debug switches: `dbg.no_spares` hides the game's spare step objects; `dbg.no_alloc`
  never makes new ones (the shortage as it was before the allocator).
- [ ] A scenario for the legit aimbot.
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
