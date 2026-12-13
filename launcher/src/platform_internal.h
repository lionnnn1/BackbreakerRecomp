// Per-system pieces used by platform.cpp.
#pragma once

#include <filesystem>

#ifdef _WIN32
inline constexpr const char* kGameExe = "backbreaker.exe";
inline constexpr const char* kRexglueExe = "rexglue.exe";
#else
inline constexpr const char* kGameExe = "backbreaker";
inline constexpr const char* kRexglueExe = "rexglue";
#endif

// The running launcher's own path.
std::filesystem::path ExePath();

void* OpenVulkanLibrary();
void* VulkanSymbol(void* lib, const char* name);
void CloseVulkanLibrary(void* lib);
