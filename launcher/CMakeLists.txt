# Backbreaker launcher: a small standalone program (SDL3 + Dear ImGui) that installs the game files,
# edits the game's settings file (backbreaker.toml) and starts the game. It does not link the ReXGlue
# runtime; it borrows the ImGui / toml++ / Vulkan header sources from the SDK tree and uses the
# system SDL3 (the SDK's own SDL3 build has the 2D renderer switched off).
cmake_minimum_required(VERSION 3.25)
project(backbreaker_launcher CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

get_filename_component(BB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(REX_SDK_SRC "${BB_ROOT}/rexglue-sdk" CACHE PATH "ReXGlue SDK source tree")
set(IMGUI_DIR "${REX_SDK_SRC}/thirdparty/imgui")

find_package(SDL3 REQUIRED CONFIG)

add_library(launcher_imgui STATIC
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(launcher_imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_link_libraries(launcher_imgui PUBLIC SDL3::SDL3)

add_executable(backbreaker-launcher
  src/main.cpp
  src/headless.cpp
  src/game_config.cpp
  src/install.cpp
  src/sha1.cpp
  src/prepare.cpp
  src/child_process.cpp
  src/achievements.cpp
  src/platform.cpp
  $<IF:$<PLATFORM_ID:Windows>,src/platform_win.cpp,src/platform_posix.cpp>
  src/key_names.cpp
  src/settings_pages.cpp
  src/friends.cpp
  src/friends_store.cpp
  src/leaderboard.cpp
  src/widgets.cpp)
target_include_directories(backbreaker-launcher PRIVATE
  src
  ${REX_SDK_SRC}/thirdparty/tomlplusplus/include
  ${REX_SDK_SRC}/thirdparty/Vulkan-Headers/include)
# Where to look when the program is not inside the project or a package. A Windows build is always packaged:
# no folder of the build PC goes into it.
set(BB_DEFAULT_ROOT "${BB_ROOT}")
if (WIN32)
  set(BB_DEFAULT_ROOT ".")
endif ()
target_compile_definitions(backbreaker-launcher PRIVATE BB_DEFAULT_ROOT="${BB_DEFAULT_ROOT}")
target_link_libraries(backbreaker-launcher PRIVATE launcher_imgui SDL3::SDL3 ${CMAKE_DL_LIBS})
if(WIN32)
  target_sources(backbreaker-launcher PRIVATE src/utf8.manifest)
  # A windowed program (no console window), named for the package.
  set_target_properties(backbreaker-launcher PROPERTIES WIN32_EXECUTABLE ON OUTPUT_NAME BackbreakerLauncher)
  target_link_libraries(backbreaker-launcher PRIVATE shell32 user32 ws2_32 iphlpapi)
  target_compile_definitions(backbreaker-launcher PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# A portable package carries its own SDL3 in launcher/lib/ (tools/package_linux.sh). When that folder
# does not exist (the development build), the system SDL3 is used.
set_target_properties(backbreaker-launcher PROPERTIES BUILD_RPATH "$ORIGIN/lib" INSTALL_RPATH "$ORIGIN/lib")
