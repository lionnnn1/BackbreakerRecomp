# Cross-compile for Linux ARM64 (aarch64, glibc) from x86-64 Linux with clang + lld, against the Debian
# arm64 sysroot made by tools/arm64/make_sysroot.py (toolchains/arm64-sysroot). The result runs in a
# Debian arm64 userland (for example proot-distro debian inside Termux on an Android handheld).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

get_filename_component(_bb_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(BB_ARM64_SYSROOT "${_bb_root}/toolchains/arm64-sysroot" CACHE PATH "Debian arm64 sysroot")
set(BB_ARM64_MARCH "armv8.2-a" CACHE STRING "CPU target for the ARM64 build")

set(CMAKE_SYSROOT "${BB_ARM64_SYSROOT}")
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_ASM_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_AR llvm-ar)
set(CMAKE_RANLIB llvm-ranlib)
# Target and sysroot also in the flags: the SDK's standard-library probe (rexglue_stdlib.cmake) runs
# the compiler with CMAKE_CXX_FLAGS only.
set(_bb_flags "--target=aarch64-linux-gnu --sysroot=${BB_ARM64_SYSROOT} -march=${BB_ARM64_MARCH}")
set(CMAKE_C_FLAGS_INIT "${_bb_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_bb_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld")

set(CMAKE_FIND_ROOT_PATH "${BB_ARM64_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
set(ENV{PKG_CONFIG_SYSROOT_DIR} "${BB_ARM64_SYSROOT}")
set(ENV{PKG_CONFIG_LIBDIR} "${BB_ARM64_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${BB_ARM64_SYSROOT}/usr/share/pkgconfig")
