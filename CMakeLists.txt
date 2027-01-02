cmake_minimum_required(VERSION 3.24)
project(Meridian VERSION 0.20.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")
set(IM vendor/imgui)
set(ui_sources ${IM}/imgui.cpp ${IM}/imgui_widgets.cpp ${IM}/imgui_tables.cpp
  ${IM}/imgui_draw.cpp ${IM}/backends/imgui_impl_dx11.cpp)
set(engine_sources engine/scene.cpp engine/runtime.cpp engine/physics.cpp engine/dynamics.cpp engine/renderer.cpp
  engine/assets.cpp engine/geometry.cpp engine/box.cpp engine/bevel.cpp engine/curve_detail.cpp engine/rig.cpp engine/color_target.cpp
  engine/d3d11/materials.cpp engine/d3d11/sky.cpp engine/d3d11/lights.cpp engine/d3d11/profile.cpp
  engine/radiance.cpp engine/prefilter.cpp engine/fields.cpp engine/sprites.cpp
  engine/playback.cpp engine/input_map.cpp engine/button_devices.cpp
  engine/responses.cpp engine/input_trace.cpp engine/camera.cpp engine/shutter.cpp engine/lens.cpp)
set(editor_sources editor/studio.cpp editor/dialogs.cpp editor/panels.cpp editor/viewport.cpp editor/performance.cpp
  editor/rig.cpp editor/audio.cpp editor/dynamics.cpp editor/lighting.cpp editor/fields.cpp editor/layers.cpp editor/sprites.cpp
  editor/project.cpp editor/actions.cpp editor/input.cpp editor/camera.cpp editor/taper.cpp)
set(player_notices vendor/cgltf-LICENSE.txt vendor/json-LICENSE.txt)
install(FILES vendor/imgui/LICENSE.txt DESTINATION licenses RENAME imgui.txt)
install(FILES vendor/ProggyClean-LICENSE.txt DESTINATION licenses)

# Optional measurements are excluded from normal builds and from the install.
function(meridian_probes)
  add_executable(bench-color EXCLUDE_FROM_ALL tests/bench-color.cpp)
  add_executable(bench-physics EXCLUDE_FROM_ALL tests/physics-performance.cpp)
  add_executable(physics-trace EXCLUDE_FROM_ALL tests/physics-trace.cpp)
  foreach(probe bench-color bench-physics physics-trace)
    target_link_libraries(${probe} PRIVATE meridian)
  endforeach()
endfunction()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(cmake/linux.cmake)
  return()
elseif(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "Supported hosts are Windows x64 with MSVC and Linux x86-64.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(NOMINMAX UNICODE _UNICODE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
add_compile_options(/utf-8 /permissive- /Zc:__cplusplus /Gy /Gw /MP2)
add_link_options(/OPT:REF /OPT:ICF /INCREMENTAL:NO)
add_library(studio_ui STATIC ${ui_sources} ${IM}/backends/imgui_impl_win32.cpp)
target_include_directories(studio_ui PUBLIC ${IM} ${IM}/backends)
add_library(meridian STATIC ${engine_sources} engine/image_io.cpp engine/media.cpp engine/aac_preroll.cpp engine/package.cpp)
include(cmake/shaders.cmake)
target_include_directories(meridian PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(meridian PUBLIC d3d11 dxgi ole32 windowscodecs PRIVATE xinput9_1_0)
add_library(editor_core STATIC ${editor_sources})
target_link_libraries(editor_core PUBLIC meridian studio_ui comdlg32 shell32 dwmapi)
add_executable(MeridianPlayer WIN32 player/main.cpp player/launch.cpp player/window.cpp editor/app.rc)
target_compile_definitions(MeridianPlayer PRIVATE MERIDIAN_PLAYER)
target_include_directories(MeridianPlayer PRIVATE editor)
target_link_libraries(MeridianPlayer PRIVATE meridian shell32)
set(notice_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/licenses")
add_custom_target(player-notices
  COMMAND ${CMAKE_COMMAND} -E make_directory "${notice_dir}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${player_notices} "${notice_dir}"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
add_dependencies(MeridianPlayer player-notices)
add_executable(MeridianStudio WIN32 editor/window.cpp editor/app.rc tools/cli.cpp)
add_dependencies(MeridianStudio MeridianPlayer)
target_include_directories(MeridianStudio PRIVATE editor)
# The default /IMPLIB:Meridian.lib aliases the engine archive. MSBuild then
# treats the engine as an output and misses engine-only changes on relink.
set_target_properties(MeridianStudio PROPERTIES OUTPUT_NAME Meridian ARCHIVE_OUTPUT_NAME MeridianStudio)
target_link_libraries(MeridianStudio PRIVATE editor_core)
add_executable(meridian-cli tools/console.cpp)
target_link_options(meridian-cli PRIVATE /NODEFAULTLIB /ENTRY:startConsole)
target_link_libraries(meridian-cli PRIVATE kernel32)
add_dependencies(meridian-cli MeridianStudio)
include(CTest)
if(BUILD_TESTING)
  foreach(test scene physics fields qa-fields sprites qa-sprites runtime media render materials rig rig-render cinematic editor layers
               qa-workbench qa-dynamics qa-sensors qa-rigging lighting radiance qa-radiance
               prefilter qa-prefilter qa-rotation qa-sky qa-lights qa-bloom shading qa-shading
               playback qa-playback package qa-package qa-transport
               input-map qa-input-map qa-button-devices responses qa-responses input-trace qa-input-trace
               camera qa-camera camera-render qa-camera-render qa-camera-editor
               shutter qa-shutter exposure qa-exposure qa-shutter-editor qa-pivots qa-rig-intervals
               box qa-box qa-taper-render qa-taper-editor
               rig-color qa-color-tracks qa-color-render qa-color-editor qa-color-import
               curve-detail qa-curve-detail qa-detail-render qa-detail-editor
               lens qa-lens qa-lens-camera qa-lens-render qa-lens-poses qa-lens-editor
               qa-physics-storage qa-pose-workspace qa-profiler qa-profile-editor
               sphere-cast qa-sphere-cast qa-style-editor qa-contact
               cast-batch qa-cast-batch qa-sun qa-sun-editor
               bevel qa-bevel qa-bevel-editor gravity-scale qa-gravity-scale
               qa-crossfade qa-crossfade-render qa-crossfade-editor qa-transition-shutter
               qa-aac-preroll
               movie-clock qa-movie-clock
               audio-envelope qa-audio-envelope qa-audio-editor
               subpixel qa-subpixel qa-spatial-render qa-spatial-editor)
    add_executable(test-${test} tests/${test}.cpp)
    target_link_libraries(test-${test} PRIVATE meridian)
    add_test(NAME ${test} COMMAND test-${test})
  endforeach()
  meridian_probes()
  add_test(NAME cli COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(cli PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME player COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/player.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(player PROPERTIES TIMEOUT 120)
  add_test(NAME actions COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/actions.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(actions PROPERTIES TIMEOUT 120)
  add_test(NAME camera-cli COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/camera.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(camera-cli PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME shutter-cli COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/shutter.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(shutter-cli PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
  add_test(NAME inspect-model COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/model-info.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(inspect-model PROPERTIES TIMEOUT 120)
  add_test(NAME box-cli COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/box.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(box-cli PROPERTIES TIMEOUT 120)
  add_test(NAME detail-cli COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/detail.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(detail-cli PROPERTIES TIMEOUT 120)
  add_test(NAME color-animation COMMAND powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/color-animation.ps1" -Cli "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(color-animation PROPERTIES TIMEOUT 120)
  add_executable(test-qa-player-window tests/qa-player-window.cpp player/window.cpp)
  target_link_libraries(test-qa-player-window PRIVATE meridian shell32)
  add_test(NAME qa-player-window COMMAND test-qa-player-window)
  set_tests_properties(qa-player-window PROPERTIES TIMEOUT 35)
  add_dependencies(test-editor MeridianPlayer)
  add_dependencies(test-qa-workbench MeridianPlayer)
  target_link_libraries(test-editor PRIVATE editor_core)
  target_link_libraries(test-layers PRIVATE editor_core)
  target_link_libraries(test-qa-workbench PRIVATE editor_core)
  target_link_libraries(test-qa-camera-editor PRIVATE editor_core)
  add_dependencies(test-qa-camera-editor MeridianPlayer)
  target_link_libraries(test-qa-shutter-editor PRIVATE editor_core mfplat mfreadwrite mfuuid)
  add_dependencies(test-qa-shutter-editor MeridianPlayer)
  target_link_libraries(test-qa-pivots PRIVATE editor_core)
  target_link_libraries(test-qa-taper-editor PRIVATE editor_core)
  target_link_libraries(test-qa-color-editor PRIVATE editor_core)
  target_link_libraries(test-qa-detail-editor PRIVATE editor_core)
  target_link_libraries(test-qa-lens-editor PRIVATE editor_core)
  target_link_libraries(test-qa-profile-editor PRIVATE editor_core)
  target_link_libraries(test-qa-style-editor PRIVATE editor_core)
  target_link_libraries(test-qa-sun-editor PRIVATE editor_core)
  target_link_libraries(test-qa-bevel-editor PRIVATE editor_core)
  target_link_libraries(test-qa-crossfade-editor PRIVATE editor_core)
  target_link_libraries(test-qa-audio-editor PRIVATE editor_core)
  target_link_libraries(test-qa-spatial-editor PRIVATE editor_core)
  add_test(NAME qa-dynamics-accuracy COMMAND test-qa-dynamics --accuracy)
  set_tests_properties(editor qa-workbench qa-camera-editor qa-shutter-editor qa-pivots qa-taper-editor qa-color-editor qa-detail-editor qa-lens-editor qa-profile-editor qa-style-editor qa-sun-editor qa-bevel-editor qa-crossfade-editor qa-audio-editor qa-spatial-editor
    PROPERTIES FAIL_REGULAR_EXPRESSION "imgui-error")
endif()
install(TARGETS MeridianStudio MeridianPlayer meridian-cli RUNTIME DESTINATION .)
install(FILES ${player_notices} DESTINATION licenses)
