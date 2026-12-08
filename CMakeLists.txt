cmake_minimum_required(VERSION 3.24)
project(P5R_VR VERSION 0.12.76 LANGUAGES C CXX ASM_MASM)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Windows x64 with Visual Studio C++ tools is required")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(cmake/Dependencies.cmake)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
include_directories("${PROJECT_SOURCE_DIR}"
  "${P5R_DEPS_DIR}/dlss/include" "${P5R_DEPS_DIR}/fsr31_dx11/include" "${P5R_DEPS_DIR}/fsr_fg31"
  "${PROJECT_SOURCE_DIR}/third_party/minhook/include"
  "${PROJECT_SOURCE_DIR}/third_party/openxr/include")
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/EHsc>")
add_library(P5R_VR SHARED
  src/host/mod.cpp
  src/input/game_input.cpp
  src/game/background_mode.cpp
  src/host/feature_host.cpp
  src/host/gpu_service.cpp
  src/renderer/shared/native_d3d11.cpp
  src/renderer/shared/diagnostics.cpp
  src/host/d3d11_observer.cpp
  src/openxr/xr_inventory.cpp
  src/host/render_trace.cpp
  src/host/pass_capture.cpp
  src/host/shader_capture.cpp
  src/game/native_shadows.cpp
  src/host/native_trace_bridge.asm
  src/game/native_shadow_bridge.asm
)
target_compile_definitions(P5R_VR PRIVATE
  [==[P5RVR_BUILD_VERSION="0.12.76"]==]
)
target_link_libraries(P5R_VR PRIVATE
  native_graphics_menu
  fp_menu_validation
  controller_input
  launch_render_settings
  minhook
  stereo_replay
  d3d11
  dxgi
  user32
  bcrypt
  d3dcompiler
  version
  native_menu_settings
  ole32
)
add_library(P5R_VR_Features SHARED
  src/host/features.cpp
)
target_link_libraries(P5R_VR_Features PRIVATE
  user32
  ole32
)
add_library(P5R_VR_Launcher SHARED
  src/standalone/standalone_launcher.cpp
)
target_link_libraries(P5R_VR_Launcher PRIVATE
  psapi
  user32
  ole32
)
add_library(P5R_VR_Renderer SHARED
  src/renderer/runtime/pipeline_probe.cpp
  src/renderer/runtime/runtime_bootstrap.cpp
  src/renderer/shared/frame_replay.cpp
  src/renderer/shared/depth_stencil_blit.cpp
  src/renderer/shared/deferred_lighting.cpp
  src/renderer/shared/temporal_surface.cpp
  src/upscaling/dlss_replay.cpp
  src/upscaling/dlss_d3d11.cpp
  src/upscaling/dlss_settings.cpp
  src/upscaling/fsr_d3d11.cpp
  src/upscaling/fsr_replay.cpp
  src/upscaling/fsr_settings.cpp
  src/renderer/shared/frame_resource_pool.cpp
  src/renderer/shared/draw_snapshot.cpp
  src/game/gfd_camera.cpp
  src/renderer/shared/native_d3d11.cpp
  src/renderer/shared/synthetic_scene.cpp
  src/renderer/shared/diagnostics.cpp
  src/openxr/xr_runtime.cpp
  src/renderer/shared/texture_blit.cpp
  src/renderer/shared/ui_projection.cpp
  src/settings/launch_render_settings.cpp
  src/renderer/shared/ui_depth.cpp
  src/renderer/shared/native_ui_filter.cpp
  src/openxr/xr_controller_input.cpp
  src/input/controller_input.cpp
)
target_compile_definitions(P5R_VR_Renderer PRIVATE
  [==[P5R_FRAME_SETTINGS=L"runtime-bindings.ini"]==]
  [==[P5R_FRAME_OUTPUT=L"vr"]==]
  [==[P5R_FRAME_USER_SETTINGS]==]
  [==[P5R_FRAME_AUTOSTART]==]
  [==[P5R_FRAME_TIGHT_CULLING]==]
  [==[P5R_FRAME_STEREO]==]
  [==[P5R_FRAME_XR]==]
  [==[P5R_FRAME_HUD]==]
  [==[P5R_FRAME_BACKGROUND]==]
  [==[P5R_FRAME_FAST]==]
  [==[P5R_FRAME_TEMPORAL_DATA]==]
  [==[P5R_FRAME_DLSS]==]
  [==[P5R_FRAME_FSR]==]
  [==[P5R_FRAME_DYNAMIC_CAMERA]==]
  [==[P5R_FRAME_SUPERRESOLUTION]==]
  [==[P5R_FRAME_RESOLUTION_AUDIT]==]
  [==[P5R_FRAME_PRESENTATION_SIZE]==]
  [==[P5R_FRAME_NO_GPU_TIMERS]==]
  [==[P5R_BENCH_SCENES=40]==]
  [==[P5R_RETAINED_POOL_MAX=4294967296ULL]==]
  [==[P5R_FRAME_PRESENT_MODE]==]
  [==[P5R_FRAME_FINAL_UI]==]
  [==[P5R_DLSS_RUNTIME=L"dlss"]==]
)
target_compile_options(P5R_VR_Renderer PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/Ob3>")
set_property(TARGET P5R_VR_Renderer PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
set_property(TARGET P5R_VR_Renderer PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
target_link_libraries(P5R_VR_Renderer PRIVATE
  minhook
  d3d11
  dxgi
  d3dcompiler
  bcrypt
  windowscodecs
  ole32
  user32
  version
  wintrust
  crypt32
  "${P5R_DEPS_DIR}/dlss/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib"
  "${P5R_DEPS_DIR}/fsr31_dx11/lib/ffx_backend_dx11_x64.lib"
  "${P5R_DEPS_DIR}/fsr31_dx11/lib/ffx_fsr3upscaler_x64.lib"
)
add_library(P5R_VR_Renderer_FG SHARED
  src/renderer/runtime/pipeline_probe.cpp
  src/renderer/runtime/runtime_bootstrap.cpp
  src/renderer/shared/frame_replay.cpp
  src/renderer/shared/depth_stencil_blit.cpp
  src/renderer/shared/deferred_lighting.cpp
  src/renderer/shared/temporal_surface.cpp
  src/upscaling/dlss_replay.cpp
  src/upscaling/dlss_d3d11.cpp
  src/upscaling/dlss_settings.cpp
  src/upscaling/fsr_d3d11.cpp
  src/upscaling/fsr_replay.cpp
  src/upscaling/fsr_settings.cpp
  src/renderer/shared/frame_resource_pool.cpp
  src/renderer/shared/draw_snapshot.cpp
  src/game/gfd_camera.cpp
  src/renderer/shared/native_d3d11.cpp
  src/renderer/shared/synthetic_scene.cpp
  src/renderer/shared/diagnostics.cpp
  src/openxr/xr_runtime.cpp
  src/renderer/shared/texture_blit.cpp
  src/renderer/shared/ui_projection.cpp
  src/settings/launch_render_settings.cpp
  src/renderer/shared/ui_depth.cpp
  src/renderer/shared/native_ui_filter.cpp
  src/openxr/xr_controller_input.cpp
  src/input/controller_input.cpp
  src/frame_generation/fg_render_session.cpp
  src/frame_generation/fg_transport.cpp
  src/frame_generation/dlss_frame_generation.cpp
  src/frame_generation/fg_camera.cpp
  src/frame_generation/fg_stereo_inputs.cpp
  src/frame_generation/fg_native_observer.cpp
  src/frame_generation/fg_endpoint_geometry.cpp
  src/frame_generation/fg_endpoint_store.cpp
  src/game/native_frame_rate.cpp
  src/frame_generation/fsr_frame_generation.cpp
)
target_compile_definitions(P5R_VR_Renderer_FG PRIVATE
  [==[P5R_FRAME_SETTINGS=L"runtime-bindings.ini"]==]
  [==[P5R_FRAME_OUTPUT=L"vr"]==]
  [==[P5R_FRAME_USER_SETTINGS]==]
  [==[P5R_FRAME_AUTOSTART]==]
  [==[P5R_FRAME_TIGHT_CULLING]==]
  [==[P5R_FRAME_STEREO]==]
  [==[P5R_FRAME_XR]==]
  [==[P5R_FRAME_HUD]==]
  [==[P5R_FRAME_BACKGROUND]==]
  [==[P5R_FRAME_FAST]==]
  [==[P5R_FRAME_TEMPORAL_DATA]==]
  [==[P5R_FRAME_DLSS]==]
  [==[P5R_FRAME_FSR]==]
  [==[P5R_FRAME_DYNAMIC_CAMERA]==]
  [==[P5R_FRAME_SUPERRESOLUTION]==]
  [==[P5R_FRAME_RESOLUTION_AUDIT]==]
  [==[P5R_FRAME_PRESENTATION_SIZE]==]
  [==[P5R_FRAME_NO_GPU_TIMERS]==]
  [==[P5R_BENCH_SCENES=40]==]
  [==[P5R_RETAINED_POOL_MAX=4294967296ULL]==]
  [==[P5R_FRAME_PRESENT_MODE]==]
  [==[P5R_FRAME_FINAL_UI]==]
  [==[P5R_FRAME_FG_RUNTIME]==]
  [==[P5R_FRAME_FG_NATIVE_HISTORY]==]
  [==[PLATFORM_WINDOWS]==]
  [==[P5R_FSR_FRAME_GENERATION]==]
  [==[P5R_DLSS_RUNTIME=L"dlss"]==]
)
target_compile_options(P5R_VR_Renderer_FG PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/Ob3>")
set_property(TARGET P5R_VR_Renderer_FG PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
set_property(TARGET P5R_VR_Renderer_FG PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
target_link_libraries(P5R_VR_Renderer_FG PRIVATE
  minhook
  d3d11
  dxgi
  d3dcompiler
  bcrypt
  windowscodecs
  ole32
  user32
  version
  wintrust
  crypt32
  "${P5R_DEPS_DIR}/dlss/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib"
  "${P5R_DEPS_DIR}/fsr31_dx11/lib/ffx_backend_dx11_x64.lib"
  "${P5R_DEPS_DIR}/fsr31_dx11/lib/ffx_fsr3upscaler_x64.lib"
  d3d12
)
add_library(P5R_CameraDriver9 SHARED
  src/game/camera/probe.cpp
  src/game/native_camera_patch.cpp
  src/game/gfd_camera.cpp
  src/renderer/shared/diagnostics.cpp
  src/game/camera/bridge.asm
)
target_compile_definitions(P5R_CameraDriver9 PRIVATE
  [==[P5R_CAMERA_SETTINGS=L"camera-driver9.ini"]==]
  [==[P5R_CAMERA_TIGHT_CULLING]==]
)
target_link_libraries(P5R_CameraDriver9 PRIVATE
  minhook_camera
  d3d11
  d3dcompiler
  bcrypt
  user32
  ole32
)
add_library(P5R_VisibilityProbe4 SHARED
  src/game/culling/probe.cpp
  src/game/native_camera_patch.cpp
  src/game/gfd_camera.cpp
  src/renderer/shared/diagnostics.cpp
  src/game/culling/bridge.asm
)
target_compile_definitions(P5R_VisibilityProbe4 PRIVATE
  [==[P5R_VISIBILITY_TIGHT_CULLING]==]
)
target_link_libraries(P5R_VisibilityProbe4 PRIVATE
  minhook_camera
  d3d11
  d3dcompiler
  bcrypt
  user32
  ole32
)
add_library(P5R_RenderSizeDriver SHARED
  src/game/runtime/render_size_driver.cpp
  src/renderer/shared/diagnostics.cpp
)
target_link_libraries(P5R_RenderSizeDriver PRIVATE
  minhook
  d3d11
  bcrypt
  user32
  ole32
)
add_library(P5R_PresentationProbe SHARED
  src/game/runtime/presentation_probe.cpp
  src/renderer/shared/diagnostics.cpp
)
target_link_libraries(P5R_PresentationProbe PRIVATE
  minhook
  bcrypt
  d3d11
  dxgi
  user32
  ole32
)
add_library(P5R_CrowdDensity SHARED
  src/game/crowds/probe.cpp
  src/renderer/shared/diagnostics.cpp
  src/game/crowds/bridge.asm
)
target_compile_options(P5R_CrowdDensity PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/Ob3>")
set_property(TARGET P5R_CrowdDensity PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
set_property(TARGET P5R_CrowdDensity PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
target_link_libraries(P5R_CrowdDensity PRIVATE
  minhook
  bcrypt
  user32
  ole32
)
add_library(P5R_CrowdAnimation SHARED
  src/game/crowds/animation.cpp
  src/renderer/shared/diagnostics.cpp
)
target_compile_options(P5R_CrowdAnimation PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/Ob3>")
set_property(TARGET P5R_CrowdAnimation PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
set_property(TARGET P5R_CrowdAnimation PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
target_link_libraries(P5R_CrowdAnimation PRIVATE
  minhook
  bcrypt
  user32
  ole32
)
add_library(P5R_FP_Compat SHARED
  src/first_person/battle_indicator_native.cpp
  src/first_person/runtime.cpp
  src/first_person/mouse_input.cpp
  src/first_person/bridge.asm
  src/first_person/cover_handoff_bridge.asm
)
set_property(TARGET P5R_FP_Compat PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_link_libraries(P5R_FP_Compat PRIVATE
  fp_compat_core
  fp_compat_minhook
  bcrypt
  user32
  ole32
)
set_target_properties(P5R_FP_Compat PROPERTIES OUTPUT_NAME P5R_FP)
add_library(controller_input STATIC
  src/input/controller_input.cpp
  src/input/controller_settings.cpp
)
add_library(fp_menu_validation STATIC
  src/first_person/settings.cpp
)
add_library(launch_render_settings STATIC
  src/settings/launch_render_settings.cpp
)
add_library(minhook STATIC
  third_party/minhook/src/buffer.c
  third_party/minhook/src/hook.c
  third_party/minhook/src/trampoline.c
  third_party/minhook/src/hde/hde64.c
)
target_compile_definitions(minhook PRIVATE
  [==[MAX_MEMORY_RANGE=0x60000000]==]
)
add_library(native_graphics_menu STATIC
  src/settings/native_graphics_menu.cpp
  src/settings/native_menu_sprite_bridge.asm
)
add_library(native_menu_settings STATIC
  src/settings/native_menu_settings.cpp
)
add_library(stereo_replay STATIC
  src/renderer/shared/stereo_replay.cpp
)
add_library(minhook_camera STATIC
  third_party/minhook/src/buffer.c
  third_party/minhook/src/hook.c
  third_party/minhook/src/trampoline.c
  third_party/minhook/src/hde/hde64.c
)
target_compile_definitions(minhook_camera PRIVATE
  [==[MAX_MEMORY_RANGE=0x60000000]==]
)
add_library(fp_compat_core STATIC
  src/first_person/settings.cpp
  src/first_person/settings_file.cpp
)
set_property(TARGET fp_compat_core PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_library(fp_compat_minhook STATIC
  third_party/minhook_fp/src/buffer.c
  third_party/minhook_fp/src/hook.c
  third_party/minhook_fp/src/trampoline.c
  third_party/minhook_fp/src/hde/hde64.c
)
target_compile_definitions(fp_compat_minhook PRIVATE
  [==[MAX_MEMORY_RANGE=0x60000000]==]
)
set_property(TARGET fp_compat_minhook PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_custom_target(full_mod ALL DEPENDS P5R_VR P5R_VR_Features P5R_VR_Launcher P5R_VR_Renderer P5R_VR_Renderer_FG P5R_CameraDriver9 P5R_VisibilityProbe4 P5R_RenderSizeDriver P5R_PresentationProbe P5R_CrowdDensity P5R_CrowdAnimation P5R_FP_Compat openxr_loader)
install(FILES "$<TARGET_FILE:P5R_VR>" "$<TARGET_FILE:P5R_VR_Features>" DESTINATION . COMPONENT P5RRuntime)
install(FILES "$<TARGET_FILE:P5R_VR_Launcher>" DESTINATION launcher COMPONENT P5RRuntime)
foreach(P5R_RUNTIME_TARGET P5R_VR_Renderer P5R_VR_Renderer_FG P5R_CameraDriver9 P5R_VisibilityProbe4 P5R_RenderSizeDriver P5R_PresentationProbe P5R_CrowdDensity P5R_CrowdAnimation openxr_loader)
  install(FILES "$<TARGET_FILE:${P5R_RUNTIME_TARGET}>" DESTINATION runtime COMPONENT P5RRuntime)
endforeach()
install(FILES "$<TARGET_FILE:P5R_FP_Compat>" DESTINATION camera COMPONENT P5RRuntime)
install(FILES "${P5R_DEPS_DIR}/dlss/lib/Windows_x86_64/rel/nvngx_dlss.dll" DESTINATION runtime/dlss COMPONENT P5RRuntime)
install(FILES "${P5R_DEPS_DIR}/dlss_fg/nvngx_dlssg.dll" DESTINATION runtime/dlss_fg COMPONENT P5RRuntime)
install(FILES "${P5R_DEPS_DIR}/fsr_fg31/bin/amd_fidelityfx_loader_dx12.dll" "${P5R_DEPS_DIR}/fsr_fg31/bin/amd_fidelityfx_framegeneration_dx12.dll" DESTINATION runtime/fsr_fg31 COMPONENT P5RRuntime)
install(DIRECTORY third_party/licenses/ DESTINATION notices COMPONENT P5RRuntime)
install(FILES "${P5R_DEPS_DIR}/dlss/LICENSE.txt" DESTINATION notices RENAME DLSS.txt COMPONENT P5RRuntime)
install(FILES "${P5R_DEPS_DIR}/fsr31_dx11/LICENSE.txt" DESTINATION notices RENAME FSR.txt COMPONENT P5RRuntime)
install(FILES "${P5R_DEPS_DIR}/fsr_fg31/LICENSE.md" DESTINATION notices RENAME FSR-FrameGeneration.txt COMPONENT P5RRuntime)
