cmake_minimum_required(VERSION 3.25)

project(PlanetTimeline VERSION 0.1.0 LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "Use a separate build directory (for example, a CMake preset).")
endif()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/RealRHI/CMakeLists.txt")
    message(FATAL_ERROR "RealRHI is missing. Run: git submodule update --init --recursive")
endif()

set(REALRHI_BUILD_VULKAN ON CACHE BOOL "Build the RealRHI Vulkan backend")
set(BUILD_EXAMPLES OFF CACHE BOOL "Build RealRHI examples")
set(REALRHI_BUILD_TESTS OFF CACHE BOOL "Build RealRHI tests")
set(REALRHI_BUILD_GPU_TESTS OFF CACHE BOOL "Build RealRHI GPU tests")
set(REALRHI_BUILD_BENCHMARKS OFF CACHE BOOL "Build RealRHI benchmarks")
set(REALRHI_BUILD_IMGUI ON CACHE BOOL "Build the RealRHI ImGui renderer")

if(NOT REALRHI_BUILD_VULKAN)
    message(FATAL_ERROR "PlanetTimeline requires REALRHI_BUILD_VULKAN=ON.")
endif()

add_subdirectory(external/RealRHI)

include(FetchContent)
set(GLM_BUILD_LIBRARY OFF CACHE BOOL "Build GLM as a compiled library")
set(GLM_BUILD_TESTS OFF CACHE BOOL "Build GLM tests")
set(GLM_BUILD_INSTALL OFF CACHE BOOL "Generate GLM install targets")
FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 8d1fd52e5ab5590e2c81768ace50c72bae28f2ed # 1.0.3
)
FetchContent_MakeAvailable(glm)

FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG f0569113c93ad095470c54bf34a17b36646bbbb5
)
FetchContent_MakeAvailable(stb)

add_executable(PlanetTimeline
    src/camera.h
    src/main.cpp
    src/renderer.cpp
    src/renderer.h
)
target_include_directories(PlanetTimeline SYSTEM PRIVATE ${stb_SOURCE_DIR})
target_compile_features(PlanetTimeline PRIVATE cxx_std_23)
set_target_properties(PlanetTimeline PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(PlanetTimeline PRIVATE RealRHI RealRHIImGui glm::glm-header-only)
target_compile_definitions(PlanetTimeline PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)

# Keep runtime shaders beside the executable, including after shader-only edits.
add_custom_target(PlanetTimelineShaders
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:PlanetTimeline>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/planet.slang"
        "$<TARGET_FILE_DIR:PlanetTimeline>/shaders/planet.slang"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/external/RealRHI/src/ImGui/shaders/realrhi_imgui.slang"
        "$<TARGET_FILE_DIR:PlanetTimeline>/shaders/realrhi_imgui.slang"
    VERBATIM
)
add_dependencies(PlanetTimeline PlanetTimelineShaders)

# Copy the entire images folder on every build, including image-only edits.
add_custom_target(PlanetTimelineImages
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/src/images"
        "$<TARGET_FILE_DIR:PlanetTimeline>/images"
    VERBATIM
)
add_dependencies(PlanetTimeline PlanetTimelineImages)

if(MSVC)
    target_compile_options(PlanetTimeline PRIVATE /W4 /permissive-)
else()
    target_compile_options(PlanetTimeline PRIVATE -Wall -Wextra -Wpedantic)
endif()
