# Roadmap

Status: `[ ]` planned · `[~]` partly done · `[x]` done. Order within a section is priority.

Checked against `integrate` at `03bea96` (2026-12-07), game build 2000951 (1.42.0.1);
`main` is 80+ commits behind. "Tested" = an in-game scenario covers it (see Testing).

Phases: **0** verify in game · **1** infrastructure · **2** rework · **3** features ·
**4** UI/UX · **5** optimisation and robustness · **6** LuaJIT.

## Priority order (work top to bottom)
Each batch: build -> independent full test run -> pass -> `main`. New findings go to the
bottom of this list, not into the running batch.

### 1. Ship what is built
1. [~] **Batch 1** (today's fixes) to `main`: all goals pass; blocked only by bots not
   walking/joining in this CS2 session. Restart CS2, rerun the 6 bot tests, promote.
2. [~] **Batch 2: `hvhfix`** (branch `b2-hvhfix`): online anti-aim camera (sent pitch pulled
   the view down), classic strafer when the server turns subtick view angles off. Local tests,
   then **your online check** (checklist in the B2 notes).
3. [~] **Ragebot vs backwards / pitch-down AA** (branch `b5-rage-aa`): head points and hit
   chance only count the aimed hit group. Written, unmeasured: baseline vs fix with
   `rage_aa_target.txt`.
4. [ ] **Test cleanup** (branch `t48-dead-tests`): junk scripts removed, loose limits tightened.

### 2. HvH essentials
5. [ ] **Online logging**: per-shot log (aimed hitbox, group hit first, damage, enemy pitch /
   yaw / speed) + camera and strafer lines, so online problems are measured, not guessed.
6. [ ] **Online visibility**: every trace stopped on the world on an HvH map (hvhfix probe).
7. [ ] **Ragebot records + backtrack** (moving targets are weakest, AK 50-75 %): server shoot
   position + input-history backtrack; write the test first.
8. [ ] **Resolver** (none exists): start from the online per-shot logs.
9. [ ] **Test environment pinned**: every setup sets game mode, bot and physics cvars;
   lifecycle restores them; direct check that anti-aim is off in water.
10. [ ] **Edge cases** (from the edge-state research): ragebot + bhop pause with chat /
    console / buy menu open; legit aimbot off for knife / C4 and spawn-protected players;
    water / ladder / noclip movement; glow after a team switch; ESP while spectating;
    ragebot while defusing. Each with a test.

### 3. Rework (unblocks features)
11. [ ] **R6** keybinds as data (hold / toggle / always) in profiles: manual AA keys,
    min-damage override, Lua.
12. [ ] **R10** menu on your ImGui widget SDK: **your decision** before Phase 4.
13. [ ] **R8** entity cache for weapons, grenades, bomb: unblocks World + bomb timer.
14. [ ] **R4** glow off the render thread · **R9** verify all signatures.
15. [ ] Split `tests/Script.hpp` (compiler nesting limit hit twice) and the single
    translation unit (Phase 5).

### 4. Smaller open items
- [ ] **Spin anti-aim lowers takeoff speed** (`stability_spin.txt` fails).
- [ ] **Chams untuned** (colours, strength); materials leak a little per reinject.
- [ ] **Split bhop and auto-strafe into two toggles** (not confirmed by you).
- [ ] Flakes: `ssg_jump` pspeed after re-centre; `rage_pick` `fov_side` 1 tick short.
- [ ] Auto-revolver: postpone fields unverified, so the revolver is skipped.
- [ ] Harness idea: `host_timescale` speed-up only for counting tests.

### Blocked / waiting on a decision
- [ ] **Server truth per shot** (`engine/ServerLog.hpp`): needs dev-only cvars retail CS2
  lacks; a cvar unhide is your call. Until then `truth.txt` can't run `expect_agree`.
- [ ] **AK spray seed prediction** agrees with the server only ~50 % (SSG 12/12).
- [ ] **Dead files to delete yourself** (blocked for Claude): `sdk.hpp`,
  `memory/PatternScan.hpp`, `offsets/declarations.hpp`, `offsets/patterns.json`.

### Done 2026-12-07
- Tests: overlay warm-up; real checks in `cmd` / `probe`; every run starts from defaults;
  failure reasons on every FAIL; skips are ENV not PASS; safety (local `-insecure` only,
  cleanup after runs); 15 new scenarios (ragebot, anti-aim, movement, visuals, robustness).
- Ragebot: `rage_move` start positions; head-only recoil timing; sniper aim points kept off
  the stomach; USP-S wall measured (really 0 damage).
- Anti-aim: jitter 180 and spin walk straight; off in water.
- Movement: subtick strafer keeps speed on landing; standing bhop after a map load.
- UserCmd: held keys borrow a buttonless step; new steps allocated via the game's protobuf.

### Ideas queued
1. Spread-seed oracle hooks (GetSpreadSeed / CalculateSpread) for the tests.
2. Auto-revolver.

## Phase 0 + 1 (done)
Self-test, CreateMove with subtick steps, signature scan, schema walker, profiles, trace, cache.

## Phase 2: Rework
Done: R1 aimbot via usercmd, R2 bones/hitboxes by name, R3 bhop on landing tick, R5 visibility,
R7 clean unload (INSERT in the first ~1 s is still missed).
- [~] **R4** Glow still written from the render thread; chams exist as the alternative.
- [~] **R6** One input layer done; open: bindings as data (hold / toggle / always) in profiles.
- [ ] **R8** Entity cache v2: non-player entities (weapons, grenades, bomb). Unblocks World.
- [~] **R9** Only the `offsets/Runtime.hpp` signatures are verified; four dead files left.
- [ ] **R10** Menu on your ImGui widget SDK (your call). Decide before Phase 4.

## Phase 3: Features
`research` = not yet known whether CS2 allows it; do a short spike first.

**Ragebot.** Done: hitscan, multipoint, target modes, autofire, auto-scope, hit chance, exact
seed, auto-stop, autowall + min damage, jump shots, slow walk, BetterPoint, teleport guard.
- [ ] Moving targets (see Now) · auto-revolver · min damage override key [R6]
- [ ] Body-aim conditions and safe point · knifebot / zeusbot · auto peek
- [ ] Resolver: no desync body found in CS2; revisit after the mimic misses are understood.
- [ ] Double tap / hide shots [research: likely not possible with subtick]

**Legitbot.** Done: FOV, smoothing, team / visible checks, silent, FOV circle.
- [ ] **A scenario for the legit aimbot** · standalone RCS (X / Y strength)
- [ ] Per-weapon-group settings, hitbox priority · triggerbot (delay, burst, hit chance)
- [ ] Switch / first-shot delay, humanised curves · smoke and flash check
- [ ] Legit backtrack [research; idea 3]

**Anti-aim.** Done: pitch / yaw / jitter / spin, off while shooting etc., movement fix + CRC.
- [ ] Manual yaw keys and freestanding [R6] · sent angles on the third-person model
- [ ] Exact movement fix with `sv_quantize_movement_input 1` · fake lag / desync [research]

**Movement.** Done: bhop, auto-strafe (directional + subtick), strafer rework, velocity graph.
- [ ] Spin takeoff speed (see Now); bhop / strafe as separate toggles
- [ ] Edge / long / mini jump; auto duck in air; quick stop · recorder; key-strokes overlay
- [ ] **M0** Movement prediction N ticks ahead (game's own code or own hull-trace sim)
- [ ] On top of M0: jump bug, edge bug, pixel surf, head surf, ladder helpers [research each]

**Visuals.** Done: box ESP, bars, skeleton, names, third person, hitmarkers, damage numbers,
penetration crosshair, chams (9 styles + overlay).
- [ ] ESP flags (distance, ammo, helmet, scoped, flashed) · weapon name + icon
- [ ] Chams: tune by eye, fix the reinject leak, Energy texture on every map
- [ ] Offscreen arrows, radar reveal, sound circles · removals · FOV / viewmodel, tracers

**World** (placeholder tab). All need R8 except modulation.
- [ ] Dropped weapon / grenade / bomb ESP, C4 timer · grenade trajectory and warning
- [ ] Molotov / smoke radius and timer; hostage / chicken ESP · world modulation, sky, fog

**Misc.**
- [~] Clan tag: animations + preview; sending needs the game's own send function.
- [ ] Spectator list · keybind list; keybinds in profiles; autoload profile [R6]
- [ ] Bomb timer + damage [R8] · hit sound, damage log · auto-accept, rank reveal, auto pistol

**Skins** (client-side only; nothing reaches the item coordinator or Steam).
- [ ] **S0** Research spike: local inventory SO cache, create / equip `CEconItem`, item schema.
- [ ] S1 picker · S2 weapon skins · S3 knives · S4 gloves · S5 agents · S6 profile items
  · S7 local case opening (simulation, never shown as real) · S8 persistence.

**Exploits** (community / `-insecure` servers). Out of scope: crashers, lag machines.
- [ ] Block-bot, follow-bot, head-stand bot · teabag / spin, chat / radio spam
- [ ] Moonwalk, door spam, name changer, airstuck [research each]

## Phase 4: UI/UX (decide R10 first)
Done: six tabs, two columns, profile list.
- [~] Colour pickers: alpha, presets and full coverage missing
- [ ] Skins tab; keybind widget [R6] · sidebar with icons, search, watermark / FPS overlay
- [ ] Open / close animation, hover transitions, DPI scaling

## Phase 5: Optimisation and robustness
Budget: < 0.3 ms per frame in Present, < 0.1 ms per tick in CreateMove.
Done: O1 profiler, O3 tick context, O4, O5, O8, O9, O11 non-blocking log.
- [~] O2 visibility: open: skip players outside the aimbot FOV
- [ ] O6 cull off-screen players · O7 ImGui draw volume · O10 glow writes only on change
- [ ] O12 `Input::Down` polls `GetAsyncKeyState` every check
- [ ] Restore render targets after ImGui · config across threads by pointer swap
- [ ] Release build without debug console / profiler · split the single translation unit

## Phase 6: LuaJIT scripting
Start after R6 (bindings as data) and R10. Plan details are in git history.
- [ ] **L0** Build and embed LuaJIT 2.1 static (GC64, capped allocator)
- [ ] **L1** Runtime core: one VM + mutex, pcall + traceback, budget, sandboxed loader, reload
- [ ] **L2** API v1, render thread (log, entities, render, vector / angle, `on_paint`)
- [ ] **L3** API v1, game thread (`on_createmove`, `on_override_view`, trace, schema)
- [ ] **L4** Menu and config: Lua tab, `ui.*`, script values in profiles, `input.*` via R6
- [ ] **L5** Unsafe tier (opt-in): `memory.*`, `find_pattern`, raw `ffi`
- [ ] **L6** Tooling: API docs, LuaLS annotations, examples, desktop test host
- [ ] **L7** Later: built-ins in Lua, `sdk.shared`, sharing

## Testing
Loop: edit -> `cmake --build build` -> `python tests/run.py <scenario>` (injects into a
`-insecure` CS2, exits non-zero on any `[FAIL]`). Every scenario, threshold and measurement
is in `tests/README.md`.
- [ ] A scenario for the legit aimbot.
- [ ] Game-event listener (`player_hurt`, `bullet_impact`); also for Lua and sound circles.
- Tests run at `host_timescale 1`: 2 breaks hit rates (client and server disagree).

## Notes
- Test offline or with `-insecure`; ragebot, anti-aim and skins are the most detectable.
- Offsets come from signatures and the schema at injection; `offsets/offsets.hpp` values are
  fallbacks. After a game update, the `[offsets]` / `[schema]` console lines show what changed.
- Bones are looked up by name, never by index (the old `CHEST` 23 was the weapon pivot).
- The server seeds spread with seed + 1; `weapon_recoil_scale` is gone (aim punch includes it).
- Anti-aim: the game copies command angles into the camera (`RestoreView` / `FixStaleCmd`).
- Low-level offsets and timing (trace, spread vtable, bhop window, 0.34 accuracy line) are
  documented in the code comments of `Trace.hpp`, `Ragebot.hpp`, `Movement.hpp`.
