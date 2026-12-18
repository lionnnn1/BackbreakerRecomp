# Cross-compile for Windows x64 (MSVC ABI) from Linux with clang + lld-link, using the MSVC CRT and
# Windows SDK downloaded by xwin into <project>/toolchains/xwin (xwin --accept-license splat).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_VERSION 10.0)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

get_filename_component(_bb_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(XWIN_DIR "${_bb_root}/toolchains/xwin" CACHE PATH "xwin splat output")

set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_ASM_COMPILER clang)
set(CMAKE_ASM_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_RC_COMPILER llvm-rc)
set(CMAKE_AR llvm-ar)
set(CMAKE_RANLIB llvm-ranlib)
set(CMAKE_MT llvm-mt)
set(CMAKE_LINKER lld-link)

set(_inc "-D_CRT_SECURE_NO_WARNINGS -idirafter ${XWIN_DIR}/crt/include -idirafter ${XWIN_DIR}/sdk/include/ucrt -idirafter ${XWIN_DIR}/sdk/include/um -idirafter ${XWIN_DIR}/sdk/include/shared -idirafter ${XWIN_DIR}/sdk/include/winrt")
# CPU target: x86-64-v3 (AVX2, FMA, F16C) for PCs, like the Linux build. For x86 emulators on ARM
# (Box64 in GameNative/Winlator) build with -DBB_WIN_MARCH=x86-64-v2: SSE translates much better.
# (The black-field bug once blamed on v2 was the async shader cache, not the CPU target.)
set(BB_WIN_MARCH "x86-64-v3" CACHE STRING "CPU target for the Windows build")
# The prefix map keeps the folders of the build PC out of the programs (__FILE__).
set(CMAKE_C_FLAGS_INIT "-march=${BB_WIN_MARCH} -ffile-prefix-map=${_bb_root}/= ${_inc}")
set(CMAKE_CXX_FLAGS_INIT "-march=${BB_WIN_MARCH} -ffile-prefix-map=${_bb_root}/= ${_inc}")
set(CMAKE_RC_FLAGS_INIT "-I ${XWIN_DIR}/sdk/include/um -I ${XWIN_DIR}/sdk/include/shared -I ${XWIN_DIR}/sdk/include/ucrt")

set(_lib "-fuse-ld=lld -Xlinker /libpath:${XWIN_DIR}/crt/lib/x86_64 -Xlinker /libpath:${XWIN_DIR}/sdk/lib/um/x86_64 -Xlinker /libpath:${XWIN_DIR}/sdk/lib/ucrt/x86_64")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_lib}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_lib}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_lib}")

set(CMAKE_FIND_ROOT_PATH "${XWIN_DIR}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# xwin ships the release CRT only (no msvcrtd.lib): always link the release DLL runtime.
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
cmake_policy(SET CMP0091 NEW)
