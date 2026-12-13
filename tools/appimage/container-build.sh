#!/bin/bash
# Runs inside the build container (see build-in-container.sh). /work/src = sources, /work/out = results.
set -euo pipefail
FLAGS=-march=x86-64-v3
COMMON=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
        -DCMAKE_C_FLAGS=$FLAGS -DCMAKE_CXX_FLAGS=$FLAGS)
B=/work/build
mkdir -p $B /work/out
# 1. SDK
cmake -S /work/src/rexglue-sdk -B $B/sdk "${COMMON[@]}" -DCMAKE_CXX_STANDARD=23 -DCMAKE_INSTALL_PREFIX=$B/sdk-install
cmake --build $B/sdk --target install
# 2. Game (codegen runs inside the build; a second pass builds the code it generated)
export PATH=$B/sdk-install/bin:$PATH
cmake -S /work/src/backbreaker -B $B/game "${COMMON[@]}" -Drexglue_DIR=$B/sdk-install/lib/cmake/rexglue
cmake --build $B/game
[ -x $B/game/backbreaker ] || cmake --build $B/game
# 3. SDL3 for the launcher (the SDK's own SDL3 has its 2D renderer switched off; Ubuntu 24.04 has none)
cmake -S /work/src/rexglue-sdk/thirdparty/sdl3 -B $B/sdl3 "${COMMON[@]}" -DSDL_SHARED=ON -DSDL_STATIC=OFF \
      -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DCMAKE_INSTALL_PREFIX=$B/sdl3-install
cmake --build $B/sdl3 --target install
# 4. Launcher
cmake -S /work/src/launcher -B $B/launcher "${COMMON[@]}" -DREX_SDK_SRC=/work/src/rexglue-sdk \
      -DSDL3_DIR=$B/sdl3-install/lib/cmake/SDL3
cmake --build $B/launcher
# Results
rm -rf /work/out/* && mkdir -p /work/out/bin /work/out/launcher/lib
cp $B/game/backbreaker $B/game/lib*.so* /work/out/bin/
cp $B/sdk-install/bin/rexglue /work/out/bin/
cp $B/launcher/backbreaker-launcher /work/out/launcher/
cp -L $B/sdl3-install/lib/libSDL3.so.0 /work/out/launcher/lib/
patchelf --set-rpath '$ORIGIN/lib' /work/out/launcher/backbreaker-launcher  # no build paths
echo "glibc needed:"; for f in /work/out/bin/* /work/out/launcher/backbreaker-launcher; do
  objdump -T "$f" 2>/dev/null | grep -o 'GLIBC_2\.[0-9]*' ; done | sort -t. -k2 -n -u | tail -1
