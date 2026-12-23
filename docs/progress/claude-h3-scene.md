## Scene, capture and water fixes of hunt round 3 (branch claude/h3-scene, GATE_OPEN: one GPU test timed out, 2026-12-23)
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
- Tests: 237 of 242 CTests pass, 4 skipped, 1 failed: `hair_primary_gpu_test` hit its 120 s timeout with no output while
  other trees ran their own tests (about 13 s in an earlier run). Not rerun; it needs one clean pass before the merge.
