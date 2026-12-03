# Expectations for the first in-game run

Written before any in-game test. Treat everything under "Confidence" as a guess to be confirmed or killed by the debug console.

## What the console should show on a healthy run

1. On injection: `injected`, then `client.dll at 0x...`, then `swapchain vtable=...`, then `SDL3.dll=... rel=... hide=...` with no zero pointers, then `hooks installed`.
2. Within a frame or two: `first Present: ... wndproc_hooked=yes`. If this never appears, the Present hook is not firing.
3. Once per second, four `INFO` lines. In a match with bots/players you want:
   - `entlist` non-null, `controllers` > 0, `pawns` > 0
   - `local_pawn` non-null, `hp` 1..100, `team` 2 or 3
   - `viewmatrix_abs_sum` clearly above 0, `on_screen` > 0 when someone is in view
   - `head_bones_ok` equal to `alive_others`
4. In the main menu (no map loaded): `local_pawn=0x0` and a WARN about no local pawn. This is normal.

The first WARN line tells you which layer broke; layers are checked in dependency order.

## Confidence by feature

| Piece | Confidence | Why |
|---|---|---|
| DX11 Present hook + ImGui draws | High | Same vtable technique as before; it already drew a menu |
| Menu look, tabs, Inter font | High | Pure ImGui; only risk is a compile/asset issue |
| Client offsets (`dwEntityList`, `dwLocalPlayerPawn`, `dwViewMatrix`, ...) | High, but only until the next game update | Straight from a2x/cs2-dumper, hex verified. Any CS2 patch makes them stale. |
| Schema offsets (`m_iHealth` 0x34C, `m_iTeamNum` 0x3E7, `m_hPlayerPawn` 0x92C, scene node 0x330, abs origin 0xC8) | High, same caveat | From the dumper's `client_dll.hpp` |
| Mouse release via SDL3 hooks | Medium | Correct API per SDL3's exports, but never run. Calling SDL from the render thread is unusual. |
| Entity chunk lookup `list + 0x10 + 8*(idx>>9)`, stride 0x78 | Medium | Matches common public code, but I changed it from the old formula without testing |
| Box ESP + health bar | Medium | Depends on the two rows above plus W2S |
| Skeleton ESP | Low | Bone array at `modelState + 0x80` is NOT in the schema, and bone indices are a guess per model |
| Glow | Medium-low | Field offsets are from the schema, but CS2 may need the glow to be re-asserted each frame, and `m_iGlowType = 3` is from memory |
| Aimbot | Low | Writes `dwViewAngles` directly; see below |

## What I expect to break, in likely order

1. **Skeleton looks like spaghetti or is missing.** The bone array offset and indices (head=5, etc.) are unverified. Boxes and health bars should still work, and `head_bones_ok` will show 0.
2. **Glow does nothing or flickers.** The game may overwrite the glow properties every frame, or the glow type value may be wrong. The console cannot detect this; you have to look.
3. **Aimbot jitters, does nothing, or fights the game.** CS2 uses subtick input, so the view angles at `dwViewAngles` may be rewritten from the input system each tick. If the camera does not move at all, writing there is not enough and the right approach is to modify the usercmd in a CreateMove hook (the CUserCMD structs are already in `interfaces/`). Pitch/yaw sign conventions may also be flipped, which shows up as aiming at the opposite side.
4. **Mouse still moves the camera with the menu open.** The cursor may appear but the camera still rotates, if the game reads input some other way than SDL relative mode. The console prints the SDL focus window on each open/close; if that pointer is `0x0`, the release call was skipped.
5. **Names show the literal word "player".** Name rendering is still a placeholder. The offset exists (`m_iszPlayerName` 0x6FC on the controller) but is not used yet.
6. **Everything is empty after a CS2 update.** Re-run the dumper values into `offsets/offsets.hpp` and `features/EntityList.hpp`.

## Things that could crash the game

- Writing to stale pointers (glow, aimbot) is not SEH-guarded; only reads are. A wrong glow offset can corrupt memory rather than fail quietly.
- Ejecting with INSERT while a hook is mid-call. There is a 200 ms drain delay, but it is not a guarantee.
- The console window has its close button removed on purpose: closing it would kill CS2.

## Risk you should be aware of

This is an internal cheat. Running it on VAC-secured servers or matchmaking risks a ban. Test in offline or bot matches (`-insecure`).

## How to report back

Paste the console output from one healthy second (the four INFO lines plus any WARN) and say which of ESP boxes, skeleton, glow, aimbot, menu mouse did or did not work. That is enough to pinpoint which row of the table above was wrong.
