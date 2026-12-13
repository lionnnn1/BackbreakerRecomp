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
