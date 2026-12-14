# In-game tests

Automated checks that run inside CS2 instead of testing by hand: the DLL sets up the
server with console commands, places a bot, sets the SDK config from code, fires, and
prints one machine-readable `[PASS]` / `[FAIL]` line per check. No menu clicks and no
screenshots are needed to judge a result.

Everything here is compiled only with `SDK_TESTS`, which defaults to `SDK_DEBUG_CONSOLE`
(`tests/Tests.hpp`). A release build carries none of it: configure with the CMake option
`SDK_RELEASE` (default OFF), which sets `SDK_DEBUG_CONSOLE=0` and `SDK_TESTS=0`:
`cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDK_RELEASE=ON` (a separate build
dir; `run.py` only ever injects `build/bin`). See "Safety" below for what guards a normal build.

## The standard loop

```
edit -> cmake --build build -> python tests/run.py <scenario> [key=value ...]
```

`tests/run.py`:

1. checks that CS2 runs with `-insecure` (it never launches CS2 and never injects into a
   game without it; exit code 2);
2. makes sure the current build is injected: an older build of ours is ejected through
   the trigger file (`abort`, then `eject`; it waits until the DLL writes
   `tests\unloaded.txt` as the very last step of its unload, after it released its
   one-copy-per-process mutex, so the new copy never meets the old one) and the new one injected with `build/bin/sdk_inject.exe` (a plain
   `LoadLibraryA` injector, `tests/inject.cpp`, built with the SDK; it fails when
   `LoadLibraryA` does not return within 10 s or the DLL is not in the game's module list
   afterwards). The DLL is copied to
   `%TEMP%\MollySDK\cs2_internal_<time>.dll` first, so the build output is never locked
   by the game. If a copy that does not answer is loaded (an old build: a `cs2_internal*.dll`
   in CS2's module list but no `loaded.txt`; when the module list can't be read: `log.txt`
   written < 3 s ago and no `unloaded.txt` of this CS2 after it), it stops and asks you to
   eject it with INSERT (exit code 3). An eject is done when the module is gone from CS2's
   module list (not a fixed wait), so `--eject` and a run right after it don't race;
3. writes the request to the trigger file (atomically: `run.tmp` renamed over `run.txt`,
   so the DLL never reads a half-written line), prints the run's `[test]` lines as they come
   and exits when the `DONE` line appears. Every 2 s it checks that CS2 still runs.

Exit codes: 0 = every check passed, 1 = a check failed, 2 = CS2 not running / not
`-insecure` / bad usage, 3 = can't inject / another copy loaded / nothing loaded,
4 = timeout (run.py then sends `abort` itself, so the game doesn't keep running the test and
refuse the next request; `--abort`: the SDK did not take the request), 5 = no check failed but
a case ended as `ENV` (an environment problem, see "Open arena"), 6 = CS2 exited (crashed)
during a run, 7 = a run made no checks at all (0 passed, 0 failed: nothing measured is never a
PASS), 8 = a run was aborted (F7, `--abort`, or the map it waited for never came),
9 = `build/bin/cs2_internal.dll` or `sdk_inject.exe` missing (build first), 10 = run.py itself
failed (a Python error; never reported as "a check failed").

Several runs in one call print one summary at the end (exit code: the worst run's, in the
order 6, 4, 8, 1, 7, 5, else 0; the summary has a `PASS` / `FAIL` / `ENV` label and the env
count per run; after a crash or a timeout the remaining runs are skipped):
`python tests/run.py smoke rage_quick scripts/cond.txt`.
`key=value` before the first name goes to every run, after a name to that run; a run's own
key wins over a global one (`run.py shots=10 scripts/a.txt scripts/b.txt shots=30`: a gets
10, b 30). The DLL also takes the last of equal keys (`Run::Param`, script variables,
`cfg.` / `pin.` settings applied in order).
The SDK stays injected afterwards, and it is re-injected only when
`build/bin/cs2_internal.dll` changed since the loaded copy (sha256 recorded at injection in
`%TEMP%\MollySDK\injected.txt`), so script and setting changes never reinject.

Options: `--timeout=S` (per run; default: the script's own `# timeout: S` header line, else
240), `--no-inject` (use what is loaded), `--reinject` (always), `--eject` (unload at the end;
alone: only unload), `--keep` (the default), `--abort` (stop the running test; exit 0 once the
SDK took the request). A long script declares its time in its header comments:
`# timeout: 900` (aa_sweep.txt, rage_aa_target.txt, ...). `python tests/run.py list` lists the C++
scenarios, the scripts and every setting with its type and default (no game needed).

The game must be in a map (offline with bots is fine). `spot nuke` (the `rage` scenarios, most
rage scripts) and any spot at its coordinates need de_nuke: on another map it loads de_nuke
before the `setpos` (once; then the run ends as ENV), never teleports there on another map
(those coordinates are outside it: the player fell through the void). CS2 does not need to be focused: while a test runs, the per-tick
features run unfocused and `engine_no_focus_sleep 0` keeps the frame rate up (every run
sends it when it starts and puts the game's default, 50, back at the end). Commands
that go through the game's input (`slot1`, `use`, `drop`) do nothing while unfocused, so
the scenarios avoid them: weapons are switched through the user command's
`weaponselect` and removed with `ent_fire <class> kill`. Keys are "held" the same way:
`Tests::Hold(buttons, move, forward, left)` writes them into every command before the
features run, as the game writes a held key (button bit, and a step + changed bit when
it goes down or up: `UserCmd::Cmd::SetHeld`).

## Safety (T44)

What keeps the harness from touching a real game or the player's own setup:

- **Local -insecure server only** (`Tests::Start`, `LocalServerBlocker`; every run: F6, `run.txt`,
  `run.py`). All four client-side signals are required, else the run ends at once with
  `[FAIL] <scenario>: refused: <why>` and `DONE <scenario> pass=0 fail=1 env=0 result=refused`:
  1. `GetCommandLineA()` contains `-insecure` (an insecure client can't join a VAC-secured server);
  2. `server.dll` is loaded in cs2.exe (a listen server runs its server in the client process);
  3. `C_CSGameRules::m_bIsValveDS` and `m_bIsQueuedMatchmaking` are both false (missing schema offsets
     count as "Valve": fail closed);
  4. the local controller is entity index 1 (the listen server's host always holds slot 0).

  Limit: an `-insecure` community server where you hold slot 0 while `server.dll` stayed loaded from
  an earlier local game passes 2-4; signal 1 alone already keeps every VAC server out. The net
  channel's loopback flag would be exact, but its slot isn't verified on this build. A map load
  request (`map=`) is refused the same way without `-insecure`.
- **F6** starts nothing until `run.txt` / `run.py` was used this session; `SDK_RELEASE=ON` builds
  have no harness at all.
- **`dbg.*` switches** (`set dbg.no_spares 1` ...) are refused outside a run (they edit every real
  command); `Start` resets them all (`DbgReset`), so none carries from one run to the next.
- **Config**: the whole-struct copies at Start / Finish and every `set` hold `ConfigIO::g_cfgLock`,
  which the menu also holds while it draws (no torn copy). While a run is active the menu's profile
  **Save / Load are disabled** with the note "Test run active: Save / Load are off until it ends",
  so the run's config never lands in a profile or `autoload.json`.
- **Harness cleanup** (`HarnessCleanup`, sent after the scenario's own cleanup, however a run ends):
  `engine_no_focus_sleep 50` when the run turned it off, and `net_fakelag 0; net_fakeloss 0` whenever
  the run sent either (`Run::Cmd` notices them). The harness owns these lines, so a scenario's
  `r.cleanup = {...}` can no longer drop them (T44 A1: 15 scenarios did). Off the game thread they
  are queued through `Console::Queue`. `Finish` also clears the legit test key
  (`Aimbot::g_testKeyUntil = 0`), releases a diag probe still pressed, and `Start` / a map change
  clear the StepAlloc "ours" set.
- **Pinned environment** (T52, `tests/Tests.hpp` `kPinned` / `ApplyPinned`): every run (`Start`, F6,
  run.txt, run.py, the lifecycle loop) first sends the same server state, then its scenario's own setup
  goes on top (a scenario overrides what it needs: `bot_stop 0` to walk a bot, damage scales, ...). Results no longer
  depend on what an earlier run, the lifecycle loop or a main-menu game left behind (2026-12-07: bots
  stopped walking / joining for the rest of a session after main-menu map loads). `pin=0` in a request
  skips it. Names and defaults are CS2's own convar list (s2docs); "suite" marks a value that is not the
  game's default but what the suite was written for:

  | Pinned | Value |
  |---|---|
  | `game_type` / `game_mode` | `0` / `1`: classic competitive (the convars' defaults). They apply at the next map load, so every `map` the SDK sends (main-menu load `SendMap`, the script verb `map`, the rage spot's `de_nuke`, `move_env` and its way back) is `game_type 0; game_mode 1; map <name>` (`MapCmd`) |
  | `sv_cheats`, `host_timescale` | `1`, `1` |
  | movement | `sv_gravity 800`, `sv_jump_impulse 301.99338`, `sv_accelerate 5.5`, `sv_airaccelerate 12`, `sv_air_max_wishspeed 30`, `sv_friction 5.2`, `sv_stopspeed 80`, `sv_maxspeed 320`, `sv_maxvelocity 3500`, `sv_wateraccelerate 10`, `sv_waterfriction 1`, `sv_staminamax 80`, `sv_autobunnyhopping 0`, `sv_enablebunnyhopping 0` (defaults) |
  | armor | `mp_free_armor 0` (default; an armored bot takes less per hit) |
  | spawn immunity | `mp_respawn_immunitytime -1` (suite: negative = off; 0 is not off) |
  | ammo, freeze time | `sv_infinite_ammo 1`, `mp_freezetime 0` (suite: every setup sets them) |
  | rules | `mp_teammates_are_enemies 0`, `weapon_accuracy_nospread 0`, `mp_damage_scale_{ct,t}_{head,body} 1` (defaults) |
  | bots, still and harmless | `bot_stop 1`, `bot_dont_shoot 1` (suite). `bot_quota` is not pinned, so bots an earlier run left can be on the map; with the defaults (0 / 0) they walked up and shot the player, and the damage slowed them (2026-12-08: `rage_pick stop_phys antiaim` failed `stop_phys` 145 of 215 u/s, `antiaim` jitter180 walked 61 vs 115, the player died). No scenario needs a bot to shoot it; the ones that need a walking bot set it themselves (`rage_moving`, the script verb `botmove on` in `cond.txt` / `rage_targets.txt` / `truth.txt`, `env` `bot_move`: `bot_ignore_players 1; bot_stop 0`; the mimic target: `bot_stop 0; bot_mimic 1`). Kicking leftover bots in the pin instead was not chosen: it would change `bot_quota` and make every bot scenario wait for a bot to join again |
  | bots, defaults | `bot_freeze 0`, `bot_zombie 0`, `bot_ignore_players 0`, `bot_ignore_enemies 0`, `bot_crouch 0`, `bot_strafe 0`, `bot_walk 0`, `bot_flipout 0`, `bot_mimic 0`, `bot_mimic_yaw_offset 180`, `bot_join_after_player 1`, `bot_join_team any`, `bot_quota_mode normal` (defaults; a competitive map load leaves `bot_quota_mode competitive`, where one `bot_add_ct` gave 2 enemy bots, 2026-12-08 T64; every bot setup that kicks sends it again too), and the command `bot_all_weapons` (undoes `bot_knives_only`). `bot_quota` is left alone: scenarios kick / add their own bots |

  Not pinned: warmup (`mp_warmup_pausetimer` / `mp_warmup_start` would restart a round mid-run; the
  setups that need endless warmup set it), `mp_respawn_on_death_*`, team balance. The `env` scenario
  reads the pin back (below).
- **Server cvars left on purpose** (T44 C4): `PushRageSetup` (the rage scenarios and the script
  `setup` verb) sets `sv_cheats 1`, endless warmup (`mp_warmup_pausetimer 1`), `sv_infinite_ammo`,
  `bot_stop`, `bot_dont_shoot`, `mp_respawn_on_death_*`, spawn immunity off. The damage scales and
  ShotLog go back at the end; the rest is intended session state of the local test server: they are
  server cvars of your own listen server, they don't carry to any other server you join, a map load
  (or the next run's setup) sets them again, and runs back to back skip a 10-20 s setup each time.
- **ENV, not PASS**: a check that could not be made (no hidden spot, the bot never dormant, a frame
  cap, a map that is missing, no lag effect on loopback) counts as `[ENV] ...` with `env` + 1, never as
  a silent pass. A script metric with nothing measured behind it fails as `metric unavailable (0 samples)`
  (every average, maximum, rate and fraction with a sample count: see "Metrics"), whatever the operator.

Verification of these (in game, T44):

```
python tests/run.py diag                                   # 3 probes a case, deploy_tick, bitonly -> fired, gate -> attack_gate
python tests/run.py rage_pick rage_safe aa_server          # raw-trace hidden checks, scan counts, lag ENV / +2
python tests/run.py scripts/rage_aa_lag.txt scripts/aw_acc.txt scripts/cond.txt
python tests/run.py bhop_long move_env esp_align vis_cost perf legit life_probe
python tests/run.py env                                    # T52: the pinned environment read back (tick rate, gravity, bots join / walk)
python tests/run.py --reinject scripts/chams_leak.txt      # load: fresh injection; cap: exactly 64
python tests/run.py scripts/chams_leak.txt                 # again WITHOUT reinject: load must FAIL (not fresh)
python tests/lifecycle.py loops=2
```

Safety by hand: start a run in a game without `-insecure` (refused), press F6 before any `run.py`
(ignored), `set dbg.no_spares 1` with no run (refused), open the menu's Config tab during a run (Save /
Load greyed), eject from the main menu during an `aa_server` run (`net_fakelag 0` reaches the game).

## Triggers and output

| Trigger | What it does |
|---|---|
| **F6** (in game) | run `rage`, but only once `run.txt` / `run.py` was used this session (T44 #17: a stray F6 in a normal game starts nothing; it logs `F6 ignored`) |
| **F7** (in game) | abort the running test |
| **F8** (in game) | hide / show the test overlay (below) |
| `%APPDATA%\MollySDK\tests\run.txt` | one line: `<scenario> [key=value ...]`, `abort`, `eject`, `set <field> <value>` or `get [field]`. Polled every 250 ms, deleted when read |

- Every line goes to the debug console and `%APPDATA%\MollySDK\log.txt` with a `[test]` tag.
- Each run writes `%APPDATA%\MollySDK\tests\results\<scenario>-<yyyymmdd-hhmmss>.txt`.
- The last line of a run is always `DONE <scenario> pass=N fail=M env=K result=<file>` (`env`:
  cases given up for environment reasons, or 1 when the run itself had to stop for one; see
  "Open arena". Never counted as passed).
- `%APPDATA%\MollySDK\tests\loaded.txt` exists while a build with tests is injected
  (pid + build time); it is deleted when the unload starts. `tests\unloaded.txt`
  (`pid=`, `result=ok`, or `stuck` when the unload gave up and the copy stays loaded) is
  written as the unload's last step.
- Unloading (INSERT or `eject`) during a run aborts it the normal way: the game thread
  sends the cleanup lines, the player's config comes back and the `DONE` line is written
  (`ABORTED ...: SDK ejected`). If the game does not tick for 3 s (main menu) the run is
  ended off the game thread and its cleanup lines are queued through the window thread
  (`Console::Queue`, the path the map load uses); the unload always queues
  `net_fakelag 0; net_fakeloss 0` too, then waits up to 2 s for the queue to drain and logs only what
  is still unsent (`[test] not sent ...`) (T44 A2).
- A run whose game ticks stop (main menu, a failed map load) is aborted after 30 s, or
  after the current step's own timeout + 5 s if that is longer (`map` / `spot` allow 90 s
  for a map load). Its cleanup lines are queued at once through the window thread
  (`Console::Queue`, as above).
- A run starts only once the player can move (`Tests::StartBlocker`; `cmd` never waits):
  - right after a map load (the request waited for it, or the map is < 60 s old): until the
    local player is alive, `jointeam 2 1` every 3 s while unassigned / spectating (up to 20 s
    in the map);
  - any run: until the round's freeze time is over (`C_CSGameRules::m_bFreezePeriod` through
    the `cs_gamerules` entity; up to 90 s; `freezewait=0` in the request skips it). The server
    moves nobody while it lasts, and after `map de_nuke` it is ~25-40 s here: runs started in
    it walked 0.0 units (`antiaim`, `stop_phys` "did not reach full speed: 0.0"). Measured: a
    key held into the freeze moves the player at full speed the moment it ends, without a new
    press, so nothing is dropped; the keys just do nothing until then.

  A waiting request prints `"<request>" waits for ... (N s)` every 5 s and
  `"<request>" starts after waiting N s`. After a limit it starts anyway and the scenario says
  what is missing (`antiaim` / `stop_phys` print `freeze time ON` when they did not move).
- Every run starts from the SDK defaults (`Config{}`), not from the player's settings: the
  whole config is saved at the start, reset to the defaults, then the scenario (`TestConfig`,
  its steps, a script's `set`) and the request's `cfg.` / `pin.` keys go on top. The saved
  config is put back whole when the run ends, however it ends (pass, fail, abort, timeout,
  no game ticks, eject), in memory only: `autoload.json` on disk is never touched. Nothing
  is read from the player's config during a run; a new config field is covered without
  any change here.

### Online log (`[olog]` lines in `log.txt`, `features/OnlineLog.hpp`)

For real (remote) HvH servers, where the tests can't run: with **Misc > Debug > Online log** on
(config key `online_log`, default on, saved in profiles) `%APPDATA%\MollySDK\log.txt` gets, at
a few reads per tick (game thread, through the non-blocking log):

| Line | When | Example |
|---|---|---|
| header | every map entry | `[olog] header: map de_mirage \| server remote \| -insecure yes \| sv_subtick_movement_view_angles 1 \| sv_maxunlag n/a \| tickrate 64 \| sv_airaccelerate 12.0 \| mp_teammates_are_enemies 1 \| ping 48 ms \| choke n/a \| build Dec  8 2026 14:02:11` |
| shot | every ragebot press | `[olog] shot#12 -> enemy (3) ssg08 \| aim Head (head) multipoint \| first chest MISMATCH \| dmg n/a hc 71% \| visible \| enemy pitch 89 down, yaw 178 back, 0 u/s ground \| me 2 u/s ping 48 \| bt 3t \| tick 51230` |
| outcome | hit / miss / no fire | `[olog] shot#12 -> hit ~head 98 (5 ticks)`, `[olog] shot#13 -> miss (resolver) exact seed said hit \| enemy yaw moved 3 deg since the press \| spread+inacc 0.0031` |
| summary | every 30 s with shots | `[olog] summary 30s: shots 14 hits 6 (head 4 = 67% of hits) misses 8 nofire 0 unknown 0 \| misses: spread 2 resolver 6 \| pose shots/hits: facing 3/2 hs 2, side 1/1 hs 0, back 10/3 hs 2 \| pitch: level 4/3 hs 2, down 10/3 hs 2, up 0/0 hs 0` |
| cam | anti-aim on: the camera was put back from sent angles, a frame was drawn with a fake, or the camera pitch sat on the anti-aim pitch for 32 ticks (at most one line per 0.5 s) | `[olog] cam: camera put back from sent angles +3 (mid-command +2, mouse-delta +1) \| frames drawn with a fake +0 \| Present saw a fake +4 \| camera 12.3 87.0, sent 89.0 -93.0` |
| bhop | bhop held, per 10 hops (and when bhop stops / the player dies) | `[olog] bhop 10 hops: no ground tick 8, 1 ground tick 2, 2+ 0 \| clean 7: in -> out avg 402 -> 399 (-0.7%), worst -4.1% \| capped by the game 2 (cap ~286): 300 -> 286 (-4.7%) \| rage stop / shot 1: 290 -> 250 (-13.8%), worst -13.8% \| strafer subtick, sv_subtick_movement_view_angles 1, sv_enablebunnyhopping 0`; then, when there is something since the last bhop line, `[olog] bhop landing phase avg 0.42 (31 decisions) \| new commands on a repeated client_tick 2` (`, applied` after the count with `dbg.bhop_phase` on) |

- `first`: the hit group the eye -> point line enters first on the client capsules
  (`Ragebot::FirstCapsule`; a backtrack shot: the record's capsules); `MISMATCH` = an aimed head
  that the line meets the body before.
- `bt`: backtrack (`features/Records.hpp`): `bt 3t` = the press aimed at a record 3 ticks behind
  the live one (its history entry carried that record's render time), `bt 0` = the live one.
- Hit = the server's hit counter (`m_totalHitsOnServer`) went up: the server's verdict, paired with
  the newest fired shot (as `ShotLog`). The damage is the target's health drop; the hit group is
  **not** sent to the client, so it is inferred from that damage against the open-air prediction per
  group at the press (`~head`; `?` without a drop, autowall off, or a kill with too little health
  left). Counter stuck at 255: health drops of the shot's target instead.
- Miss = no hit within 16 ticks + the ping in ticks. Reasons (client side only, first match): `wall`,
  `target gone`, `lagcomp/moved`, `recoil` (centre line off every capsule), `spread` (centre line on
  a capsule, weapon spread, sampled hit chance), `resolver` (centre line on a capsule and no spread,
  or the exact seed said hit: the server's hitboxes were elsewhere), `unknown`.
- Choke is not read (n/a); `sv_maxunlag` only when client.dll registers it.

Checked by `scripts/shotlog.txt`: `olog_shots` / `olog_hits` / `olog_misses` / `olog_nofire` /
`olog_unknown` (this case's lines), `olog_headers`, `olog_on`, and `olog_shot_err` /
`olog_hit_err` / `olog_miss_err` / `olog_nofire_err` = |online log - shot log| (presses, hits,
misses, nofire), expected 0.

## Overlay

While a test runs, and for 10 s after it ends (the last second fades), the game shows
what is going on, in the menu's look (theme colours, Inter, gradient title):

```
+--------------------------------------------- top-right, 360 px ---+
| Test runner                                               RUNNING |
| rage  cases=ak300,ak800,ak1500 rcs=1                               |
| Step 6/8  fire  2.1 / 21 s                                  14.3 s |
| [==========================--------------]   (cases + shots done)  |
| CASE 2/3                            rcs 1 . nospread 0 . hc 0      |
| ak800  ak47 @ 800 u                                                |
| [#][#][#][#][#][#][#][#][#][#][#][#][#][ ][ ][ ][ ][ ][ ][ ]       |
| 12/20          8            67%            6                       |
| shots 1 nofire hits         hit rate       head                    |
| #14  ...    waiting for the server                                 |
| #13  HIT    head . dmg 7 . 1 t                               hc 61 |
| #12  MISS   spread                                           hc 58 |
| CHECKS                                     4 passed . 0 failed     |
| PASS  ak300: hit rate 90% (>= 70%, rcs on, nospread 0)             |
| rage: 5 passed, 1 failed in 24.6 s          (when done, red/green) |
| F8 hide    F7 abort                                                |
+--------------------------------------------------------------------+
```

- One square per shot of the case: bright green = head hit, dark green = body hit, red =
  miss, grey = did not fire, pulsing violet = waiting for the server, dark = not fired yet.
- Checks appear as the report step adds them; once the run is done failures are listed first.
- In the world: the test bot gets a violet corner box with `test bot <distance> u` under
  it; every ragebot press puts a dot on its aimed point (violet while pending), which turns
  green (hit, ring on a head hit) or red with the miss reason (`spread`, `recoil`, ...) and
  fades out within 1 s; a thin line from the crosshair to the newest aimed point (silent
  aim does not move the view) shows for 0.4 s.
- **F8** hides / shows it (for the rest of the session); `overlay=0` in the request hides it
  for one run: `python tests/run.py rage overlay=0`.
- Every run ends with `[test] overlay: N panel frames at x,y wxh` and checks it: shown, the
  panel was drawn in > 0 frames (and >= 25 per second of the run less 2 for the first frame's
  lag, when the run could send `engine_no_focus_sleep 0`; without console commands only > 0)
  inside the screen; hidden (`overlay=0` or F8), in 0 frames.
- Warm-up: a run's first step waits until its panel has drawn 3 frames, at most 0.5 s
  (`Tests::OverlayWarm`; none with `overlay=0` or F8). Without it a run whose steps all end on
  the first tick (`probe`, `cmd`, `cfg_roundtrip`) finished before the render thread drew a
  frame and failed the overlay check with a working overlay. A panel that does not draw still
  fails: after 0.5 s the floor is 10 frames. The first step's timeout counts from the warm-up's end.

`tests/Overlay.hpp` builds a fixed-size snapshot on the game thread once per tick (from
`Tests::OnCreateMove` and `Tests::Finish`) and copies it under a short SRW lock; Present
(profiler zone `testoverlay`) copies it out only when it changed and draws from that copy:
no game memory is read on the render thread beyond the view matrix. Scenarios report their
current case with `TestOverlay::SetCase(...)` (the rage scenario does it in its "weapon"
step); other scenarios get the step / progress / checks part only. Drawing is in
`tests/OverlayDraw.hpp`, which needs no game code (a scratch preview can render it).

## Scenarios

| Name | Time | What it does |
|---|---|---|
| `smoke` | < 1 s | Console commands work (`setang` moves the view), the aim punch, the server hit counter and the engine trace resolve |
| `bhop` | ~7 s | Jump held through the command: once with bhop off, 4 s with bhop on; jumps and grounded ticks per landing. `trace=1`: one line per tick near the ground (bhop mode, the last command's jump steps and button state) |
| `antiaim` | ~8 s | W held through the command for 0.7 s with anti-aim off / Backward / Jitter 180 / Spin 45: walk distance and direction, sent yaw, camera |
| `rage_quick` | ~4 s | `rage` with the AK at 800 units, 15 shots |
| `rage` | ~37 s | The ragebot against one standing bot; cases below |
| `rage_settings` | ~40 s | Every ragebot setting against standing bots: hit chance, hitboxes, recoil compensation, FOV, auto-fire, multipoint + head scale, auto-scope, target modes (below) |
| `rage_move` | ~77 s | Shooting while strafing: auto-stop off / Quick / Full, a Deagle, Quick with anti-aim, the same with hit chance 0, an SSG's early stop after its bolt (below) |
| `rage_moving` | ~12 s | The ragebot against a walking bot (AK, Deagle): hit rate and miss reasons (below) |
| `stop_phys` | ~5 s | Auto-stop physics without a bot: speed per tick for off / Quick / Full (below) |
| `steps` | ~2 s | Six key steps put into 8 live commands with the game's spare step objects hidden: all added (new objects from `engine/StepAlloc.hpp`), the server's step check passes, no object lost or doubled; then taken out again. `fresh`: W held with no step object of the game's usable, the vtable checked by RTTI: walks (below) |
| `diag` | ~30 s | The failure diagnostics label known causes right: a probe press (attack for one tick) right after a weapon switch -> `deploy`, at an empty clip -> `reload`, in a freeze time -> `freeze`, with no step objects -> labelled (below, "Why a check failed") |
| `probe` | < 1 s | Prints where you stand and the clear distance in 16 directions (to pick a spot); checks the origin is read (finite, not 0) and all 32 traces came back (0-4000 units) |
| `env` | ~15 s | The pinned environment read back (T52, `tests/ScenariosEnv.hpp`; below) |
| `cmd` | < 1 s | Sends one console line: `cmd c=sv_cheats+1` (`+` = space); checks it went out. With no `c=` (a full-suite run) it sends a harmless `echo` line, so it passes instead of failing on usage |

### `rage`

Setup (console): `bot_kick`, `sv_cheats 1`, endless warmup (`mp_warmup_pausetimer 1;
mp_warmup_start`: after a round ends hits do nothing), respawn on death, `bot_stop 1`,
`bot_dont_shoot 1`, `sv_infinite_ammo 1`, `weapon_accuracy_nospread <nospread>`,
`host_timescale <timescale>`, damage scales head x0.05 / body x0.02 (hits rarely kill and
the health drop tells head from body). Then it stands on the spot (de_nuke, Outside,
1,775 units clear; `spot=here` = where you stand), adds one enemy bot and for each case:
gives the weapon (another gun in that slot is removed first), puts the bot `dist` units in front (`setpos_player`), waits until it is
still, turns the ragebot on until N shots are fired and resolved. The ragebot config
for the run: head only, no multipoint, autofire + auto-scope, FOV 180, recoil
compensation `rcs`. At the end the damage scales, nospread and timescale go back to the
defaults; the bot stays.

| Case | Weapon | Distance | Shots | Default hit chance |
|---|---|---|---|---|
| `ak300` / `ak800` / `ak1500` | AK-47, full auto | 300 / 800 / 1500 | 20 / 20 / 30 | 0 (raw spray) |
| `deagle800` | Desert Eagle | 800 | 20 | 0 |
| `awp1500` | AWP, scoped | 1500 | 6 | 60 |
| `ssg1500` | SSG 08, scoped | 1500 | 5 | 60 |

Snipers default to hit chance 60 (the menu's default): with 0 the ragebot fires the
moment the scope is up, before scoped accuracy has recovered (0/5 AWP hits measured).

Parameters: `cases=ak300,ak800,...` (default all but `ssg1500`), `shots=N` (all cases),
`rcs=0|1` (default 1), `nospread=0|1` (default 0), `hc=X` (all cases), `hitboxes=<bits>`
(default 1 = head), `multipoint=1`, `spot=nuke|here`, `verbose=1` (one line per shot),
`timescale=X` (default 1; **2 broke the hit rate**: client prediction and the server
disagree, so don't use it for measurements), `nofire_max=X` (% of presses that may not fire:
default 3; measured 0, the old press-tick release gave 1 a case), `dec_cap=X` (us per decision,
average, default 75; measured 24-32), `offpress=1` (the ragebot is turned off on every press tick and back on the next: it
must keep those presses itself; checks `kept` >= 1), `cfg.dbg.hc_verify=1` (every hit chance
computed in 2D and 3D: the largest difference <= 2 points; the cost check is skipped then).

The fire step turns the ragebot off once enough presses are out, but never on a press tick
(it runs after the tick's first CreateMove call; the game's later calls build the same
command). Turned off on the press tick, the old ragebot let go of attack on the press's own
command and the shot never fired: `rage_quick` right after `aw_fire` had 59 % nofire.

The table:

```
case       shots  hits   hit%  head% nofire |  occl moved recoil spread resolv  unkn |   hc%  punch    lat t   cost us |    dec us    aw     f>p kept
```

- `shots` fired and resolved, `hits` confirmed by the server, `head%` of the hits that did
  not kill (health drop >= 5 with the test damage scales).
- `nofire`: presses that did not fire (the weapon was not ready after all).
- miss reasons, see below; `hc%` the exact hit chance of the bullet's real direction
  (sent angles + aim punch) averaged; `punch` the average aim punch in degrees;
  `lat t` press-to-hit ticks (min-max); `cost us` the ragebot's time per CreateMove call
  (average / worst) during the case; `dec us` per decision (the one call a tick that
  decides; average / worst); `aw` autowall calls; `f>p` ticks from the target found to the
  press (average / worst); `kept` presses the ragebot kept on a tick it was turned off.
- A press that did not fire prints its reason (`tests/Diag.hpp`, "Why a check failed" below) and
  what the reason was read from: `ready` (next attack tick - tick base) and `ready after` (ticks
  until it was), `ratio` / `when` (the ready ratio inside the tick, the press step's time), `clip`,
  `reload`, `anim` (weapon gameplay anim state), `inspect`, `deploy_ago`, `switch_ago`, `freeze`,
  `waitnoatk`, and the command as sent (`bit` / `chg` / `step@when` / `hist` / `steps` /
  `prev_held` / `after_rage`). The first 12 a case (`verbose=1`: all); then a `[why]` line per
  case, and a failing `presses that did not fire` check names the top 3 reasons.

### How a shot is resolved (`features/ShotLog.hpp`)

- **Hit**: the local player's `m_pBulletServices -> m_totalHitsOnServer` (the server's
  count of our bullets that hit a player) goes up. A rise is given to the most recent
  fired shot pressed at least one tick earlier. Offline the answer comes back 1 tick
  after the press, against 6+ ticks between AK shots; `lat t` shows it, and the checks
  fail if it ever exceeds 8 ticks.
- **Fired**: the weapon's `m_nNextPrimaryAttackTick` moved within 4 ticks of the press.
- **Miss**: fired, no hit within 16 ticks. Reason, first match wins:
  - `occlusion`: the trace eye -> aimed point did not reach the target at the press;
  - `lagcomp/moved`: the target moved > 2 units between press and resolution, or was
    moving > 10 u/s at the press;
  - `recoil`: the bullet's centre line (sent angles + aim punch) misses every hitbox
    capsule and the punch is > 0.05 deg;
  - `spread`: the centre line is on a capsule and the weapon has spread: the random
    spread took it off;
  - `resolver`: the target's eye yaw changed > 15 deg while it stood still (mostly n/a
    against `bot_stop` bots);
  - `unknown`: none of these.

  A backtrack press (T69, an older record shot, `Records::ShotOf`) is judged against that record's
  capsules (the pose the server rewinds the target to): the centre lines, hit chance and seed use
  them, and `lagcomp/moved` does not apply (wherever the target went, the server puts it back on
  the record).

Not used yet: the game-event listener (`player_hurt` / `bullet_impact`). The hit
counter and health are enough for these tests; impacts would let `spread` vs `unknown`
be told apart exactly.

### Thresholds

Checks per case: all shots fired and resolved; at most 3 % of presses did not fire;
press-to-hit latency <= 8 ticks (or the hit pairing above can't be trusted); the camera
moved < 0.05 deg during the case (the ragebot aims silently: only the sent command); and,
with `rcs=1`:

- **no miss that is not spread**: `recoil`, `resolver` and `unknown` must be 0, `occlusion`
  + `moved` (a bot still settling after a respawn) at most 2. This is the regression check:
  broken recoil compensation turns ~every miss into `recoil` (measured with `rcs=0`), aim
  off the target gives `recoil` / `unknown`, a resolver or lag-comp bug its own reason;
- a minimum hit rate:

| Case | spread on | `nospread=1` | measured (spread on) |
|---|---|---|---|
| ak300 | 65 % (13/20) | 90 % | 149/160 = 93 % |
| ak800 | 25 % (5/20) | 90 % | 99/160 = 62 % |
| ak1500 | 13 % (4/30) | 90 % | 71/160 = 44 % |
| deagle800 | 5 % (1/20) | 90 % | 36/110 = 33 % |
| awp1500 | 15 % (1/6) | 66 % | 28/40 = 70 % |
| ssg1500 | 20 % | 80 % | 6/10 |

`nospread=1` isolates recoil: with recoil compensation working every gun lands every
shot on the head (measured 98-100 %), so 90 % catches a broken punch read. With spread on
a hit is chance, so the floors are binomial: at the measured rate the chance of a false
fail is < 0.1 % per case and ~0.13 % for the whole run (~1.3 % if every gun's true rate were
at the 95 % lower bound of its measurement). The old floors (70/35/30/20 % with 20 AK and
10 Deagle shots) failed ~18 % of runs at the same rates. They only catch "the hits
stopped" (e.g. the hit signal broke); the miss-reason check does the rest. `rcs=0` runs
report but do not check the hit rate or the reasons.

### `rage_settings`

Setup as `rage` (de_nuke spot, one bot `dist` in front, test damage scales). Each case starts from `TestConfig`
(head only, no multipoint, head / body scale 70 / 60, auto-fire, auto-scope, FOV 180, rcs on, hc 0), sets its own
`rage_*` fields, gives the bot 500 health (`ent_fire player sethealth 500`: a bot that dies mid-case respawns out of
sight) and runs the ragebot for a time window or N presses. `cases=a,b,...` picks some; `verbose=1` prints the
ragebot state every 8 ticks, `trace=1` the scope / fire state every tick (scoped, scope / attack press, `CanFire`,
next attack tick - tick base) and each shot's result. The ragebot stays on through the tick of the case's last press
(off from the next one: switched off on the press tick, the game's later CreateMove calls of that tick would release
attack and the shot would not fire). Every case checks that every aim point is in the selected hitboxes.

| Cases | Setting | Checks |
|---|---|---|
| `hc0` / `hc30` / `hc60` / `hc90` | `rage_hitchance`, AK at 800, 1.5 s each | every press has the ragebot's hit chance >= the setting; hc 90 presses >= 3 fewer than hc 0 (T69: no ">= 1" any more: head-only, only rays meeting the head first count (B5), and from this spot that stays under 90, so 0 presses is right); hc 90 hits >= half |
| `box_head` / `box_body` | `rage_hitboxes` 0x01 / 0x1C, nospread, 8 presses | every hit in that group (health drop >= 5 = head); hits >= fired - 2 |
| `rcs_on` / `rcs_off` | `rage_rcs`, AK spray at 800, nospread, 10 presses | on >= 7 hits, off <= 5 with >= half of its misses `recoil`, on >= off + 3 |
| `fov10` / `fov60` | `rage_fov`, the view turned 30 deg off the bot | 10: no target, no press; 60: a target on >= half the ticks |
| `nofire` | `rage_autofire` off | a target on >= half the ticks, 0 presses |
| `mp_off` / `mp_on_s20` / `mp_on_s90` | `rage_multipoint`, `rage_head_scale` | the player is moved where the bot's head centre is behind cover and only the scale-90 edge points are visible (traced search, one forward row per tick); off and scale 20: no target, no press; scale 90: a target on >= half the ticks, every one a surface point, presses > 0. If no such position is found the three are reported "not checked" |
| `scope_off` / `scope_on` | `rage_autoscope`, SSG 08 at 1500, hc 60 | off: no scope press, never scoped; on: scoped, then >= 1 shot fired |
| `tgt_fov` / `tgt_dist` / `tgt_health` / `tgt_cycle` | `rage_target` 0-3, a second bot 400 units out, 48 to the side | 0-2: on every tick the chosen bot is the rule's best (crosshair angle / distance / health; ties either) among the bots the ragebot can shoot now (T69 `RuleShootable`: a visible selected centre whose line meets the aimed group first; a head dipped behind the neck in the hit reaction is no candidate); `tgt_fov` fires 6 shots at the line bot so the health mode has a difference to follow (checked); 3: consecutive shots alternate between the bots |

Auto-stop (`rage_autostop` 0 / 1 / 2) is `rage_move`'s. Floors (nospread rates measured 98-100 %, rcs off ~10 %,
hc 90 ~90 %): P(a false fail) under 0.2 % per check. Measured 2026-12-04 (3 runs): hc 0/30/60/90 presses 13 / 16 / 14 / 6,
hc 90 hits 17/18; nospread head 7/7 and body 7/7 in their group; rcs on 9/9, off 2/9 (7 recoil misses); cover at 71 units
sideways. SSG (`trace=1`): scope pressed, scoped the next tick, the first press 6-7 ticks later (hc 60 waits for the
scoped accuracy) fires (next attack +80 ticks, unscoped by the shot); the game scopes in again by itself the tick the
bolt is done. The "2 presses, 1 shot" measured before was the case's last press, switched off on its own tick (above).

### `stop_phys`

Starts on the same known spot as `antiaim` (de_nuke: the `rage` spot; `spot=here` or another map: where you
stand, on the floor), then a facing with 300 units clear to the left (none: ENV), takes the AK (`weapon=ak47|deagle|m4a1|awp|ssg08|glock`),
then per case: still, A held to full speed, then off = A let go (friction), Quick / Full = A still held and the
ragebot's auto-stop forced through `Tests::ApplyMove` (`g_forceStop`: the real `Ragebot::StopPre / StopDecide /
StopApply`, as if a target held the shot back; the ragebot itself is off, no bot). Speed after k commands, k = 0..16.
Checks: the first stopped command takes >= 30 u/s off (friction alone ~17: a write one tick late fails this), Quick
under 0.34 x max speed in <= 6 ticks, Full under 5 u/s in <= 11 and stays there, off slower than Quick, never in the air,
and no key change went without a step object (`UserCmd::g_stepsDropped`; the first stop tick needs a release and a
press, and a command often had a single spare object: before the step allocator the first tick then only released,
"17.3 u/s off", in about half of the runs; `cfg.dbg.no_spares=1 cfg.dbg.no_alloc=1` still shows that).
Measured 2026-12-04, AK (max 215, line 73.1): Quick / Full 213 178 145 114 87 61 (under the line after 5), Full 36 12 5 0
(under 5 after 9); off 213 196 180 165 152 ... (under the line after 13).

### `rage_move` / `rage_moving`

Setup as `rage` (de_nuke spot, one bot 800 units in front, test damage scales), hit chance 50 (`hc=X`).

`rage_move`: per engagement the player strafes (A, then D) to full speed with the ragebot off, then the ragebot goes on
with the key still held; the engagement ends at the press (or 64 ticks, 40 with auto-stop off). Cases (`cases=`):
`off` (6), `quick` (10), `full` (10), `deagle` (Quick, 8), `quick_aa` (Quick with anti-aim Backward: the rotated key path, 8),
and with hit chance 0: `hc0_off` (6), `hc0_quick` (10), `hc0_full` (10), `ssg_hc0` (SSG 08, Quick, 4, below).
The ragebot goes on from the step, so its first decision is made in a later CreateMove call of that same tick: a
press there (hc 0 with auto-stop off fires at once) is told by the shot counter and judged at that tick's speed.
Per press: ticks from target found to the press, the speed the ragebot judged and the speed the shot left with (after
the press command's own move: the next tick's read), on the ground. Checks: off never presses while running;
with auto-stop >= 75 % of engagements press, every shot under 0.34 x max speed, found -> press median <= 8 ticks,
hit rate >= the standing floor (ak800 35 %, deagle800 20 %), no press in the air, <= 25 % presses that did not fire.
Hit chance 0: `hc0_off` >= 75 % of engagements press, every press judged at or over the line, no stop tick (nothing
holds the shot); `hc0_quick` / `hc0_full` as Quick / Full, plus every press *judged* under the line too (only auto-stop
holds an hc 0 shot; judged = the speed after the press tick the ragebot predicts, `ShotInfo::pspeed`, so a press may
come while the speed read at CreateMove is still over the line; the prediction within 6 u/s of the real speed: measured 0.1), found -> press <= 8 ticks for every press, hits >= 60 % of fired (measured 134/140 = 96 %, 95 % lower
bound 91 %: P(a false fail) 0.003 % per case at 96 %, 0.11 % at 91 %; running fire `hc0_off` hits 0-17 %).
`ssg_hc0` (the bolt early stop): every engagement starts on the spot with the weapon ready and strafes left; after the
first press the keys are let go and the ragebot stays on through the cooldown; 30 ticks before the weapon is ready the
player runs right again, so it is at full speed when the early stop may start (`kStopEarly` = 5 ticks before ready);
the engagement ends at the second press (or 200 ticks). Judged over the engagements whose stop started while running
(>= half of them: one that loses the bot is not): the stop started 1-6 ticks before the weapon was ready, and the second
press <= 3 ticks after it (a stop that starts at the ready tick presses 5 later). No hit floor (6-8 shots).
`autoscope=0` turns auto-scope off (default on, as `TestConfig`); `trace=1` prints every tick of the engagements.
Measured 2026-12-04: off 0 presses in 6; Quick AK 10/10 hits, shot at 45.6 u/s; Full 8-10/10, shot at 27 u/s;
Deagle 4-5/8; Quick + anti-aim 6-8/8; found -> press 4 ticks (Deagle 3-4). The first Deagle press of a run is judged
at 82.8 u/s (over its 78.2 line) and leaves at 56.4. Hit chance 0 (4 runs): `hc0_off` 6/6 presses, judged 194-211 u/s,
0-1/6 hits; `hc0_quick` 9-10/10 hits, judged 52.1, shot at 45.6; `hc0_full` 9-10/10, judged 52.1, shot at 27.2; found
-> press 4 (once 6). `ssg_hc0` (SSG max 230, line 78.2): the first engagement of the case finds no press in 64 ticks
in every run (the bot is lost on the way left), 2-3 of 3 others are judged. With auto-scope on (the default) the
stop starts 5 ticks before the bolt is ready (211.8 u/s) and the second press comes on the ready tick (3/3 runs).
Before the fix the auto-scope branch pressed scope during the cooldown and the stop only began at the ready tick.
`autoscope=0`: stop 2-5 ticks before ready, second press 0-3 ticks after it.

`rage_moving`: the player stands, the bot walks its route (`bot_ignore_players 1; bot_stop 0`; with `bot_stop 0`
alone it stands aiming at us), put back in front when it is out of sight for 40 ticks or stands 3 s; the ragebot
fires only while the bot walks (> 20 u/s). Cases `walk_ak` (20 shots), `walk_deagle` (10). Checks: all shots fired,
the bot moving (> 10 u/s) at >= half of them, hit rate >= 30 % (AK) / 20 % (Deagle). Measured over 5 runs: AK
50-75 %, Deagle 40-60 %; 47 of 49 misses were `lagcomp/moved`: a miss resolves 16 ticks after the press, by then a
walking bot has always moved > 2 units, so that reason does not tell lag compensation from spread here.

### `steps`

On 8 ticks: press + release of forward, back and left at when 0.1 .. 0.6 go into the live command through
`UserCmd::Raw::AddStep` with `dbg.no_spares` on for that call (only objects the SDK made count as spares, so every
step needs one from the allocator or an earlier run), then `RemoveSteps` takes them out again (the button state is
never touched). Checks: the allocator resolved, and per command all six added, the server's step check (`GateOk`)
passes with them, the list is intact before and after (every object up to `allocated_size` there once) and keeps
every object it had.

Then `place` + `fresh`: the walk starts on the same known spot as `antiaim` (de_nuke: the `rage` spot;
`spot=here` / another map: where you stand, on the floor) facing a direction with 200 units clear (none: ENV),
so it never walks into a wall left by the run before (T61). `fresh`: the state of a CS2 that has had no keyboard / mouse input since it started, whose commands carry no
step object at all (before T56 held keys then got no step and walked 0.0 units, "step objects made 0", until someone
pressed a key in CS2). Forced: the learned vtable is forgotten, the command's own objects are used neither to check a
new object's class (`StepAlloc::g_dbgNoRef`) nor as spares (`dbg.no_spares`, no dbg mouse step), and W is held 64
ticks. Checks: the CSubtickMoveStep vtable was found by RTTI (`.?AVCSubtickMoveStep@@` -> complete object locator ->
vtable, unique, at `Resolve`) and the first new object checked against it; that vtable is the game's step objects'
(an `[ENV]` line instead when the command has none to compare with); every key step got a new object, none dropped;
the player walked > 50 units (ENV in a freeze time). To see the real state: start CS2, touch neither keyboard nor
mouse in it, `python tests/run.py steps` (or any walking test, e.g. `antiaim`): it must walk.

If the vtable can't be found by RTTI (a later build), the first object still waits for one of the game's: held keys
then get no step. The runner logs once `[ENV] no subtick step objects yet: focus CS2 and press a key once` after
32 ticks in a row of that, and the run's failed checks count as ENV (`tests/Tests.hpp` NoStepObjectsTick).

### `bhop`

Stands where you are. Phase 1: jump held 1.5 s with bhop off: must jump at most once (a
jump needs a fresh press; `sv_autobunnyhopping 0` is set). Phase 2: jump held `secs`
(default 4) with bhop on (`Movement::g_testHold` stands in for the key). Sampled once per
tick: a takeoff is the vertical speed rising > 150 u/s in one tick to above 100 u/s;
grounded ticks are the ticks with `FL_ONGROUND` between two takeoffs. Checks: >= 1.2
takeoffs per second, no landing grounded 3+ ticks, at least half grounded <= 1 tick.
Standing jumps land too slowly for the jump at the landing itself, so measured
(2026-12-04): 6 takeoffs, grounded ticks 1,1,1,2,2, every run the same. `forward=1` holds W too.

### `antiaim`

Starts on a known spot, not where the last test left the player (T61, review M7): on de_nuke the `rage`
spot facing its yaw (`spot=here`: where you stand); on any map the player must stand on the map's floor
(`tests/SpotCheck.hpp` `GoOpenStart`), else ENV. No direction open there: ENV ("stand somewhere open").
Finds a direction with 400 units clear (the view yaw first, then 45 deg steps), then per
case: `setpos` / `setang` back to the start, standing still, W held through the command
(button + forward 1.0) for 0.7 s. Checks: anti-aim off walked 20-220 units (the speed
depends on the weapon out), direction within 10 deg of the view, camera
still on the real angles (< 0.5 deg), and with anti-aim: walked within 15 units of the
anti-aim off walk, active >= 90 % of the ticks, sent yaw different from the view (>= 90
deg, spin >= 30). Measured 2026-12-04, the same before and after the O3 rework: AK out,
off / Backward / Jitter 180 115.4 units, Spin 45 106.1 (0.4 deg off); scoped AWP on the
`rage` spot 37.3 / 37.3 / 37.3 / ~28 units (Spin walks a little less, before and after).
Spin 45 walks off by its phase (the offset's distance to the nearest multiple of 45: the keys only say
8 directions, and at 45 a tick the phase never changes). The spin used to go on from where an earlier
spin left it (a spin at 20 a tick before: phase 15, "sent yaw - view 15..165", 15.0 deg off in 3 of 5
runs, T50); it now starts at offset 0 whenever it starts or its speed changes (`AntiAim::g_spin`).

## Ragebot / anti-aim checks (T40)

`mp_warmup_start` begins with a freeze time of its own (~7-11 s measured in T43, `mp_freezetime 0` or not):
the rage setup (`PushRageSetup`) and the script `setup` verb (T44 R1-9) both wait until `m_bFreezePeriod`
is clear and the local pawn is alive (at most 40 s for `setup`, then the run fails saying which never came);
`setupwait=S` stays as an extra minimum wait.

C++ scenarios in `tests/ScenariosRage2.hpp` and two scripts. Every limit has its reason; limits marked
**provisional** were set without a game run (written while the game was in use) and the first in-game
run settles them (measured value into the comment, the limit kept or moved with a reason).

```
python tests/run.py rage_pick rage_geo rage_lat rage_safe aa_server
python tests/run.py scripts/aw_acc.txt scripts/rage_aa_lag.txt
python tests/run.py rage_safe ffa=1          # + the FFA case (needs the hvhfix branch, below)
```

**Watch** (every case of `rage_pick`, `rage_geo` and `rage_safe`): on every tick the ragebot decided
and on every press:

- aimed point (`Ragebot::g_aimPoint`) inside a capsule of the chosen hitbox: distance to the capsule
  axis - radius <= 0.02 u. The line along the sent angles + the punch through that capsule <= 0.05 u
  (rcs on). With multipoint on, every point `BuildPoints` makes for the target that tick inside its
  capsule (<= 0.02 u). A backtrack decision (T69, `Records::g_sel` of that tick) is checked against
  the record's capsules it aimed at (the count is in the first check's line). Not provisional: the same capsule cache (`Skeleton::HitboxPointsAt` at
  `Ragebot::g_tick`), points built at r <= radius x scale; the limits are float round-off bounds.
- presses: never two in one tick, never on adjacent ticks (`g_pressPrev`), never with the weapon not
  ready (`ShotInfo::ready > 0`); never at a dead / dormant target; never at a point the eye can't see
  (re-traced with `Visibility::PointVisible`) and never a wall shot with autowall off; never outside
  `rage_fov` (head bone, as `Candidates`); never at a team mate (unless the case expects FFA). All 0.

| Scenario | Cases | Checks (limit, reason) |
|---|---|---|
| `rage_pick` (check 1) | `fov_line`, `fov_side`, `fov_hidden`, `dist`, `health`, `cycle` | three enemy bots: L on the line at 900, B at `bdist` (450) 48 to the side, H on a spot hidden from the eye closer than B (traced search; none found: H stands at 1,400 in the open and the exposure checks are `[ENV]`, T44 B2). Hidden / visible is re-checked independently of the ragebot (T44 B5): a raw `Trace::Ray` with `kMaskShot` from the eye to every skeleton bone (not `Visibility::PointVisible` / `BuildPoints`): H must have no bone seen, and a chosen bot with no bone seen fails. `fov_line` puts 6 hits on L, `fov_side` (the view on B) 3 on B: FOV picks L, distance B (H closer but hidden), health L. The random damage can leave L and B on the same health (79 / 79, T50): `health` then first fires one more shot at L (FOV mode, view on the line), up to 4 times, else `[ENV]`; `reroll=1` forces one such shot (to test that path). Every tick after 8 (the visibility state settling, provisional): the chosen bot = the lowest score among the live enemies inside the FOV with a selected centre the ragebot can shoot (ties within 1e-3), and visible (T69 `RuleShootable`: visible and its line meets the aimed group first, the ragebot's head rule; after each hit the head dips behind the neck for ~10 ticks and the ragebot rightly takes the other bot); H never chosen in `dist` / `fov_hidden` (the view on H); a target on >= half the ticks; `cycle`: consecutive presses change target every time (>= 4 transitions), never H |
| `rage_geo` (check 3) | `geo_head`, `geo_all_mp` (all hitboxes, scale 100), `geo_body_mp50`, `geo_rcs_off`, `geo_ssg` (scale 90, hc 60) | the Watch; a decision on >= half the ticks; multipoint points / aim lines were checked (> 0). Damage x0.01 |
| `rage_lat` (check 4) | `lat_ak`, `lat_deagle` (5 engagements), `lat_ssg`, `lat_awp` (3) | per engagement the ragebot goes on with the weapon ready (nospread, hc 0): on -> found <= 2 ticks (provisional: first decision on that tick or the next, one bot fits the 6-trace budget); found -> press <= 1 (rifle / pistol, provisional) / <= 8 (scoped snipers, provisional: scope 1 tick, the SSG's hc-60 press measured 6-7 after it); press -> hit <= 3 (measured 1 offline); hits >= K - 1 (nospread 98-100 % measured); every press pressed and fired. `k=N` engagements |
| `rage_safe` (checks 5, 6) | `fov_out`, `fov_edge`, `hidden`, `kill`, `mate_fov`, `mate_dist`, `ffa` (with `ffa=1`) | `fov_out`: FOV 10, bot 30 deg off: no target, no press, and the ragebot scanned on >= half the case's ticks (T44 B3: "no press" means nothing if it never ran); `fov_edge`: FOV 20, bot 12 deg off: presses, all inside; `hidden`: the bot on a traced hidden spot (raw-trace checked, still hidden at the end; no spot: `[ENV]`), autowall off: no target, no press, scanned on >= half the ticks; `kill`: damage x1 until 3 kills (>= 2 seen), the Watch's dead-target count 0; `mate_fov` / `mate_dist`: a team-mate bot at 300 (40 to the side) with the view on it (FOV and distance would both take it): never aimed / pressed, the enemy behind still shot; `ffa`: `mp_teammates_are_enemies 1` (put back to 0): >= 1 press at the mate |
| `aa_server` (checks 7, 8, 9) | `off`, `back`, `jit` (90), `spin` (20 a tick), `back_lag`, `jit_lag`, `spin_lag` | a bot copies our commands (`bot_mimic 1`; a probe first: a 90 deg setang turn must reach its yaw within 1.5 s). Its networked `m_angEyeAngles` vs the angles we sent, per tick at the best delay (0-31 ticks): within 2 deg on >= 90 % of 192 ticks (>= 80 % with loss: a lost snapshot leaves a stale value; provisional); Backward / Jitter: server yaw >= 90 deg off the real view on >= 90 % (provisional); Spin: >= 8 of 12 30-deg sectors (provisional); camera never moved (<= 0.5 deg, the `antiaim` limit; provisional under lag; the baseline is taken once the case's level `setang` has held for 16 ticks, setang again every 1 s up to 3 times: after a map load the baseline came before the view settled, a fake 175.5 deg move in `off`, T50) and never on the fake angles; anti-aim active >= 90 %. `_lag` cases: `net_fakelag lag=50` + `net_fakeloss loss=5` (release commands, s2docs), 0 again at the end. T44 B4: the lag must show: a `_lag` case passes its lag check only when its best delay >= the no-lag cases' best delay + 2 ticks (T43 measured 1-2 ticks without lag); smaller (fake lag not applied on loopback) or no no-lag baseline: `[ENV]` with that reason |

Scripts:

| Script | Checks |
|---|---|
| `aw_acc.txt` (check 2) | the thin wall of `aw_fire.txt`, nospread, chest only, damage head x0.1 / body x0.25: Deagle, M4A4, SSG 08, AWP, USP-S: every non-killing hit within 3 of the prediction, mean <= 0.75, >= 3 such hits (`aw_fire.txt`'s limits, AK measured max 0.94 / mean 0.40-0.43; provisional for these guns); per gun min damage = predicted + 5: no press (fail closed; 5 = ~2x the largest error measured); AWP at the thick wall with min damage = predicted + 5: no press; `thin2_ak`: the thin wall nearest `thin2yaw` (89.3, the sweep's first hit; provisional) with the AK |
| `rage_aa_lag.txt` (check 8) | anti-aim (pitch Down) + ragebot, Deagle nospread at 800: `base_aa` (no lag), `lag_aa1..3` (Backward / Jitter 90 / Spin 20 with `net_fakelag 50` + `net_fakeloss 5`): `expect_binom hits 0.98 0.001` (T44 D6: was a hard-coded >= 8), nofire <= 10 %, no recoil miss, press -> hit <= 12 ticks (2 x 50 ms = 6.4 ticks + server tick + slack); `lag_ak_jit`: AK spray, binomial floor at 90 %. All provisional under lag. Lag can't be tested on the loopback listen server: `net_fakelag` has no effect there (`latency_min` 1 with lag 50, as without; `aa_server` reports its lag cases `[ENV]` for the same reason). The T44 B4 proof `latency_min >= 3` always failed and the script language has no ENV for a metric, so it was removed (T50): on loopback the lag cases run without lag |

Not on this branch (`integrate` 067b7a5): FFA support (`GameState::TeammatesAreEnemies`, the ragebot's
team check letting team mates through on `mp_teammates_are_enemies 1`) and the anti-aim camera fixes
with their metrics (`view_pitch_absmax`, `aa_leak_frames`, `aa_drawn_*`, OverrideView restore) are on
the `hvhfix` branch, where `tests/scripts/aa_camera.txt` and `ffa.txt` already are repo scripts. Until
it is merged, `rage_safe ffa=1` fails its FFA check (the feature is missing, not the test) and
`aa_server`'s camera checks are the game-thread version (camera read once per tick) of `aa_camera.txt`.

## Settings from outside

Every setting in `config/ConfigIO.hpp` `CFG_FIELDS` can be changed without a rebuild
(`python tests/run.py list` shows them; bools take `0/1/on/off`, ints `12` or `0x1D`, colours
`r,g,b,a`). Every value goes through `ConfigIO::Sanitize` (the menu's ranges).

- `cfg.<field>=<value>` in a run: checked at the start (a typo or bad value fails the run at
  once), set on top of the SDK defaults and the scenario's start config (`TestConfig` ends with it, so it wins
  over the scenario's defaults, but a step that sets the field per case still sets it later).
- `pin.<field>=<value>`: the same, and put back before every tick, so no step can change it.
- Test-only switches, not config fields (also with `set` in a script): `dbg.hc_verify 0|1`
  (the ragebot's 2D hit chance against the 3D one on every call: `hc_eq_max`), `dbg.press_ratio
  0|1` (the press step at the weapon's ready ratio, default, or always at 0), `dbg.no_spares 0|1`
  (act as if the commands had none of the game's spare step objects, and put a mouse step into
  each one: the state in which held keys did nothing; the objects the SDK makes,
  `engine/StepAlloc.hpp`, still count, so the steps go out; `antiaim` / `stop_phys` print the
  key-step counts when they did not walk), `dbg.no_alloc 0|1` (never make new step objects:
  with `dbg.no_spares` the shortage as it was before the allocator), `dbg.rage_anygroup 0|1`
  (the ragebot's old rule: a head point / head spread ray counts when it meets any capsule first,
  T53), `dbg.bt_force 0|1` (backtrack: an older record is shot whenever one has a visible point,
  oldest first, even with the live head visible), `dbg.bt_peek 0|1` (backtrack: the live scan's
  result is dropped, as if the target had just stepped behind cover; only records can be shot),
  `dbg.rage_mouse1 0|1` (the rage key counts as Mouse 1, held: `Ragebot::g_dbgMouse1`),
  `dbg.bhop_phase 0|1` (bhop: a landing predicted from the pawn read is taken as at the command's
  player_tick_fraction: `Movement::g_dbgLandPhase`). Back to the defaults when the run ends.
- `python tests/run.py set <field> <value>` / `get [field]` (run.txt `set ...` / `get ...`):
  at once, with or without a run. Without a run it changes the player's own config (it
  stays, but no run reads it: the next run starts from the defaults, so set a run's settings
  with `cfg.` / `pin.` or in the script). During a run it changes the run's config only.
- After a run the player's config comes back exactly as it was when the run started (in
  memory; `autoload.json` is never written), whatever the run, a `set`, a menu edit or a
  profile load changed meanwhile: menu edits made during a run are lost.

```
python tests/run.py rage_quick cfg.rage_multipoint=1 cfg.rage_head_scale=90
python tests/run.py rage pin.rage_hitchance=80 cases=ak800
python tests/run.py set rage_fov 30
```

## Scripts

Scenarios written as text, read when the run starts: editing one needs no rebuild and no
reinject. `tests/scripts/<name>.txt` (copied by run.py to `%APPDATA%\MollySDK\tests\scripts`,
where the DLL reads it): `python tests/run.py scripts/<name>.txt [key=value ...]`. Examples:
`smoke.txt` and `rage_quick.txt` (ports of the C++ ones), `hc_sweep.txt` (a `for` loop),
`cond.txt` (the ragebot under player / bot movement conditions), `truth.txt` (server truth +
exact per-shot prediction, below), and the feature tests below (`aw_static`, `aw_fire`,
`rage_jump`, `rage_runshoot`, `rage_targets`, `vis`).

```
# hit chance sweep at a standing bot          # '#' at the start or after a space: comment
param shots 10                                # $shots, unless the request gives shots=N
spot nuke                                     # stand on the de_nuke spot (loads the map if needed)
setup                                         # test server: warmup, still bots, damage scales, ShotLog
bots 1
weapon ak47
place bot 800                                 # the bot 800 units in front, still
for hc 0 30 60 90                             # the block once per value, $hc
  case hc$hc hit chance $hc                   # new case: own stats, overlay case panel
  set rage_hitchance $hc
  crouch on                                   # kept up while fire runs
  fire $shots
  expect shots >= $shots
  expect_binom hits 0.5 0.001
end
```

Each instruction is one runner step named after its line, so the
overlay shows the line, the case and its checks as for the C++ scenarios. A bad line fails the
run with `script x.txt, line N: ...` (unknown verb / metric / setting / variable, wrong
arguments, `repeat` without `end`), never a crash. Scripts start from the SDK defaults plus `TestConfig` (the
ragebot only, off; head only; hc 0) plus the request's `cfg.` settings, never from the
player's own settings.

| Verb | What it does |
|---|---|
| `param <name> <default>` | a variable's default (`key=value` in the request wins) |
| `repeat <n> ... end` / `for <var> <v1> <v2> ... end` | the block n times (`$i` = 1..n) / once per value (`$var`); unrolled when the run starts |
| `map <name>` | loads the map, waits until that map is in (`GameState`) and the player is alive (8 s at least) |
| `spot nuke \| here \| <x> <y> <z> <yaw>` | stand there (`nuke`: the `rage` spot, checks the line of sight for the farthest `place`, loads de_nuke once and starts the script again if not usable). A spot at kNukeSpot's coordinates (`nuke`, or its numbers typed out) on another map loads de_nuke first, never a `setpos` there. "There" is 3D (`tests/SpotCheck.hpp`): within 24 units in 2D and 40 in height, grounded, world geometry within 64 units under the feet; else after 3 s the run ends as ENV (a spot in the void or in a wall, not a project failure). A trace that did not run never counts as a clear line of sight |
| `setup` | the rage scenarios' server: `sv_cheats`, endless warmup, respawn, no spawn immunity, `bot_stop`, `bot_dont_shoot`, infinite ammo, damage x0.05 / x0.02, ShotLog on (reset); the damage scales restored at the end (the rest: "Safety", session state). Bots already there stay. Then waits out the warmup restart `mp_warmup_start` causes: 1.5 s at least, until its freeze time is over and the local pawn is alive (T44 R1-9; at most 40 s, then the run fails), and at least `setupwait=S` (default 5, 0 = only the freeze / pawn wait), so no script needs its own wait |
| `cmd <console line>` / `cleanup <console line>` | send now / send at the end of the run (also after a failure) |
| `set <field> <value>` | any setting (as `cfg.`), e.g. `set rage_enabled 1` |
| `bots <n>` | n enemy bots: kept when exactly n enemies and no team mates are there already, else kicked and added |
| `botmove on\|off` | the bots walk their routes (`bot_ignore_players 1; bot_stop 0`) / stand |
| `place bot <dist>\|wall [side] [now]` | the player on the spot, the first enemy bot `dist` units in front (`side` to the right), still for 2 ticks (a walking bot: 600 ms); `wall`: 40 units behind the wall `wallspot` found. `now`: on as soon as it is there (teleport tests) |
| `weapon <name>` | `ak47`, `deagle`, `awp`, `ssg08`, `m4a1`, `usp_silencer`, ..., `knife` (any knife carried) (out through the command) |
| `hold <keys> <seconds>` | keys held (`w+a+jump`; `w a s d jump duck walk attack attack2 use`), then let go |
| `move <keys>\|off [seconds]` | keys held until `move off` (or for `seconds`) |
| `crouch on\|off`, `walk on\|off`, `bhop on\|off` | crouched / shift-walk / jump held with bhop on, until off |
| `jump` / `jump on [ticks]` / `jump off` | one jump / a fresh jump every N ticks (default 48) |
| `strafe on [ticks]\|off` / `strafe <seconds> [ticks]` | A / D alternating, N ticks a side (default 32) |
| `circle on\|off\|<seconds>` | strafing left around the bot, facing it |
| `leash <units>` | while a movement condition is on, the player is put back on the spot when farther (default 300, 0 = off; the arena's own leash replaces it while the arena is on) |
| `turn <deg per tick>\|off` | the view yaw turns that much every tick (`setang`, a mouse turn) until `turn off` |
| `mate <dist> [side]` | a team-mate bot (added with `bot_add_t` / `bot_add_ct` when there is none), put `dist` units in front of the spot (`side` to the right); next once it is within 32 units of its place |
| `arena [radius] [reach]` / `arena off` | the player on an open, flat, wall-free floor with `radius` units clear all around (default 600) and `reach` along its most open direction (default: the farthest `place bot` + 64); the view turned along that direction, `place bot` puts the bot along it. On until `arena off` (back to the script's spot) or `spot`. See "Open arena" |
| `wait <seconds>` / `wait <N>t` / `wait still [max s]` | time / ticks / until standing still 0.3 s |
| `fire <shots> [timeout s]` | ragebot on until that many shots fired and resolved (bot put back if it leaves its place; walking bot: shoots while it walks). With a timeout the step just ends there (no fail) |
| `case <name> [description]` | starts a case: its own stats from here, the overlay's case panel; the run ends with a table of all cases |
| `expect <metric> <op> <value>` | a check on the current case (`< <= > >= == !=`) |
| `expect_binom hits <p> [alpha]` | hits >= the binomial floor for the case's shots at rate p, false-fail chance alpha (default 0.001). p is a fraction `0 < p <= 1` (`0.62`; `1` = 100 %) or a percentage with `%` (`62%`); a plain number above 1 is an error. Fails when the case fired no shots |
| `print <text>` | a line in the output |
| `show <metric>` | prints the metric's value (`[INFO] case: metric = v`): no check, not counted as a pass. For values that are only of interest (counters that can't go below 0); never `expect <metric> >= 0` |
| `mark` | the case's per-tick samples (ticks, speed, air / duck / walking, takeoffs, the bot's, model error, visuals) start again; presses and shots stay the case's |
| `wallspot thin\|thick [min] [max] [yaw]` | from the spot, the first direction (from `yaw`, 2 deg steps either way) with a flat wall `min`..`max` units away (default 150-900) at eye, head-top, chest, pelvis and knee height: thin 0.5-14 units, thick 32-160 (traced front and back faces), open and floored behind, the bot's width covered. The spot turns to it and prints the values to pin it |
| `aim bot head\|chest`, `aim sky\|down\|wall` | `setang` at the bot's head / chest centre, straight up / down, the spot's yaw |
| `set_from <field> <metric> [offset]` | a setting from a metric now: `set_from rage_mindmg aw_chest 5` |
| `truth on\|off` | server truth: the server's per-shot logging cvars, the logging listener and its echo probe (fails the run if it does not come back: "server truth unavailable"); off at the end of the run |
| `mimic on <yaw offset>\|off` | the bot copies our commands (`bot_knives_only 1; bot_mimic 1; bot_mimic_yaw_offset <yaw>`): our anti-aim angles, movement and jumps become its own; off: `bot_mimic 0` |
| `expect_agree <max>` | at most `max` shots of the case where the predicted hit / miss differs from the server's (and at least one predicted) |
| `bonediff on\|off` | client vs server bones of the first enemy bot, sampled every tick until off (`tests/BoneDiff.hpp`, offline only: fails the run if the server's pawns can't be read). Metrics `bd_*` and a `[bonediff]` line per case (see "Client vs server bones") |

Movement conditions (`move`, `crouch`, `walk`, `bhop`, `jump on`, `strafe`, `circle`) are
written into every command by `Tests::ApplyMove`, before Movement and the ragebot (which see
them as the player's keys, auto-stop included), and they combine: `bhop on` + `strafe on` =
strafe-jumping. They end with `off` or at the end of the run.

Metrics (per case): `presses` (ragebot presses), `shots` (fired and resolved), `hits`,
`misses`, `misses.<occlusion|moved|recoil|spread|resolver|unknown>`, `nofire`, `nofire_rate`
(%), `pending`, `head`, `killed`, `hitrate` (% of shots), `headrate`, `latency_max`, `latency_min`
(the fastest press -> hit, ticks; unavailable without a hit),
`air_presses`, `speed_at_press_max` / `_avg` (speed the press was judged at),
`shot_speed_max` (the tick after), `ticks_to_press_median` / `_max` (target found -> press),
`target_ticks`, `rage_ticks`, `ticks`; right now: `speed`, `grounded`, `bot_dist`,
`view_pitch`, `view_yaw`, `console_ok`, `trace_ok`, `aimpunch_ok`, `hitcounter`.
Prediction + server truth (below): `agree`, `disagree`, `predicted`, `predicted_hits`,
`truth_ok`, `truth_lines`, `truth_missing`, `truth_extra`, `late_hits`, `seed_match`, `seed_n`,
`inacc_err_max`, `spread_err_max`, `lc_checked`, `lc_head_max` / `_p95`, `lc_pos` (= `_max`) /
`lc_pos_p95`, `lc_ang` (= `_max`) / `lc_ang_p95`, `shootpos_err_n`, `lc_fallback_n`, `tp_held`
(presses the teleport guard held), `tp_presses` (presses within 3 ticks of the target jumping
> 64 u, measured by ShotLog), `seed_held`, `self_tp_waits` (presses held because the local
player itself teleported, until its speed moves as predicted), `decisions`, `dec_us_avg`,
`dec_us_max` (the ragebot's decisions and their cost in us), `rage_aw_calls`, `rage_aw_per_dec`,
`rage_aw_skip_dmg`, `rage_aw_skip_hc` (autowall calls, and those skipped: even open air too little
damage / the hit chance can't pass), `hc_eq_max`, `hc_eq_n` (2D vs 3D hit chance, `dbg.hc_verify 1`),
`kept_presses`, `land_held` (presses held because the player lands within 2 ticks), `rage_gun.<def>`
(1 = the ragebot uses that gun; `rage_gun.64` is 0: the revolver), and
`misses.<nofire|seed|accuracy|eye|lagcomp_time|pose_angle|pose_position|pose_anim|predicted|hitbox>`.
Why (tests/Diag.hpp, "Why a check failed"): `nofire.<freeze|wait_no_attack|revolver|deploy|reload|anim|burst|cooldown|detect|credit|unread|attack_gate|cancelled|server_reject|unknown>`,
`missdiag.<seed|lagcomp|punch|anim|resolver|lag>`, `loss.<landing|ground_tick|misfit|step_alloc|aa_key_remap|yaw_budget|wish_clamp|off|unknown>`,
`loss_n`, `loss_worst`. A metric with nothing measured behind it fails its `expect` as
`metric unavailable (0 samples)` instead of reading as 0 / -1 / -9999 (T44 R1-5, review M6), whatever the
operator: `loss.*`, `loss_n`, `loss_worst` with no sampled tick; `nofire.*` and `nofire_rate` with no
press; `latency_min` with no hit; `aw_err_avg|max`, `aw_signed_avg` with `aw_err_n` 0; `model_err_avg|max`
with `model_err_n` 0; `dec_us_avg`, `rage_aw_per_dec` with no decision; `speed_avg`, `air_frac`,
`duck_frac`, `walking_frac` with no alive tick; `headrate` with no non-kill hit; `speed_at_press_avg|max`
with no press; `along_speed_avg`, `dir_err_avg|max` with `dir_n` 0; `bot_duck_frac`, `bot_air_frac` with
no bot sample; `strafe_model_err_max`, `strafe_segs_avg|min` with no strafe tick; `air_dir_err_*`,
`vg_speed_err_max`, `ground_ticks_*`, `dv2_air_*`, `jump_gain_avg`, `vg_gain_*` with no such sample;
`lc_*` (head / pos / ang) with `lc_checked` 0 (tests/Script.hpp `kSampleReqs`). `set_from` from one
fails too.
Open arena: `arena_on`, `arena_ok` (on and found with the radius asked for), `arena_clear` (its smallest
clearance), `arena_reach` (along its open direction), `arena_resets` (re-centres in the case),
`env_retries` (environment retries in the run so far).

### Open arena and environment failures (`arena`, `tests/Arena.hpp`)

Movement cases used to run on a pinned spot (de_nuke Outside: 1,767 units clear ahead, but only
150-240 to the sides), and the player ran into walls: failures that said nothing about the SDK.
`arena` puts the player where nothing but the feature can go wrong, and tells the rest apart.

How the spot is chosen (each time `arena` runs; a search takes ~1 spot per tick, 3 ms a tick):

1. Candidates: the spot that passed last on this map (session cache) and the map's list in
   `tests/Arena.hpp` `kCands` (de_nuke: the rage spot and 400 / 800 units along its line; de_dust2 and
   de_mirage: rough positions from memory, unverified). None is trusted: each is checked with the
   engine's traces (below) every time.
2. Without one that passes, a search: rings 320 units apart out to 2,560 around the player, the
   script's spot and the candidates, each point traced from 700 units above (roofs: "on top of the
   map") and from near the seed's height. The spot with the largest clearance wins (it stops early at
   one as open as the check can see). Under half the radius anywhere: ENV "no open area".
3. The check (`Arena::Evaluate`, geometry only: the bullet mask without players / hitboxes, plus the
   camera mask with 0x10, taken to be player clip, so invisible clip walls around roofs count;
   `arena_clip=0`: bullets only): a floor (a 32-unit box traced down), flat (4 rays at 24 units within
   12: normal z > ~0.9), 150 units free above the head, then in 16 directions the first wall (boxes
   at foot height 20-48, above step height, and head height 44-72) and the first floor gap / step /
   rise over 48 (probes every 96 units). Clearance = the smallest of the 16; the view yaw = the most
   open direction.
4. After the teleport (`setpos` / `setang`, `sv_cheats 1` is sent): standing there 8 ticks, then 1 s
   (the first time per spot and session; 0.25 s after) without damage, a fall or sliding off.
   Otherwise the spot is never used again this session and the next is taken (4 rejects: ENV).
   Trigger_hurt / out-of-bounds volumes are not traced: this watch is what catches them.

The line: `[test] arena: de_nuke (x y z) clear=NNN u, yaw Y with NNN u (wanted R, reach N), from the
candidate|cache|search, N spot(s) checked` (`WARNING ... arena_ok 0` when only 0.5-1 x the radius was
found: it is used, the leash just re-centres more). `verbose=1` prints every candidate.

Leash (while a movement condition is on): when the player gets within 150 units (0.4 x on small
arenas) of the cleared edge in its direction from the centre, or a box trace along the velocity
finds geometry within 100 + 0.15 x speed units, it is put back half the clearance behind the centre
(opposite its heading), at the same height above the floor, view and keys unchanged. The next 6 ticks
are left out of the per-tick samples and the jump chain is cut (no jump gain / grounded run across
it); `arena_resets` counts them, `[test] arena: re-centred (...)` logs them.

Environment problems, checked every tick while the arena is on in a case (not for 16 ticks after a
teleport): world damage or death, a fall below the arena floor, a wall (speed halved in a tick with
geometry within 32 units ahead), stuck (move keys held on the ground, ragebot off, no movement for 1 s),
the placed bot's head hidden by geometry for 1.5 s while the ragebot runs, a bot that `place` can't
put down in 6 s, more than `arena_maxresets` (25) re-centres in a case, and `arena` finding no spot.
Each logs `[ENV] <case>: <reason>`; the case starts again in the arena with its checks so far
dropped (up to `envretries=N`, default 2); after that it is reported `ENV`: no checks, `ENV` in the
case table, `env=1` in the DONE line, run.py exit code 5. Its remaining `set` / `cmd` / `leash` /
`botmove` / `mimic` / condition on-off lines still run, so the next case starts as the script meant.
Outside a case the run stops as ENV. Feature metrics that are wrong stay `FAIL`, never retried.

Used by the movement cases of `strafe.txt`, `velgraph.txt` (900 around, 1,600 along the view),
`fixes.txt` (`spares_*`, 600), `cond.txt`, `rage_jump.txt`, `rage_runshoot.txt` (300 around, the bot
`$dist` + 64 along it; `arena off` before their standing / bot cases), and `arena.txt` (the arena
itself: placed with `arena_clear >= radius`, then 3 s of W + bhop + auto-strafe with few re-centres
and no retry). The wallbang scripts (`aw_*.txt`) keep their walls: no arena there.

### Server truth and exact prediction (`truth.txt`)

Offline the listen server runs inside cs2.exe, so what it prints about each shot reaches the
SDK through tier0's logging system (`engine/ServerLog.hpp`: a logging listener, a lock-free
line ring, a parser on the game thread; unregistered at the end of the run and on eject).
`truth on` turns on `weapon_accuracy_logging 1` (per bullet: inaccuracy, spread, speed, seed),
`sv_csgo_shoot_assert_lagcompensation_error 1` + `sv_csgo_shoot_lagcompensation_max_error 0` +
`log_verbosity Shooting detailed` (lag-comp head / origin / angle differences, shoot-position
mismatch, lag-comp fallback to target time) and `cl_lagcompensation_test_auto_target 1`.

`features/ShotLog.hpp` pairs each server line with a press (oldest first) and predicts each
press exactly: the seed (SHA1 of the 0.5 deg bucketed sent pitch / yaw and the tick,
`engine/Seed.hpp`, never tier0's shared random stream), the spread draws, the shot-tick
inaccuracy, the target's capsules. So a case checks "predicted == actual" per shot
(`expect_agree`) instead of a hit-rate floor (30 shots, 1 allowed: a bug in >= 10 % of shots
still fails 82 % of runs), a failure names the shot, and every miss gets a class from the
server (first match): `nofire` (no server line), `seed` (server seed != predicted),
`accuracy` (inaccuracy / spread off by > max(5e-4, 5 %)), `eye` (shoot position mismatch),
`lagcomp_time` (fallback / clamp), `pose_angle` (abs angle diff > 1 deg: the resolver class),
`pose_position` (> 0.25 u), `pose_anim` (head > 0.5 u with origin and angles equal),
`predicted` (the prediction said miss: spread, expected), `hitbox` (none of these). With truth
on a shot resolves 2 ticks after its server line (not 16); a hit that comes later turns it
back (`late_hits`). `cmd weapon_accuracy_nospread 1` in a script tells the prediction there is
no spread. Without truth the old reasons stay.

The ragebot side: `rage_seedhc` ("Exact seed hit chance") uses the press tick's own bullet
instead of 128 samples (hit = press, miss = hold; `rage_seedwait` 1-2: when no tick that far
ahead hits either, the samples decide), and a teleport guard holds fire for 3 ticks after a
target's origin jumps > 64 u or it (re)appears (`tp_held`). Separately, after the local
player's own teleport (> 32 u sideways in a tick) the press waits until a tick's speed
comes out as predicted (`self_tp_waits`; checked first, so a press is counted once).

`truth.txt` cases: `truth_plumb` (AK, spread: every shot has its line, seeds match,
inaccuracy within 5e-4, no fallback, 19/20 agree), `still` (no spread: 30/30, head diff <=
0.25), `bot_strafe` / `bot_walk` / `bot_crouch`, `aa_1..3` (the bot mimics our anti-aim
yaw: backward / jitter / spin; `pose_angle` 0), `mimic_jump`, `teleport` (shot while it lands:
the guard held, no press within 3 ticks), `seed_ak` / `seed_ssg` (spread on: predicted ==
actual), `seedhc_ssg` (`rage_seedhc` on: every press a predicted hit, >= 9/10 hits). Unverified in game (the first run settles them): the echo probe reaching the
listener, the head-check lines per shot (`lc_checked`), the seed inputs (a mismatch logs the
tick / angle / digest variant that matches), `bot_mimic` / `bot_strafe` behaviour.

More per case (`tests/Script.hpp` `Sample` / `Compute` / `Metric`):

- player, once per tick (`mark` restarts them): `air_ticks` / `air_frac`, `duck_ticks` / `duck_frac` (eye
  height < 56), `walking_ticks` / `walking_frac` (`m_bIsWalking`), `takeoffs`, `landings`, `alive_ticks`,
  `speed_max`, `speed_avg`, `speed_ratio_max` (x max speed), `dir_err_avg` / `dir_err_max` (deg,
  velocity heading vs the held move keys relative to the real view yaw, ground ticks >= 50 u/s, not
  with strafe / circle; -1 = no such tick), `along_speed_avg` (u/s along that line), `dir_n` (ticks); the bot: `bot_duck_frac`, `bot_air_frac`,
  `bot_speed_max`, `bot_dmg` (health lost, a death = what it had left), `bot_deaths`; now: `bot_hp`,
  `bot_armor`, `bot_visible` (hitbox centres visible from the eye);
- auto-strafe (`Movement::Strafe`), sampled on the tick after a strafed tick (`mark` restarts them):
  `strafe_ticks`, `strafe_segs_avg` / `_min` (segments of the plan sent), `steps_max` (steps in the
  command after it, all features), `dv2_air_avg` / `_min` / `_n` (d(speed^2) per whole air tick),
  `air_dir_err_avg` / `_max` (deg, velocity heading vs the held move keys relative to the real view yaw,
  none held, or `strafe_follow` 1: the view; air ticks >= 50 u/s, not with strafe / circle), `strafe_model_err_max` (|predicted -
  read| speed after a strafed tick); per jump (a takeoff: ground -> air, or straight out of the air when
  vz rises > 150 u/s in a tick: the bhop jumped at a mid-tick landing): `jumps`, `jump_gain_avg` / `_min`
  (takeoff speed - the previous takeoff speed), `takeoff_speed_last`, `ground_ticks_max` / `_avg`
  (grounded ticks before each takeoff but the first); counters: `gate_fail` (commands failing the local
  copy of the server's step check), `strafe_starved` (no step object for the plan), `strafe_yields`
  (ragebot movement / attack ticks); -1 / -9999 = no such tick / jump; the step-object pool
  (`Movement::g_strafePool` / `g_strafeCapped`): `strafe_pool_capped` (strafed ticks with fewer segments
  than wanted because the slot had too few spare step objects: the strafer never allocates, and an
  unfocused run with only W / jump steps keeps the pool at 1-4), `strafe_free_ticks` (not capped),
  `strafe_uncapped_short` (not capped, yet fewer segments than wanted: a planning failure),
  `strafe_segs_min_free`, `strafe_pool_unused` (fewer segments than min(spare objects, wanted)),
  `strafe_pool_min` / `_avg` / `_max`; each strafing case prints a `strafe:` line with them and a
  histogram of spare objects per tick;
- ragebot counters since the case started: `tick_held` (takeoff / landing ticks held), `air_held`,
  `fallbacks`, `air_stop_ticks`, `slow_ticks`; `model_err_max` / `_avg` / `_n` (`Ragebot::g_acc.modelErr`);
  slow walk `slow_speed_max` / `slow_speed_ticks` (speed after 10+ ticks of the slow plan in a row),
  `walk_held_after` (IN_SPEED in the command now);
- per press (presses are seen through `Ragebot::g_shotSeq`, also when made in a later CreateMove call of
  the tick): `takeoff_presses` / `landing_presses` (ground -> air / air -> ground over the press tick),
  `airnext_presses`, `window_presses` / `air_nowindow` (airborne after the tick with the predicted air
  term <= 0.001 / above), `pspeed_max`, `pspeed_ratio_max` (the speed after the tick the ragebot
  predicted, x max), `pspeed_err_max` (|predicted - real| speed after the press tick), `fallback_presses`,
  `wall_presses`, `open_presses`, `pred_dmg_min` / `_max`; `verbose=1` prints every press at the case end;
- per shot (ShotLog): `air_shots`, `air_hits`, `wall_shots`, `wall_hits`, `wall_misses` (= `misses.wall`,
  not in `misses.occlusion`), autowall prediction vs the health lost on hits that did not kill:
  `aw_err_max`, `aw_err_avg`, `aw_err_n`, `aw_err_le1`, `aw_signed_avg` (the case end prints `pred/got`
  per shot);
- autowall now, eye -> the bot's head / chest capsule centre: `aw_ok`, `aw_head`, `aw_chest`
  (`Autowall::Damage`), `aw_open_*` (`OpenDamage`, the formula), `aw_ratio_*` (chain / formula),
  `aw_walls_*`, `aw_hg_*` (hitgroup hit), `aw_us` (us per call), `aw_fuzz` (500 random rays, still on);
- visuals: `hitfx_spawned`, `hitfx_extra` (events - hits), `hitfx_merged`, `hitfx_dmg` (sum of the events'
  damage), `hitfx_dmg_diff` (vs `bot_dmg`), `hitfx_multi`; `pen_state` (0 hidden, 1 red, 2 yellow,
  3 green), `pen_dmg`, `pen_walls`, `pen_runs`, `pen_<state>_ticks`, `pen_vs_aw_chest`; `tp_zoom`,
  `tp_zoom_min` / `_max`, `tp_leaving`, `tp_leaving_ticks`; `tp_cam` (the camera distance written now, 0 in
  first person), `tp_cam_min` (its minimum over the case's ticks with third person on, -1 none),
  `tp_off_ticks` (ticks with third person on but not applied: first person); `esp_drawn` /
  `esp_mates_drawn` (players the ESP drew in its last frame / of them on our team; scripts `esp_team.txt`,
  `tp_mate.txt`);
- skins (`features/Skins.hpp`, `tests/ScriptSkins.hpp`, script `skins.txt`): `skins_ready`, `skins_sigs` /
  `skins_sigs_total` (signatures that matched exactly once / needed), `skins_knife_ok`, `skins_gloves_ok`,
  `skins_mask_ok`, `skins_econ_ok` + `skins_kits` (paint kits read from the econ schema); read back now:
  `skins_active_def`, `skins_active_kit` (paint kit attribute 6 of the active weapon's item view, -1 none),
  `skins_active_fallback` (its m_nFallbackPaintKit), `skins_knife_def` / `skins_knife_kit`,
  `skins_glove_def` / `skins_glove_kit`; since the injection: `skins_applies`, `skins_knife_applies`,
  `skins_glove_applies`, `skins_faults` (exceptions caught), `skins_runs`. Per-gun skins are one text
  setting: `set skin_weapons 7:282:0.01:0;61:504:0.05:12;` (`<def>:<kit>:<wear>:<seed>;`).
- chams (`features/Chams.hpp`): draw entries drawn with our material since the case start / `mark`:
  `chams_enemy_draws`, `chams_team_draws`, `chams_xqz_draws` (the through-walls pass); now:
  `chams_draws_frame` (entries in the last frame), `chams_hooked`, `chams_material_ok` (1 made, -1 failed,
  0 not yet), `chams_owner_ok` (a draw's owner handle matched a player pawn), `chams_active`,
  `chams_entities` / `chams_enemies` / `chams_mates` (players in the hook's snapshot); overlay:
  `chams_ov_draws` / `chams_ov_xqz_draws` (entries the overlay drew over, visible / through walls) and
  `chams_orig_draws` (entries drawn with their own material: chams off, overlay on) since the mark,
  `chams_ov_col_changes`, now `chams_ov_passes`, `chams_ov_ok` (the selected overlay available),
  `chams_ovs_ok` (overlays available), `chams_ov_col_r/g/b`; textures: `chams_tex_check` (binding
  layout verified), `chams_textures_ok` (every texture of the drawn materials loaded now, no error
  texture), `chams_tex_missing` (textures found missing since the mark). Test hook (not a setting):
  `set chams_test_missing 1` makes the overlay a material whose texture does not exist (must be
  found missing and never drawn), `2` the same with a fallback that loads (the fallback draws),
  `3` a missing texture other than `g_tColor` / `g_tMask1` (`g_tMask2`: only that material is
  unavailable). More test hooks: `chams_test_noflat 1` (the Flat material counts as unavailable:
  its styles off, the overlay still draws), `chams_test_slow 1` (remade material pairs read "still
  loading" for 1 s). All three are 0 at every script start. Remakes: `chams_remake_live` (remade
  pairs that replaced the drawn one) and `chams_pairs_made` (material pairs made) since the mark;
  absolute since the injection (no mark, T44 B6/B7): `chams_pairs_total`, `chams_remade_total`, and
  `chams_pairs_at_case` (pairs made before the case started);
  `chams_remake_pending` (remade pairs waiting for their textures now). Layout checks:
  `chams_color_ok` (1 the draw entry colour read FF FF FF FF on players, -1 not: chams off),
  `chams_owner_fail` (the owner handle not found in time: chams off), `chams_layers` /
  `chams_views` (distinct layer / view arguments of the draws we painted, last frame),
  `chams_layers_other` (of those, layers not the colour pass CsgoForward: 0; a player is drawn in
  5-7 layers a frame, depth / shadow ones pass through).

### Movement stability (`stability.txt`, `[stab]` lines)

Every movement case (one with jumps or strafed ticks) ends with one line, also in run.py's summary:

```
[stab] dir: gain+ 100.0% | jumps kept 100% (9) | model +-2u 100.0% | cv 0.21 | lost 0% | ground 1.8% | drop max 0.0 u/s (-) | dir p95 3.1 | wish p95 0.1 max 0.1 (477) | STABLE
```

The numbers stop at the case's `bhop off` or first `expect` (the last landing without a jump after it is
not the movement under test). Metrics (`tests/Script.hpp` `StabCompute`, -1 = no such tick / jump):

| Metric | What | STABLE needs |
|---|---|---|
| `stab_gain_pct` | % of whole air ticks (no landing / takeoff in them) whose d(speed^2) > 0 | >= 95 (strafing) |
| `stab_kept_pct` | % of jumps whose next takeoff keeps >= 98 % of the takeoff speed | >= 95 (strafing: W-only hops settle ~140 u/s, +-4 a jump) |
| `stab_model_pct` | % of strafed air ticks within 2 u/s of the strafer's own model | >= 95 (strafing) |
| `stab_lost_pct` | % of jumps grounded 2+ ticks (a lost bhop) | <= 5 (strafing) |
| `stab_drop_max` | the largest one-tick speed loss (a takeoff the game scales down to its bhop cap, knife 286 u/s, is counted apart) | <= 20 u/s |
| `stab_dir_p95` | air heading vs view + keys, 95th percentile (deg) | <= 10 (strafing) |
| `stab_cv` | std / mean of d(speed^2) per strafed air tick | <= 1 (strafing) |
| `stab_wish_p95` / `_max` / `_n` | one-segment ticks: the velocity change's direction vs the planned wish (deg) | <= 5 (strafing, 10+ ticks) |
| `stab_ground_pct`, `stab_jumps` | % of ticks on the ground; jumps measured (>= 2 needed) | |
| `stab_stable` | 1 STABLE / 0 UNSTABLE | |

UNSTABLE names the failing numbers; every case of `stability.txt` checks `stab_stable == 1`, so it
FAILS (not ENV: only the arena's environment detectors make a case ENV). The case end also prints
`<case> stability: N whole air ticks, M without gain (by the strafer's reason the tick before: ...)`.
`verbose=2` prints each takeoff (speed before / after, heading, the sent yaw).

`stability.txt` (8 s a case, knife, bhop + W in the arena): none, dir, sub, dir_aa / sub_aa (anti-aim
jitter 90), dir_turn / sub_turn (the view turning 1.5 deg a tick), dir_follow (A held, `strafe_follow` 1).
`stability_spin.txt`: anti-aim spin, an open issue (takeoffs come out under the bhop cap on a quarter to a
third of the jumps, before and after the strafer fixes; see the script). `yawref.txt`: the step yaw
deltas count from this command's base yaw (test hook `set strafe_yaw_ref 0|1`; 1 = the previous
command's, the control: 90 / 20 / 3 deg off with jitter 90 / spin 20 / a 3 deg-a-tick turn).

### Feature scripts

Measured 2026-12-04 (de_nuke spot, AK unless said; walls found with `wallspot` and pinned:
thin = yaw -90.7, 8 units at 1,056; thick = yaw -94.7, 131 units at 937).

| Script | What it checks | Measured |
|---|---|---|
| `aa_hold_fire.txt` | anti-aim and the strafer with Mouse 1 / Mouse 2 held (`features/AttackTick.hpp`): AWP / Deagle attack held after their shot (walking, bhop + Subtick / Directional strafe), knife slashing, AUG scoped and USP-S silencer with attack2 held. Anti-aim applied on >= 90 % of the ticks (95 % with attack2, which never steps it aside: `aa_yield_ticks` 0; knife >= 75 %), no fire with anti-aim applied around it (`aa_fire_fake` 0), strafer STABLE numbers as without a button, camera never moved. Metrics `aa_ticks`, `aa_active_pct`, `aa_yield_ticks`, `aa_fires`, `aa_fire_fake` (`tests/ScriptCounters.hpp`, since the case start / `mark`) | not yet run |
| `aw_static.txt` | open air 300 / 800 / 1500: chain == formula within 0.5 %, hitgroup 1 / 2, no walls; the client reads the replicated `mp_damage_scale_*`; thin wall 0 < pred < open; thick wall 0; 500 random rays | ratio 1.0002-1.0023; scales x0.05 -> 6.78 = 135.6 x 0.05; thin: 23 % of open (head 32.4, chest 8.1); 22-39 us per call |
| `aw_fire.txt` | through the thin wall, nospread, one hitbox: every hit's prediction vs the health lost (scales head x0.1 / body x0.25); wallbang AK / AWP (spread on, min damage 10): presses, hits, misses `wall` not `occlusion`; thick wall: 0 presses and AK fire held on the bot does no damage; thin: held fire does; min damage = pred + 5: 0 presses, pred - 5: presses; legs only with min damage 50: no autowall call at all (`rage_aw_skip_dmg`), no press | chest pred 2.06 -> 2/3, head 3.29 -> 3/4 (max error 0.94, mean 0.40-0.43); wallbang AK 9/15, AWP 4/5 |
| `rage_fast.txt` | ragebot speed / reliability: AK at 800, per-decision cost <= 150 us and nofire <= 5 %; AK at 1500, hc 50: the 2D hit chance within 2 points of the 3D one on every call; the R8 revolver: no press (not a ragebot gun). Run after `aw_fire.txt` + `rage_quick` | |
| `rage_jump.txt` | shot-tick model error standing / running / jumping; AK / Deagle / AWP jumping: no air shot, no press on takeoff / landing (held: `tick_held`); scoped SSG jumping / bhop / hc 0: air shots in the apex window, predicted and real speed under 0.34 x max; slow walk; BetterPoint fallback at 1500 | model error 0 (8e-8 jumping); AK / Deagle / AWP 0 presses in 20 s, ~50 takeoff / landing holds |
| `rage_runshoot.txt` | running / strafing / walking AK (Quick, Full) and Deagle: every press judged and every shot under 0.34 x max, binomial floors | |
| `rage_targets.txt` | standing / crouching / walking bot (bots can't jump from the console) | |
| `rage_aa_target.txt` | the ragebot vs anti-aim poses (T53), head only, multipoint off / on, 800 / 1500: (a) facing us pitch 0, (b) backward + pitch down, (c) backward, (d) facing us pitch down, (e) jitter around backward + down. Pose: the bot mimics us with our anti-aim on, then `mimic off` and our anti-aim off before any shot (a mimicking bot faces us on our press ticks); each case checks the pose at the presses (`press_pitch_*`, `press_yaw_rel_*`). Per case an AA line: head / body hits, `body_first` (by group), `aw_body_first`, `group_rejects`. Params `wpn` (deagle / ssg08), `ns` (1 nospread, 0 spread + hit chance `hc`), `shots`; `cfg.dbg.rage_anygroup=1` runs the old rule | not yet measured (see below) |
| `rage_aa_neck.txt` | the ragebot's neck points (T64), SSG 08 scoped, 800 / 1500: control (neck only, facing us: the neck line meets the head first, kept as a head shot), backward + pitch down with neck only (hold fire) and head + neck, multipoint off / on. Per case the AA line with `neck_presses` and `body_first` (must be 0). Params `wpn`, `ns`, `hc`, `half`, `wait`; `cfg.dbg.rage_anygroup=1` runs the old rule | see below |
| `rage_neck_dmg.txt` | neck damage (T64): damage scales 1, nospread, 800 u, the bot facing us with its pitch up (the neck line meets the neck first), SSG 08 / AK-47, no armor / kevlar + helmet, neck vs chest vs head, each shot at full health. `drop_<group>_n/_min/_max/_kill` (health drop per hit by the group the line met first), `aw_err_max` (the neck prediction). Measured 2026-12-08: neck = chest (SSG 85/85, armored 72-73; AK 34-35, armored 27), the head kills; the engine's trace reports a neck hit as group 2 (chest) | all pass |
| `rage_backtrack.txt` | backtrack (T69, `features/Records.hpp`): truth on, AK at 800, no spread, hc 0, auto-stop off. `walk_off` / `walk_on`: the bot walks its route, backtrack off vs on (default rules), hits / presses to compare, no record press with it off; `walk_force` (`dbg.bt_force`): the oldest record with a visible point (~12 ticks behind a walking bot) is shot: age 4-13 ticks, every press's history entry written (`bt_applied`, no `bt_apply_fail`), the check fields moved, the server lag-compensated to the record (`bt_lc_head_max` <= 1, `bt_lc_pos_max` <= 0.5, no target-time fallback) and hit rate >= 90 %; `bt_ms50`: `rage_bt_ms 50`, no record older than 3 ticks; `peek_strafe` (`dbg.bt_peek`, the bot strafing): only records shot, still >= 90 % hits; `peek_off`: the same with backtrack off, no press; `teleport`: re-placing the bot throws its records away (`bt_teleports`); `still`: a standing bot, default rules: none of its records shot (`bt_presses` 0, `bt_still` >= 1; `Records::Still`). The case's backtrack line: `backtrack: N/P presses at a record (age a..b, avg t), fired F hit H \| picks applied fail \| truth: lc_head max, pos max, fallback` | not yet run |
| `strafe.txt` | auto-strafe, knife, bhop + W from standing, 3 s per case: off (no gain), Directional (every air tick gains, d(v^2) >= 400 a tick, heading within 5 deg of the view, 1 segment, <= 11 steps, no grounded tick per landing, step check passes, model error <= 2 u/s), Subtick 8 (no fewer than 8 segments on a tick the step pool did not cap, >= 1.5 on average, >= 480 a tick), Directional with anti-aim Backward +22.5 (same gain), turn W -> A (heading within 8 deg) | |
| `chams.txt` | chams: hook verified and materials made; an enemy bot in front drawn with our material (no team / XQZ draws); a team mate in view not drawn with `chams_team` 0, drawn with 1; flat / shaded / glow each draw; the bot behind the thin wall (`bot_visible` 0) drawn by the XQZ pass; still drawn after `bot_kill` + respawn; nothing drawn when off | ~30 entries a frame per bot (9,400-9,600 in 1 s), the same through the wall |
| `chams_disc.txt` | chams on through a map change (de_nuke -> de_dust2), then `disconnect` (sent as cleanup: the run needs ticks to end) | see below |
| `chams_mats.txt` | chams materials: all 9 styles available and each draws the enemy bot; Flat paints the set colour; Pulse / Rainbow / Rim colour changes every frame when animated, stands still at speed 0 (pulse the primary colour, rainbow grey at saturation 0 + brightness 0.5, rim = the rim colour); a new speed / scale / rim width remakes the layer materials and they still draw; a remake still loading (test hook) replaces the drawn pair only once loaded, one pending per material; Galaxy's three passes through the wall (XQZ); nothing drawn when off | ~300 colour changes a second animated |
| `chams_overlay.txt` | chams textures and overlays: texture check verified, all 9 styles and 6 overlays available with every texture loaded; chams off + each overlay: the model's own material, then the overlay; each overlay over each style; pulse / rainbow overlay colour changes every frame, steady at speed 0, glow = colour x intensity; a new overlay speed remakes the galaxy / energy overlay materials; overlay through walls (chams off) draws the bot behind the thin wall; overlay off = no overlay draws; test hook: a missing texture found and never drawn (the style still draws), with a fallback the fallback draws; a missing `g_tMask2` takes only its own material away; Flat unavailable (test hook): the overlay still draws | 390 checks pass in ~75 s |
| `bonediff.txt` | client vs server bones / head hitbox of a posed bot (T66), no shots: standing facing / backward / down (facing, pitch down) / back_down / side / side_down (backward + 90) / jit (jitter, mimic on); moving: mv_facing / mv_back_down (the bot mimics us walking A / D), walk (its own route). Checks only that the measurement ran and the server has the pose (`bd_ok`, `bd_n`, `bd_mismatch`, `bd_sv_head_height`, `bd_sv_pitch`, `bd_sv_yaw_rel`); the distances are the result. Params `dist`, `hold`, `jit` | not yet run |
| `shotlog.txt` | online log (`[olog]` lines): per case its shot / hit / miss / no-fire lines equal the shot log's presses / hits / misses / nofire (`olog_*_err == 0`), a header was written; (a) AK at a standing bot, (b) Deagle at a bot looking backward + pitch down | not yet run |
| `vis.txt` | hit feedback events = hits, damage = health lost (kills too), stacking; pen crosshair green / yellow at the thin wall (damage within 3 % of `Autowall::Damage`), red at the floor, hidden at the sky / knife; third-person zoom out and back in | |


Chams survival (map change, disconnect, eject while drawing): `set` outside a run changes the
player's own config, so chams stay on between runs and across the disconnect (the runs
themselves start from the defaults and turn chams on with their own `set`), and the next run
loads de_nuke from the main menu:

```
python tests/run.py set chams_enabled 1 && python tests/run.py set chams_xqz 1
python tests/run.py scripts/chams_disc.txt scripts/chams.txt scripts/chams_mats.txt scripts/chams_overlay.txt   # map change + disconnect + reload
python tests/run.py --eject && python tests/run.py scripts/chams.txt   # unload while drawing, reinject
```

Measured 2026-12-05: both runs pass, `unload: all hooks returned` with chams drawing, `unloaded.txt`
`result=ok`, the game keeps running.

World eject (features/World.hpp; `world.txt` checks on / off / restore inside one run): night and
tint turned on outside a run, eject, then the reinjected copy checks nothing marked is left
(every float World writes carries a marker in its low mantissa bits; `world_pp_marked`,
`world_leftover`, `world_pp_leftover` must be 0):

```
python tests/run.py scripts/world.txt
python tests/run.py set world_night 1 && python tests/run.py set world_tint 1
python tests/run.py --eject && python tests/run.py scripts/world_eject.txt
```

Not run yet.

Anti-aim target metrics (`rage_aa_target.txt`, T53): `bot_pitch` / `bot_yaw_rel` (now: the bot's
eye pitch, + = down, and how far its eye yaw is off the bot -> us line, 0 facing us, 180 its back to
us), `bot_pitch_min` / `_max`, `bot_yaw_rel_min` / `_max` (over the case's sampled ticks, from `mark`),
`press_pitch_min` / `_max`, `press_yaw_rel_min` / `_max` (at the presses), `head_presses` (presses
aimed at the head), `neck_presses` (aimed at the neck), `body_first` (of the head / neck presses, the
ones whose eye -> point line enters a body group other than the aimed one first on the client
capsules of the press tick: the bullet registers that group; the head and "none" don't count), `body_first_n`
(the same count, 0 instead of "unavailable" when there was no head / neck press: hold-fire cases), `enemy_bots` / `mate_bots` (live
bots on the other team / ours now), `drop_<head|neck|chest|stomach>_<n|kill|min|max>` (health drop
per hit that did not kill / kills, by the group the press's line met first; the case's "drop by
first group" line), `aw_first_n` /
`aw_body_first` (head presses only: the engine's trace reports a neck hit as group 2, chest; the AA
line lists the engine's groups for head and neck presses) (the same by the engine's own trace: `Autowall::Damage`'s hitgroup of the first
target record, open-air head presses), `body_hits` (hits - head - killed), `group_rejects`
(`Ragebot::g_groupRejects`: head points the ragebot dropped because their line meets another group
first). The case's AA line: `head H/N  body B  killed K  body_first F/P (head .. chest .. neck ..)
aw_body_first ..  group_rejects ..  pose pitch lo..hi yaw_rel lo..hi`.

Ragebot rule behind it (`features/Ragebot.hpp`, "the aimed hit group"): a head point counts only when
the line to it meets the head capsule first (`GroupOk`; a wallbang head point only when the engine's
hitgroup is the head), and the hit chance / exact seed of a head point count only the spread rays
whose first capsule is the head (`HitChanceWith` / `SeedHits`, `aimGroup`). Body points take any
group, with the damage of the group met first. Neck points (T64) follow the same rule, except that a
neck line meeting the head first is kept (a head shot; the neck capsule is nearly enclosed by the
head and the chest), and a spread ray of a neck point also counts when it meets the head or a hitbox
that is on first (`LineGroupOk` / `FirstOk`). `dbg.rage_anygroup 1` (test switch) restores the old
rule (any capsule) for a baseline in the same build.

Backtrack metrics (`rage_backtrack.txt`, T69; `tests/ScriptBacktrack.hpp`, its own chain outside
`Script.hpp`'s, C1061). Per case, the case's presses paired with `Records`' shot ring by press tick:
`bt_on` (`rage_backtrack` now), `bt_presses` (presses at an older record, age > 0) / `bt_live_presses`
(the rest), `bt_shots` / `bt_hits` / `bt_misses` / `bt_hitrate` (of the record presses that fired; the
server's hit counter), `bt_age_min` / `_max` / `_avg` (ticks behind the live record, render time).
Counters since the case start: `bt_nolive` (record looks with no visible live point), `bt_picks`
(decisions that went to a record), `bt_applied` / `bt_apply_fail` (presses whose attack history entry
did / did not get the record's timing), `bt_check_moved` (presses whose lag-comp check fields were
moved to the record: truth on only), `bt_teleports` (record histories thrown away for a jump > 64
units), `bt_still` (record looks that skipped records of a target standing where it is now), `bt_evals` / `bt_traces` (records looked at, traces spent), `bt_age_seen` (oldest usable
record seen). Now: `bt_records` (records held for the first enemy bot). Server truth (truth on):
`bt_truth_n`, `bt_lc_head_max` / `bt_lc_pos_max` (the server's lag-compensated head / origin vs the
record: the press moves the client's check fields by the record's offset from the live pose, so ~0 =
the server rewound to the record; a shot with no "Head pos diff" line counts 0), `bt_lc_fallback`
(record shots lag-compensated by target time / clamped to `sv_maxunlag` instead of the history
entry), `live_lc_head_max` (the same head check over the live presses). Records are taken only while
the ragebot runs (the tests turn it on during `fire`). Truth-based prediction checks (`expect_agree`,
`misses.*` classes) use the live capsules: not meaningful for record presses. With `rage_backtrack`
on by default, older scripts can now get record presses where the live scan had no visible head
(e.g. `truth.txt` `expect_agree` on walking bots): set `rage_backtrack 0` there for the old behaviour.

Counters (`tests/ScriptCounters.hpp`, since the case start): `ground0_pct` (% of the measured
jumps re-jumped with no grounded tick; unavailable with none), `jump_cancels` (ragebot presses
taken back because a jump appeared on a later call), `user_strips` (ticks the player's own attack
was stripped), `seed_tick_diff` (presses whose attack player_tick differed from client_tick),
`fb_traces` (ragebot fallback traces), `gate_dropped` / `gate_unfixable` (subtick steps the step
gate dropped / commands it could not fix), `truth_other` (truth on: server records fired by
another player, skipped by the shot pairing; counted since the run's shot log reset).
### Client vs server bones (`bonediff.txt`, `tests/BoneDiff.hpp`, T66)

Online most ragebot misses were "resolver" misses (our seed said hit, the server said miss). The
ragebot aims at the model's own hitboxes on the CLIENT's bones; `bonediff on` measures how far those
are from the SERVER's. Offline the listen server runs in cs2.exe, so its pawns are read straight
from server.dll's memory: read-only, every read SEH-guarded, only while a script has `bonediff on`.

- Server pawn: engine2 `GameResourceServiceServerV001` -> its CGameEntitySystem, at the offset where
  `GameResourceServiceClientV001` holds the client's (found by scanning the client service for
  `client + dwEntityList`; not found: 0x58, logged). Identity chunks as on the client (+0x10, 512 x
  0x70); the slot's handle must hold the index and the entity must point back at its identity. The
  index is the client pawn's. A sample whose server origin is more than 64 units from the client's
  counts as `bd_mismatch` and is left out.
- Server fields from the server.dll schema scope: `CBaseEntity::m_CBodyComponent` ->
  `CBodyComponent::m_pSceneNode` (the CSkeletonInstance), `CSkeletonInstance::m_modelState` /
  `m_nHitboxSet`, `CModelState::m_hModel`, `CGameSceneNode::m_vecAbsOrigin`,
  `CBaseEntity::m_flSimulationTime`, `CCSPlayerPawn::m_angEyeAngles`. The bone array (not a schema
  field) is as far below `m_hModel` as on the client (0x80 vs 0xA0). The offsets are logged as
  `[bonediff]` lines at the first `bonediff on`.
- Bones by name (head_0, neck_0, pelvis) and the head hitbox (group 1 of the active set) from each
  side's own CModel (`Skeleton::WithModel`), so the same model code reads both.
- Ticks: each sample stores the server snapshot under its sim tick (`m_flSimulationTime` x 64). The
  client bones are the ones the ragebot uses (last rendered frame, interpolated). Compared with:
  **net** = the server snapshot of the client's latest networked sim tick; **best** = the closest
  server snapshot within +-8 ticks (and its tick offset: how far the client's bones lag); **live** =
  the server's newest.

Metrics (per case, from `mark`; NaN = nothing measured, `expect` fails it as unavailable):
`bd_ok` (server reader up), `bd_samples`, `bd_n` (samples at the networked tick), `bd_fail` (a side
not readable / the bot dead on the server), `bd_mismatch`, `bd_net_miss` (no server snapshot of the
client's tick), `bd_stale` (server sim tick and origin moved, its head bone did not: the server did
not refresh its bones), `bd_head_avg` / `_max`, `bd_neck_avg` / `_max`, `bd_pelvis_avg` / `_max`
(net, units), `bd_best_head_avg` / `_max`, `bd_lag_avg` (best tick - networked tick),
`bd_live_head_avg`, `bd_head_fwd` / `_right` / `_up` (mean client - server head offset in the bot's
frame: its server eye yaw), `bd_head_in_pct` (% of samples whose client head capsule centre lies
inside the server's head capsule), `bd_head_out_max` (the farthest it lay outside), `bd_eye_pitch_diff_avg`
/ `_max`, `bd_eye_yaw_diff_avg` / `_max` (client vs server `m_angEyeAngles`), `bd_sv_pitch`,
`bd_sv_yaw_rel` (the server's eye pitch and yaw off the bot -> us line, averages), `bd_sv_head_height`
(server head bone above its origin: a sanity check that the server bones are world-space). The case's
`[bonediff]` line has all of them.

Tick poses (T76, `features/TickPose.hpp`): every bonediff sample also reads the enemy pawn's own
hitbox history (the game's per-sim-tick hitbox transforms, newest entry) and compares it with the
server snapshot of that entry's tick: `bd_tp_n` / `bd_tp_fail` / `bd_tp_miss`, `bd_tp_head_avg` /
`_max` (head bone), `bd_tp_cap_avg` / `_max` (head capsule centre; `bd_cap_avg` / `_max` is the same
for the old rendered pose at the networked tick: the like-for-like pair), `bd_tp_head_in_pct`,
`bd_tp_best_head_avg` / `bd_tp_lag_avg` (closest server snapshot within +-8 ticks and its offset:
non-zero = the history key is off), `bd_tp_age_avg` (networked tick - entry tick), `bd_tp_ok`.

Tick-pose ragebot metrics (`rage_tickpose`, `rage_tp_timing`; `tests/ScriptBacktrack.hpp`, A/B cases
`tp_*` in `rage_backtrack.txt` and `f_tp*_t*` in `rage_aa_target.txt`): `bt_tp_on` / `bt_tp_ok`,
`bt_tp_captures`, `bt_tp_stale`, `bt_tp_gaps`, `bt_tp_fail`, `bt_tp_timed` (presses with render tick =
sim tick + 1, fraction 0), `bt_tp_live_shots` (live presses at the target's own tick record),
`bt_prio_picks` (records where the target fired / pitched up), `bt_aw` / `bt_aw_hits` (record
autowall, engine override on), `bt_ovr_sets` / `bt_ovr_busy`, `bt_render_diff` (render time - the
sv_interp0 interp time of our history entries), and for the live presses `live_shots`, `live_hits`,
`live_hitrate`, `live_truth_n`, `live_lc_head_avg` (next to `live_lc_head_max`). Test switch
`dbg.tp_override 0` keeps the engine hitbox override off (traces meet the rendered pose).

The parser is `tests/ScriptParse.hpp` (no game code: it can be compiled and checked on its
own), the verbs `tests/Script.hpp`. A new verb: its name and usage in `kVerbs`, its argument
check in `Expander::Check`, its action in `Script::Exec`, its timeout in `TimeoutOf`. ShotLog
keeps 1,024 presses after a `setup`.

## Movement / visuals checks (T41)

C++ scenarios in `tests/ScenariosMoveVis.hpp` (namespace `Tests::MoveVis`) and scripts. Limits marked
**provisional** have not been measured in game yet: each has its reason below, and the first in-game
run settles them (change the limit and its comment together).

| Check | Where | Limit | |
|---|---|---|---|
| bhop: % of landings re-jumped with no extra ground tick, standing (jump held in place) | `bhop_long` mode `stand` | >= 50 % of 50+ landings, none grounded 3+ | provisional: 3 of 5 measured (bhop, 2026-12-04) |
| the same, W + auto-strafe Directional | `bhop_long` mode `strafe` | >= 95 %, none 3+ | provisional: the stability table's lost bhops <= 5 % |
| grounded ticks per landing histogram (0 / 1 / 2 / 3 / 4+), extra ticks per landing | `bhop_long` | printed | |
| auto-strafe gain per whole air tick / the air-acceleration maximum | `strafe_theory` (dir, sub) | mean >= 0.90, 10th percentile >= 0.80, max <= 1.03 | provisional |
| the strafer's wishspeed is the knife's | `strafe_theory` | 249-251 | |
| straight line with no direction key (W run-up, then bhop only) | `strafe.txt` case `nokey` | heading mean <= 5 deg, p95 <= 10, every air tick gains | p95 from the stability table |
| slow walk under 0.30 x max with a target in sight (no fire) | `slowwalk.txt` `ak_w` / `ak_ad` / `deagle_w` | `slow_speed_max` <= 66.0 (AK) / 70.5 (Deagle) u/s | rage_jump.txt's `slowcap` (0.30 x max + 1.5) |
| slow walk controls: off, or no target: full speed | `slowwalk.txt` `off` / `notarget` | `speed_ratio_max` >= 0.9 | |
| ladder / pool / stairs with bhop + strafe, anti-aim, both vs off | `move_env` | reached the goal in <= 1.25 x the off time + 0.25 s | provisional |
| ESP box bottom / centre on the projected feet, head bone in the top 20 % | `esp_align` (300 / 800 / 1500 u) | tol max(4 px, 8 % of the box height) | provisional |
| ESP name centred above the box, health bar with the bot's health (also after 100 -> 63), drawn origin not stale | `esp_align` | 1 px; exact; 2 units | |
| no box on a dead or dormant pawn | `esp_align` (`dead`, `dormant=x,y,z`, every frame sampled) | 0 | |
| chams materials made per injection | `chams_leak.txt` `load` | <= 16 pairs | provisional: MatCount (13 + 3 test materials) |
| chams style / overlay switching makes no material, 3 cycles | `chams_leak.txt` `styles_1..3` | 0 pairs | |
| chams baked-setting change (Galaxy speed 1 -> 2 -> 1), 3 cycles | `chams_leak.txt` `remake_1..3` | <= 4 pairs a cycle, none pending | 2 layer pairs per change (chams_mats.txt) |
| chams remakes capped | `chams_leak.txt` `cap` | <= 64 (`kMaxRemade`) | |
| our Present work per frame, every visual on | `vis_cost` | <= 300 us; visuals' share <= 250 us | provisional: the frame budget (debug/Profile.hpp) |
| frame time, every visual on vs off | `vis_cost` | <= 1.15 x off + 1 ms | provisional |

### `bhop_long`

Knife. Modes (`modes=stand,strafe`): `stand` = jump held in place with the bhop (`Movement::g_testHold`),
until `landings` (50) landings; `strafe` = W + jump + auto-strafe Directional in bursts of `burst` s (4) along
a lane: the most open of 72 directions (5 deg) with `lane` (1,100) units clear, from the move spot (de_nuke `1210 -1968 -352`, the user's pick, T43: 1,164 units along yaw 90 measured; `spot=x,y,z` moves it, `spot=here` stays where the player stands; `bhop` starts there too) (hull path:
eye and knee height, centre and +-16 to the sides), else, on de_nuke, the rage spot. A burst ends before the
lane does, at a wall (a one-tick speed loss > 30 %) or after `burst` s; the player goes back to the start and
the next one begins (up to 60). Per landing, as the `bhop` scenario samples it: grounded ticks between two
takeoffs. 1 = a perfect re-jump (the jump went out on the first command after the landing: no tick began on
the ground with friction), 0 = jumped at a mid-tick landing; each tick more is an extra ground tick. A
burst's first takeoff starts a new chain (no landing spans two bursts); a landing still grounded 3+ ticks
when a burst ends counts as missed. The `stand` floor is binomial (T44 D1): T43 measured 36 of 50 landings
re-jumped with no extra ground tick (72 %, histogram 0:0 1:36 2:14); the floor is the least k with
P(X < k) <= 0.001 for X ~ Binomial(n, 0.72), n the landings measured: 26 of 50 = 52 %. A real 72 % fails
it 1 run in 1,000; a drop to ~45 % fails it most runs. `stand_p` / `stand_alpha` change it, `stand_min=<pct>`
sets a flat floor; `strafe_min` (95) the strafe one.

### `strafe_theory`

Theory (Source `AirAccelerate`; `features/Movement.hpp` "Physics"; `strafe/NOTES.txt`, which that comment
cites, is not in the repo, so it is derived in `tests/ScenariosMoveVis.hpp`): per movement segment of 1/n tick
`a = 12 (sv_airaccelerate) x wishspeed x friction / 64 / n`, `cap = min(wishspeed, 30)`; the best wish angle
gives `d(v^2) = cap^2` if `a >= cap`, else `2 cap a - a^2`, at any speed above `cap - a` (~18-30 u/s): the
maximum depends on wishspeed, friction and n, not on the speed (the report still splits the ratio by speed:
< 300, 300-400, 400+). Tick maximum = n x that (566 / 686 for 1 / 8 segments while hopping, friction 0.25;
900 / 2538 at friction 1). The strafer keeps 1.5 u/s of margin (`kStrafeMargin`), which alone gives
`(57 - a) / (60 - a)` of the maximum: 0.94 at friction 0.25, one segment: hence the mean floor 0.90.
Sampled like `tests/Script.hpp`: on tick t for a planned (`g_strafeApplied`), whole air tick t - 1 whose
plan ran to the tick's end (`g_sEnd` 1) at >= 50 u/s, with the plan's own `g_sW`, `g_sFric`,
`g_strafeSegs`. Above 1.03 means the server used other inputs than the strafer read. Knife, W + jump, bhop,
bursts as `bhop_long`; `modes=dir,sub`, `steps=8`, `ticks=300` per mode, `avg` / `p10` / `max` limits.

### `env` (the pinned environment, T52)

A self-check to run first in a session (`python tests/run.py env`; `lifecycle.py` runs it at its end).
The pin (above, "Pinned environment") is sent by `Start` like for every run; the SDK has no convar
reader, so the values are read back through what they do. A mismatch is `[ENV]` with what looks wrong,
never a PASS and never a project FAIL (run.py exit code 5):

| Check | Reads | Range (provisional) |
|---|---|---|
| `timescale` | game ticks per wall-clock second over 2 s (`host_timescale 1`, the game not starved) | 54..74 |
| `gravity` | one jump in place: the median vertical-speed change per air tick x 64 (`sv_gravity 800`) | 760..840 u/s^2 |
| `jump` | the first air tick's vertical speed (`sv_jump_impulse 301.99`, less up to a tick of gravity) | 270..310 |
| `bot_join` | an enemy bot is there, or joins within 10 s of `bot_add_ct` / `bot_add_t` (every 2 s) | |
| `bot_move` | told to walk (`bot_ignore_players 1; bot_stop 0`, as `botmove on`) the bot reaches 80 u/s within 8 s; else `[ENV] ... BOTS FROZEN` | >= 80 u/s |

`game_type` / `game_mode` themselves are not read back (no reader; they show through `bot_join` /
`bot_move`). The run's cleanup sets `bot_ignore_players 0` (it is set at the start so a bot does not
shoot the player during the jump).

### `move_env`

On `sdk_testmap_draft` (`tools/testmap/v2`, MovementStrip; loaded when another map is on, `map=` for
another). This branch's scripts have no station names yet, so the coordinates of
`tests/maps/sdk_testmap_draft.stations.txt` are in the scenario (`ladder=` / `pool=` / `stairs=x,y,z,yaw`
move one):

| Station | From | Keys | Goal |
|---|---|---|---|
| `ladder` | `st_move_ladder_bottom` (-704 -6160 0, yaw 270), pitch -30 | W | feet z >= 184 (the 192 tower) |
| `pool` | `st_move_pool_in` (-64 -6144 -72), yaw 0 | W + jump | out over the east rim: x >= 270, z >= -1 |
| `stairs_w` / `stairs_wj` | `st_move_stairs_bottom` (-1952 -6080 0, yaw 0) | W / W + jump | z >= 120 (the 128 platform) |

Feature sets (`sets=`): `off`, `move` (bhop, its key held when the keys jump; auto-strafe Directional), `aa`
(anti-aim pitch down, yaw backward), `all`. Each line prints the time to the goal, the ticks on the ladder
(and with anti-aim active there: `AntiAim` skips ladder movetype), anti-aim and strafed ticks. `off` not
reaching a goal is the station's problem: `[ENV]`, that station's checks skipped. The map not loaded
10 s after `map` (still ticking on the old one: not built / installed) ends the run as ENV, not a FAIL
after 90 s (T44 D2). At the end the map the run started on (or `de_nuke`) is loaded again, which puts the
bots and the freeze time back as the game mode has them (T44 C2).

`aa_water` (T52, its own check per set `aa` / `all`, reported with the `pool` station): a direct check
that anti-aim is OFF in water (`AntiAim::LocalCanAA`, `m_flWaterLevel > 0`). For every finished tick
(`FixChecks` keeps the last command and that tick's camera, water level and `aa_enabled`:
`Tests::g_lastSent`) in water with anti-aim on, the command's sent pitch / yaw must equal the camera's
within 0.5 deg (anti-aim here sends pitch 89 / yaw +180). Fewer than 16 such ticks (the pool not reached)
is `[ENV]`; `m_flWaterLevel` unresolved is a FAIL (anti-aim would have no water check at all).
"In water" is per tick: wet on any CreateMove call of it. At the waterline the client's re-prediction
flips the level within one tick (2026-12-08: 0.008 / 0.016 on the first call, 0.000 on the last, 1-2
ticks of ~160 per pool run), and the sent command is the last call's: anti-aim faked those ticks (a
real 1-tick leak at feet depth). `LocalCanAA` now keeps the whole tick off once a call saw water
(`AntiAim::g_waterTick`). A faked tick is listed (`aa_water: faked tick ...`) with the level of its
calls (first / last / min / max).

### `esp_align`

The rage setup (de_nuke spot, one still bot, test damage scales); cases `ak300` / `ak800` / `ak1500` give
the distances. ESP on (full boxes, bars, names, skeleton). `features/ESP.hpp` has a test-only read hook
(`ESPTest`, `#if SDK_TESTS`; it only records): per frame the box as drawn, the bar's health, the name's
place and size, and the origin / head bone with that frame's view matrix and screen. The scenario projects
the origin and head bone again and compares. The box's bottom edge is the collision box's near bottom
corners, which project below the origin by ~`64 x 720 x 16 / d^2` px on 1080p (8 px at 300 units, 4.8 % of
the box there): hence 8 % of the height. `dormant=x,y,z` moves the bot there for a dormancy check (no default
spot is known to make it dormant: without it, or when the bot never goes dormant, `[ENV]`, T44 B2); `bot_kill`
with respawn off for the dead check: the bot is killed again (up to 3 times) if the warmup brings it back,
and frames count only while the slot has no live pawn (T44 D3). Then `revive`: respawn on, the bot alive
again (kicked and re-added if it does not respawn in 3 s), health 100 for everyone (T44 C3).

Independent reference (T44 B1): the ESP hook's own origin / matrix are no longer the yardstick. The game
thread records per tick the bot's `m_vecAbsOrigin`, its head bone and the view matrix it reads itself
(`dwViewMatrix`); an ESP frame seen at tick T is graded against ticks T-3..T (interpolated, the closest
counts), projected with the game thread's matrix. Per distance, after the still second: a moving second
(the bot moved by `setpos_player` on every tick, 3 units a tick = 192 u/s, back and forth 0-64 units along the
line to us. The bot's own walk was not reliable: with `bot_stop 0` it saw us and stood aiming, 0 / 0 / 23
units, always `[ENV]`; with `bot_ignore_players 1` too it still stood, 0 units in 2.5 s, T50): "not stale" (drawn origin within 2 units of the reference) and the box
on the walking bot (>= 90 %, provisional). A stale origin is several units off per tick of walking, so the
check can fail; a bot that moved < 32 units fails (the test moves it itself). Also: ESP's view matrix == the game thread's.

### `vis_cost`

The rage setup, the bot at 300 units. 1.5 s with every visual on (priming: chams materials made), then
`rounds` (2) x off / on, `secs` (4) s each, the first 0.5 s of each left out. Every visual: ESP (all parts,
visibility colours), glow (team too), chams Galaxy + Galaxy overlay through walls (team too), velocity
graph, pen crosshair, hit markers / numbers. From the profiler: the render thread's `frame` zone (our work
per Present; read every tick, Report's once-a-second reset detected) and its calls per second (the frame
rate). Chams draw inside the game's scene rendering, outside `frame`: only the frame time shows them.
`budget` / `extra` / `ftslack` change the limits. Needs `SDK_PROFILE` (on with the debug console). Both
phases within 3 % of each other AND at a frame cap (the monitor's refresh rate or half of it, or a common
`fps_max` value, within 2 %): the frame-time check is `[ENV]` ("lift the cap: fps_max 0, vsync off"),
not a pass (T44 B9; fps_max itself can't be read: no convar access).

### Missing

- **Fake duck**: not in the SDK (no setting in `Config.hpp`, no code): nothing to check.
- **Station names in scripts** (`spot st_...`): not in this branch, so `move_env` is C++ with the
  coordinates copied. No new stations were needed: ladder, pool and stairs exist on `sdk_testmap_draft`.
- **Eject / reinject inside a run**: a script can't, so the three reinjects of the chams leak check are
  three runs (below).

### Verification plan (in game)

```
python tests/run.py bhop_long strafe_theory               # de_nuke (or any open floor): the lane is found
python tests/run.py scripts/strafe.txt scripts/slowwalk.txt
python tests/run.py move_env                               # loads sdk_testmap_draft (built by tools/testmap/v2, untracked in the main checkout)
python tests/run.py esp_align vis_cost
python tests/run.py --reinject scripts/chams_leak.txt      # three times: each a fresh injection
python tests/run.py --reinject scripts/chams_leak.txt
python tests/run.py --reinject scripts/chams_leak.txt
```

Then per provisional limit: read the printed numbers (`bhop_long` histograms, `strafe_theory` ratios by
speed, `move_env` times, `esp_align` max px errors, `vis_cost` us / ms), set the limit from them with a
margin and write the measurement next to it. `strafe_theory` above 1.03 or a mean far under 0.94 means the
theory's inputs are off (check `sv_airaccelerate`); `move_env` `[ENV]` means the station coordinates moved.
## Why a check failed (`tests/Diag.hpp`)

Every press that did not fire, every miss and every tick a movement case lost speed gets a reason,
counted per case and printed (read-only: nothing here changes a feature; only the `diag` scenario's
probe presses attack itself). Each failing case gets one line with the top 3:

```
[why] ak300: 165/185 presses did not fire: attack_gate 140 (76 %), cooldown 20 (11 %), unknown 5 (3 %)
[why] ak800: 7 misses, diagnosed: punch 2 (29 %)        (the rest: no finer reason than the miss reason)
[why] sub: speed lost on 31 tick(s): landing 12 (39 %), ground_tick 9 (29 %), yaw_budget 6 (19 %); worst tick 81234: 300.1 -> 85.0 u/s (ground_tick, ground -> air, ground run 1; tick before: sent 1, steps 9 (0 borrowed), jump bit 1 step 1@0.00, bhop press ground@0.00, strafer 'ground' segs 8/8 pool 6, aa 0, restores 0, steps dropped 0, alloc short 0)
```

and a failing `expect` / C++ check appends ` -- why: <top 3>` to its FAIL line (scripts: metrics
`nofire*`, `shots`, `presses` -> no-fire reasons; `misses*`, `missdiag.*`, `hitrate`, `hits` -> miss
diagnoses; `stab_*`, `jump_gain*`, `jumps`, `vg_gain*`, `vg_lost*`, `loss*`, `ground_ticks*` -> speed
loss). `[stab] ... UNSTABLE (...)` ends with ` why: <top 3>` too. Script metrics: `nofire.<reason>`,
`missdiag.<reason>`, `loss.<reason>`, `loss_n` (ticks that lost > 0.5 u/s), `loss_worst` (u/s).

What is read, and when (game thread, `Tests::OnCreateMove`, after the ragebot): the press's weapon /
pawn / round state at the press tick and on the 8 ticks after it; the command right after the ragebot
(last call of the tick); the command **as sent** (after anti-aim and the strafer), read at the next
tick's first call through the pointer kept from the press tick (as `Tests::FixChecks` does). Every
read is SEH-guarded; a schema field that is missing reads -1 and its reason is never chosen (the
`[diag] fields:` log line lists the offsets found). Confidence: **high** = read straight from a
networked / predicted field the game itself uses for the decision; **medium** = inferred from a
field whose exact role in the fire path was not checked in the binary; **unverified** = a guess
from timing, kept so it shows instead of `unknown`.

### No-fire reasons (`nofire.<reason>`, first match in this order)

| Reason | Detected by | Fields | Confidence |
|---|---|---|---|
| `freeze` | round in its freeze time at the press or within 8 ticks after | `C_CSGameRules::m_bFreezePeriod` (via the `cs_gamerules` proxy, `Tests::ReadRound`) | high |
| `wait_no_attack` | the pawn waits for attack to be let go (e.g. after a respawn); its own label since T44 R1-5 (was `freeze`) | `C_CSPlayerPawn::m_bWaitForNoAttack` (`waitnoatk` in the detail) | medium |
| `revolver` | the weapon is the R8 (def 64: fires only after a held hammer pull) | item definition index | high |
| `deploy` | the active weapon changed <= 4 ticks before the press or within 8 after it, or the weapon is not ready (`ready` > 0), was deployed <= 96 ticks ago and has not fired since (`m_fLastShotTime` x 64 < the deploy tick), or the anim state is DEPLOY (11) and not ready | weapon pointer per tick, `C_CSWeaponBase::m_nDeployTick` vs the tick base, `m_fLastShotTime`, `m_iWeaponGameplayAnimState` | high (switch), medium (deploy tick / anim) |
| `reload` | reloading at the press or within 8 ticks, the clip is 0, or a RELOAD anim state (800-803) | `m_bInReload`, `C_BasePlayerWeapon::m_iClip1`, anim state | high |
| `anim` | inspect / silencer anim state (1000, 1001, 600, 601), `m_bInspectPending`, or `m_bIsHauledBack` (gun lowered at a wall) | `C_CSWeaponBase` fields | medium (inspect may be cancelled by attack in CS2) |
| `burst` | burst mode on (Glock / FAMAS) and not ready | `m_bBurstMode`, ready | medium |
| `cooldown` | not ready (`ready` > 0: next primary attack tick after the tick base; bolt / cycle time), or on the ready tick with the press step before the ready ratio (`when` < `ratio`) | `m_nNextPrimaryAttackTick`, `m_flNextPrimaryAttackTickRatio`, `CBasePlayerController::m_nTickBase` | high |
| `detect` | the weapon's `m_fLastShotTime` moved within 8 ticks: the client DID fire, ShotLog's next-attack-tick signal missed it (a counting problem, not a shot problem) | `C_CSWeaponBase::m_fLastShotTime` | medium |
| `credit` | a later press within 4 ticks was credited with a fire seen on its own press tick (ShotLog gives a fire to the newest unfired press): the fire was probably this press's | ShotLog fire ticks | **unverified** |
| `unread` | the press tick's sent command could not be read at all (not in the history / a faulting read): nothing about the gate is known. Its own label since T44 R1-3 (was `attack_gate`); `gap` in the detail is set only when that press tick itself was not read. A weapon field whose read faults reads -1 (not 0: a failed clip read is no longer "clip 0" -> `reload`) | the sent command history | n/a |
| `attack_gate` | the command never carried a usable press: the sent command for the press tick was read, and: the press was not in the command after the ragebot (`after_rage 0`), the sent command has neither the bit nor a step (`sent 0`), the step's `when` outside [0, 1), or `attack1_start_history_index` outside the input history (unverified: whether the server rejects those two). NOT the gate (T50): the button bit with no pressed IN_ATTACK step. T44 assumed that acts a tick late; measured (`diag` `bitonly`), the game fires it, so such a press that did not fire is `unknown` | the sent command (`CUserCmd` +0x60 / +0x68, subtick steps, `CSGOUserCmdPB::attack1_start_history_index`, input history) | high (no press in the command), unverified (`when` / history index) |
| `cancelled` | the press was in the command after the ragebot (`after_rage 1`) but the sent command has neither the bit nor a pressed step: something later in CreateMove (anti-aim / strafer / SyncKeys) took it out | the same, two reads | high |
| `server_reject` | (server truth only, `truth on`) the client predicted the shot but the server logged no bullet: counted from fired misses whose truth class is `nofire`; not part of the client `nofire` count | `ShotLog::Shot::tclass` | high (with truth), n/a without |
| `unknown` | none of these: ready, clip, no anim, a press step at a valid time with a history entry was sent, and still no fire | | |

Timing per press (detail): `ready` at the press and `ready after` (ticks after the press until the weapon was
ready, -1 never within 8), `ratio` vs `when` (inside the ready tick), `deploy_ago`, `switch_ago`.

### Miss diagnoses (`missdiag.<reason>`, first match; on top of the miss reason above, which stays as it is)

| Reason | Detected by | Confidence |
|---|---|---|
| `seed` | server truth only: the server's seed differs from the predicted one; prints the angle (deg) between the bullet of the predicted seed and that of the server's (same angles, inaccuracy, spread; `engine/Seed.hpp` Direction). Without truth there is no impact direction to compare with (no `bullet_impact` listener): never chosen | high with truth |
| `lagcomp` | target record age > 13 ticks (sv_maxunlag 0.2 s: our tick base - the target's `m_flSimulationTime` in ticks), the attack's input history entry `player_tick_count - render_tick_count` > 13, or the entry's `target_ent_index` is another entity than the target pawn | medium (unverified: the entity index read at `entity + 0x10 -> identity + 0x10`) |
| `punch` | the RCS punch used at the press vs the punch the predicted shot stored in the weapon (`C_CSWeaponBase` +0x1D9C, not in the schema; T33 measured it equal to `AimPunch::At` on 550 shots), read the tick after the fire, > 0.05 deg either axis. A read that is not finite or over 45 deg counts as unavailable | medium (fixed offset, plausibility-checked) |
| `anim` | the target's `FL_ONGROUND` or `FL_DUCKING` (`m_fFlags` bits 0 / 1) changed from the tick before the press to 2 ticks after: landing / crouch transition | medium |
| `resolver` | the target's eye yaw changed > 15 deg from the press to the miss's resolution. The ragebot has no resolver (no mode / side to report): this is the yaw delta only | medium |
| `lag` | our ping (`CCSPlayerController::m_iPing`) > 100 ms at the press, or a tick without CreateMove within 8 ticks after it. Choke / loss are not read (no net channel access): unavailable | unverified |

`verbose=1` (scripts) prints every miss's numbers: seed error, sim age, render age, entity mismatch, punch diff,
landed / duck, yaw delta, ping, skipped tick.

### Speed-loss reasons (`loss.<reason>`, first match; movement cases)

A tick that lost > 0.5 u/s of 2D speed (a takeoff the game scales to its bhop cap is not a loss), by what
the tick before did (its sent command, the strafer's state, counters over that tick):

| Reason | Detected by | Confidence |
|---|---|---|
| `ground_tick` | the tick started on the ground: friction (the bhop's jump did not come at the landing; the worst tick shows the sent jump bit / step and the bhop mode) | high |
| `landing` | it landed inside the tick (or took off straight from a mid-tick landing): the subtick landing (the strafer's landing cut, the ground part of the tick) | high (that it landed), medium (that the cut is why) |
| `misfit` | no strafe plan fit after the command was edited and it was put back (`Movement::g_strafeRestores` went up) | high |
| `step_alloc` | a step object was missing over the tick (`StepAlloc::g_short` or `UserCmd::g_stepsDropped` went up: counters bumped at the time it happened). T44 R1-2: no longer inferred from yaw deltas on a sent button step (that fired on almost every strafed tick). A counter at StepOntoFree / StepRetime themselves needs `engine/UserCmd.hpp`, outside this change: those borrows show only when the allocator miss (`g_short`) that precedes them does | medium |
| `aa_key_remap` | anti-aim applied on the tick (its next-tick key mapping) | medium (it ran; not that it caused the loss) |
| `yaw_budget` | strafed with fewer segments than wanted (`g_strafeCapped` / segs < want), or not strafed for lack of steps (`no steps` / `landing`) | high |
| `wish_clamp` | strafed, and the speed came out > 2 u/s under the strafer's own model (the server used another wish / clamp than planned) | unverified |
| `off` | the strafer did not run (strafe off, no jump, the ragebot owned the tick, attack pressed) | high |
| `unknown` | none of these, or the tick before was not read (no `[diag]` data for it) | |

The worst tick (the largest loss, the same tick as `stab_drop_max` when > 0.5) prints the speed before / after,
ground / air, the ground run, and the tick before's sent command (steps, borrowed steps, jump bit / step time),
the bhop mode, the strafer's state, anti-aim and the counters.

### `diag` (the self check)

`python tests/run.py diag [freeze=0] [gate=0]`: no bot; setup and the return to warmup wait until the warmup restart's own freeze time is over (~7-11 s even with `mp_freezetime 0`, T43); aims at the floor; a probe press = attack pressed on one
tick (value + changed + a step at 0 + the history entry, `UserCmd::Cmd::Press`) and let go on the next, judged
fired when the weapon's next attack tick moved within 4 ticks. Every case probes 3 times and checks the
majority label (T44 R1-14; each probe prints `<case> probe i/3: <label>`). The probe's release goes out on
the first tick at or after its release tick (not only exactly the next one), and `Diag::Stop` / `Finish`
let a pressed probe go the Hold way (T44 #11). Checks: `control` (AK out and ready) fired;
`deploy` (the Deagle selected, the probe the tick after it is active) -> `deploy`; `deploy_tick` (the same switch, the probe `deploy_wait` (16)
ticks after it, past the 4-tick switch window) -> `deploy` through the `m_nDeployTick` path (`Diag::DeployByTick`;
T44 R1-4: the first case passed by construction); `reload` (`sv_infinite_ammo 2`,
the clip tapped empty, the probe 20 ticks later while it reloads) -> `reload`; `freeze` (`mp_warmup_end;
mp_freezetime 4; mp_restartgame 1`, the probe 16 ticks into the freeze time) -> `freeze`; `bitonly`
(`dbg.no_spares` + `dbg.no_alloc`, and the dbg mouse step skipped: the command has no step object for the
press, so it goes out as the attack bit alone) -> `fired`, with the sent command read and no attack step in
it. This was the T44 `gate` case wanting `attack_gate`; it failed `fired` 3/3 (T50): the game fires a
bit-only press, so that premise and the label's claim were dropped. `gate` (`Diag::g_probeDrop`: the probe's
press recorded but left out of the command, the way a press a feature drops before the command goes out
looks) -> `attack_gate` with `after_rage 0`. No way is known to make the server refuse a press that did go
out (`when` outside [0, 1) and the history index are unverified), so this is the only tested path of the
label. `gate=0` skips both. Leaves the
server in warmup with `sv_infinite_ammo 1` and `mp_freezetime 0`.

## Adding a scenario

1. Write `BuildX(Run& r)` in `tests/Scenarios.hpp`: push steps
   `{ "name", [](Run& r) -> Res { ... }, timeoutMs }`. A step is called once per game tick
   until it returns `Next`; `Wait` = call again next tick (fails after `timeoutMs`);
   `Fail` (or `r.Failf("why")`) stops the run. `r.First()` is true on a step's first call,
   `r.StepMs()` is the time in the step, `r.Goto(i)` jumps.
2. In a step: `r.ctx` is the call's `TickContext` (engine/TickContext.hpp: local pawn,
   eye, view, weapon, the command as `r.ctx->cmd`), `Hold(...)` holds keys from the next
   command on, `r.Cmd("...")` sends a console line, `g_cfg.x = ...` sets the config (the
   player's comes back at the end), `r.Out(...)` prints and goes into the result file,
   `r.AddCheck(pass, "...")` is a check line, `r.Param("key", "default")` reads
   `key=value` from the request. State shared between steps goes in a
   `std::make_shared<...>()` captured by the lambdas. `r.cleanup` lists console lines
   sent at the end, also after a failure.
3. Add it to `BuildScenario` and `ScenarioList`, and to the table above.

Steps run on the game thread inside CreateMove, after the ragebot: never block or sleep
in one, return `Wait` instead.

## Robustness / coverage checks (T42)

C++ scenarios in `tests/ScenariosRobust.hpp` (included by `tests/Scenarios.hpp`), the lifecycle
driver `tests/lifecycle.py` and its two scripts (`scripts/life_map.txt`, `scripts/life_disc.txt`).
Limits marked *provisional* have not been measured in game yet: the first runs settle them (change
the number in the code / the option default and drop the word).

| Name | Time | What it checks |
|---|---|---|
| `sanity` | < 1 s | Everything the SDK resolved at injection, one `[PASS]` / `[FAIL]` line per item: the 5 client globals (signature, not the built-in default, inside client.dll's data), every `SchemaTable` field (resolved, the schema still says the same, 0 < offset < 0x10000), every field the modules ask the schema for themselves (ragebot, autowall, shot log, aim punch, the runner's freeze-time fields; the value the module holds = the schema's now), the tests' hard-coded `m_hMyWeapons` 0x48, the modules' signature results (trace, AimPunch wrapper + shot-time GetAimPunch, StepAlloc, ragebot spread getters / auto-stop / shot-tick accuracy, autowall, skeleton, third person, chams, console, game state), the CreateMove hook, and the interfaces (`SchemaSystem_001`, `Source2EngineToClient001`, `VMaterialSystem2_001`, asked again; the schema scope ready). Prints client.dll's PE time stamp / image size. **Run it first after every CS2 update.** |
| `perf` | ~20 s | Our own CreateMove (`tick` profiler zone) and Present (`frame` zone) time, average and worst per call, per case: `idle` (the defaults), `visuals` (ESP, glow, chams, hit markers, pen crosshair, velocity graph), `rage` (ragebot on, no autofire). Plus every other zone's average / worst in the log line |
| `legit` | ~20 s | The legit aimbot (`features/Aimbot.hpp`) against one still bot: acts inside its FOV, never faster than its smoothing, reaches the target, not when off / key up / outside the FOV / the ragebot on |
| `life_probe` | ~2 s | The hooks are live (CreateMove, Present, OverrideView call counts over 1.5 s; WndProc: in our module = PASS; another module subclassed after us (T44 D5): a VK_F24 down / up sent to the window must reach our handler (`Input::Presses`), `[INFO]` line + PASS, else `[ENV]`; chams hook installed; game ticks) and a `life:` line with the process memory and our counters. Run by `lifecycle.py` |
| `cfg_roundtrip` | < 1 s | Two more steps: `migrate` and `menu_roundtrip` (below) |

Skins: **not implemented** (ROADMAP "Skins S0-S8" all open; no skin code in `features/`), so there is
no `skins` scenario. When S2 lands: the weapon entity's paint kit / model after `give`, after
`mp_restartgame 1` and after a drop / pick-up.

### `sanity`

`python tests/run.py sanity`. Reads what the modules recorded at injection (the `[offsets]`,
`[schema]`, `[ragebot]`, `[autowall]`, `[aimpunch]`, ... lines) and asks the schema system again for
every field. Signatures are not scanned again: a hooked function's first bytes are our jump now, and
the record is what the features use. `StepAlloc` resolves lazily ("at the first need"); the scenario
resolves it if nothing did yet. Every missing item FAILs, optional ones too (a missing optional field
means a feature runs degraded: after an update that is worth knowing). The last line:
`sanity: N items, M missing`.

### `perf`

Zones from `debug/Profile.hpp`, followed across its once-a-second report reset (sampled every tick: a
counter that goes down was reset). The average is exact (calls lost at a reset are lost from both the
sum and the count); the worst is taken from the first reset seen in the case (before that the zone's
max may hold a spike from before the case; if no reset is seen the line says so). The test panel's
own time (`testoverlay` zone) is taken off the frame average; `overlay=0` removes it entirely.
Each case: `warm` seconds (default 1) after its settings go on, then up to 3 s until the profiler's
next reset of both the tick and frame zones (T44 B8: the first, partial second is not sampled; the
tracks restart there, so the worst is clean), then `secs` (default 5) sampled.
`cases=idle,visuals,rage`; the limits can be overridden: `tick_avg=`, `tick_max=`, `frame_avg=`,
`frame_max=` (all cases). Needs `SDK_PROFILE` (on with the debug console) and one enemy bot (added).

| Check | Limit | Why |
|---|---|---|
| CreateMove avg per call, idle / visuals | 100 us | ROADMAP Phase 5 / EXPECTATIONS.md budget |
| CreateMove avg per call, rage | 150 us, provisional | decisions measured 24-32 us each (`dec us`) on top of the idle work |
| CreateMove worst call, idle / visuals | 1000 us, provisional | 1/16 of a 15.6 ms tick: no idle feature should stall that long |
| CreateMove worst call, rage | 4000 us, provisional | autowall scans; a quarter of a tick |
| Present avg per frame (test panel off) | 300 us | ROADMAP Phase 5 budget |
| Present worst frame | 4000 us, provisional | over half of a 144 Hz frame (6.9 ms) is a visible hitch |
| calls sampled | >= 32 CreateMove/s, >= 10 frames/s | the hooks ran at all (one call per 64 Hz tick at least; the runner keeps >= 25 fps unfocused) |

### `legit`

Setup: one enemy bot (`bot_kick` first), `bot_stop`, `bot_dont_shoot`; from where you stand the first
direction with `dist` + 32 units clear (the view yaw first, then 45 deg steps); the bot `dist` (default
400) in front, still for 600 ms. Per case the view goes `off` degrees (yaw) from the aim point
(`Aimbot::AimPoint`: the head, or the visible part) with `setang`, then the key is "held" for `ms`
(default 1500). The key: CS2 is unfocused during a run, so the real key never reads down; the test hook
`Aimbot::g_testKeyUntil` (`#if SDK_TESTS`, like `Movement::g_testHold`) counts the key as held until
that time, renewed every tick, so it lapses 150 ms after a run stops however it stops; `Finish` also
sets it to 0 (T44 A3). Cleanup (T44 C1, `perf` too): `bot_kick; bot_stop 0; bot_dont_shoot 0`, respawn
off again, `mp_ignore_round_win_conditions 0`, `mp_autoteambalance 1; mp_limitteams 2`.

| Case | Setting | Checks |
|---|---|---|
| `off` | aimbot off, key held, 3 deg off | no aimed call, camera moved < 0.05 deg |
| `nokey` | on, key up | the same |
| `smooth1` / `smooth8` / `smooth20` | FOV 5 / 10 / 10, smooth 1 / 8 / 20, 3 / 4 / 8 deg off | starts inside the FOV; aimed; ends within 0.5 deg; never faster than the smoothing; never away from the target |
| `outside` | FOV 5, 9 deg off | no aimed call, camera still |
| `rage_on` | the ragebot on too (no autofire) | no aimed call, camera still: the ragebot replaces it |

The smoothing bound: each CreateMove call moves the view by 1 - (1 - 1/smooth)^(64 dt) of what is left
(dt = real time since its last call, 1/64 on a hold's first call), so after a real time T at least
e0 x (1 - 1/smooth)^(64 T + 1) must be left. Checked every tick from the hold's start (cumulative: the
aimbot's per-call windows do not line up with the ticks), with 5 % on the exponent and 0.1 deg for the
head's idle sway. 0.5 deg "reached" and 0.05 deg "camera still": the bot's head sways a few hundredths
of a degree at 400 units; setang lands within 0.2 (provisional, all of them). `cases=` picks some.

### Lifecycle loop (`tests/lifecycle.py`)

```
python tests/lifecycle.py [loops=10] [home=de_nuke] [other=de_dust2] [--timeout=S]
                          [--max-private-mb=150] [--max-ws-mb=400] [--max-slope-mb=8]
```

Drives `tests/run.py` (never injects or ejects by itself, never launches CS2). Per loop: map change
(`scripts/life_map.txt to=<other|home>`, alternating) -> disconnect (`scripts/life_disc.txt`, the
`disconnect` is its cleanup; then it waits until `state.txt` leaves `InMap`) -> reconnect
(`life_probe map=<home>`: the DLL loads the map from the main menu, then the probe) -> eject
(`run.py --eject`) -> reinject (`run.py life_probe`: run.py injects the build again, the probe checks
the hooks) -> cs2.exe private bytes and working set, read from the script (they survive the eject).
After every step: the same cs2.exe pid is still alive (`[FAIL] ... the game died or restarted`, exit
code 3) and run.py's exit code is 0 (the SDK answered and the probe passed). A failed eject or
reinject stops the loop at once with exit code 3 and the summary so far (T44 D4: the next loop would
not test a fresh injection). "The game left the map" fails when `state.txt` has no state for this pid
(T44 B10: unknown is not proof). Loop 0 (a probe before the
first eject) is printed only. Exit code: 0 pass, 1 a check failed, 2 no CS2 / bad usage, 3 crash.

Game mode (T52): every map the loop loads goes through the DLL (`life_map.txt`'s `map`, the reconnect's
main-menu load), which sends `game_type 0; game_mode 1` in front of `map`, and every probe run applies
the pinned environment first. After the loops `run.py env` puts the pinned values back and reads them back;
its exit code must be 0: an `[ENV]` there (exit 5, e.g. bots frozen) fails the lifecycle, since that is
the state the loop left (2026-12-07: bots stopped walking / joining after this loop).

| Check | Limit | Why |
|---|---|---|
| private bytes growth, loop 1 -> N | < 150 MB, provisional | a leaked copy of our state per reinject (ImGui context + font atlas, ~5-10 MB) over 10 loops is 50-100 MB; the game's map-load churn is the margin |
| private bytes slope (least squares, loops 1..N) | < 8 MB per loop, provisional | about one leaked ImGui context a loop |
| working set growth | < 400 MB, provisional | noisier: the OS trims, the game streams |

The `life:` line of each probe also prints our own counters (`steps_made`: step objects StepAlloc
made, `chams_pairs`: material pairs made, `console_cmds`); they start from 0 at every injection.

### Config migration (`cfg_roundtrip` steps `migrate` and `menu_roundtrip`)

`config/ConfigIO.hpp` writes `"version": 1` but never reads it: a profile loads by starting from the
defaults and taking every known key of the right type. `migrate` writes profiles by hand and loads them:

- a version 0 profile with 4 known fields, 5 unknown ones (number, array, string, bool, null) and 3 of
  the wrong type (`"glow_range": "500"`, `"esp_boxes": 0`, a 3-value colour): the 4 set, every missing
  field at its default, the rest ignored;
- a version 99 profile with every current field and two unknown ones: every field as written;
- a profile without `"version"`: loads;
- refused whole with the current settings untouched (no half load): truncated, empty, not an object,
  a nested object (the parser is flat-only: a future build that nests a value makes the whole file
  unreadable here), an array of strings, trailing garbage.

`menu_roundtrip`: every field in `CFG_FIELDS` changed (bool flipped, int / float moved, colour
moved, text set), put into the menu's ranges (`Sanitize`), saved, the config reset to the defaults,
loaded: every field back exactly (and the serialized text equal). Checks that >= half the fields
really differ from their defaults (else the comparison says little). New fields are covered with no
change. Both steps delete their throwaway profiles (`zz_test_migrate`, `zz_test_menu`).
