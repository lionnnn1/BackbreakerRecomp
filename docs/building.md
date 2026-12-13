# Building

This repository holds no game code. The game's code is recompiled on your own machine, from your own
`default.xex`, by the launcher's **Prepare game** step (or by hand, below).

## What you need

- Linux x86-64, a CPU with AVX2 (x86-64-v3), a Vulkan 1.3 driver.
- clang 20 or newer (C++23) with lld, CMake 3.25+, Ninja, git, SDL3 (for the launcher), bsdtar (to install from a zip/7z/rar).
- Optional: python3 with Pillow and numpy (the PlayStation / Switch / Xbox / keyboard button-prompt sets).

| Distribution | Packages |
|---|---|
| Arch / CachyOS | `pacman -S clang lld cmake ninja git sdl3 libarchive python-pillow python-numpy` |
| Debian 13 / Ubuntu 25.04+ | `apt install clang-20 lld-20 cmake ninja-build git libsdl3-dev libarchive-tools python3-pil python3-numpy` |

On Debian/Ubuntu, if `clang` is older than 20, use the `clang-20` packages (from apt.llvm.org if your release
lacks them) and pass `-DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20` when building by hand.

About 1.5 GB of free space for the SDK and game builds.

## The easy way: the launcher

```sh
git clone https://github.com/lionnnn1/BackbreakerRecomp.git
cd BackbreakerRecomp
tools/get_sdk.sh                         # downloads the ReXGlue SDK v0.14.0 and applies sdk_changes/
cmake -S launcher -B launcher/out/build -G Ninja -DCMAKE_CXX_COMPILER=clang++
cmake --build launcher/out/build
launcher/out/build/backbreaker-launcher
```

In the launcher:

1. **Install game files**: pick your Backbreaker: Vengeance XBLA package, a zip of it, a disc image or a folder of
   extracted files (or drag it onto the window). The launcher extracts it into `game/` and checks it: title ID
   `58410B39`, media ID `47A2F1BB`, `default.xex` version 0.0.0.2 (no title update) and its SHA-1.
2. **Prepare game**: copies your `default.xex` into `backbreaker/assets/`, builds the SDK (first time only), runs the
   recompiler and compiles the game. The log is in `logs/prepare_<time>.log`.
3. **Play**. Settings open once the game is prepared.

## By hand

```sh
tools/get_sdk.sh

# 1. SDK (Release, AVX2), installed into rexglue-sdk/out/install/opt
cmake -S rexglue-sdk -B rexglue-sdk/out/build/opt -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_C_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_STANDARD=23 \
      -DCMAKE_INSTALL_PREFIX=$PWD/rexglue-sdk/out/install/opt
cmake --build rexglue-sdk/out/build/opt --target install

# 2. Game: your own default.xex goes into backbreaker/assets/ (the build recompiles it first)
cp game/default.xex backbreaker/assets/
export PATH=$PWD/rexglue-sdk/out/install/opt/bin:$PATH
cmake -S backbreaker -B backbreaker/out/build/opt -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_C_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_FLAGS=-march=x86-64-v3 \
      -Drexglue_DIR=$PWD/rexglue-sdk/out/install/opt/lib/cmake/rexglue
cmake --build backbreaker/out/build/opt

./run_backbreaker.sh
```

Notes:

- Do not rebuild while the game is running: the build replaces libraries the game has loaded.
- Leave `REXGLUE_ENABLE_TRACY` / `REXGLUE_ENABLE_PERF_COUNTERS` at their defaults (turning perf counters off breaks
  linking the SDK's null GPU module); the Release configuration disables both anyway.
- `-DBACKBREAKER_TEST_HOOKS` compiles developer test hooks into the game (`BB_TEST_ACTION`, `BB_TEST_OVERLAY`, ...).
- The SDK changes this project needs (`sdk_changes/rexglue-sdk-local.diff`, against the commit in
  `sdk_changes/rexglue-sdk-base-commit.txt`): a frame counter and frame-time recorder, a fix for a freeze when the
  on-screen keyboard closes, the `kernel.user_name` profile name, `hid.player_order` / `hid.mnk_player`, the
  first-start shader progress, a `memfd_create` fallback for systems without `/dev/shm`, and two inert
  experiments switched on only by environment variables (`BB_GPUCONST`, `BB_CHARSMOOTH`).

## Windows (cross-compiled from Linux, experimental)

Needs the MSVC CRT and Windows SDK, downloaded with [xwin](https://github.com/Jake-Shadle/xwin) (you accept
Microsoft's licence when you run it):

```sh
cargo install xwin
xwin --accept-license --cache-dir toolchains/xwin-cache splat --output toolchains/xwin
tools/cmake/xwin_case_links.sh toolchains/xwin rexglue-sdk/src rexglue-sdk/include rexglue-sdk/thirdparty
cmake -S rexglue-sdk -B rexglue-sdk/out/build/win-cross -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$PWD/tools/cmake/windows-clang-xwin.cmake -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_STANDARD=23 -DCMAKE_INSTALL_PREFIX=$PWD/rexglue-sdk/out/install/win-amd64
cmake --build rexglue-sdk/out/build/win-cross --target install
cmake -S backbreaker -B backbreaker/out/build/win -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$PWD/tools/cmake/windows-clang-xwin.cmake -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=$PWD/rexglue-sdk/out/install/win-amd64 \
      -DREXGLUE_HOST_TOOL=$PWD/rexglue-sdk/out/install/opt/bin/rexglue
cmake --build backbreaker/out/build/win
```

The code generator runs with the Linux `rexglue` (build the Linux SDK first).

Launcher and release zip:

```sh
# SDL3 for the launcher (with its 2D renderer; the SDK's own SDL3 has it switched off)
cmake -S rexglue-sdk/thirdparty/sdl3 -B toolchains/win-sdl3/build -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$PWD/tools/cmake/windows-clang-xwin.cmake -DCMAKE_BUILD_TYPE=Release \
      -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
      -DCMAKE_INSTALL_PREFIX=$PWD/toolchains/win-sdl3/install
cmake --build toolchains/win-sdl3/build --target install
cmake -S launcher -B launcher/out/build-win -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$PWD/tools/cmake/windows-clang-xwin.cmake -DCMAKE_BUILD_TYPE=Release \
      -DSDL3_DIR=$PWD/toolchains/win-sdl3/install/cmake
cmake --build launcher/out/build-win
tools/get_vcredist.sh                         # Microsoft's VC++ runtime DLLs, bundled in the zip
tools/package_windows.sh --no-shader-seed     # dist/BackbreakerRecomp-windows-x64.zip + .sha256
```

## Linux ARM64 (Android handhelds through Termux, experimental)

`tools/arm64/make_sysroot.py toolchains/arm64-sysroot` unpacks a Debian 13 arm64 sysroot;
`tools/cmake/linux-arm64-clang.cmake` is the CMake toolchain file (configure the SDK and the game as for Windows,
with `-DREXGLUE_HOST_TOOL`). `tools/arm64/meson-aarch64.ini` cross-builds Mesa's Turnip driver with the KGSL backend;
`tools/arm64/tmp_redirect.c` is a small preload shim for running without proot. On current handhelds the game does
not reach full speed yet.

## Release packages

- **Linux AppImage**: `tools/appimage/setup-container.sh` once (an Ubuntu 24.04 build image, so the result runs
  on older systems too), then `tools/appimage/build-in-container.sh` and `tools/package_appimage.sh`.
- **Windows zip**: see above.
- `tools/package_linux.sh` (a plain folder + .tar.zst) and `tools/package_linux_arm64.sh` also exist.

A package contains the game's program recompiled from your copy, but no game files. `--no-shader-seed` leaves
out the shader cache seed (built from the game's shaders); always use it for packages you share.
