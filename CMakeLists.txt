cmake_minimum_required(VERSION 3.25)
project(BG3RTX LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT DEFINED ENV{VULKAN_SDK})
  message(FATAL_ERROR "VULKAN_SDK is not set")
endif()
file(TO_CMAKE_PATH "$ENV{VULKAN_SDK}" VULKAN_SDK)

# Everything lands in bin/ so the layer runs straight from the repository.
# A second build tree (for example BG3RTX_DIAGNOSTICS=OFF) can point it elsewhere.
set(BG3RTX_BIN ${CMAKE_SOURCE_DIR}/bin CACHE PATH "Output folder of the DLLs and executables")
foreach(cfg "" _DEBUG _RELEASE _RELWITHDEBINFO)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY${cfg} ${BG3RTX_BIN})
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY${cfg} ${CMAKE_BINARY_DIR}/lib)
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY${cfg} ${CMAKE_BINARY_DIR}/lib)
endforeach()

add_compile_definitions(VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR NOMINMAX WIN32_LEAN_AND_MEAN)
add_compile_options(/W3 /utf-8 /Zi)
add_link_options(/DEBUG)

# Stable host: the Vulkan layer. Restart the game to pick up changes here.
add_library(VkLayer_bg3rtx SHARED
  layer/layer.cpp
  layer/tracker.cpp
  layer/cmd.cpp
  layer/tracer.cpp
  layer/hotreload.cpp
  layer/shaders.cpp
  layer/shader_cache.cpp
  layer/util.cpp
  layer/dump.cpp
  layer/replay.cpp
  layer/ngx.cpp
  layer/dlss5.cpp
  layer/rrpost.cpp
  layer/geocapture.cpp
  layer/rtscene.cpp

  layer/omm_backend.cpp
  layer/hair_groom.cpp
  layer/hair_capture.cpp
  layer/rt_pipeline.cpp
  layer/omm_submit.cpp
  layer/omm_content.cpp
  layer/omm_sampler.cpp
  layer/omm_native_plain.cpp
  layer/omm_bake.cpp
  layer/alphatest.cpp
  layer/hit_material.cpp
  layer/bvhsplit.cpp
  layer/emissive.cpp
  layer/water.cpp
  layer/hair_primary.cpp
  layer/devfault.cpp
  layer/aftermath.cpp
  layer/streamline.cpp
  layer/savefilter.cpp
  layer/background.cpp
  layer/assetdb.cpp
  layer/sebridge.cpp
  layer/hookguard.cpp
  layer/framecap.cpp
  layer/layer.def)
target_include_directories(VkLayer_bg3rtx PRIVATE ${VULKAN_SDK}/Include)
# Diagnostic-only host code (terrain packet dump, pan bursts, rt_order_trace, cpu_timing
# hook timers, ls_native_direct_validate). OFF compiles it out; the hooks become no-ops.
option(BG3RTX_DIAGNOSTICS "Compile diagnostic-only host code into the layer" ON)
target_compile_definitions(VkLayer_bg3rtx PRIVATE BG3RTX_DIAGNOSTICS=$<BOOL:${BG3RTX_DIAGNOSTICS}>)

# NVIDIA Nsight Aftermath SDK (optional, aftermath=1 in bg3rtx.ini): headers at build
# time; GFSDK_Aftermath_Lib.x64.dll is copied into bin/ for development and loaded at
# run time (scripts/package.ps1 copies an explicit file list, so it is never packaged).
set(BG3RTX_AFTERMATH_SDK "D:/BG3_Tools/nsight-aftermath-sdk-2026.3" CACHE PATH "Nsight Aftermath SDK (include/, lib/x64/)")
if(EXISTS "${BG3RTX_AFTERMATH_SDK}/include/GFSDK_Aftermath.h")
  message(STATUS "Nsight Aftermath SDK: ${BG3RTX_AFTERMATH_SDK}")
  target_include_directories(VkLayer_bg3rtx PRIVATE ${BG3RTX_AFTERMATH_SDK}/include)
  target_compile_definitions(VkLayer_bg3rtx PRIVATE BG3RTX_AFTERMATH=1)
  add_custom_command(TARGET VkLayer_bg3rtx POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BG3RTX_AFTERMATH_SDK}/lib/x64/GFSDK_Aftermath_Lib.x64.dll
            ${BG3RTX_BIN}/GFSDK_Aftermath_Lib.x64.dll)
  add_executable(aftermath_decode tools/aftermath_decode.cpp)
  target_include_directories(aftermath_decode PRIVATE ${BG3RTX_AFTERMATH_SDK}/include ${VULKAN_SDK}/Include)
  target_link_libraries(aftermath_decode PRIVATE ${BG3RTX_AFTERMATH_SDK}/lib/x64/GFSDK_Aftermath_Lib.x64.lib)
else()
  message(STATUS "Nsight Aftermath SDK not found (BG3RTX_AFTERMATH_SDK): aftermath=1 is unavailable")
endif()

# NVIDIA SDKs (DLSS headers only: NGX is reached through the driver's
# _nvngx.dll at run time, nothing is linked). external/ is not versioned; a
# worktree under .claude/worktrees/ finds the main checkout's copy.
set(BG3RTX_EXTERNAL "${CMAKE_SOURCE_DIR}/external" CACHE PATH "NVIDIA SDK clones (DLSS, Streamline, NRD, SHARC)")
if(NOT EXISTS "${BG3RTX_EXTERNAL}/DLSS/include/nvsdk_ngx_vk.h")
  get_filename_component(_main "${CMAKE_SOURCE_DIR}/../../../external" ABSOLUTE)
  if(EXISTS "${_main}/DLSS/include/nvsdk_ngx_vk.h")
    set(BG3RTX_EXTERNAL "${_main}" CACHE PATH "" FORCE)
  else()
    message(FATAL_ERROR "DLSS SDK not found: clone github.com/NVIDIA/DLSS into ${BG3RTX_EXTERNAL}/DLSS")
  endif()
endif()
target_include_directories(VkLayer_bg3rtx PRIVATE ${BG3RTX_EXTERNAL}/DLSS/include)

# NVIDIA Streamline (DLSS-G): headers at build time, prebuilt signed binaries
# copied next to the layer (bin/sl production, bin/sl_dev development).
# external/ is not part of the repository; a worktree finds the main checkout's.
set(BG3RTX_SL_SDK "" CACHE PATH "Streamline SDK release (with bin/x64 and include/)")
if(NOT BG3RTX_SL_SDK)
  foreach(c "${CMAKE_SOURCE_DIR}/external/streamline-sdk-v2.14.16"
            "$ENV{BG3RTX_SL_SDK}"
            "${CMAKE_SOURCE_DIR}/../../../external/streamline-sdk-v2.14.16")
    if(c AND EXISTS "${c}/include/sl.h")
      get_filename_component(BG3RTX_SL_SDK "${c}" ABSOLUTE)
      break()
    endif()
  endforeach()
endif()
if(NOT BG3RTX_SL_SDK)
  message(FATAL_ERROR "Streamline SDK not found: download streamline-sdk-v2.14.16.zip from github.com/NVIDIA-RTX/Streamline/releases into external/streamline-sdk-v2.14.16 or set BG3RTX_SL_SDK")
endif()
message(STATUS "Streamline SDK: ${BG3RTX_SL_SDK}")
target_include_directories(VkLayer_bg3rtx PRIVATE ${BG3RTX_SL_SDK}/include)
# nvngx_dlss(d) are there for the game: its DLSS SR shares Streamline's NGX
# instance (fg_game_ngx=2), which looks for snippets in this folder.
set(SL_DLLS sl.interposer.dll sl.common.dll sl.dlss_g.dll sl.reflex.dll sl.pcl.dll nvngx_dlssg.dll NvLowLatencyVk.dll
    nvngx_dlss.dll nvngx_dlssd.dll)
foreach(dll ${SL_DLLS})
  add_custom_command(TARGET VkLayer_bg3rtx POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${BG3RTX_BIN}/sl ${BG3RTX_BIN}/sl_dev
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BG3RTX_SL_SDK}/bin/x64/${dll} ${BG3RTX_BIN}/sl/${dll}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BG3RTX_SL_SDK}/bin/x64/development/${dll} ${BG3RTX_BIN}/sl_dev/${dll})
endforeach()
add_custom_command(TARGET VkLayer_bg3rtx POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BG3RTX_SL_SDK}/bin/x64/development/WinPixEventRuntime.dll ${BG3RTX_BIN}/sl_dev/WinPixEventRuntime.dll)
add_custom_command(TARGET VkLayer_bg3rtx POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/layer/VkLayer_bg3rtx.json ${BG3RTX_BIN}/VkLayer_bg3rtx.json)

# Unit test of the inline-hook guard (layer/hookguard.cpp): mock Detours-style patches.
add_executable(hookguard_test tools/hookguard_test.cpp layer/hookguard.cpp)
add_test(NAME hookguard_test COMMAND hookguard_test)

# Track D tools: offline check of the XFB shader patch over a folder of dumps (a tool, not a CTest: capture_stride_test
# covers the patch).
add_executable(xfb_patch_test tools/xfb_patch_test.cpp)
# Track D cost probe: BLAS/TLAS builds over a captured scene.bin on its own device.
add_executable(geo_blas_bench tools/geo_blas_bench.cpp)
target_include_directories(geo_blas_bench PRIVATE ${VULKAN_SDK}/Include)
target_link_directories(geo_blas_bench PRIVATE ${VULKAN_SDK}/Lib)
# Driver statistics (registers) of a compute shader on its own device: tools/pipeline_stats.py.
add_executable(pipeline_stats tools/pipeline_stats.cpp)
target_include_directories(pipeline_stats PRIVATE ${VULKAN_SDK}/Include)
target_link_directories(pipeline_stats PRIVATE ${VULKAN_SDK}/Lib)

# Player settings and launcher: bin/BG3RTX.exe (tools/launcher, docs/USER_SETTINGS.md).
enable_language(RC)
set(BG3RTX_WEBVIEW2_SDK "$ENV{USERPROFILE}/.nuget/packages/microsoft.web.webview2/1.0.4258.31/build/native" CACHE PATH "WebView2 NuGet build/native directory (headers and static loader)")
if(NOT EXISTS "${BG3RTX_WEBVIEW2_SDK}/include/WebView2.h" OR NOT EXISTS "${BG3RTX_WEBVIEW2_SDK}/x64/WebView2LoaderStatic.lib")
  message(FATAL_ERROR "WebView2 SDK missing. Set BG3RTX_WEBVIEW2_SDK to microsoft.web.webview2/1.0.4258.31/build/native (include/WebView2.h and x64/WebView2LoaderStatic.lib required).")
endif()
add_executable(bg3rtx_launcher WIN32 tools/launcher/main.cpp tools/launcher/launch.cpp tools/launcher/gpu.cpp
  tools/launcher/diagnostics.cpp tools/launcher/compatibility.cpp tools/launcher/web_bridge.cpp
  tools/launcher/web_host.cpp tools/launcher/preparation.cpp tools/launcher/launcher.rc)
set_target_properties(bg3rtx_launcher PROPERTIES OUTPUT_NAME BG3RTX)
target_include_directories(bg3rtx_launcher PRIVATE ${VULKAN_SDK}/Include "${BG3RTX_WEBVIEW2_SDK}/include" "${CMAKE_SOURCE_DIR}/tools/launcher")
target_compile_definitions(bg3rtx_launcher PRIVATE UNICODE _UNICODE)
target_link_libraries(bg3rtx_launcher PRIVATE comctl32 ole32 shell32 advapi32 user32 gdi32 comdlg32 shlwapi version wintrust crypt32 bcrypt "${BG3RTX_WEBVIEW2_SDK}/x64/WebView2LoaderStatic.lib")
add_custom_target(bg3rtx_launcher_ui
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/tools/launcher/ui" "$<TARGET_FILE_DIR:bg3rtx_launcher>/ui"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/fonts" "$<TARGET_FILE_DIR:bg3rtx_launcher>/ui/fonts"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/branding" "$<TARGET_FILE_DIR:bg3rtx_launcher>/ui/branding")
add_dependencies(bg3rtx_launcher bg3rtx_launcher_ui)

# Settings model unit tests (common/settings.h): bin/settings_test.exe, also via ctest.
enable_testing()
add_executable(perf_hook_state_test tests/perf_hook_state_test.cpp)
add_test(NAME perf_hook_state_test COMMAND perf_hook_state_test)
add_executable(cpu_opt1_test tests/cpu_opt1_test.cpp)
add_test(NAME cpu_opt1_test COMMAND cpu_opt1_test)
add_executable(cpu_opt2_material_test tests/cpu_opt2_material_test.cpp)
add_test(NAME cpu_opt2_material_test COMMAND cpu_opt2_material_test)
add_executable(cpu_opt2_scene_test tests/cpu_opt2_scene_test.cpp)
add_test(NAME cpu_opt2_scene_test COMMAND cpu_opt2_scene_test)
add_executable(cpu_opt3_material_test tests/cpu_opt3_material_test.cpp)
add_test(NAME cpu_opt3_material_test COMMAND cpu_opt3_material_test)
add_executable(cpu_opt3_capture_test tests/cpu_opt3_capture_test.cpp)
add_test(NAME cpu_opt3_capture_test COMMAND cpu_opt3_capture_test)
add_executable(submit_batch_test tests/submit_batch_test.cpp)
target_include_directories(submit_batch_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME submit_batch_test COMMAND submit_batch_test)
add_executable(native_hit_gi_bindings_test tests/native_hit_gi_bindings_test.cpp)
target_include_directories(native_hit_gi_bindings_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME native_hit_gi_bindings_test COMMAND native_hit_gi_bindings_test)
add_executable(native_hit_rf_bindings_test tests/native_hit_rf_bindings_test.cpp)
target_include_directories(native_hit_rf_bindings_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME native_hit_rf_bindings_test COMMAND native_hit_rf_bindings_test)
add_executable(native_hit_pipeline_test tests/native_hit_pipeline_test.cpp)
target_include_directories(native_hit_pipeline_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME native_hit_pipeline_test COMMAND native_hit_pipeline_test)
add_executable(native_hit_tileset_inputs_test tests/native_hit_tileset_inputs_test.cpp)
target_include_directories(native_hit_tileset_inputs_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME native_hit_tileset_inputs_test COMMAND native_hit_tileset_inputs_test)
add_executable(occ_stats_test tests/occ_stats_test.cpp)
add_test(NAME occ_stats_test COMMAND occ_stats_test)
add_executable(native_hit_order_test tests/native_hit_order_test.cpp)
add_test(NAME native_hit_order_test COMMAND native_hit_order_test)
add_executable(native_hit_join_test tests/native_hit_join_test.cpp)
add_test(NAME native_hit_join_test COMMAND native_hit_join_test)
add_executable(native_hit_batch_test tests/native_hit_batch_test.cpp)
add_test(NAME native_hit_batch_test COMMAND native_hit_batch_test)
add_executable(native_hit_recycle_test tests/native_hit_recycle_test.cpp)
add_test(NAME native_hit_recycle_test COMMAND native_hit_recycle_test)
add_executable(native_hit_abi_test tests/native_hit_abi_test.cpp)
target_include_directories(native_hit_abi_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME native_hit_abi_test COMMAND native_hit_abi_test)
add_executable(material_submit_stages_test tests/material_submit_stages_test.cpp)
target_include_directories(material_submit_stages_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME material_submit_stages_test COMMAND material_submit_stages_test)
add_executable(transport_bsdf_test tests/transport_bsdf_test.cpp)
add_test(NAME transport_bsdf_test COMMAND transport_bsdf_test)
add_executable(native_hit_bounce_test tests/native_hit_bounce_test.cpp)
add_test(NAME native_hit_bounce_test COMMAND native_hit_bounce_test)
add_executable(native_hit_direct_test tests/native_hit_direct_test.cpp)
add_test(NAME native_hit_direct_test COMMAND native_hit_direct_test)
add_executable(terrain_packet_contract_test tests/terrain_packet_contract_test.cpp)
add_test(NAME terrain_packet_contract_test COMMAND terrain_packet_contract_test)
add_executable(native_terrain_surface_test tests/native_terrain_surface_test.cpp)
add_test(NAME native_terrain_surface_test COMMAND native_terrain_surface_test)
add_executable(transport_frame_test tests/transport_frame_test.cpp)
add_test(NAME transport_frame_test COMMAND transport_frame_test)
add_executable(native_opaque_transport_test tests/native_opaque_transport_test.cpp)
add_test(NAME native_opaque_transport_test COMMAND native_opaque_transport_test)
add_executable(omm_scene_binding_test tests/omm_scene_binding_test.cpp)
add_test(NAME omm_scene_binding_test COMMAND omm_scene_binding_test)
add_executable(native_tileset_surface_test tests/native_tileset_surface_test.cpp)
add_test(NAME native_tileset_surface_test COMMAND native_tileset_surface_test)
add_executable(native_vt_surface_test tests/native_vt_surface_test.cpp)
add_test(NAME native_vt_surface_test COMMAND native_vt_surface_test)
add_executable(trace_sampled_view_test tests/trace_sampled_view_test.cpp)
target_include_directories(trace_sampled_view_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME trace_sampled_view_test COMMAND trace_sampled_view_test)
add_executable(trace_terrain_table_test tests/trace_terrain_table_test.cpp)
add_test(NAME trace_terrain_table_test COMMAND trace_terrain_table_test)
add_executable(omm_material_cache_test tests/omm_material_cache_test.cpp)
add_test(NAME omm_material_cache_test COMMAND omm_material_cache_test)
add_executable(omm_spatial_support_test tests/omm_spatial_support_test.cpp)
add_test(NAME omm_spatial_support_test COMMAND omm_spatial_support_test)
add_executable(omm_plain_bake_test tests/omm_plain_bake_test.cpp)
add_test(NAME omm_plain_bake_test COMMAND omm_plain_bake_test)
add_executable(sun_raster_domain_test tests/sun_raster_domain_test.cpp)
target_include_directories(sun_raster_domain_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME sun_raster_domain_test COMMAND sun_raster_domain_test)
add_executable(sun_caster_coverage_test tests/sun_caster_coverage_test.cpp)
add_test(NAME sun_caster_coverage_test COMMAND sun_caster_coverage_test)
add_executable(native_hair_geometry_test tests/native_hair_geometry_test.cpp)
add_test(NAME native_hair_geometry_test COMMAND native_hair_geometry_test)
add_executable(native_hair_origin_test tests/native_hair_origin_test.cpp)
add_test(NAME native_hair_origin_test COMMAND native_hair_origin_test)
add_executable(shader_variant_test tests/shader_variant_test.cpp)
add_test(NAME shader_variant_test COMMAND shader_variant_test ${CMAKE_SOURCE_DIR})
add_executable(pipeline_async_test tests/pipeline_async_test.cpp)
target_include_directories(pipeline_async_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME pipeline_async_test COMMAND pipeline_async_test)
add_executable(variant_matrix_test tests/variant_matrix_test.cpp)
add_test(NAME variant_matrix_test COMMAND variant_matrix_test ${CMAKE_SOURCE_DIR})
# The runtime SPIR-V cache (layer/shader_cache.cpp): keys against tests/shader_cache_key_golden.txt (Python's), the store.
add_executable(shader_cache_test tests/shader_cache_test.cpp layer/shader_cache.cpp)
add_test(NAME shader_cache_test COMMAND shader_cache_test ${CMAKE_SOURCE_DIR})
add_executable(shader_prefetch_test tests/shader_prefetch_test.cpp layer/shader_cache.cpp)
target_include_directories(shader_prefetch_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME shader_prefetch_test COMMAND shader_prefetch_test)
# The layer below folders named with cp1252 (0), Cyrillic (1) and CJK (2) characters: common/path_encoding.h.
add_executable(path_encoding_test tests/path_encoding_test.cpp layer/shader_cache.cpp)
target_include_directories(path_encoding_test PRIVATE ${VULKAN_SDK}/Include)
foreach(folder rules 0 1 2)
  add_test(NAME path_encoding_${folder}_test COMMAND path_encoding_test ${folder} ${CMAKE_SOURCE_DIR})
endforeach()
add_executable(core_reload_test tests/core_reload_test.cpp)
add_test(NAME core_reload_test COMMAND core_reload_test)
add_executable(ls_exact_k_test tests/ls_exact_k_test.cpp)
add_test(NAME ls_exact_k_test COMMAND ls_exact_k_test)
add_executable(native_hair_receiver_test tests/native_hair_receiver_test.cpp)
add_test(NAME native_hair_receiver_test COMMAND native_hair_receiver_test)
add_executable(native_hair_test tests/native_hair_test.cpp)
add_test(NAME native_hair_test COMMAND native_hair_test)
add_executable(rt_capture_budget_test tests/rt_capture_budget_test.cpp)
add_test(NAME rt_capture_budget_test COMMAND rt_capture_budget_test)
add_executable(capture_stride_test tests/capture_stride_test.cpp)
add_test(NAME capture_stride_test COMMAND capture_stride_test)
add_executable(host_memory_test tests/host_memory_test.cpp)
add_test(NAME host_memory_test COMMAND host_memory_test)
add_executable(rt_capture_elastic_test tests/rt_capture_elastic_test.cpp)
add_test(NAME rt_capture_elastic_test COMMAND rt_capture_elastic_test)
add_executable(as_chunk_alloc_test tests/as_chunk_alloc_test.cpp)
add_test(NAME as_chunk_alloc_test COMMAND as_chunk_alloc_test)
add_executable(vram_compact_test tests/vram_compact_test.cpp)
add_test(NAME vram_compact_test COMMAND vram_compact_test)

add_executable(vram_guard_test tests/vram_guard_test.cpp)
add_test(NAME vram_guard_test COMMAND vram_guard_test)
add_executable(native_fur_test tests/native_fur_test.cpp)
add_test(NAME native_fur_test COMMAND native_fur_test)
add_executable(bg_input_test tests/bg_input_test.cpp)
add_test(NAME bg_input_test COMMAND bg_input_test ${CMAKE_SOURCE_DIR})
add_executable(native_tileset_coverage_test tests/native_tileset_coverage_test.cpp)
add_test(NAME native_tileset_coverage_test COMMAND native_tileset_coverage_test)
add_executable(native_scalp_coverage_test tests/native_scalp_coverage_test.cpp)
add_test(NAME native_scalp_coverage_test COMMAND native_scalp_coverage_test)
add_executable(omm_classify_test tests/omm_classify_test.cpp)
add_test(NAME omm_classify_test COMMAND omm_classify_test)
add_executable(vt_alpha_masks_test tests/vt_alpha_masks_test.cpp)
add_test(NAME vt_alpha_masks_test COMMAND vt_alpha_masks_test ${CMAKE_SOURCE_DIR}/data/assetdb/vt_alpha)
add_executable(omm_alpha_bounds_test tests/omm_alpha_bounds_test.cpp)
add_test(NAME omm_alpha_bounds_test COMMAND omm_alpha_bounds_test)
add_executable(omm_mask_bake_test tests/omm_mask_bake_test.cpp)
add_test(NAME omm_mask_bake_test COMMAND omm_mask_bake_test)
add_executable(omm_bake_identity_test tests/omm_bake_identity_test.cpp)
add_test(NAME omm_bake_identity_test COMMAND omm_bake_identity_test)
# Optional OFFLINE CPU-baker probe. This does not enable a Vulkan extension or
# create a device; it verifies the installed SDK's incompatible strict cutoff.
option(BG3RTX_OMM_CPU_PROBE "Build the offline OMM SDK 1.10 CPU contract probe" OFF)
if(BG3RTX_OMM_CPU_PROBE)
  set(BG3RTX_OMM_SDK "${BG3RTX_EXTERNAL}/omm-sdk-1.10.0" CACHE PATH "Offline OMM SDK 1.10")
  if(NOT EXISTS "${BG3RTX_OMM_SDK}/include/omm.h" OR NOT EXISTS "${BG3RTX_OMM_SDK}/lib/omm-lib.lib"
      OR NOT EXISTS "${BG3RTX_OMM_SDK}/bin/omm-lib.dll")
    message(FATAL_ERROR "OMM CPU probe requested but BG3RTX_OMM_SDK is incomplete")
  endif()
  add_executable(omm_cpu_contract_probe tools/omm_cpu_contract_probe.cpp)
  target_include_directories(omm_cpu_contract_probe PRIVATE ${BG3RTX_OMM_SDK}/include)
  target_link_libraries(omm_cpu_contract_probe PRIVATE ${BG3RTX_OMM_SDK}/lib/omm-lib.lib)
  add_custom_command(TARGET omm_cpu_contract_probe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BG3RTX_OMM_SDK}/bin/omm-lib.dll ${BG3RTX_BIN}/omm-lib.dll)
  add_test(NAME omm_cpu_contract_probe COMMAND omm_cpu_contract_probe)
  # rt_omm_dyn: the micro-triangle order and bound of common/omm_mask_bake.h against the SDK's baker.
  add_executable(omm_mask_bake_sdk_probe tools/omm_mask_bake_sdk_probe.cpp)
  target_include_directories(omm_mask_bake_sdk_probe PRIVATE ${BG3RTX_OMM_SDK}/include)
  target_link_libraries(omm_mask_bake_sdk_probe PRIVATE ${BG3RTX_OMM_SDK}/lib/omm-lib.lib)
  add_test(NAME omm_mask_bake_sdk_probe COMMAND omm_mask_bake_sdk_probe)
endif()
add_executable(descriptor_epoch_test tests/descriptor_epoch_test.cpp)
add_test(NAME descriptor_epoch_test COMMAND descriptor_epoch_test)
add_executable(mapped_copy_test tests/mapped_copy_test.cpp)
add_test(NAME mapped_copy_test COMMAND mapped_copy_test)
add_executable(omm_backend_plan_test tests/omm_backend_plan_test.cpp)
add_test(NAME omm_backend_plan_test COMMAND omm_backend_plan_test)
add_executable(omm_submit_state_test tests/omm_submit_state_test.cpp)
add_test(NAME omm_submit_state_test COMMAND omm_submit_state_test)
add_executable(omm_content_registry_test tests/omm_content_registry_test.cpp)
add_test(NAME omm_content_registry_test COMMAND omm_content_registry_test)
add_executable(omm_native_plain_recipes_test tests/omm_native_plain_recipes_test.cpp)
add_test(NAME omm_native_plain_recipes_test COMMAND omm_native_plain_recipes_test)
add_executable(omm_sampler_metadata_test tests/omm_sampler_metadata_test.cpp)
target_include_directories(omm_sampler_metadata_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME omm_sampler_metadata_test COMMAND omm_sampler_metadata_test)
add_executable(omm_sampler_bindings_test tests/omm_sampler_bindings_test.cpp layer/omm_sampler.cpp)
target_include_directories(omm_sampler_bindings_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME omm_sampler_bindings_test COMMAND omm_sampler_bindings_test)
add_executable(omm_native_plain_test tests/omm_native_plain_test.cpp layer/omm_native_plain.cpp)
target_include_directories(omm_native_plain_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME omm_native_plain_test COMMAND omm_native_plain_test)
# Explicit synthetic GPU probe only. Never registered in routine CTest and never
# launched by a build. No game, presentation or global loader settings changes.
option(BG3RTX_OMM_GPU_SMOKE "Build the opt-in synthetic EXT OMM console probe" OFF)
if(BG3RTX_OMM_GPU_SMOKE)
  add_executable(omm_ext_smoke tools/omm_ext_smoke.cpp layer/omm_backend.cpp layer/omm_submit.cpp layer/omm_bake.cpp layer/omm_content.cpp)
  target_include_directories(omm_ext_smoke PRIVATE ${VULKAN_SDK}/Include)
endif()
add_executable(spirv_visibility_test tests/spirv_visibility_test.cpp)
add_test(NAME spirv_visibility_test COMMAND spirv_visibility_test)
add_executable(hotkeys_test tests/hotkeys_test.cpp)
add_test(NAME hotkeys_test COMMAND hotkeys_test)
add_executable(hair_live_test tests/hair_live_test.cpp)
add_test(NAME hair_live_test COMMAND hair_live_test)
add_executable(hair_draw_filter_test tests/hair_draw_filter_test.cpp)
add_test(NAME hair_draw_filter_test COMMAND hair_draw_filter_test)
add_executable(settings_test tests/settings_test.cpp)
target_compile_definitions(settings_test PRIVATE BG3RTX_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME settings_test COMMAND settings_test)
add_executable(launcher_launch_test tools/launcher/launch_test.cpp)
target_compile_definitions(launcher_launch_test PRIVATE UNICODE _UNICODE)
target_link_libraries(launcher_launch_test PRIVATE advapi32)
add_test(NAME launcher_launch_test COMMAND launcher_launch_test)
# Native strand groom converter (docs/RTX_HAIR_ROADMAP.md 2d): .hcap -> .hgrm v3, no Python / LSLib / granny2.
add_library(hairconv_core STATIC tools/hairconv/core.cpp tools/hairconv/curves2d.cpp tools/hairconv/validate.cpp
  tools/hairconv/pipeline.cpp tools/hairconv/pak.cpp tools/hairconv/granny.cpp tools/hairconv/dds.cpp tools/hairconv/catalogue.cpp
  tools/hairconv/all.cpp
  tools/hairconv/io.cpp)
target_compile_options(hairconv_core PRIVATE /O2 /fp:precise)
add_executable(bg3rtx_hairconv tools/hairconv/main.cpp)
target_link_libraries(bg3rtx_hairconv PRIVATE hairconv_core Cabinet)
# The launcher runs it (Preparation card) and ships beside it: building the launcher builds the converter.
add_dependencies(bg3rtx_launcher bg3rtx_hairconv)
add_executable(hairconv_test tests/hairconv_test.cpp)
target_link_libraries(hairconv_test PRIVATE hairconv_core Cabinet)
add_dependencies(hairconv_test bg3rtx_hairconv)   # it runs the converter in accented and Cyrillic folders
add_test(NAME hairconv_test COMMAND hairconv_test ${CMAKE_SOURCE_DIR}/tests/fixtures/hairconv $<TARGET_FILE:bg3rtx_hairconv>)
# --all inputs (roadmap 2f): synthetic LSPK v18 (LZ4 block / frame, zstd refused), patch override, catalogue, synthetic
# GR2 walk without granny2.dll, Pillow-compatible DXT5, and the granny-less path (exit 3, "unavailable").
add_executable(hairconv_all_test tests/hairconv_all_test.cpp)
target_link_libraries(hairconv_all_test PRIVATE hairconv_core Cabinet)
add_test(NAME hairconv_all_test COMMAND hairconv_all_test)
# The layer capture's CPU side (common/hair_capture.h): full-mask rule, stretch, .hcap v2 round trip into hairconv.
add_executable(hair_capture_cpu_test tests/hair_capture_cpu_test.cpp)
target_link_libraries(hair_capture_cpu_test PRIVATE hairconv_core Cabinet)
add_test(NAME hair_capture_cpu_test COMMAND hair_capture_cpu_test ${CMAKE_SOURCE_DIR}/tests/fixtures/hairconv)
# Preparation card (hair conversion, shader compile before Play): settings, lines and run policy.
add_executable(launcher_preparation_test tools/launcher/preparation_test.cpp tools/launcher/preparation.cpp tools/launcher/launch.cpp)
target_compile_definitions(launcher_preparation_test PRIVATE UNICODE _UNICODE)
target_link_libraries(launcher_preparation_test PRIVATE advapi32 shell32 ole32)
add_test(NAME launcher_preparation_test COMMAND launcher_preparation_test)
add_executable(launcher_ui_state_test tools/launcher/ui_state_test.cpp)
add_test(NAME launcher_ui_state_test COMMAND launcher_ui_state_test)
add_executable(launcher_web_bridge_test tools/launcher/web_bridge_test.cpp
  tools/launcher/web_bridge.cpp tools/launcher/compatibility.cpp tools/launcher/launch.cpp)
target_compile_definitions(launcher_web_bridge_test PRIVATE UNICODE _UNICODE BG3RTX_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(launcher_web_bridge_test PRIVATE advapi32)
add_test(NAME launcher_web_bridge_test COMMAND launcher_web_bridge_test)
add_executable(launcher_diagnostics_test tests/launcher_diagnostics_test.cpp
  tools/launcher/diagnostics.cpp tools/launcher/compatibility.cpp tools/launcher/gpu.cpp)
target_include_directories(launcher_diagnostics_test PRIVATE ${VULKAN_SDK}/Include)
target_compile_definitions(launcher_diagnostics_test PRIVATE UNICODE _UNICODE)
target_link_libraries(launcher_diagnostics_test PRIVATE user32)
# Offline Python tooling checks (no build products): host-visible atomics lint, every-window
# queue gates, the lean-batch energy gates, progress fragments, the coverage HANDLING table, the native ambient
# table, the gi_hit_direct replay invariant (tools/gi_hit_invariant.py), the shader compile cache keys
# (tools/shader_identity.py).
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME launcher_web_bridge_json COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_SOURCE_DIR}/tests/launcher_web_bridge_json_test.py $<TARGET_FILE:launcher_web_bridge_test>)
  add_test(NAME launcher_diagnostics_fixtures COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_SOURCE_DIR}/tests/launcher_diagnostics_test.py $<TARGET_FILE:launcher_diagnostics_test>
    ${CMAKE_BINARY_DIR}/launcher-diagnostics-fixtures)
  foreach(py_test launcher_version gi_source dlss5_teardown hotkey_poll post_recording rr_r11 opt_scene_jobs cons_reprojection cons_rr_math cons_shader_bounds core_resource_init layer_init_failure recording_lifecycle merge_scope host_atomics_lint queue_gates post_temporal_pair dialogue_pair_registration edge_flicker fold_progress coverage_handling ambient_table m4_promotion_gate m5_promotion_gate gi_hit_invariant gi_far_roof shader_identity shader_cache_key hit_material_blockers roof_cap assets_locate mesh_materials mesh_material_replay_audit vram_motion_gate package_licences diagnostics_package release_install release_setup reflection_toggle spec_cascade_check char_energy box_lights_art_energy hair_groom mesh_paks_offline mesh_paks_compact live_flow live_guard launcher_ui hair_validation hair_diagnostic batch_jobs_lint release_qual opt_profile water_surface_shader water_surface_gate assets_discovery qa_evidence build_config test_registration qa_detectors fg_log_audit fg_motion_gate fg_static_effects m1_coverage_log pan_artifacts pan_fg_evidence rebase_gate rotation_preflight hair_prefetch hair_patterns hair_storage hair_capture gpu_logging_gate package_runtime cpu_opt_jobs cpu_opt3_jobs compact_hit_jobs compact_rf_jobs roof_jobs replay_numeric replay_seed_gate linked_path sane_gates script_guards ps_suite merge_green camera_fade_table live_phases_cancel material_families p1_fg_plan release_lifecycle release_shader_equivalence em_roof_ab vt_alpha_masks_tool liveness)
    add_test(NAME ${py_test}_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/${py_test}_test.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # A unittest run that skipped cases (no asset DB, no dumped GLSL, no PowerShell) shows as Skipped, not as a pass.
    set_tests_properties(${py_test}_test PROPERTIES ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}" SKIP_REGULAR_EXPRESSION "OK \\(skipped=")
  endforeach()
  foreach(py_test gi_1ray_qual/test_analyze tileset_qual/test_evidence)
    get_filename_component(py_name ${py_test} DIRECTORY)
    add_test(NAME ${py_name}_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/live_batches/${py_test}.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(${py_name}_test PROPERTIES ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}")
  endforeach()
else()
  message(WARNING "Python 3 not found: about 100 tooling and release tests are not registered (build.ps1 -Test refuses such a run)")
endif()
# Asset database loader (layer/assetdb.cpp) against data/assetdb; skips when not built.
add_executable(se_classification_test tests/se_classification_test.cpp layer/sebridge.cpp)
target_include_directories(se_classification_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME se_classification_test COMMAND se_classification_test)
add_executable(assetdb_test tests/assetdb_test.cpp layer/assetdb.cpp layer/sebridge.cpp)
target_include_directories(assetdb_test PRIVATE ${VULKAN_SDK}/Include)
target_compile_definitions(assetdb_test PRIVATE BG3RTX_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME assetdb_test COMMAND assetdb_test)
set_tests_properties(assetdb_test PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME assetdb_malformed_test COMMAND assetdb_test --malformed)
add_executable(layer_cpu_test tests/layer_cpu_test.cpp)
add_test(NAME layer_cpu_test COMMAND layer_cpu_test)
add_executable(resource_retirement_test tests/resource_retirement_test.cpp)
add_test(NAME resource_retirement_test COMMAND resource_retirement_test)
# Light BVH for many-light sampling (common/light_tree.h, docs/DESIGN_SOTA_NEXT.md item 1).
add_executable(light_tree_test tests/light_tree_test.cpp)
add_test(NAME light_tree_test COMMAND light_tree_test)
add_executable(pan_epoch_test tests/pan_epoch_test.cpp)
add_test(NAME pan_epoch_test COMMAND pan_epoch_test)
# gi_rt_pipeline (common/rt_pipeline.h): device features, SBT layout, compute fallback.
add_executable(rt_pipeline_test tests/rt_pipeline_test.cpp)
add_test(NAME rt_pipeline_test COMMAND rt_pipeline_test)
add_executable(camera_epoch_test tests/camera_epoch_test.cpp)
add_test(NAME camera_epoch_test COMMAND camera_epoch_test)
add_executable(camera_motion_test tests/camera_motion_test.cpp)
add_test(NAME camera_motion_test COMMAND camera_motion_test)
# Scene handout increment 3 (docs/SCENE_HANDOUT_DESIGN.md 3.1): the slot state machine under every interleaving.
add_executable(scene_handout_test tests/scene_handout_test.cpp)
add_test(NAME scene_handout_test COMMAND scene_handout_test)
add_executable(dyn_hold_test tests/dyn_hold_test.cpp)
add_test(NAME dyn_hold_test COMMAND dyn_hold_test)
add_executable(rr_mode_latch_test tests/rr_mode_latch_test.cpp)
add_test(NAME rr_mode_latch_test COMMAND rr_mode_latch_test)
add_executable(hair_fibre_timing_test tests/hair_fibre_timing_test.cpp)
add_test(NAME hair_fibre_timing_test COMMAND hair_fibre_timing_test)
add_executable(sl_present_metering_test tests/sl_present_metering_test.cpp)
add_test(NAME sl_present_metering_test COMMAND sl_present_metering_test)
add_executable(fg_input_retirement_test tests/fg_input_retirement_test.cpp)
add_test(NAME fg_input_retirement_test COMMAND fg_input_retirement_test)
add_executable(fg_present_stats_test tests/fg_present_stats_test.cpp)
add_test(NAME fg_present_stats_test COMMAND fg_present_stats_test)
add_executable(fg_stability_test tests/fg_stability_test.cpp)
add_test(NAME fg_stability_test COMMAND fg_stability_test)
add_executable(fg_copy_lease_test tests/fg_copy_lease_test.cpp)
add_test(NAME fg_copy_lease_test COMMAND fg_copy_lease_test)
add_executable(fg_extent_test tests/fg_extent_test.cpp)
add_test(NAME fg_extent_test COMMAND fg_extent_test)
add_executable(sl_init_trigger_test tests/sl_init_trigger_test.cpp)
add_test(NAME sl_init_trigger_test COMMAND sl_init_trigger_test)
# bg3rtx.log size cap (common/log_rotate.h, docs/release/RELEASE_BETA.md).
add_executable(log_rotate_test tests/log_rotate_test.cpp)
add_test(NAME log_rotate_test COMMAND log_rotate_test)
add_executable(log_stats_test tests/log_stats_test.cpp)
add_test(NAME log_stats_test COMMAND log_stats_test)
# rt_omm_dyn_retry_frames and the fault-range log budget (common/omm_dyn_refusal.h, common/log_budget.h).
add_executable(omm_dyn_refusal_test tests/omm_dyn_refusal_test.cpp)
add_test(NAME omm_dyn_refusal_test COMMAND omm_dyn_refusal_test)
add_executable(async_capture_queue_test tests/async_capture_queue_test.cpp)
add_test(NAME async_capture_queue_test COMMAND async_capture_queue_test)
# rt_cascade_casters (common/cascade_casters.h, docs/TRACK_D_RT.md 6.7 item 2).
add_executable(cascade_casters_test tests/cascade_casters_test.cpp)
add_test(NAME cascade_casters_test COMMAND cascade_casters_test)
add_executable(native_light_validation_test tests/native_light_validation_test.cpp)
target_include_directories(native_light_validation_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME native_light_validation_test COMMAND native_light_validation_test)
add_executable(ufloat_interval_test tests/ufloat_interval_test.cpp)
add_test(NAME ufloat_interval_test COMMAND ufloat_interval_test)
# Box light math (common/box_light.h, rt/bg3_boxes.hlsli) against the game's box loop; ls_box=2 segments.
add_executable(box_light_test tests/box_light_test.cpp)
add_test(NAME box_light_test COMMAND box_light_test)
# rf_hit_gi: the hit's composition against the screen's chain (common/hit_gi_compose.h).
add_executable(hit_gi_compose_test tests/hit_gi_compose_test.cpp)
add_test(NAME hit_gi_compose_test COMMAND hit_gi_compose_test)
add_executable(native_hit_qualify_test tests/native_hit_qualify_test.cpp)
add_test(NAME native_hit_qualify_test COMMAND native_hit_qualify_test)
add_executable(native_hit_pool_test tests/native_hit_pool_test.cpp)
add_test(NAME native_hit_pool_test COMMAND native_hit_pool_test)
add_executable(mesh_content_id_test tests/mesh_content_id_test.cpp)
add_test(NAME mesh_content_id_test COMMAND mesh_content_id_test)
add_executable(mesh_paks_test tests/mesh_paks_test.cpp layer/shader_cache.cpp)
add_test(NAME mesh_paks_test COMMAND mesh_paks_test)
add_executable(pak_uv_join_test tests/pak_uv_join_test.cpp layer/shader_cache.cpp)
add_test(NAME pak_uv_join_test COMMAND pak_uv_join_test)
add_executable(hair_groom_asset_test tests/hair_groom_asset_test.cpp)
add_test(NAME hair_groom_asset_test COMMAND hair_groom_asset_test)
add_executable(hair_groom_decode_test tests/hair_groom_decode_test.cpp)
add_test(NAME hair_groom_decode_test COMMAND hair_groom_decode_test)
# .hgrm v3 (common/hair_groom_v3.h, LZMS via the Windows Compression API) against the Python reference decode.
add_executable(hair_groom_v3_test tests/hair_groom_v3_test.cpp)
add_test(NAME hair_groom_v3_test COMMAND hair_groom_v3_test ${CMAKE_SOURCE_DIR}/tests/fixtures/hair_v3)
add_executable(native_vt_recipes_test tests/native_vt_recipes_test.cpp)
add_test(NAME native_vt_recipes_test COMMAND native_vt_recipes_test)
# rt_hit_material_instanced (common/native_hit_instanced.h): per-draw rows of instanced wind / 2S draws.
add_executable(native_hit_instanced_test tests/native_hit_instanced_test.cpp)
add_test(NAME native_hit_instanced_test COMMAND native_hit_instanced_test)
add_executable(emissive_policy_test tests/emissive_policy_test.cpp)
add_test(NAME emissive_policy_test COMMAND emissive_policy_test)
# M5.1 water policy (common/water_policy.h): classes of the asset-DB water families, records.
add_executable(water_policy_test tests/water_policy_test.cpp)
add_test(NAME water_policy_test COMMAND water_policy_test)
# M5.3 water composition (common/water_compose.h, water_fs_patch.h): record buffer, ownership
# check, FS patch refusals; with the dumped game module (captures/, not in git) the patch itself.
add_executable(water_compose_test tests/water_compose_test.cpp)
# The shader dump folder (every FS of the water id table it holds is patched): the checkout's own
# captures/, else the main checkout's when this is a worktree under .claude/worktrees/.
get_filename_component(_bg3_root "${CMAKE_SOURCE_DIR}/../../.." ABSOLUTE)
set(BG3RTX_WATER_FS_DUMP "")
foreach(_d "${CMAKE_SOURCE_DIR}/captures/shaders" "${CMAKE_SOURCE_DIR}/../captures/shaders" "${_bg3_root}/captures/shaders")
  if(NOT BG3RTX_WATER_FS_DUMP AND EXISTS "${_d}/7b44a567771ecbec.spv")
    set(BG3RTX_WATER_FS_DUMP "${_d}")
  endif()
endforeach()
if(BG3RTX_WATER_FS_DUMP)
  add_test(NAME water_compose_test COMMAND water_compose_test "${BG3RTX_WATER_FS_DUMP}" "${CMAKE_BINARY_DIR}")
  set_tests_properties(water_compose_test PROPERTIES FIXTURES_SETUP water_fs_patched)
else()
  add_test(NAME water_compose_test COMMAND water_compose_test)
endif()
# The water FS/VS pre-audit (tools/water_audit.py) against the id tables, and spirv-val of every module
# water_compose_test patched (skips without the dumps, the asset DB or the SPIR-V tools).
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME water_audit_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/water_audit_test.py
           "${CMAKE_BINARY_DIR}" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(water_audit_test PROPERTIES SKIP_RETURN_CODE 77)
  if(BG3RTX_WATER_FS_DUMP)
    set_tests_properties(water_audit_test PROPERTIES FIXTURES_REQUIRED water_fs_patched)
  endif()
endif()
# D-EM policy in the core (ABI 24): core/em_policy.cpp against the former layer path, bit for bit.
add_executable(emissive_core_test tests/emissive_core_test.cpp core/em_policy.cpp)
target_include_directories(emissive_core_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME emissive_core_test COMMAND emissive_core_test)
# RT sun trust slot (core/sun_trust.cpp) against a fake host; gi_mv_copy source rule (common/gi_mv_source.h).
add_executable(sun_trust_test tests/sun_trust_test.cpp core/sun_trust.cpp)
target_include_directories(sun_trust_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME sun_trust_test COMMAND sun_trust_test)

# Windowless, validation-enabled R11G11B10 boundary oracle (no game hooks).
add_executable(rr_r11_fixture tools/rr_r11_fixture.cpp)
target_include_directories(rr_r11_fixture PRIVATE ${VULKAN_SDK}/Include)
target_link_directories(rr_r11_fixture PRIVATE ${VULKAN_SDK}/Lib)
target_link_libraries(rr_r11_fixture PRIVATE vulkan-1)
if(Python3_Interpreter_FOUND)
  set_tests_properties(rr_r11_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endif()

option(BG3RTX_HAIR_GPU_PROBE "Build the isolated, windowless native Hair Vulkan probe" OFF)
if(BG3RTX_HAIR_GPU_PROBE)
  add_executable(native_hair_gpu_probe tools/native_hair_gpu_probe.cpp)
  target_include_directories(native_hair_gpu_probe PRIVATE ${VULKAN_SDK}/Include)
  target_link_directories(native_hair_gpu_probe PRIVATE ${VULKAN_SDK}/Lib)
  target_link_libraries(native_hair_gpu_probe PRIVATE vulkan-1)
endif()

# Windowless analytic GPU fixture of the hidden-hit shading functions (tools/native_hit_gpu_fixture.md):
# the real native_hit_direct / native_hit_sun / native_hit_ao / hd_scatter on closed-form scenes. Its
# SPIR-V is compiled from the shader headers at build time; the test skips (77) without a ray-query device.
set(NATIVE_HIT_FIXTURE_SPV ${CMAKE_BINARY_DIR}/native_hit_gpu_fixture.spv)
file(GLOB NATIVE_HIT_FIXTURE_DEPS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/shaders/rt/*.hlsli
     ${CMAKE_SOURCE_DIR}/shaders/gi/*.hlsli ${CMAKE_SOURCE_DIR}/common/*.h)
add_custom_command(OUTPUT ${NATIVE_HIT_FIXTURE_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/native_hit_gpu_fixture.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${NATIVE_HIT_FIXTURE_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/native_hit_gpu_fixture.hlsl ${NATIVE_HIT_FIXTURE_DEPS} VERBATIM)
add_custom_target(native_hit_gpu_fixture_spv ALL DEPENDS ${NATIVE_HIT_FIXTURE_SPV})
add_executable(native_hit_gpu_fixture tools/native_hit_gpu_fixture.cpp)
target_include_directories(native_hit_gpu_fixture PRIVATE ${VULKAN_SDK}/Include)
target_link_directories(native_hit_gpu_fixture PRIVATE ${VULKAN_SDK}/Lib)
target_link_libraries(native_hit_gpu_fixture PRIVATE vulkan-1)
add_dependencies(native_hit_gpu_fixture native_hit_gpu_fixture_spv)
add_test(NAME native_hit_gpu_fixture COMMAND native_hit_gpu_fixture ${NATIVE_HIT_FIXTURE_SPV})
set_tests_properties(native_hit_gpu_fixture PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

# Scene handout increment 1 (docs/SCENE_HANDOUT_DESIGN.md 3.2): the layer's set 1 update-after-bind policy and empty
# dummy TLAS (common/scene_handout_layout.h) under validation: update after bind, fallback copy before the submit.
set(SCENE_HANDOUT_FIXTURE_SPV ${CMAKE_BINARY_DIR}/scene_handout_gpu_fixture.spv)
add_custom_command(OUTPUT ${SCENE_HANDOUT_FIXTURE_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/scene_handout_gpu_fixture.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${SCENE_HANDOUT_FIXTURE_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/scene_handout_gpu_fixture.hlsl VERBATIM)
add_custom_target(scene_handout_gpu_fixture_spv ALL DEPENDS ${SCENE_HANDOUT_FIXTURE_SPV})
add_executable(scene_handout_gpu_fixture tools/scene_handout_gpu_fixture.cpp)
target_include_directories(scene_handout_gpu_fixture PRIVATE ${VULKAN_SDK}/Include)
target_link_directories(scene_handout_gpu_fixture PRIVATE ${VULKAN_SDK}/Lib)
target_link_libraries(scene_handout_gpu_fixture PRIVATE vulkan-1)
add_dependencies(scene_handout_gpu_fixture scene_handout_gpu_fixture_spv)
add_test(NAME scene_handout_gpu_fixture COMMAND scene_handout_gpu_fixture ${SCENE_HANDOUT_FIXTURE_SPV})
set_tests_properties(scene_handout_gpu_fixture PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

# Primary strand hair GPU check (docs/RTX_HAIR_PRIMARY.md 1b): LSS camera rays and the G-buffer variant's helpers
# against the CPU reference (tests/hair_primary_gpu_test.py); skips (77) without linear swept spheres.
set(HAIR_PRIMARY_CHECK_SPV ${CMAKE_BINARY_DIR}/hair_primary_gpu_check.spv)
add_custom_command(OUTPUT ${HAIR_PRIMARY_CHECK_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_primary_gpu_check.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${HAIR_PRIMARY_CHECK_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_primary_gpu_check.hlsl ${CMAKE_SOURCE_DIR}/shaders/rt/hair_primary.hlsli VERBATIM)
set(HAIR_COVERAGE_CHECK_SPV ${CMAKE_BINARY_DIR}/hair_coverage_gpu_check.spv)
add_custom_command(OUTPUT ${HAIR_COVERAGE_CHECK_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_primary_gpu_check.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -DHP_CHECK_COVERAGE=1 -Fo ${HAIR_COVERAGE_CHECK_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_primary_gpu_check.hlsl ${CMAKE_SOURCE_DIR}/shaders/rt/hair_primary.hlsli
          ${CMAKE_SOURCE_DIR}/shaders/rt/hair_primary_coverage.hlsli VERBATIM)
set(HAIR_BSDF_CHECK_SPV ${CMAKE_BINARY_DIR}/hair_bsdf_gpu_check.spv)
add_custom_command(OUTPUT ${HAIR_BSDF_CHECK_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_bsdf_gpu_check.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${HAIR_BSDF_CHECK_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_bsdf_gpu_check.hlsl ${CMAKE_SOURCE_DIR}/shaders/rt/hair_bsdf.hlsli VERBATIM)
set(HAIR_DUAL_CHECK_SPV ${CMAKE_BINARY_DIR}/hair_dual_gpu_check.spv)
add_custom_command(OUTPUT ${HAIR_DUAL_CHECK_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_dual_gpu_check.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${HAIR_DUAL_CHECK_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_dual_gpu_check.hlsl ${CMAKE_SOURCE_DIR}/shaders/rt/hair_dual.hlsli
          ${CMAKE_SOURCE_DIR}/shaders/rt/hair_dual_table.hlsli ${CMAKE_SOURCE_DIR}/shaders/rt/hair_bsdf.hlsli
          ${CMAKE_SOURCE_DIR}/shaders/rt/hair_depth_match.hlsli
          ${CMAKE_SOURCE_DIR}/shaders/rt/hair_volume_table.hlsli
          ${CMAKE_SOURCE_DIR}/shaders/rt/hair_dual_table.hlsli ${CMAKE_SOURCE_DIR}/shaders/rt/hair_bsdf.hlsli VERBATIM)
set(HAIR_SHADOW_CHECK_SPV ${CMAKE_BINARY_DIR}/hair_shadow_gpu_check.spv)
add_custom_command(OUTPUT ${HAIR_SHADOW_CHECK_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_shadow_gpu_check.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${HAIR_SHADOW_CHECK_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_shadow_gpu_check.hlsl ${CMAKE_SOURCE_DIR}/shaders/rt/hair_primary.hlsli VERBATIM)
# 5u rt_hair_groom_nearest: hp_nearest against the strand G-buffer variant's restart loop on a twin groom.
set(HAIR_NEAREST_CHECK_SPV ${CMAKE_BINARY_DIR}/hair_nearest_gpu_check.spv)
add_custom_command(OUTPUT ${HAIR_NEAREST_CHECK_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_nearest_gpu_check.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${HAIR_NEAREST_CHECK_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_nearest_gpu_check.hlsl ${CMAKE_SOURCE_DIR}/shaders/rt/hair_primary.hlsli
          ${CMAKE_SOURCE_DIR}/shaders/rt/hair_primary_nearest.hlsli VERBATIM)
# M4.3: the game's hair term of a shadow-mapped local light (rt/bg3_materials.hlsli lobes) for gi/hair_fibre.hlsl.
set(HAIR_GAME_LIGHT_CHECK_SPV ${CMAKE_BINARY_DIR}/hair_game_light_gpu_check.spv)
add_custom_command(OUTPUT ${HAIR_GAME_LIGHT_CHECK_SPV}
  COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_game_light_gpu_check.hlsl -spirv -fspv-target-env=vulkan1.3
          -HV 2021 -T cs_6_6 -E main -O3 -Fo ${HAIR_GAME_LIGHT_CHECK_SPV}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_game_light_gpu_check.hlsl ${CMAKE_SOURCE_DIR}/shaders/rt/bg3_materials.hlsli
          ${CMAKE_SOURCE_DIR}/shaders/rt/bg3_lights.hlsli VERBATIM)
add_custom_target(hair_primary_gpu_check_spv ALL DEPENDS ${HAIR_PRIMARY_CHECK_SPV} ${HAIR_BSDF_CHECK_SPV} ${HAIR_DUAL_CHECK_SPV}
                  ${HAIR_SHADOW_CHECK_SPV} ${HAIR_COVERAGE_CHECK_SPV} ${HAIR_GAME_LIGHT_CHECK_SPV} ${HAIR_NEAREST_CHECK_SPV})
add_executable(hair_primary_gpu_check tools/hair_primary_gpu_check.cpp)
target_include_directories(hair_primary_gpu_check PRIVATE ${VULKAN_SDK}/Include)
target_link_directories(hair_primary_gpu_check PRIVATE ${VULKAN_SDK}/Lib)
target_link_libraries(hair_primary_gpu_check PRIVATE vulkan-1)
add_dependencies(hair_primary_gpu_check hair_primary_gpu_check_spv)
if(Python3_Interpreter_FOUND)
  add_test(NAME hair_primary_gpu_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/hair_primary_gpu_test.py
           $<TARGET_FILE:hair_primary_gpu_check> ${HAIR_PRIMARY_CHECK_SPV} --bsdf-spv ${HAIR_BSDF_CHECK_SPV}
           --dual-spv ${HAIR_DUAL_CHECK_SPV} --shadow-spv ${HAIR_SHADOW_CHECK_SPV} --coverage-spv ${HAIR_COVERAGE_CHECK_SPV}
           --game-light-spv ${HAIR_GAME_LIGHT_CHECK_SPV} --nearest-spv ${HAIR_NEAREST_CHECK_SPV}
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(hair_primary_gpu_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endif()

# Hair cost gate (docs/RTX_HAIR_GROOM_EXPERIMENT.md): alpha-tested cards vs an LSS strand groom on a
# standalone device. Needs VK_NV_ray_tracing_linear_swept_spheres and an input from
# python -m tools.hair_groom.bench_data, so it is a manual tool, not a CTest.
option(BG3RTX_HAIR_LSS_BENCH "Build the standalone hair LSS vs card cost bench" OFF)
if(BG3RTX_HAIR_LSS_BENCH)
  set(HAIR_LSS_SPV_DIR ${CMAKE_BINARY_DIR}/hair_lss_bench_spv)
  set(HAIR_LSS_SPVS)
  foreach(entry trace_opaque trace_alpha deform update)
    add_custom_command(OUTPUT ${HAIR_LSS_SPV_DIR}/${entry}.spv
      COMMAND ${CMAKE_COMMAND} -E make_directory ${HAIR_LSS_SPV_DIR}
      COMMAND ${VULKAN_SDK}/Bin/dxc.exe ${CMAKE_SOURCE_DIR}/tools/hair_lss_bench.hlsl -spirv -fspv-target-env=vulkan1.3
              -HV 2021 -T cs_6_6 -E ${entry} -O3 -Fo ${HAIR_LSS_SPV_DIR}/${entry}.spv
      DEPENDS ${CMAKE_SOURCE_DIR}/tools/hair_lss_bench.hlsl VERBATIM)
    list(APPEND HAIR_LSS_SPVS ${HAIR_LSS_SPV_DIR}/${entry}.spv)
  endforeach()
  add_custom_target(hair_lss_bench_spv ALL DEPENDS ${HAIR_LSS_SPVS})
  add_executable(hair_lss_bench tools/hair_lss_bench.cpp)
  target_include_directories(hair_lss_bench PRIVATE ${VULKAN_SDK}/Include)
  target_link_directories(hair_lss_bench PRIVATE ${VULKAN_SDK}/Lib)
  add_dependencies(hair_lss_bench hair_lss_bench_spv)
endif()

# Offline frame replay (tools/frame_replay.md): loads a replay pack, rebuilds
# the TLAS, dispatches the REAL production pass shader (compiled from this checkout's shaders/ at run
# time with the layer's DXC flags). The test writes a synthetic pack and replays it twice.
add_executable(frame_replay tools/frame_replay.cpp)
target_include_directories(frame_replay PRIVATE ${VULKAN_SDK}/Include)
target_link_directories(frame_replay PRIVATE ${VULKAN_SDK}/Lib)
target_link_libraries(frame_replay PRIVATE vulkan-1)
target_compile_definitions(frame_replay PRIVATE BG3RTX_SOURCE_DIR="${CMAKE_SOURCE_DIR}" BG3RTX_DXC="${VULKAN_SDK}/Bin/dxc.exe")

# Standalone DLSS5 external-memory/timeline fixture: never launched by CTest.
# GPU runs are explicit and refuse while bg3.exe/bg3_dx11.exe is running.
add_executable(dlss5_fixture tools/dlss5_fixture.cpp)
target_include_directories(dlss5_fixture PRIVATE ${VULKAN_SDK}/Include ${BG3RTX_EXTERNAL}/DLSS/include)
target_link_directories(dlss5_fixture PRIVATE ${VULKAN_SDK}/Lib)
target_link_libraries(dlss5_fixture PRIVATE vulkan-1 d3d12 dxgi d3dcompiler wintrust crypt32 bcrypt version
  ${BG3RTX_EXTERNAL}/DLSS/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib)
add_executable(dlss5_fixture_logic_test tests/dlss5_fixture_logic_test.cpp)
add_test(NAME dlss5_fixture_logic_test COMMAND dlss5_fixture_logic_test)

# Pure CPU native-NR boundary/guide contract and user-runtime selection.
add_executable(dlss5_nr_frame_test tests/dlss5_nr_frame_test.cpp)
add_test(NAME dlss5_nr_frame_test COMMAND dlss5_nr_frame_test)
add_executable(dlss5_runtime_policy_test tests/dlss5_runtime_policy_test.cpp)
add_test(NAME dlss5_runtime_policy_test COMMAND dlss5_runtime_policy_test)
add_test(NAME frame_replay_origin_adapter_test COMMAND frame_replay --origin-self-test)
add_test(NAME frame_replay_ab_statistics_test COMMAND frame_replay --ab-self-test)
add_test(NAME frame_replay_rf_test COMMAND frame_replay --rf-self-test ${CMAKE_BINARY_DIR}/frame_replay_rf_test)
set_tests_properties(frame_replay_rf_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
add_test(NAME frame_replay_ls_test COMMAND frame_replay --ls-self-test ${CMAKE_BINARY_DIR}/frame_replay_ls_test)
set_tests_properties(frame_replay_ls_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
add_test(NAME frame_replay_test COMMAND frame_replay --self-test ${CMAKE_BINARY_DIR}/frame_replay_test)
set_tests_properties(frame_replay_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
# Offline PT reference (tools/pt_reference.hlsl): furnace and slab checks of the path tracer.
add_test(NAME pt_reference_test COMMAND frame_replay --pt-self-test ${CMAKE_BINARY_DIR}/pt_reference_test)
set_tests_properties(pt_reference_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
# The pack writer's CPU side (common/replay_pack.h: manifest writer round trip, InstInfo spans,
# budget) that the live writer (layer/replay.cpp) and --synthesize share.
add_executable(replay_codec_test tests/replay_codec_test.cpp)
add_test(NAME replay_codec_test COMMAND replay_codec_test)
add_executable(replay_pack_test tests/replay_pack_test.cpp)
add_test(NAME replay_pack_test COMMAND replay_pack_test)

add_library(bg3rtx_core SHARED core/core.cpp core/gi.cpp core/ls_lights.cpp core/sun_trust.cpp core/sharc.cpp core/emissive.cpp core/em_policy.cpp core/water.cpp)
target_include_directories(bg3rtx_core PRIVATE ${VULKAN_SDK}/Include)
# SHaRC radiance cache: inject the D-EM effects-target emission. AUTO follows whether
# common/host_api.h defines BG3RTX_HOST_HAS_RT_EMISSIVE (D-EM's Bg3HostApi::rt_emissive);
# ON forces it (needs D-EM), OFF builds without it.
set(BG3RTX_SHARC_EM "AUTO" CACHE STRING "SHaRC injection of the D-EM emission: AUTO, ON or OFF")
if(BG3RTX_SHARC_EM STREQUAL "OFF")
  target_compile_definitions(bg3rtx_core PRIVATE BG3RTX_SHARC_EM=0)
elseif(BG3RTX_SHARC_EM STREQUAL "ON")
  target_compile_definitions(bg3rtx_core PRIVATE BG3RTX_SHARC_EM=1)
endif()
# A fixed PDB name would stay locked by a debugger attached to the old copy.
set_target_properties(bg3rtx_core PROPERTIES PDB_NAME "bg3rtx_core_$<CONFIG>")

add_executable(native_hit_recording_test tests/native_hit_recording_test.cpp)
add_test(NAME native_hit_recording_test COMMAND native_hit_recording_test)


add_executable(rr_post_temporal_test tests/rr_post_temporal_test.cpp)
add_test(NAME rr_post_temporal_test COMMAND rr_post_temporal_test)

add_executable(recording_history_test tests/recording_history_test.cpp)
add_test(NAME recording_history_test COMMAND recording_history_test)

add_executable(core_completion_lease_test tests/core_completion_lease_test.cpp)
target_include_directories(core_completion_lease_test PRIVATE ${VULKAN_SDK}/Include)
add_test(NAME core_completion_lease_test COMMAND core_completion_lease_test)

add_executable(frame_memo_test tests/frame_memo_test.cpp)
add_test(NAME frame_memo_test COMMAND frame_memo_test)
