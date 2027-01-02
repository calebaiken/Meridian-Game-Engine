# The SDK directory is populated explicitly by tools/prepare-linux.py.
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "The pinned DXVK Native runtime targets Linux x86-64.")
endif()
set(MERIDIAN_LINUX_SDK "${CMAKE_BINARY_DIR}/sdk" CACHE PATH "Meridian native Linux SDK")
set(sdk "${MERIDIAN_LINUX_SDK}")
if(NOT EXISTS "${sdk}/dxvk/d3d11.h")
  message(FATAL_ERROR "Run python3 tools/prepare-linux.py \"${sdk}\" before configuring Linux.")
endif()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
find_package(PNG REQUIRED)
find_package(JPEG REQUIRED)
find_package(SDL2 2.26 CONFIG REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(AV REQUIRED IMPORTED_TARGET libavformat>=59 libavcodec>=59 libavutil>=57 libswresample>=4)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_BUILD_RPATH_USE_ORIGIN TRUE)
set(CMAKE_INSTALL_RPATH "$ORIGIN/lib")
add_compile_options(-ffunction-sections -fdata-sections $<$<CONFIG:Release>:-O2>)
# A relative RPATH also covers DXGI when the loader resolves it through D3D11.
add_link_options("LINKER:--gc-sections" "LINKER:--disable-new-dtags")

set(graphics_libs "${sdk}/lib/libdxvk_d3d11.so.0" "${sdk}/lib/libdxvk_dxgi.so.0")
list(APPEND player_notices "${sdk}/licenses/DirectXMath-LICENSE.txt" "${sdk}/licenses/DXVK-LICENSE.txt")
foreach(path IN LISTS graphics_libs)
  get_filename_component(name "${path}" NAME)
  configure_file("${path}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lib/${name}" COPYONLY)
endforeach()
foreach(path IN LISTS player_notices)
  get_filename_component(name "${path}" NAME)
  configure_file("${path}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/${name}" COPYONLY)
endforeach()

set(shader_output "${CMAKE_BINARY_DIR}/generated")
set(shader_header "${shader_output}/meridian/shaders.hpp")
set(studio_header "${shader_output}/meridian/studio_shaders.hpp")
file(GLOB_RECURSE shader_sources CONFIGURE_DEPENDS engine/shaders/*.hlsl engine/shaders/*.hlsli)
add_custom_command(OUTPUT "${shader_header}" "${studio_header}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/shader_cache.py" extract "${shader_output}/meridian"
  DEPENDS tools/shader_cache.py tools/shader_build.cpp engine/shaders/portable.dxbc ${shader_sources}
  VERBATIM)
add_custom_target(meridian-shaders DEPENDS "${shader_header}" "${studio_header}")

add_library(native_graphics INTERFACE)
target_include_directories(native_graphics SYSTEM INTERFACE "${sdk}/dxvk" "${sdk}/math"
  "${CMAKE_SOURCE_DIR}/engine/linux/annotations")
target_link_libraries(native_graphics INTERFACE ${graphics_libs} SDL2::SDL2)
add_library(studio_ui STATIC ${ui_sources} "${sdk}/imgui/imgui_impl_sdl2.cpp")
target_include_directories(studio_ui PUBLIC ${IM} ${IM}/backends "${sdk}/imgui" PRIVATE "${shader_output}")
target_link_libraries(studio_ui PRIVATE native_graphics)
add_dependencies(studio_ui meridian-shaders)

add_library(meridian STATIC ${engine_sources} engine/linux/button_devices.cpp
  engine/linux/image_io.cpp engine/linux/media.cpp engine/linux/package.cpp)
target_include_directories(meridian PUBLIC "${CMAKE_SOURCE_DIR}" PRIVATE "${shader_output}")
target_link_libraries(meridian PUBLIC native_graphics Threads::Threads PRIVATE PNG::PNG JPEG::JPEG PkgConfig::AV)
add_dependencies(meridian meridian-shaders)
add_library(editor_core STATIC ${editor_sources} editor/linux/dialogs.cpp)
target_link_libraries(editor_core PUBLIC meridian studio_ui)

add_executable(MeridianPlayer player/linux/main.cpp player/launch.cpp player/linux/window.cpp)
target_compile_definitions(MeridianPlayer PRIVATE MERIDIAN_PLAYER)
target_link_libraries(MeridianPlayer PRIVATE meridian)
add_executable(MeridianStudio editor/linux/window.cpp tools/cli.cpp)
set_target_properties(MeridianStudio PROPERTIES OUTPUT_NAME Meridian)
target_link_libraries(MeridianStudio PRIVATE editor_core)
add_dependencies(MeridianStudio MeridianPlayer)
add_executable(meridian-cli tools/linux_console.cpp)
target_include_directories(meridian-cli PRIVATE "${CMAKE_SOURCE_DIR}")
add_dependencies(meridian-cli MeridianStudio)

install(TARGETS MeridianStudio MeridianPlayer meridian-cli RUNTIME DESTINATION .)
install(FILES ${graphics_libs} DESTINATION lib)
install(FILES ${player_notices} DESTINATION licenses)

include(CTest)
if(BUILD_TESTING)
  foreach(test scene physics fields qa-fields sprites runtime rig layers qa-dynamics qa-sensors
               prefilter qa-prefilter qa-rotation playback qa-playback qa-transport input-map qa-input-map
               responses qa-responses input-trace qa-input-trace qa-camera shutter qa-shutter lens qa-lens qa-lens-camera
               qa-rig-intervals box qa-box rig-color qa-color-tracks qa-color-import curve-detail qa-curve-detail
               linux-files linux-images linux-input linux-launch linux-media qa-physics-storage qa-pose-workspace
               sphere-cast qa-sphere-cast cast-batch qa-cast-batch
               bevel gravity-scale qa-gravity-scale qa-crossfade qa-transition-shutter
               movie-clock qa-movie-clock
               audio-envelope qa-audio-envelope subpixel qa-subpixel)
    add_executable(test-${test} tests/${test}.cpp)
    target_link_libraries(test-${test} PRIVATE meridian)
    add_test(NAME ${test} COMMAND test-${test})
    set_tests_properties(${test} PROPERTIES TIMEOUT 45)
  endforeach()
  foreach(test qa-lens-poses qa-lens-render qa-profiler qa-contact qa-sun qa-bevel qa-crossfade-render qa-spatial-render)
    add_executable(test-${test} tests/${test}.cpp)
    target_link_libraries(test-${test} PRIVATE meridian SDL2::SDL2)
    add_test(NAME ${test} COMMAND xvfb-run -a -s "-screen 0 1600x1000x24 -nolisten tcp"
      $<TARGET_FILE:test-${test}> --warp)
    set_tests_properties(${test} PROPERTIES TIMEOUT 75)
  endforeach()
  target_link_libraries(test-layers PRIVATE editor_core)
  meridian_probes()
  target_link_libraries(test-linux-images PRIVATE JPEG::JPEG)
  target_link_libraries(test-linux-media PRIVATE PkgConfig::AV)
  target_sources(test-linux-launch PRIVATE player/launch.cpp)
  add_executable(test-linux-package tests/linux-package.cpp)
  target_link_libraries(test-linux-package PRIVATE meridian)
  target_link_options(test-linux-package PRIVATE "LINKER:--wrap=fsync")
  add_dependencies(test-linux-package MeridianPlayer)
  add_test(NAME linux-package COMMAND test-linux-package "$<TARGET_FILE:MeridianPlayer>")
  add_executable(test-linux-dialogs tests/linux-dialogs.cpp editor/linux/dialogs.cpp)
  target_include_directories(test-linux-dialogs PRIVATE "${CMAKE_SOURCE_DIR}")
  target_link_libraries(test-linux-dialogs PRIVATE SDL2::SDL2)
  target_link_options(test-linux-dialogs PRIVATE "LINKER:--wrap=posix_spawn" "LINKER:--wrap=SDL_ShowMessageBox")
  add_test(NAME linux-dialogs COMMAND test-linux-dialogs)
  add_test(NAME qa-dynamics-accuracy COMMAND test-qa-dynamics --accuracy)
  add_test(NAME cli-headless COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cli-headless.py"
    "$<TARGET_FILE:meridian-cli>")
  set_tests_properties(cli-headless PROPERTIES TIMEOUT 30)
  set_tests_properties(linux-dialogs linux-package qa-dynamics-accuracy PROPERTIES TIMEOUT 45)
endif()
