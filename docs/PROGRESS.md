# BG3RTX progress - 2026-12-24 (repo cleaned; code as main 5e2d796d)

## Repository cleanup (branch claude/repo-cleanup, 2026-12-24)
- No product code changed (two comments only): nothing the layer, core, shaders or launcher reads at runtime. No live needed.
- Rules: AGENTS.md rewritten shorter. User rules keep their meaning; dropped: dead paths (`D:\BG3_Tools`), the 2026-10-30
  program text and lessons that tools now enforce. The progress file is `docs/PROGRESS.md` (was `PROGRESS_CODEX.md`).
- Docs: 32 closed plans and audits moved to `docs/archive/`, new index, links fixed, about 230 images and JSON files that nothing
  referenced removed (in git history).
- Removed code: the pak mesh catalogue (`mesh_paks*`, `pak_uv_join`; 4 tests, only their own users) and three unused scripts
  (`stall-test`, `game-watchdog`, `sweep_sheet`).
- Deleted with the user's go: 49 worktrees (about 135 GB), 61 merged and 12 dead branches (local and remote), one stash,
  unpublished 0.9.5/0.9.6 packages (8.4 GB), unread `data/assetdb` files (2.2 GB), 241 November captures (8 GB). Unmerged branches
  are in `.scratch/branch-backup-20261224/unmerged.bundle`.

## Release 0.9.8-beta prepared (branch claude/release-0.9.8, READY_FOR_LIVE, 2026-12-23)
- User, 2026-12-23: 0.9.7-beta is already published, so the round 3 fixes ship as 0.9.8-beta.
- Version 0.9.8.0, RELEASE_NOTES_0.9.8.md, changelog, sticky post (4616 characters), description and guides.
- 0.9.7 texts: known issue added (Play refused on RTX 20/30/40; clicking the preset once works around it).
- Not run in the game. Before publishing: `package_smoke`, both `release_final` jobs, Setup and launcher opened by hand.

## Hunt round 3: whole-code review (coordinator, merged 0c2198b2, 2026-12-23)
- Eleven read-only reviews over all code and past work, then eight fix branches in one bundle. merge-green full: 252 of
  252 tests, 0 skipped; `hair_primary_gpu_test`, which had timed out on a busy PC, passed in 16.7 s.
- Offline only, by the user's request: **nothing here has run in the game.** The game was updated on 2026-12-10
  (Hotfix 11: same shaders, new executable) and no live has run on it either.
- User decisions still in force: OMM on in High (2026-11-21), `gi_far_roof_emission` off (2026-11-21),
  `assetdb_level_vote` on in Medium, High and Ultra (2026-11-24), small lighting differences are fine (2026-11-24).

Live tests: every earlier go has expired; a new session must ask again.
State and next steps: [HANDOFF_SESSION](HANDOFF_SESSION.md). Release check: [RC_CHECK](release/RC_CHECK.md).
Older entries: [2026-12-23, round 3 per area](archive/PROGRESS_2026-12-23.md), [2026-11-24](archive/PROGRESS_CODEX_2026-11-24.md), [2026-11-21](archive/PROGRESS_CODEX_2026-11-21.md),
[2026-11-20](archive/PROGRESS_CODEX_2026-11-20.md), [2026-11-15](archive/PROGRESS_CODEX_2026-11-15.md),
[2026-11-14](archive/PROGRESS_CODEX_2026-11-14.md).
