// Starting helper tools (extractors, the build) and waiting for them, on Linux and Windows.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct ChildProcess {
  intptr_t handle = -1;  // pid on Linux, HANDLE on Windows
};

// Starts args[0] (searched on PATH) with stdout+stderr appended to log_file (or discarded when empty)
// and stdin empty. path_prepend, when not empty, is put in front of PATH for the child.
bool StartProcess(const std::vector<std::string>& args, const std::filesystem::path& log_file,
                  const std::string& path_prepend, ChildProcess& child, std::string& error);

// 0 = still running, 1 = exited (exit_code set), -1 = lost (error).
int PollProcess(ChildProcess& child, int& exit_code);

// Waits until the process ends; returns its exit code, or -1.
int WaitProcess(ChildProcess& child);

// A program on PATH (with .exe on Windows), or an empty path.
std::filesystem::path FindOnPath(const std::string& name);
