# backbreaker - ReXGlue Recompiled Project
#
# The SDK package provides rexglue_project and the rexglue_setup_* functions.

cmake_minimum_required(VERSION 3.25)
project(backbreaker LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (REXSDK_DIR)
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else ()
  find_package(rexglue 0.14.0 REQUIRED CONFIG)
endif ()
# Cross build (Windows from Linux): rexglue.exe cannot run on the build machine, so the code
# generator runs with the host's rexglue (the generated C++ is the same for every platform).
if (CMAKE_CROSSCOMPILING AND REXGLUE_HOST_TOOL)
  set_target_properties(rex::rexglue PROPERTIES IMPORTED_LOCATION "${REXGLUE_HOST_TOOL}"
                                                IMPORTED_LOCATION_RELEASE "${REXGLUE_HOST_TOOL}")
endif ()
rexglue_project(backbreaker OUTPUT_DIR generated/default)

# Host sources. src/main.cpp stays on the executable.
set(BACKBREAKER_HOST_SOURCES src/backbreaker_hooks.cpp)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(backbreaker_common OBJECT ${BACKBREAKER_HOST_SOURCES})
rexglue_setup_host_library(backbreaker_common)

if (WIN32)
  add_executable(backbreaker WIN32 src/main.cpp)
else ()
  add_executable(backbreaker src/main.cpp)
endif ()

rexglue_setup_target(backbreaker)
target_link_libraries(backbreaker PRIVATE backbreaker_common)

# F1 port menu: the launcher's settings pages (launcher/src), shared so both show the same tabs.
get_filename_component(BB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(BB_LAUNCHER_SRC "${BB_ROOT}/launcher/src")
set(BB_SDK_SRC "${BB_ROOT}/rexglue-sdk" CACHE PATH "ReXGlue SDK source tree (toml++ and Vulkan headers)")
if (WIN32)
  set(BB_PLATFORM_SRC ${BB_LAUNCHER_SRC}/platform_win.cpp)
else ()
  set(BB_PLATFORM_SRC ${BB_LAUNCHER_SRC}/platform_posix.cpp)
endif ()
target_sources(backbreaker PRIVATE
  ${BB_LAUNCHER_SRC}/settings_pages.cpp
  ${BB_LAUNCHER_SRC}/widgets.cpp
  ${BB_LAUNCHER_SRC}/game_config.cpp
  ${BB_LAUNCHER_SRC}/platform.cpp
  ${BB_LAUNCHER_SRC}/child_process.cpp
  ${BB_PLATFORM_SRC})
target_include_directories(backbreaker PRIVATE
  ${BB_LAUNCHER_SRC}
  ${BB_SDK_SRC}/thirdparty/tomlplusplus/include
  ${BB_SDK_SRC}/thirdparty/Vulkan-Headers/include)
target_compile_definitions(backbreaker PRIVATE BB_DEFAULT_ROOT="${BB_ROOT}")
# The SDK's own SDL3 (already shipped next to the game): pads, PNG icons, ticks for the menu.
if (TARGET SDL3::SDL3-shared)
  target_link_libraries(backbreaker PRIVATE SDL3::SDL3-shared)
endif ()
if (WIN32)
  target_link_libraries(backbreaker PRIVATE shell32 user32)
  target_compile_definitions(backbreaker PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif ()
