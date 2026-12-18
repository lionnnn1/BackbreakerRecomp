// Linux side of the launcher's platform code.
#include "platform.h"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <spawn.h>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <vector>

#include "platform_internal.h"

extern char** environ;

namespace fs = std::filesystem;

namespace {

// Processes started by SpawnDetached (the game, file managers). Only these are reaped by
// ReapChildren: the installer and the prepare step wait for their own tools, and a waitpid(-1) here
// would steal those exit codes ("Lost track of ...").
std::mutex g_detached_mutex;
std::vector<pid_t> g_detached;

// Spawns argv detached: own session, stdin/stdout/stderr on /dev/null, no other inherited files
// (the launcher's window and GPU handles must not leak into the game).
pid_t SpawnDetached(const std::vector<std::string>& args, std::string& error) {
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
  if (DIR* fd_dir = opendir("/proc/self/fd")) {
    const int dir_fd = dirfd(fd_dir);
    while (const dirent* entry = readdir(fd_dir)) {
      const int fd = std::atoi(entry->d_name);
      if (fd > 2 && fd != dir_fd) {
        posix_spawn_file_actions_addclose(&actions, fd);
      }
    }
    closedir(fd_dir);
  }
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
  std::vector<std::string> copies = args;
  std::vector<char*> argv;
  for (std::string& a : copies) {
    argv.push_back(a.data());
  }
  argv.push_back(nullptr);
  pid_t pid = -1;
  const int rc = posix_spawnp(&pid, argv[0], &actions, &attr, argv.data(), environ);
  posix_spawnattr_destroy(&attr);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) {
    error = "Could not start " + args[0] + ": " + std::strerror(rc);
    return -1;
  }
  std::lock_guard lock(g_detached_mutex);
  g_detached.push_back(pid);
  return pid;
}

}  // namespace

fs::path ExePath() {
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  return ec ? fs::path() : exe;
}

void* OpenVulkanLibrary() { return dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL); }
void* VulkanSymbol(void* lib, const char* name) { return dlsym(lib, name); }
void CloseVulkanLibrary(void* lib) { dlclose(lib); }

bool IsGameRunning() {
  DIR* proc = opendir("/proc");
  if (!proc) {
    return false;
  }
  bool found = false;
  while (const dirent* entry = readdir(proc)) {
    if (entry->d_name[0] < '0' || entry->d_name[0] > '9') {
      continue;
    }
    std::ifstream comm(std::string("/proc/") + entry->d_name + "/comm");
    std::string name;
    if (std::getline(comm, name) && name == "backbreaker") {
      found = true;
      break;
    }
  }
  closedir(proc);
  return found;
}

long LaunchGame(const ProjectPaths& paths, const std::vector<std::string>& extra_args, std::string& error) {
  std::error_code ec;
  if (!fs::exists(paths.run_script, ec)) {
    error = "Missing " + paths.run_script.string();
    return -1;
  }
  std::vector<std::string> args = {"/bin/sh", paths.run_script.string()};
  args.insert(args.end(), extra_args.begin(), extra_args.end());
  return SpawnDetached(args, error);
}

int RunGame(const ProjectPaths& paths, const std::vector<std::string>& extra_args, std::string& error) {
  setenv("BB_WAIT", "1", 1);  // the script stays with the game and passes on its exit code
  std::vector<std::string> args = {"/bin/sh", paths.run_script.string()};
  args.insert(args.end(), extra_args.begin(), extra_args.end());
  std::vector<char*> argv;
  for (std::string& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);
  execv(argv[0], argv.data());
  error = "Could not start " + paths.run_script.string() + ": " + std::strerror(errno);
  return 1;
}

int CloseGame(bool force) {
  int count = 0;
  DIR* proc = opendir("/proc");
  if (!proc) return 0;
  while (const dirent* entry = readdir(proc)) {
    if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
    std::ifstream comm(std::string("/proc/") + entry->d_name + "/comm");
    std::string name;
    if (std::getline(comm, name) && name == "backbreaker") {
      if (kill(std::atoi(entry->d_name), force ? SIGKILL : SIGTERM) == 0) ++count;
    }
  }
  closedir(proc);
  return count;
}

void ReapChildren() {
  std::lock_guard lock(g_detached_mutex);
  for (size_t i = 0; i < g_detached.size();) {
    int status = 0;
    const pid_t r = waitpid(g_detached[i], &status, WNOHANG);
    if (r == g_detached[i] || r < 0) {
      g_detached[i] = g_detached.back();
      g_detached.pop_back();
    } else {
      ++i;
    }
  }
}

void OpenFolder(const fs::path& folder) {
  std::string error;
  SpawnDetached({"xdg-open", folder.string()}, error);
}

