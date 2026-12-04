# Expectations for the first in-game run

Written before any in-game test. Treat everything under "Confidence" as a guess to be confirmed or killed by the debug console.

> **Update 2026-12-04:** Phase 0 is done: every item was confirmed in game (see ROADMAP.md,
> Phase 0). The console checklist below is still how to read a run. The confidence table
> and "what I expect to break" were updated where the code changed since (aimbot via
> CreateMove, visibility via the hit entity, clean unload); the rest is the original guess,
> kept for reference.

## What the console should show on a healthy run

1. On injection: `injected`, then `client.dll at 0x...`, then:
   - five `[offsets]` lines, each `same via ...`, ending `OK [offsets] 5/5 resolved, all equal the built-in defaults`. After a game update some may say `CHANGED` (fine: the scan found the new place) or `DEFAULT (signature failed)` (that global is now a guess).
   - `OK [schema] client.dll scope=... class layout: 2026 ...` then `OK [schema] 30/30 field offsets resolved, all equal the built-in defaults`. Any `moved 0x.. -> 0x..` line is the schema correcting a stale offset.
   - `OK [trace] TraceShape=client+0xA19830 ... fraction@+0xAC hit_entity@+0x8`.
   - `swapchain vtable=...`, `SDL3.dll=... rel=... hide=...` with no zero pointers, `[tp] ready`, `[createmove] hooked`, then `hooks installed`.
2. Within a frame or two: `first Present: ... wndproc_hooked=yes`. If this never appears, the Present hook is not firing.
3. Once per second, four `INFO` lines. In a match with bots/players you want:
   - `entlist` non-null, `controllers` > 0, `pawns` > 0
   - `local_pawn` non-null, `hp` 1..100, `team` 2 or 3
   - `viewmatrix_abs_sum` clearly above 0, `on_screen` > 0 when someone is in view
   - `head_bones_ok` equal to `alive_others`
   - `cache players=N alive=M` with M equal to `alive_others`; `offsets=5/5 schema=30/30 trace=ok`
   - with ESP "Visible check" or aimbot "Visible only" on: `vis checked` equal to the alive enemies (plus alive teammates if the aimbot's or ragebot's team check is off) and `age` under ~50 ms. Teammates are skipped when nothing uses them; each player is re-traced at most every 30 ms. The `vis parts` line shows each player's best visible body part (`00` = hidden). `calls` keeps rising. `visible` changes as people walk behind walls.
   - `prof render: frame Nus (max M) | cache .. debug .. aimbot .. glow .. esp .. menu .. imgui ..`, `prof game: tick ..` and `prof view: thirdperson ..`: average and worst microseconds per frame / tick for our own code. Budget: `frame` under 300, `tick` under 100. The game's own Present / CreateMove are not included.
4. In the main menu (no map loaded): `local_pawn=0x0` and a WARN about no local pawn. This is normal.
5. About 10 seconds after you're in a match with other players: a block starting
   `==== Phase 0 self-test` with one `[PASS]` / `[FAIL]` / `[WAIT]` / `[CHECK]` line per
   Phase 0 item. Press **HOME** to run it again, e.g. after turning on glow or "Visible check".
   - `[WAIT]` just means "not testable yet" (no bots alive, feature off); the line says what to do.
   - `[CHECK]` means the numbers look right and the rest needs your eyes (does glow show, does `visible` drop behind a wall).

The first WARN line tells you which layer broke; layers are checked in dependency order.

## Confidence by feature

| Piece | Confidence | Why |
|---|---|---|
| DX11 Present hook + ImGui draws | High | Same vtable technique as before; it already drew a menu |
| Menu look, tabs, Inter font | High | Pure ImGui; only risk is a compile/asset issue |
| Client offsets (`dwEntityList`, `dwLocalPlayerPawn`, `dwViewMatrix`, ...) | High, but only until the next game update | Straight from a2x/cs2-dumper, hex verified. Any CS2 patch makes them stale. |
| Schema offsets (`m_iHealth` 0x34C, `m_iTeamNum` 0x3E7, `m_hPlayerPawn` 0x92C, scene node 0x330, abs origin 0xC8) | High, same caveat | From the dumper's `client_dll.hpp` |
| Mouse release via SDL3 hooks | Medium | Correct API per SDL3's exports, but never run. Calling SDL from the render thread is unusual. |
| Entity chunk lookup `list + 0x10 + 8*(idx>>9)`, stride 0x70 | Medium | Matches common public code, but I changed it from the old formula without testing |
| Box ESP + health bar | Medium | Depends on the two rows above plus W2S |
| Skeleton ESP | Medium-high | Bone array (`modelState + 0x80`, 32-byte entries) matches the game's own bone lookup; indices read from all 78 agent skeletons. `CHEST` was wrong (weapon pivot) and is fixed. The self-test checks the pose in game |
| Glow | Medium-low | Field offsets are from the schema, but CS2 may reset the glow every frame, and `m_iGlowType = 3` is from memory. The self-test now measures whether our values survive a frame |
| Aimbot | Confirmed | Runs per tick in CreateMove and edits the usercmd (R1); normal and silent mode tested in game |
| Ragebot | Confirmed | `features/Ragebot.hpp`: hitscan, hit chance, recoil compensation and auto-stop measured in game by `tests/` (`rage`, `rage_move`, `rage_moving`, `stop_phys`); see ROADMAP Phase 3, Ragebot |
| Runtime offset scan (`offsets/Runtime.hpp`) | High | Every signature was run by the real C++ resolver against the on-disk client.dll (build 2000951): all six resolve to the dumper values, each signature matches once |
| Schema walker | Medium-high | Vtable indices (13, 2) read from schemasystem.dll's disassembly; class/field layout checked on client.dll's schema data. Never run against the live schema system. Fails closed to the built-in offsets |
| Local pawn via controller handle | High | Same path as the game's own GetLocalPawn (client+0x96AC20) |
| Entity cache | High | Same reads as before, done once per frame |
| Visibility check | Confirmed | Bullet mask 0x1C300B stops on player hitboxes; a point is visible when the trace's hit entity is the target pawn (R5). The 24-unit rule is only the fallback when the hit entity offset isn't found |
| Config profiles | High | Round-trip, malformed, partial and overlong files tested natively |

## What I expect to break, in likely order

1. **Skeleton looks like spaghetti or is missing.** Less likely now (both the array and the indices were checked against the game files). If the self-test's bones line FAILs, its reason ("no bone array", "head not above the feet", ...) says which part is wrong. A few failures for players planting, on ladders or dying are normal.
2. **Glow does nothing or flickers.** The self-test's glow line tells the two causes apart: "the game resets our values" (FAIL) means glow must be applied elsewhere (ROADMAP R4); "values stay put" (CHECK) but nothing glows means the glow type or another field is wrong.
3. **(Resolved by R1.)** **Aimbot jitters, does nothing, or fights the game.** CS2 uses subtick input, so the view angles at `dwViewAngles` may be rewritten from the input system each tick. If the camera does not move at all, writing there is not enough and the right approach is to modify the usercmd in a CreateMove hook (the CUserCMD structs are already in `interfaces/`). Pitch/yaw sign conventions may also be flipped, which shows up as aiming at the opposite side.
4. **Mouse still moves the camera with the menu open.** The cursor may appear but the camera still rotates, if the game reads input some other way than SDL relative mode. The console prints the SDL focus window on each open/close; if that pointer is `0x0`, the release call was skipped.
5. **Names are blank or garbled.** Names now come from `m_iszPlayerName` (0x6FC on the controller, schema-resolved) via the entity cache. The END-key slot dump prints the same field, so compare the two.
6. **Everything is empty after a CS2 update.** This should now mostly fix itself (signatures + schema). Check the `[offsets]` / `[schema]` lines: only entries marked `DEFAULT` or `not found` need new values in `offsets/offsets.hpp`, `offsets/Runtime.hpp` (signatures) or `offsets/SchemaTable.hpp`.
7. **ESP colours everyone as hidden / nobody as hidden.** `vis checked=0`: CreateMove isn't running or no consumer is on. Everyone hidden in plain view: check the `[trace]` line for `hit_entity@+0x0` (offset not found, distance rule in use) and paste one `vis parts` line.

## Things that could crash the game

- Writes are SEH-guarded (an invalid address fails quietly), but a wrong offset into a valid object still corrupts that object. The schema walker makes a wrong glow/entity offset much less likely.
- The engine trace is called from CreateMove. If it ever faults, the console prints `[trace] exception inside TraceShape: tracing disabled` and camera collision + visibility switch off instead of crashing.
- Ejecting with INSERT while a hook is mid-call. Fixed by R7: unload waits until no hook is running (up to 10 s) and otherwise stays loaded instead of freeing the DLL.
- The console window has its close button removed on purpose: closing it would kill CS2.

## Risk you should be aware of

This is an internal cheat. Running it on VAC-secured servers or matchmaking risks a ban. Test in offline or bot matches (`-insecure`).

## How to report back

Paste:
1. the start-up lines (`[offsets]`, `[schema]`, `[trace]`),
2. the self-test block (run it once more with HOME after turning on glow and "Visible check"),
3. one second of the regular INFO lines,

and say which of ESP boxes, skeleton, glow, aimbot and menu mouse did or did not work. That is enough to pinpoint which row of the table above was wrong.
