## NGX without DLSS-G support, Reflex without FG, game camera reset for FG (branch claude/h3-dlss, not run live, 2026-12-23)

- D1 fixed: with FG on and DLSS-G not supported (GPU, driver, OS), Streamline does not initialise NGX, but the game's
  NGX Init was still answered "success": no DLSS and no RR. The game's own Init and Shutdown now run there. Rule and tests:
  `common/sl_init_trigger.h` (`ngx_owner`, `forward_game_init`). RTX 40/50 with FG working: unchanged by design.
- D2: `reflex_without_fg=0` (new, restart). 1 loads only Reflex and PCL with `fg=0`; NGX stays with the game. Off by default:
  it puts the swapchain behind Streamline's proxies for players who run without them today. Until qualified, Reflex acts only
  with Frame Generation available, and the launcher text should say so.
- D4: `fg_game_reset=0` (new, live). 1 passes the game's own NGX Reset to DLSS-G for that present. Off by default: the logs show
  Reset=1 only on the first evaluate, so whether the game sets it at dialogue cuts is unknown.
- READY_FOR_LIVE checks:
  - Default keys, FG 2x: `NGX`/RR lines as before, displayed/rendered 2.00, no `forwarded to the game's NGX` line.
  - D1: on an RTX 20/30 with `fg=2`; or on the RTX 5090 with `sl_dev=1` and a `bin\sl_dev` that holds the `bin\sl` files except
    `sl.dlss_g.dll` (Streamline then has no plugin that needs NGX). Expect `forwarded to the game's NGX ... 0x00000001`, then `RR create`.
  - D2: `fg=0, reflex_without_fg=1`: `slReflexSetOptions(mode 1...): ok`, RR active, swapchain created, no validation errors;
    also a resolution change and alt-tab. Cost: frame time against key 0.
  - D4: a dialogue with shot changes: count `game camera reset` lines. None at the cuts means drop the key.
- Tests: full suite 242: 237 passed, 3 skipped in part (captures, old logs or a local tool missing here), 2 failed: the teardown fixture lacked the new globals (fixed)
  and `hair_primary_gpu_test` timed out at 120 s with seven other suites running. Both pass in the rerun (hair 59 s).
