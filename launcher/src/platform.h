// Linux helpers: project paths, starting and watching the game, opening folders, listing GPUs.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include <sys/types.h>

struct ProjectPaths {
  std::filesystem::path root;         // the repository root (holds run_backbreaker.sh)
  std::filesystem::path run_script;   // root/run_backbreaker.sh
  std::filesystem::path game_dir;     // root/game (extracted game files)
  std::filesystem::path game_binary;  // root/backbreaker_opt/out/build/opt/backbreaker
  std::filesystem::path config_file;  // next to the game binary: backbreaker.toml
  std::filesystem::path logs_dir;     // root/logs
  std::filesystem::path user_dir;     // next to the game binary: user/ (saves, achievements)
  std::filesystem::path launcher_settings;  // root/launcher/launcher.toml
  std::filesystem::path rexglue_tool;  // `rexglue` (vfs dump, init achievements)
  bool packaged = false;               // portable package layout (bin/, launcher/, tools/)
  // Writable folder for the game files, settings, saves, logs and caches. The root, unless
  // BB_DATA_DIR is set (the AppImage sets it: its own files are read-only).
  std::filesystem::path data_dir;
  std::filesystem::path cache_dir;     // launcher caches (achievement list): root/launcher/cache or data_dir/cache
  // Building the game from the user's own default.xex ("Prepare game"):
  std::filesystem::path project_dir;   // root/backbreaker_opt (development tree) or root/backbreaker
  std::filesystem::path build_dir;     // project_dir/out/build/opt
  std::filesystem::path sdk_src;       // root/rexglue-sdk
  std::filesystem::path sdk_prefix;    // root/rexglue-sdk/out/install/opt
};

ProjectPaths FindProjectPaths();

// True if a process named exactly "backbreaker" (the game) is running, started by us or not.
bool IsGameRunning();

// Starts the game through run_backbreaker.sh (which writes logs/run_<time>.log). The game runs in its
// own session and inherits no open files from the launcher. Returns the pid or -1.
pid_t LaunchGame(const ProjectPaths& paths, const std::vector<std::string>& extra_args, std::string& error);

// Asks every running "backbreaker" process to quit (SIGTERM), or kills it (SIGKILL) when force is set.
// Returns how many processes were signalled.
int CloseGame(bool force);

// Splits a command line into arguments (spaces separate, "double" or 'single' quotes group).
std::vector<std::string> SplitArgs(const std::string& text);

// Collects exited children so they do not linger as zombies.
void ReapChildren();

// Opens a folder in the desktop's file manager.
void OpenFolder(const std::filesystem::path& folder);

// Vulkan physical devices in the order the game numbers them (gpu.vulkan.device).
std::vector<std::string> ListVulkanDevices();
