#include "platform.h"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <spawn.h>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <vector>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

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

ProjectPaths FindProjectPaths() {
  fs::path root = BB_DEFAULT_ROOT;
  // Prefer the folder the launcher actually sits in (walk up until run_backbreaker.sh is found).
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (!ec) {
    for (fs::path dir = exe.parent_path(); !dir.empty() && dir != dir.root_path(); dir = dir.parent_path()) {
      if (fs::exists(dir / "run_backbreaker.sh", ec)) {
        root = dir;
        break;
      }
    }
  }
  ProjectPaths p;
  p.root = root;
  p.run_script = root / "run_backbreaker.sh";
  p.game_dir = root / "game";
  p.logs_dir = root / "logs";
  p.launcher_settings = root / "launcher/launcher.toml";
  // Portable package (tools/package_linux.sh): the game and its libraries in bin/.
  p.packaged = fs::exists(root / "bin/backbreaker", ec) && !fs::exists(root / "backbreaker_opt", ec);
  // The development tree keeps the main project in backbreaker_opt/ (backbreaker/ is the stock one);
  // the public repository has only backbreaker/.
  p.project_dir = fs::exists(root / "backbreaker_opt/CMakeLists.txt", ec) ? root / "backbreaker_opt" : root / "backbreaker";
  p.build_dir = p.project_dir / "out/build/opt";
  p.sdk_src = root / "rexglue-sdk";
  p.sdk_prefix = p.sdk_src / "out/install/opt";
  const fs::path game_build = p.packaged ? root / "bin" : p.build_dir;
  p.game_binary = game_build / "backbreaker";
  p.config_file = game_build / "backbreaker.toml";
  p.user_dir = game_build / "user";
  p.rexglue_tool = p.packaged ? root / "bin/rexglue" : p.sdk_prefix / "bin/rexglue";
  p.data_dir = root;
  p.cache_dir = root / "launcher/cache";
  if (const char* data = std::getenv("BB_DATA_DIR"); data && *data) {
    p.data_dir = data;
    fs::create_directories(p.data_dir, ec);
    p.game_dir = p.data_dir / "game";
    p.logs_dir = p.data_dir / "logs";
    p.launcher_settings = p.data_dir / "launcher.toml";
    p.config_file = p.data_dir / "backbreaker.toml";
    p.user_dir = p.data_dir / "user";
    p.cache_dir = p.data_dir / "cache";
  }
  // Test hook: install into another folder.
  if (const char* dir = std::getenv("BB_LAUNCHER_GAME_DIR")) p.game_dir = dir;
  return p;
}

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

pid_t LaunchGame(const ProjectPaths& paths, const std::vector<std::string>& extra_args, std::string& error) {
  std::error_code ec;
  if (!fs::exists(paths.run_script, ec)) {
    error = "Missing " + paths.run_script.string();
    return -1;
  }
  std::vector<std::string> args = {"/bin/sh", paths.run_script.string()};
  args.insert(args.end(), extra_args.begin(), extra_args.end());
  return SpawnDetached(args, error);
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

std::vector<std::string> SplitArgs(const std::string& text) {
  std::vector<std::string> out;
  std::string current;
  bool in_arg = false;
  char quote = 0;
  for (char c : text) {
    if (quote) {
      if (c == quote) quote = 0;
      else current += c;
    } else if (c == '"' || c == '\'') {
      quote = c;
      in_arg = true;
    } else if (c == ' ' || c == '\t') {
      if (in_arg) out.push_back(current);
      current.clear();
      in_arg = false;
    } else {
      current += c;
      in_arg = true;
    }
  }
  if (in_arg) out.push_back(current);
  return out;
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

std::vector<std::string> ListVulkanDevices() {
  std::vector<std::string> names;
  void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    return names;
  }
  auto get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
  auto create = get_proc ? reinterpret_cast<PFN_vkCreateInstance>(get_proc(nullptr, "vkCreateInstance")) : nullptr;
  if (create) {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "backbreaker-launcher";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    if (create(&info, nullptr, &instance) == VK_SUCCESS) {
      auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
          get_proc(instance, "vkEnumeratePhysicalDevices"));
      auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
          get_proc(instance, "vkGetPhysicalDeviceProperties"));
      auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(get_proc(instance, "vkDestroyInstance"));
      uint32_t count = 0;
      if (enumerate && properties && enumerate(instance, &count, nullptr) == VK_SUCCESS && count) {
        std::vector<VkPhysicalDevice> devices(count);
        enumerate(instance, &count, devices.data());
        for (uint32_t i = 0; i < count; ++i) {
          VkPhysicalDeviceProperties props{};
          properties(devices[i], &props);
          names.emplace_back(props.deviceName);
        }
      }
      if (destroy) {
        destroy(instance, nullptr);
      }
    }
  }
  dlclose(lib);
  return names;
}
