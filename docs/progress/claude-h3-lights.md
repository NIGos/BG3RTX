## Level vote robustness, DB build on the current game (branch claude/h3-lights, READY_FOR_LIVE, 2026-12-23)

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
