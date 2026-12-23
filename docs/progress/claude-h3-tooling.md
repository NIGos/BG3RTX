## Tooling and docs fixes of hunt round 3 (branch claude/h3-tooling, merge pending, 2026-12-23)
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
