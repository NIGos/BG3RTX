# BG3RTX progress - 2026-12-23 (main 0c2198b2: hunt round 3 merged)

## Hunt round 3: whole-code review (coordinator, merged 0c2198b2, 2026-12-23)
- Eleven read-only reviews over all code and past work, then eight fix branches in one bundle. merge-green full: 252 of
  252 tests, 0 skipped; `hair_primary_gpu_test`, which had timed out on a busy PC, passed in 16.7 s.
- Offline only, by the user's request: **nothing here has run in the game.** The game was updated on 2026-12-10
  (Hotfix 11: same shaders, new executable) and no live has run on it either.
- User decisions still in force: OMM on in High (2026-11-21), `gi_far_roof_emission` off (2026-11-21),
  `assetdb_level_vote` on in Medium, High and Ultra (2026-11-24), small lighting differences are fine (2026-11-24).

Live tests: every earlier go has expired; a new session must ask again.
State and next steps: [HANDOFF_SESSION](HANDOFF_SESSION.md). Release check: [RC_CHECK](release/RC_CHECK.md).
Older entries: [2026-11-24](archive/PROGRESS_CODEX_2026-11-24.md), [2026-11-21](archive/PROGRESS_CODEX_2026-11-21.md),
[2026-11-20](archive/PROGRESS_CODEX_2026-11-20.md), [2026-11-15](archive/PROGRESS_CODEX_2026-11-15.md),
[2026-11-14](archive/PROGRESS_CODEX_2026-11-14.md).

## Tooling and docs fixes of hunt round 3 (branch claude/h3-tooling, merged 0c2198b2, not live-tested, 2026-12-23)
- Player texts (T1): the 0.9.6/0.9.7 notes said the cutout masks and opacity micromaps work for players. They never did in a
  download: the masks derive from game textures and are not shipped. Texts corrected; `package_runtime_test` (in verify_rc)
  now lists every data path the layer opens and fails on one neither shipped nor declared "not shipped", and on a text that
  promises one. The built 0.9.7 archives and `.scratch/release/v0.9.7-beta/nexus` still carry the old texts.
- Masks on the player's PC (P4_OMM.md 11.2j): Ultra gains about 1 ms at the camp, High loses 0.3-0.4 ms; 3-4 days of work.
- Release smoke: requires real loaded masks; `analyze_final.py` compares costs with two reference runs per job and exits 1
  on a rise beyond their spread plus the floor (T2). On the 8 kept results: 0 FAIL, the four older runs EXPLAIN.
  `package_smoke` (staged) starts the game from an unpacked ZIP outside the repository.
- `test-tree.ps1 -SkipBuild` builds when the last good build has other sources and stops when git refuses the checkout (T3).
- `remove-worktree.ps1` refuses uncommitted or unpushed work without `-Discard` and counts shared subfolders (T4).
- Queue: readiness floor in every phase (T5); no self-restart after a receipt was used (T6); a job error writes an invalid
  JSON record (T11). `diagnostics.ps1` reads a log the running game holds open (T7).
- Liveness gate: a row that is unproven although the scene has its content fails, a row that worked and then stopped is
  unproven (T12). `python -m scripts.qa` exits 1 unless every scene passes, and a PASS names what was not evaluated (T10).
- CTest: a skip needs a reason in `tests/expected_skips.json`, else `build.ps1 -Test` fails. Material families (17 of 17) and
  the liveness log cases run again; hookguard, gi_1ray_qual and tileset_qual are registered (T8, T9).
- Docs: HANDOFF_SESSION, COVERAGE ranks and handling ("Ultra" cells), staged batch states.

## Could be closed or deleted (list only, user decision; branch claude/h3-tooling, 2026-12-23)
- Branches: fix-roof-moving-shadow (older copy of claude/roof-moving-shadow); claude/hair-edge-still (superseded by -2);
  claude/hair-async, claude/r4-hitch, claude/r5-ultra-shift, claude/hair-density (result notes only, code in main or
  rejected); reshade-compat (notes only); claude/roof-em-on (user kept it off); claude/hair-footprint and water-glint
  (rejected); variant-migration (one probe tool); worktree-agent-a0dba2e726bdabdad (superseded by 58153461).
  Keep: claude/roof-moving-shadow, anim-materials, claude/hair-edge-still-2.
- `data/assetdb` (2.2 GB, no preset reads it): `pak_textures_20261103_v4.*` 1,683 MB, `mesh_materials_cov_*_v1/v2.json`
  431 MB, `mesh_paks_*` 207 MB. With them the code `common/mesh_paks.h`, `tools/assets/mesh_paks*.py` and their tests.

## Scene, capture and water fixes of hunt round 3 (branch claude/h3-scene, merged 0c2198b2, not live-tested, 2026-12-23)
- No new key, no ABI change, no shader change. Nothing was run in the game.
- Dropped command buffers (S1, S2, CAP-3): the cascade caster BLAS is refitted or kept only once its record was
  submitted. A mesh pool growth or trim whose command buffer was dropped now makes the whole pool content again (cached
  meshes, hold snapshots, grooms). An RT scene capture dropped inside its pass starts over (logged once); before, the
  scene stopped updating.
- S3: a per-draw slot that loses its BLAS frees its groom ranges. S4: a refused compaction is tried again after 240
  frames, and a discarded copy is recorded again; before, the mesh stayed uncompacted.
- H4: with `rt_hair_groom_async` the pool range is checked before the decode, so a full pool no longer throws decoded
  LODs away. H7: the camera level's late decode uses the worker too.
- Allocation failure (hunt2 lifecycle 4): the split and the legacy build stop for 600 frames (doubling, at most 4800) and
  try again when the VRAM guard has room. Before, one failure lasted the session. A build that stops half way now drops
  its state: the next refit could read a BLAS that was never built.
- CAP-1: with `rt_omm_dyn=1` no content epoch dispatch or barrier is recorded. No reader is left: the static path no
  longer captures its draws then, and the dynamic scenes' 'OMM3' proof reads no epoch. Presets set both OMM keys to 0
  (Low, Medium) or both to 1 (High, Ultra).
- W1: a render with more pixels than the water record buffer (5.24 Mpx at 160 MB) keeps the game's water, logged once
  with the `rt_water_compose_mb` that covers it. The buffer is not sized from the render: its address and size are baked
  into the water shaders before the first G-buffer pass. W3: the water soup also grows when no draw fitted.
- MAT-1: the handout descriptor pools are freed and cleared with the device.
- Not done: W2 (changes the first frames of water, needs a key and a live), W4 (lock scope, no measured stall).
- Live check, one Ultra run with the usual jobs: `[omm content] rt_omm_dyn=1` once, accelerated scenes unchanged in
  `[omm dyn]`, no `compose refused` at 2560x1067, frame cost not higher.

## Launcher, installer and player guide fixes from the third review (branch claude/h3-product, merged 0c2198b2, not live-tested, 2026-12-23)
- Play is never refused for a value the player did not choose (P1; in the published 0.9.6 a fresh install could not be
  started from the launcher on a GPU before RTX 50). Values the known GPU cannot run are lowered with the clamp and
  dependency helpers, named in the notice and written at Play. An unknown GPU blocks nothing. Any option can be turned
  Off. Basic window and `--launch` follow the same rule. `hair_motion_stability` no longer needs linear swept spheres.
- GPU series from the PCI id first; Quadro RTX is Turing (P12). No DLSS on the GPU: the game's own upscaler stays (P11).
- An install folder the game's ANSI code page cannot hold is named by Setup, the launcher and `--launch`, with the way out
  (P2). The layer half (ANSI and 8.3 paths) is on claude/h3-infra.
- Shader preparation passes ANSI list paths, and never says "Ready" when it prepared nothing (P6).
- A row says when its choice has no effect yet: no ray-traced scene (Low), or Windows GPU scheduling off for Frame
  Generation (P3, D3). Rendering on Low is unchanged.
- One settings window per install; settings changed outside the window are loaded, not overwritten (P4).
- Reports keep the start and end of a log over 4 MB, at whole lines, redacted (P5). Redaction reads only lines that can hold
  private text: a 4 MB log took minutes before, the test now takes 2 s.
- Uninstall also removes the window state, the window's browser data and the DLSS 5 file the launcher copied (only when its
  log names that file); `-KeepSettings` keeps the game folder too (P8). Player guide texts corrected (P13).
- `--launch` shows a box only for errors and the folder warning (P9, P10). A dead WebView2 reloads once, then the basic
  window opens; two cards of one model need no choice (P14).
- Reflex texts say it works only while Frame Generation is on.
- Not done: remembering the choice between two different GPUs of equal rank (it no longer blocks Play). P7 needed no
  launcher change (wide command line already); the converter fix is on claude/h3-hair.
- Not run: Setup itself, the launcher window, the game. The WebView2 failure path, the single-window path and the Setup
  folder check are compiled only.

## Level vote robustness, DB build on the current game (branch claude/h3-lights, merged 0c2198b2, not live-tested, 2026-12-23)

- Vote readback: cached host memory first (flushed and invalidated when not coherent), uncached only as a fallback. An
  offline replay of the access pattern cost 2.5-16 ms per vote on write-combined memory, 0.01-0.7 ms on cached. The
  game's cost before the change was never measured.
- The vote line now ends with "N voters listed; CPU x ms (copy read y), worst since the last line z ms", and is also
  printed every 16th vote. `[assetdb] light-list readback: ... (cached)` names the memory once.
- Projector slots that no froxel lists still support a level, but no longer count as evidence against one (59 of 62
  voters in the S8 logs). With fewer than 3 listed voters, a match for another level alone clears the current one.
  After a clear in play the vote re-runs every 30 presents, up to 10 times.
- One match with no level known stays enough (Dialogue1: 1 of 24 voters in every log). A random position near lights
  matches a database light about 12 times in a million, so a stricter rule would lose more than it saves.
- A pending copy is dropped with its device. Nested triggers compare real volumes. The join diagnostics take the nearest
  light.
- `tools.assets build` works again: dangling trigger links (1156) and absent presets (237) of the game's own data are
  counted in the manifest. It fails only when a preset is missing and a preset bank could not be read.
- Rebuilt from Hotfix 11 (into .scratch, shipped file untouched): levels, lights, triggers, probes, presets and
  material parameters are the same as the shipped database. 125 shader labels differ: the name of 18 engine shaders
  and the stage/pass of 107 material shaders.
- Not done: scaled box lights (6 lights in WLD_Main_A; what the game does with them is unknown).
- Live check (Ultra, any save with a load): the memory line says cached, the vote CPU times, and the level found
  after the load as before.
- Tests: 242 CTests, 236 passed and 4 skipped (data not in a worktree) in the full run. The 2 others pass on their own
  rerun: `host_atomics_lint_test` (new file added to its reviewed list) and `hair_primary_gpu_test` (timed out at 120 s
  while other trees ran it too; 90 s on the rerun).

## Layer infrastructure fixes from hunt 3 (branch claude/h3-infra, merged 0c2198b2, not live-tested, 2026-12-23)
- Paths (`common/path_encoding.h`): one rule. A path in a string is ANSI and is decoded as ANSI. Before, an accent in the
  install or user folder broke every shader, the shader cache and Streamline (decoded as UTF-8).
  Characters outside the code page use the 8.3 name; without one, one clear `[paths] ERROR` line in `bg3rtx.log`, which
  still opens beside the real folder. Paths over MAX_PATH are no longer cut in silence. The log is always UTF-8.
  ASCII installs: same strings, so the same cache keys and DXC arguments (golden key test passes).
- Core load: a failed load is tried again when the file changes, or after 1 s doubling to 60 s (was four times a second,
  with a copy and a queue wait each). The failed copy is deleted. No queue wait when no core runs.
- A core that faulted is no longer unloaded (a lock it held could hang the game). It stays in memory until the game exits.
- Tracker: shader modules, pipelines, framebuffers, render passes, update templates, command buffers, pools and swapchain
  images are forgotten before the driver destroys them (handle reuse on another thread). Swapchain images were never
  forgotten: after a resize a reused handle kept the old size.
- Device and instance creation retries start from our own layer link again (a retry with another layer below skipped it).
  Dispatch keys are read before the destroy.
- Hotkeys act only while a window of the game has the focus. The test runner uses the `ab_off` key, not the hotkeys.
- Logs: `discard filter` and `recorded EXT build` need detailed logging; repeated `slDLSSGSetOptions` failures and
  `temporal REFUSED` are logged four times, then every 300th.
- No ABI change, no new key, no shader change.
- Live check left: start from a folder with an accent, resize the window, Ctrl+Shift+F9 with and without focus, clean exit.

## Hair fixes from hunt 3 (branch claude/h3-hair, merged 0c2198b2, not live-tested, 2026-12-23)

- Converter paths (H2): every path is Unicode (wmain, UTF-8 inside). Accents, Cyrillic and Chinese folder names work in
  both modes; before, "granny2.dll not found" or an abort. The command line is unchanged.
- Deleted grooms (H1): a style is done only if its .hgrm is in the output folder. A deleted groom, or a state kept from
  another install folder, is converted again. "Ready" counts the current captures only.
- I/O failures (H3): a disk or file-in-use failure is not stored as a reject. The run ends with exit 5 and a plain last
  line for the launcher; three failed writes in a row stop it. Wrong rejects stored by older versions are found by their
  reason and retried. Real rejects, grooms and state stay valid: converter version unchanged, no forced reconversion.
- Packages (H6): a .pak that is not LSPK v18 or has a cut file list is logged and skipped. One that cannot be opened still
  stops the run (a Steam update must not look like a finished conversion).
- Pixel record (H5): the header tag is cleared before the new record is allocated, so a failed allocation no longer leaves
  the strand passes on a freed buffer.
- Captures (H8): a dropped or unwritten capture is tried again after 300 frames, at most 20 times.
- Groom files (H9 to H11): the decode worker waits up to 0.4 s for a file in use; a wrapped point index and stream sizes
  the header does not imply are refused before use; running out of memory keeps the cards.
- Exit (H13): the capture worker's thread object is never destroyed (no abort if the game leaves without a device destroy).
- Not done: H12 (two styles with one index count in one session): needs an index hash per draw, and the next session
  captures the second style. H4 and H7 belong to claude/h3-scene.
- No GPU cost change, no new key, no shader change, no ABI change.
- Check in game: turn RTX Hair on, change the resolution or DLSS mode, hair must stay strands.

## GI and sun fixes of hunt round 3 (branch claude/h3-gi, merged 0c2198b2, not live-tested, 2026-12-23)
- GI-1, motion vectors: `has_mv` is 0 in all 10 stored replay packs. The velocity pass runs before the lighting on the GPU
  (241 of 241 stored frames) but is recorded after it, and the test asked for "recorded this frame". The image does not
  rotate per frame (0 interleaved ranges in 33 sessions; TRACK_B_FG said it did). New key `gi_mv_copy` (live, off, Advanced):
  the core copies the image at the end of the velocity pass and the GI and reflections read the copy. New stats line
  `gi: motion vectors`. Not proven for normal play until the staged live `gi_mv/gm-s8-gi-mv` runs.
- GI-2, sun counters: they now run only while statistics can print (detailed logging, dev, rt_stats, a stats period). The
  release profile skips the roof test where its answer changes nothing. No shader edit; same mask by the shader's own
  argument (`vis == fold`). The release smoke sets a stats period, so its liveness rows still see the line. GPU gain not measured:
  a run that prints GPU ms also has the counters on.
- PA1, sun under roofs: after one frame without level, camera set or `rt_sun_roofs`, the roof list stayed empty for up to 30
  frames while the sun was trusted. The list is now queried in the first frame back.
- GI-3, GI-4, S1: one `retire_pipeline` destroys every pipeline variant and forgets its handle in the OMM, handout and raygen
  SBT tables (a reused handle found the old entry).
- GI-5: a refused ray-origin dispatch falls back to the screen-space passes instead of dropping the frame's lighting work.
- GI-7: the SHaRC fine-cell line that the QA gate parses is printed again.
- GI-6 skipped: `rt_strength` below 1 is a developer key; the fix would change the default sun resolve shader.
- Tests: `sun_trust_test` (fake host: counters flag, roof query after a gap, copy source rule), `gi_source_test`.
- No shader file changed: `shaders/variants.txt` delta 0, SPIR-V identical by construction.
- `build.ps1 -Test`: 244 tests, 239 passed, 4 skipped (no asset database or logs in this tree), 1 failed: the fixture of
  `core_resource_init_test` lacked the new `retire_*` functions; fixed, rerun alone and passed.

## NGX without DLSS-G support, Reflex without FG, game camera reset for FG (branch claude/h3-dlss, merged 0c2198b2, not live-tested, 2026-12-23)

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
