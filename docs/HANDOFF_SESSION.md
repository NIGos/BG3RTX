# Session handoff - 2026-12-23 (hunt round 3 merged, game updated, 0.9.7-beta to rebuild)

Read [PROGRESS_CODEX.md](PROGRESS_CODEX.md) first (top: round 3 and the decisions in force).
Release check: [RC_CHECK](release/RC_CHECK.md). Design and history: [RTX_HAIR_PRIMARY](RTX_HAIR_PRIMARY.md) 6g-6k,
[SCENE_HANDOUT_DESIGN](SCENE_HANDOUT_DESIGN.md) section 8. Main with round 3: 0c2198b2 plus docs, ABI 31.

## State

- **0.9.6-beta** is published on Nexus (built from b7532c90) and is the build installed on this PC.
- **0.9.7-beta** is built from 3dc3ed67 (2026-11-24): level recognised from the game's lights (`assetdb_level_vote`,
  Medium, High, Ultra), Play on a fresh install saves the preset, two restart notices, tracker and level fixes.
  verify_rc 11 PASS, Setup SKIPPED (another install present). Hashes: RC_CHECK "Candidate". Upload set (Nexus only, no
  GitHub release): `.scratch/release/v0.9.7-beta/` with `PUBLISH.md`. **Publication by the user is not confirmed: ask.**
- **Player texts corrected on main:** cutout masks and with them opacity micromaps never work in a download
  (the masks derive from game textures and are not shipped). The built 0.9.7 archives and the `nexus/` folder of the upload
  set still carry the old README.md, USER_SETTINGS.md, changelog and sticky post: repackage before publishing, or, if it
  is already published, correct the Nexus texts and let the next version carry the files.
- **Game update 2026-12-10 (Hotfix 11):** shaders unchanged, the executable changed. **No live run since.** The next live
  is first a check that hooks, level vote and Frame Generation still work on the new executable.
- **Hunt round 3 (whole-code review) is merged** (0c2198b2, merge-green full: 252 of 252 tests, 0 skipped). Reports:
  `.scratch/coord/hunt3_*.md`; per area: PROGRESS. **None of it is live-tested.** New keys, all off: `gi_mv_copy`,
  `reflex_without_fg`, `fg_game_reset`.
- Lives: every earlier go has expired. Ask again; after a go, tell the user and wait for their ok right before launching
  the runner. Nothing is queued. Staged jobs and their state: `tools/live_batches_staged/README.md`.

## Release smoke

- `release_final` last passed on 2026-11-24: final-s8-ultra-high 194541 and 200936, final-stock-hair-dialogue1 201324.
- Its analyzer now judges costs against those runs (`tools/live_batches/release_qual/reference_final.json`): a rise beyond their spread plus
  the floor fails the run. Run it on the round 3 main, read the FAIL and EXPLAIN rows, and refresh the reference only with a reason.
- `package_smoke` (staged, never run) starts the game from an unpacked release ZIP outside the repository, so nothing
  can fall back to the main checkout's data. Run it for every candidate.

## What the night of 2026-11-21 changed (details in the PROGRESS archive 2026-11-21)

Release profile, confirmed by the user 2026-11-21: `rt_hold_pack_base`, `rt_hair_header_early`, `rt_as_size_class`,
`rt_cascade_keep_refused` on by default; `rt_hair_groom_async` in the RTX Hair On bundle (27 keys).
Fixes: OMM back in High and Ultra (dead since 2026-11-14), water one-frame no-scene flips, groom BLAS overflow into
compacted storage, groom decode scheduling, smoke tooling (derived gates, stats resets, readiness).
Kept off: `gi_far_roof_emission` (PT CLOSER, but +0.7-1 ms GI/RT in Dialogue1; user 2026-11-21), `rt_sun_overlap`, `rr_post_jitter_align`,
`rt_mesh_pool_trim_move` (READY_FOR_LIVE, hair only).

## Known, not fixed

- High OMM downgrades about 1 per 60 frames (no pass waits for the commit without hit materials); correct image. A fix
  changes the handout protocol.
- RTX Hair: a head decoded for the first time shows cards for about 19 frames (slot key churn of heads that appear
  together, not the decode queue).
- After Ctrl+Shift+F9 ON, GI starts one non-emission raygen build that is superseded 34 ms later (12 s of wasted driver
  work in the background, no visible effect).
- Water game shadow NaN at Vg = 0 (`common/water_fs_patch.h:699`): the pixel keeps the game colour. No small fix.
- RR post history rejected in motion (`rr_post_temporal.hlsl:51`, energy-safe; needs a per-frame matrix).
- GI ray cone in RR mode one mip too coarse (`gi_trace_rt.hlsl:141, 313`): about 0 energy effect, skipped.
- The pixel-LOD camera BLAS is not compacted (about 16 MB per groom; log the compaction ratio first).

## RTX Hair strands

- Off in every preset. In release it is an opt-in Beta control (Lighting > RTX Hair, Ctrl+Shift+F7). On keeps all 27
  bundle keys (26 plus `rt_hair_groom_async`, confirmed 2026-11-21) under the release policy. The user decides whether it goes On in a preset.
- Instability under camera motion is solved for converted styles (hx1 202905: 0 strands->cards).
- Open: styles without a groom file stay cards. Inn dolly hitches (100-220 ms groom decodes) fixed by `rt_hair_groom_async` (live 2026-11-21).
- Launcher controls: "RTX Hair detail at distance" (Off / 1/4 / 1/8, live) and "RTX Hair motion stability" (On in
  High and Ultra, restart). Staged hair jobs: `tools/live_batches_staged/README.md` (hx1 in `hair_stable/`).

## Release profile (do not change without a user decision)

- Stock visible hair. Ultra: temporal post, exact-k, two GI rays. High and Ultra: OMM and offline masks, active only in a
  development checkout that has `data/assetdb/vt_alpha` (High pays about 0.4 ms, Ultra gains; kept on by the user
  2026-11-21). In a download they do nothing; making the masks on the player's PC: P4_OMM.md 11.2j.
- Always on: wf9 water camera correction, far-GI roof-leak fix. Low-latency scene On in High and Ultra, with the hit wait.
- The four VRAM right-sizing policies are On by default. Since 2026-11-21 (confirmed by the user): hold pack
  base, strand header early, BLAS size classes, cascade keep refused.
- Experimental page (behind "Show experimental options", all off): Water surface reflections, two Frame Generation
  pacing tests, Strand hair edge resolve. RTX Hair: Beta control on Lighting, off. Tilesets hidden and off.
- 23 visible controls, 32 developer knobs hidden. Without a user file the package resolves to High without OMM and masks.
- Ctrl+Shift+F9 master RT toggle. GPL-3.0-or-later plus NVIDIA exception. "Tested only on RTX 5090".
- Asset database ships in the archive (user decision). Nothing is uploaded by agents.

## Next work

1. Ask the user for one live batch on Hotfix 11: `package_smoke` on a repackaged candidate, the two `release_final` jobs and
   `gi_mv`. Read also: `light-list readback: ... (cached)` in the vote log, `[omm content] rt_omm_dyn=1`, no `compose refused`,
   GPU cost not higher. By hand: launcher and Setup windows, a start from a folder with accents, hotkeys with and without focus.
2. Ask whether 0.9.7-beta was published, then repackage or correct the texts as above.
3. `rt_mesh_pool_trim_move` (READY_FOR_LIVE, hx1 hair job with the key on).
4. The known items above, cheapest first.
5. RTX Hair: unconverted styles, head slot-key churn on appearance, then the preset decision.
6. Deferred: L11, L12, L17, C4/C7/C8/C12, S-F05, T2 (2026-11 lists); SHaRC removal; native Tilesets; water off-screen shading.

## Gates

- Sensible gates: `AGENTS.md` and `tools/live_batches/sane_gates.py`. FAIL only beyond the OFF noise plus a floor.
- An unpredicted drop is EXPLAIN, not a pass. Short windows are "not judged" instead of making the run INVALID.

## Housekeeping

- 11 remote branches are not in main. Close or keep: PROGRESS, "Could be closed or deleted" (one reason each); the user decides.
- About 45 worktrees under `.claude/worktrees/`, most of merged branches. `scripts/remove-worktree.ps1 -Name <folder>` now
  refuses uncommitted or unpushed work unless `-Discard` is given.
- Superseded data that could be deleted (2.2 GB in `data/assetdb`): same place.
- `test-main` is used by merge-green; keep. `scripts/test-tree.ps1 -SkipBuild` builds when its last good build has other sources.
- E: is a mounted disk: read free space with `Get-Volume -FilePath`, not drive E:.

## Rules that bit recently

- A cost that falls without a predicted reason is not a gain. Check energy and counts.
- Frame time measured while the user uses the PC is not evidence.
- A job `post` must not rely on `python` resolving (the Store alias made vr-s8 and vr-inn INVALID; the runner uses `py -3`).
- Give a job's any-line `expect` only lines that its first state prints; per-state lines go in the per-window gates.
- `reg.exe` in the Bash sandbox and PowerShell read different Apps versions (hairtest10 against hairtest18): read the install's `VERSION.txt`.
- A spirv-opt crash prints nothing: the equivalence gate now names it. Do not rerun an exhaustive cross blindly.
- Check blobs over 20 MB before every commit and merge. Generated files stay in `.scratch/`.
- Never run builds or merge-green while the user plays (`captures/queue/USER_PLAYING` or bg3.exe running).
- Follow [AGENTS.md](../AGENTS.md): never saves, backups in D:\BG3_Tools, force-push or snapshot tags;
  remove worktrees only with scripts/remove-worktree.ps1; launch the game only via scripts/test-queue.ps1.

## Open for the user

1. Was 0.9.7-beta uploaded to Nexus? If not, it needs the corrected texts first.
2. Cutout masks for players: build the preparation step (3-4 days, Ultra gains about 1 ms at the camp; P4_OMM.md 11.2j), or
   drop the OMM keys from High in the release profile.
3. Does RTX Hair go On in a preset? Unconverted styles: convert them or accept cards.
4. 4K native: Water lighting needs about 330 MB more VRAM (`rt_water_compose_mb=253`); today it keeps the game's water and logs it.
   Raise the buffer automatically or not?
5. The branches, worktrees and old data listed under Housekeeping: keep or remove.
