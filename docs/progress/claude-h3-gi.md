## GI and sun fixes of hunt round 3 (branch claude/h3-gi, offline done, one live staged, 2026-12-23)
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
