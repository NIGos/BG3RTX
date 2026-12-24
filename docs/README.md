# BG3RTX documentation index

One line per current document. Closed plans, dated audits and old progress are in [archive/](archive/): history, not
current state. Measurements that code or documents still cite are in [evidence/](evidence/).

## Start here

- [HANDOFF_SESSION.md](HANDOFF_SESSION.md): current state, what waits for the user, next work. The one status source.
- [PROGRESS.md](PROGRESS.md): recent changes and decisions. Branches write [progress/](progress/README.md) fragments.
- [../AGENTS.md](../AGENTS.md): rules for every agent working in this repo.
- [USER_SETTINGS.md](USER_SETTINGS.md): user guide for the launcher and settings.

## How things work

- [ARCHITECTURE.md](ARCHITECTURE.md): host layer, hot-reloaded core, the C ABI between them.
- [FRAME_MAP.md](FRAME_MAP.md): BG3's Vulkan frame, pass by pass.
- [ASSET_DB.md](ASSET_DB.md): offline game data (lights, materials, roofs, probes) and how it is built.
- [GAME_DATA_AUDIT.md](GAME_DATA_AUDIT.md): which game data each RT feature reads.
- [LIGHT_CONVENTIONS.md](LIGHT_CONVENTIONS.md): light flags, units, box ramps, roofed rooms.
- [MATERIAL_FAMILIES.md](MATERIAL_FAMILIES.md): G-buffer shader families for the hit-material provider.
- [COVERAGE.md](COVERAGE.md): what the game draws against what our RT handles, gaps ranked by screen impact.
- [SETTINGS_DESIGN.md](SETTINGS_DESIGN.md): settings table, presets, layered ini, launcher.
- [SE_BRIDGE.md](SE_BRIDGE.md): Script Extender bridge for game state the GPU never sees.
- [BUILD_AND_PACKAGE_EFFICIENCY.md](BUILD_AND_PACKAGE_EFFICIENCY.md): build, shader check and package times.

## Effects

- [TRACK_A_RR.md](TRACK_A_RR.md): DLSS Ray Reconstruction. [TRACK_B_FG.md](TRACK_B_FG.md): Frame Generation.
  [TRACK_DLSS5.md](TRACK_DLSS5.md): DLSS 5 Neural Rendering.
- [TRACK_C_GI.md](TRACK_C_GI.md): screen-space GI. [TRACK_D_ALPHA_GI.md](TRACK_D_ALPHA_GI.md): alpha test, hybrid RT GI.
- [TRACK_D_RT.md](TRACK_D_RT.md): hardware RT index, with the map from old section numbers to files.
- [TRACK_D_SCENE_BUILD.md](TRACK_D_SCENE_BUILD.md): geometry capture, BVH, `rt_scene_wait`.
  [SCENE_HANDOUT_DESIGN.md](SCENE_HANDOUT_DESIGN.md): scene handout. [P4_OMM.md](P4_OMM.md): opacity micromaps.
- [TRACK_D_SUN.md](TRACK_D_SUN.md), [SUN_CURRENT_SCENE.md](SUN_CURRENT_SCENE.md): sun shadows.
  [DIALOGUE_SHADOWS.md](DIALOGUE_SHADOWS.md): dialogue face shadows and distant casters.
- [TRACK_D_LOCAL_LIGHTS.md](TRACK_D_LOCAL_LIGHTS.md): local-light shadows, box lights.
- [TRACK_D_REFLECTIONS.md](TRACK_D_REFLECTIONS.md), [REFLECTIONS_PLAN.md](REFLECTIONS_PLAN.md),
  [PLAN_M4_REFLECTIONS_GI.md](PLAN_M4_REFLECTIONS_GI.md): reflections and lighting at hits.
- [PLAN_M5_WATER.md](PLAN_M5_WATER.md), [WATER_SURFACE_ANALYSIS.md](WATER_SURFACE_ANALYSIS.md): water.
- [TRACK_D_EMISSIVE.md](TRACK_D_EMISSIVE.md): emissive geometry.
- [NATIVE_TILESET.md](NATIVE_TILESET.md): native tileset coverage (off).
- [INN_ROTATION_MATCH.md](INN_ROTATION_MATCH.md): the inn rotation primary mismatch.

## RTX Hair

- [RTX_HAIR_PRIMARY.md](RTX_HAIR_PRIMARY.md): the current strand path (state at the top, history below).
- [RTX_HAIR_INTEGRATION.md](RTX_HAIR_INTEGRATION.md): strands in secondary rays.
  [RTX_HAIR_GROOM_EXPERIMENT.md](RTX_HAIR_GROOM_EXPERIMENT.md): the card-to-strand converter.
- [RTX_HAIR_COMPLETE_PLAN.md](RTX_HAIR_COMPLETE_PLAN.md), [RTX_HAIR_ROADMAP.md](RTX_HAIR_ROADMAP.md): plans.
- [NATIVE_HAIR.md](NATIVE_HAIR.md): native hair cards. [HAIR_VALIDATION.md](HAIR_VALIDATION.md): offline suite.

## References and studies

- [PT_FEASIBILITY_OFFLINE.md](PT_FEASIBILITY_OFFLINE.md): path tracing feasibility and the offline PT reference.
- [OPAQUE_TWO_SURFACE_REFERENCE.md](OPAQUE_TWO_SURFACE_REFERENCE.md): bounded two-surface lighting reference.
- [DESIGN_SOTA_NEXT.md](DESIGN_SOTA_NEXT.md): many lights, radiance cache, OMM.

## Testing and QA

- [QUALITY.md](QUALITY.md): quality rules R0 to R10. [QA.md](QA.md): the QA harness (`py -3 -m scripts.qa`).
- [REGRESSION_PROCESS.md](REGRESSION_PROCESS.md): why misses passed, and liveness.
- [TEST_SCENES.md](TEST_SCENES.md): the test saves S1 to S14.
- [Staged live batches](../tools/live_batches_staged/README.md): prepared jobs and their state.

## Release

- [release/RC_CHECK.md](release/RC_CHECK.md): the current candidate, hashes and evidence.
- [release/README.md](release/README.md): the player README in the package. Release notes:
  [0.9.8](release/RELEASE_NOTES_0.9.8.md), [0.9.7](release/RELEASE_NOTES_0.9.7.md), [0.9.6](release/RELEASE_NOTES_0.9.6.md)
  ([evidence](release/RELEASE_EVIDENCE_0.9.6.md)). Nexus texts: [release/nexus/](release/nexus/README.md).
- [release/RELEASE_BETA.md](release/RELEASE_BETA.md): Nexus checklist. [release/THIRD_PARTY.md](release/THIRD_PARTY.md): licences.
- [release/CONTROL_CONTRACT.md](release/CONTROL_CONTRACT.md), [release/LAUNCHER_QA.md](release/LAUNCHER_QA.md),
  [release/VISUAL_STYLE.md](release/VISUAL_STYLE.md): launcher controls, checks, style.
- [ui_rework/PROPOSAL.md](ui_rework/PROPOSAL.md), [ui_rework/AUDIT.md](ui_rework/AUDIT.md): the launcher layout and why.

## Naming legend

| Name | Meaning | Defined in |
|---|---|---|
| P1 to P6 | Work phases before 2026-10-30 (P3 box lights, P4 OMM, P6 water) | archive/PROGRESS_CODEX_2026-10-31.md |
| M0 to M6 | Milestones of the 2026-10-30 rendering program | archive/RENDERING_EXECUTION_PLAN.md |
| S1 to S14 | Test scenes (player saves) | TEST_SCENES.md |
| R0 to R10 | Quality rules (write "QUALITY R3") | QUALITY.md |
| R1, R2, ... after a feature name | Numbered live runs of that feature (write "GI R3") | the feature's TRACK doc |
| PROGRESS_CODEX | The name of PROGRESS.md until 2026-12-24 | archive/ |
