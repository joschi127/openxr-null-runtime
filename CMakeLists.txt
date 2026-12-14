cmake_minimum_required(VERSION 3.21)
project(openxr-null-runtime VERSION 0.3.0 LANGUAGES CXX)

if (NOT WIN32)
  message(FATAL_ERROR "openxr-null-runtime currently targets Windows (x64 and x86).")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (MSVC)
  # Link the CRT statically so release binaries run without a separate VC++ Redistributable.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(openxr_null_runtime SHARED
  src/runtime_config.cpp
  src/runtime_control.cpp
  src/image_writer.cpp
  src/runtime_core.cpp
  src/backend_d3d12.cpp
  src/backend_d3d11.cpp
  src/backend_vulkan.cpp
  src/openxr_null_runtime.def
)

target_include_directories(openxr_null_runtime PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/external/openxr/include
  ${CMAKE_CURRENT_SOURCE_DIR}/external/vulkan/include
)

target_link_libraries(openxr_null_runtime PRIVATE dxgi d3d12 d3d11 windowscodecs ole32)

if (MSVC)
  target_compile_options(openxr_null_runtime PRIVATE /W4 /EHsc /permissive- /utf-8)
  target_compile_definitions(openxr_null_runtime PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# Place the OpenXR runtime manifest alongside the built DLL so XR_RUNTIME_JSON
# can point directly to the build output directory.
configure_file(
  ${CMAKE_CURRENT_SOURCE_DIR}/openxr_null_runtime.json.in
  ${CMAKE_CURRENT_BINARY_DIR}/openxr_null_runtime.json
  @ONLY
)

add_custom_command(TARGET openxr_null_runtime POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_BINARY_DIR}/openxr_null_runtime.json
    $<TARGET_FILE_DIR:openxr_null_runtime>/openxr_null_runtime.json
)

add_executable(loader_probe tools/loader_probe.cpp)
target_include_directories(loader_probe PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/external/openxr/include
)
if (MSVC)
  target_compile_options(loader_probe PRIVATE /W4 /EHsc /permissive- /utf-8)
endif()

enable_testing()

add_executable(null_runtime_tests tests/null_runtime_tests.cpp)
target_include_directories(null_runtime_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/external/openxr/include
  ${CMAKE_CURRENT_SOURCE_DIR}/external/vulkan/include
)
target_link_libraries(null_runtime_tests PRIVATE dxgi d3d12 d3d11)
if (MSVC)
  target_compile_options(null_runtime_tests PRIVATE /W4 /EHsc /permissive- /utf-8)
  target_compile_definitions(null_runtime_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

add_test(NAME null_runtime_tests
  COMMAND $<TARGET_FILE:null_runtime_tests> $<TARGET_FILE:openxr_null_runtime>
)
