# Keep the compiler out of the editor's runtime and install directories.
add_executable(meridian-shader-build EXCLUDE_FROM_ALL tools/shader_build.cpp)
target_link_libraries(meridian-shader-build PRIVATE d3dcompiler)
set_target_properties(meridian-shader-build PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")

set(shader_dir "${CMAKE_CURRENT_SOURCE_DIR}/engine/shaders")
set(shader_output "${CMAKE_CURRENT_BINARY_DIR}/generated/$<CONFIG>")
set(shader_header "${shader_output}/meridian/shaders.hpp")
file(GLOB_RECURSE shader_sources CONFIGURE_DEPENDS "${shader_dir}/*.hlsl" "${shader_dir}/*.hlsli")
# Track additions and removals too, even when the surviving files are older than the header.
file(GENERATE OUTPUT "${shader_output}/shader-files.txt" CONTENT "${shader_sources}\n")

add_custom_command(
  OUTPUT "${shader_header}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_output}/meridian"
  COMMAND meridian-shader-build "${shader_dir}/scene.hlsl" "${shader_header}"
          "$<IF:$<CONFIG:Debug>,debug,release>"
  WORKING_DIRECTORY "${shader_dir}"
  DEPENDS meridian-shader-build "${CMAKE_CURRENT_LIST_FILE}" "${shader_output}/shader-files.txt" ${shader_sources}
  COMMENT "Compiling Meridian scene shaders"
  VERBATIM)

target_sources(meridian PRIVATE "${shader_header}")
target_include_directories(meridian PRIVATE "${shader_output}")
