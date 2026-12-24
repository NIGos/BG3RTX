# AGENTS.md: rules for any agent working on BG3RTX

Start each session with `docs/HANDOFF_SESSION.md`, then the top of `docs/PROGRESS.md`. `docs/README.md` is the index.
These rules come from mistakes already made in this repo. They apply on every branch and to every AI model.
The dated background of each rule is in this file's git history before 2026-12-24.

## Never
- Touch the user's game saves.
- Force-push, rewrite history, or move/delete tags (`snapshot-20261027/*`, `archive-*`, releases).
- Launch the game outside `scripts/test-queue.ps1`, or start the runner while the user plays
  (a bg3.exe the runner did not launch, or `captures/queue/USER_PLAYING` exists).
- Queue or launch a live test without a fresh go from the user (see "Live tests").
- Hold `captures/queue/results.md` open (`tail -f` included): it stops the runner.
- Delete recursively, archive or clean a checkout that has NTFS junctions to the shared folders (`external/`,
  `data/assetdb`): the delete follows them, and **no backup of the SDKs exists**. Remove worktrees only with the main
  checkout's `scripts/remove-worktree.ps1 -Name <folder>`, then check that the shared folders are still full.
- Upload or publish anything: Nexus is the user's action. Never ship `granny2.dll` or files derived from game textures.
- Use bare `git stash` / `git stash pop`: the stash is shared by all worktrees.
- Rerun a GPU fixture that lost the device without the user's ok.

## Project map (full picture: docs/ARCHITECTURE.md)
- `layer/` = host layer `VkLayer_bg3rtx.dll`: stable, needs a game restart to change. Hooks,
  tracking, geometry capture, BVH (`rtscene`, `bvhsplit`, `alphatest`), NGX/Streamline, asset DB.
- `core/` = `bg3rtx_core.dll`: hot-reloaded on rebuild. All lighting/RT/GI logic. Put new logic
  here whenever possible: it is testable live without restarting the game.
- `common/host_api.h` = the plain C ABI between them (`BG3RTX_ABI_VERSION`). Change it only when
  the core truly needs new host data; bump the version, rebuild both DLLs, say so in the commit, merge early.
- `shaders/` = HLSL compiled at runtime by DXC (edit, save, the pipeline rebuilds in game).
  Variants are defines in the request (`gi/x.hlsl?RT_A=1`, `common/shader_variant.h`, all listed in
  `shaders/variants.txt`), not wrapper files. With a new key off, the ordinary shaders must compile to
  byte-identical SPIR-V: that proves the default path is untouched.
- `common/settings.h` = the one table of settings. New key: add it to `bg3rtx.ini`, run
  `py -3 scripts/gen_settings_defaults.py`, and the settings test must pass. A user knob's category is
  Lighting, Surfaces, Performance, Advanced or DLSS 5: the launcher renders no knobs in any other page.
- `data/assetdb` = offline game data (lights, materials, roofs, probes, grooms); `tools/assets` builds it. Not in git.
- Tests: `.\scripts\build.ps1 -Test` (build + all CTests); QA harness `py -3 -m scripts.qa` (docs/QA.md).
  Add a unit test for any non-trivial CPU logic. Python is `py -3`: plain `python` may be the Store alias.
- Offline work runs at BelowNormal priority (`scripts/low-priority.ps1`); the game stays Normal.

## Developing
- Current work: `docs/HANDOFF_SESSION.md`. Gaps ranked by screen impact: `docs/COVERAGE.md`. Per-effect design and
  history: `docs/TRACK_*.md`; read the existing section before implementing and update it when the design changes.
- The goal is a visible, physically correct improvement in game (QUALITY R0). Tools are a means, never the
  deliverable. If the next step is a known fix, do the fix.
- One hypothesis -> read the code -> the smallest change behind an ini key (off by default) -> A/B -> keep or revert.
  Before writing a new tool, check whether existing logs, `rt_debug`/`ls_debug` views, `rt_stats`/`ls_stats`
  counters, `Ctrl+Shift+F9` or the QA detectors already answer the question. No overengineering.
- Physical correctness is the judge: a correct result may be darker than the game (RT AO self-occlusion);
  only physically wrong artefacts get fixed. Small lighting differences are fine.
- Quality before frame rate on Ultra, but always report the cost (GPU ms of the pass, from the `gpu` log lines).
  Budgets are targets: never drop a correct, visible effect only for its ms; the user decides with the numbers.
- Branches: one per phase or fix, from current main, short-lived. Merge small verified steps, off by default.
- When a feature is done: its key, gate numbers, cost, and how the user checks it in game (what to look at, which
  save) go in the progress fragment and the effect's TRACK doc.
- Liveness (docs/REGRESSION_PROCESS.md): a key whose default or preset value becomes non-zero needs its row in
  `tools/live_batches/liveness.json` in the same branch, naming the log line that proves the feature works in that
  preset. `liveness_test` fails otherwise. Read `DEAD` lines like a failed gate.
- Confirm a bug report from a review yourself (read the code path) before launching its fix.
- Do not ask the user to edit INI files or perform an A/B. Expose meaningful experimental features in the settings
  model and launcher, off in presets until qualified.

## Shaders and tools
- Compile offline only through `tools/shader_identity.py`, the `tests/*_shader_test.py` gates and
  `tools/compile_shaders.py` (cached on preprocessed text, with progress). Don't call DXC directly.
- A new on/off key is a Vulkan specialization constant (ids in `common/shader_variant.h`, `kSpecId*`), not a define,
  unless it changes a layout or binding. Report the `shaders/variants.txt` delta of every branch.
- DXC slots are machine-wide: run one heavy compile at a time.
- Tools that run more than a minute print progress at least every 30 s (done/total, rate, ETA, failures, flushed)
  and cache what does not change (`tools/longrun.py`). Use the shared helper, not a copy per feature.
- GPU statistics counters live in device-local memory, reduced per workgroup, copied to the host after the timed
  region (`host_atomics_lint_test`). Allocate rtStats counters only after the last index of the table next to
  `kStatsCounters` in `core/gi.cpp`.

## Measuring
- Compare A/B within ONE run (toggle the key during the same session), never images or energy across runs.
- A gate FAILS only beyond the run's own noise (OFF repeats) PLUS a materiality floor (cost: max of 0.1 ms and 1%;
  energy: 0.5%; equal counts: 1%); use `tools/live_batches/sane_gates.py`. Within that, print INFO. Events in OFF
  windows are the baseline; counters the feature owns stay at 0. A window with too few periods is "not judged";
  a run is INVALID only when no decisive window is left.
- An unpredicted drop of a cost or of energy is EXPLAIN at the top of the report (it may be skipped work), never a
  silent pass. A lower residual with lower energy is not an improvement.
- Every threshold is derived (encoding precision, footprint, OFF noise), never tuned.
- Energy: a reconstruction change (denoise, temporal, sampling, caching) must not change mean brightness. Rejected
  history falls back to the fresh sample. A shading-model change is gated against the PT reference instead.
- Energy is the float mean of the pre-post scene colour in `dumps.json`, never PNG previews or bloom dumps.
- A gate must hold in every ON window: use `expect_every` (`scripts/queue_gates.py`); plain `expect` is any-line and
  only checks that lines exist. Give every job `patterns` and `expect`. Stats lines need `"hold": 90` or more.
- A failed or confounded measurement: note it in one line and fix the test, not the theory. When a live result
  disproves a hypothesis or a gate was wrong, write it down in the same batch.

## Live tests
- Every batch needs its own explicit go from the user. Old goes, `USER_AWAY`, a missing `USER_PLAYING` and background
  modes do not count. After the go, tell the user and wait for their ok right before the runner launches the game.
- Offline first: replay pack, PT reference, fixtures, unit tests. A live confirms one named, decision-critical
  observable, with its predicted delta committed before the run (`predicted.json`). Without a go, stop at
  `READY_FOR_LIVE` (not a quality pass) and do other offline work.
- Keep unauthorized jobs in `tools/live_batches_staged/`, outside `captures/queue/pending`. Lint every job
  before queuing it (`tools/live_batches/live_flow.py`).
- One launch per save, 2-5 minutes per scene, never one launch over 15 minutes. Size phases in frames, with warm-up
  before measured windows. An INVALID run is mined for its numbers before any rerun.
- Expensive diagnostics (`rt_stats` + `rt_primary_check`) only in short dedicated windows, never in cost windows.
- With the user at the PC use `"window_mode": "visible_unfocused_fg"` (never takes focus). Judge only GPU ms, energy
  and log lines when `unfocused_occluded_checks` is not 0. Don't minimise the game.
- No builds, shader compiles or GPU tests during a live's cost windows; if they overlap, judge only GPU ms lines.
- Every feature that may ship also runs in the real preset with the other qualified keys on (`release_final`), and
  every release candidate runs `package_smoke`.
- Disk: about 2 GB per batch, PNG pairs instead of float bursts unless flicker needs them. Delete raw dumps after
  analysis, keep summaries, the replay packs and the gate baselines. Superseded generated data may be deleted once a
  newer verified version is in use.

## Coordinating agents
- One agent per area (files that change together), with several related items; never one agent per tiny task, never
  two agents on the same files. Run independent work in parallel, up to 3 agents unless the user allows more.
- Briefs carry the evidence and file:line pointers, ask for the smallest fix that passes the gate, and cap the
  report (about 15 lines: commit, cause, fix, numbers, what is left). Follow up with the same agent.
- The coordinator briefs, reads the diff, re-runs the checks, resolves conflicts and merges.
- Before a gate or a long tool, run `git merge main` in the tree: main has the latest tools.
- Add Python tests to the single CMake `foreach` list.

## Merging
- Only `scripts/merge-green.ps1`, after reading the deciding numbers yourself. Trust only its own
  `MERGED <branch> onto` line. Bundle verified branches into one merge, conflicts resolved in a worktree first.
- Never commit on main while a merge-green runs (`.git/MERGE_HEAD` exists): the commit becomes the merge. If one was
  stopped, stop its children too (`taskkill /T`) and run `git merge --abort` before anything else.
- merge-green updates the test tree: no live can run during it.
- Features stay off by default until their gates pass. Push main after a merge, then delete the merged branch (local
  and remote) and its worktree.

## Writing
- Plain English, short sentences, a space between words and numbers. No log dumps.
- Branches write `docs/progress/<branch>.md` (format in `docs/progress/README.md`), never `docs/PROGRESS.md`. The
  coordinator folds them with `py -3 scripts/fold_progress.py`; PROGRESS and HANDOFF stay at about 150 lines, older
  entries go to `docs/archive/`.
- A closed plan or dated audit moves to `docs/archive/`; generated output stays in `.scratch/` or `captures/`. Check
  for files over 20 MB before every commit.
- If a user decision is needed, put the question at the top of `docs/PROGRESS.md`, take the conservative option or do
  other work, and keep going.
