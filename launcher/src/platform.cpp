// Shared launcher platform code: project paths, argument splitting, the GPU list. The parts that
// differ per system are in platform_posix.cpp and platform_win.cpp (platform_internal.h).
#include "platform.h"

#include <cstdlib>
#include <cstring>
#include <fstream>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "platform_internal.h"

namespace fs = std::filesystem;

ProjectPaths FindProjectPaths() {
  fs::path root = BB_DEFAULT_ROOT;
  // Prefer the folder the launcher actually sits in (walk up until run_backbreaker.sh is found).
  std::error_code ec;
  const fs::path exe = ExePath();
  bool found = false;
  if (!exe.empty()) {
    for (fs::path dir = exe.parent_path(); !dir.empty() && dir != dir.root_path(); dir = dir.parent_path()) {
      // run_backbreaker.sh: source tree or Linux package; bin/backbreaker.exe: the Windows package.
      if (fs::exists(dir / "run_backbreaker.sh", ec) || fs::exists(dir / "bin" / kGameExe, ec)) {
        root = dir;
        found = true;
        break;
      }
    }
    // A standalone launcher (no game tree around it): keep its data next to the program.
    if (!found) root = exe.parent_path();
  }
  ProjectPaths p;
  p.root = root;
  p.run_script = root / "run_backbreaker.sh";
  p.game_dir = root / "game";
  p.logs_dir = root / "logs";
  p.launcher_settings = root / "launcher/launcher.toml";
  // Portable package (tools/package_linux.sh): the game and its libraries in bin/.
  p.packaged = fs::exists(root / "bin" / kGameExe, ec) && !fs::exists(root / "backbreaker_opt", ec);
  // The development tree keeps the main project in backbreaker_opt/ (backbreaker/ is the stock one);
  // the public repository has only backbreaker/.
  p.project_dir = fs::exists(root / "backbreaker_opt/CMakeLists.txt", ec) ? root / "backbreaker_opt" : root / "backbreaker";
  p.build_dir = p.project_dir / "out/build/opt";
  p.sdk_src = root / "rexglue-sdk";
  p.sdk_prefix = p.sdk_src / "out/install/opt";
  const fs::path game_build = p.packaged ? root / "bin" : p.build_dir;
  p.game_binary = game_build / kGameExe;
  p.config_file = game_build / "backbreaker.toml";
  p.user_dir = game_build / "user";
  p.rexglue_tool = p.packaged ? root / "bin" / kRexglueExe : p.sdk_prefix / "bin" / kRexglueExe;
  p.data_dir = root;
  p.cache_dir = root / "launcher/cache";
  const char* data = std::getenv("RECOMPLAUNCHER_DATA");
  if (!data || !*data) data = std::getenv("BB_DATA_DIR");
  if (data && *data) {
    p.data_dir = data;
    fs::create_directories(p.data_dir, ec);
    p.game_dir = p.data_dir / "game";
    p.logs_dir = p.data_dir / "logs";
    p.launcher_settings = p.data_dir / "launcher.toml";
    p.config_file = p.data_dir / "backbreaker.toml";
    p.user_dir = p.data_dir / "user";
    p.cache_dir = p.data_dir / "cache";
    // The package's own default settings (Windows: the Vulkan driver) are the start of new ones.
    const fs::path defaults = game_build / "backbreaker.toml";
    if (p.packaged && !fs::exists(p.config_file, ec) && fs::exists(defaults, ec))
      fs::copy_file(defaults, p.config_file, ec);
  }
  // Test hook: install into another folder.
  if (const char* dir = std::getenv("BB_LAUNCHER_GAME_DIR")) p.game_dir = dir;
  return p;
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

std::vector<std::string> ListVulkanDevices() {
  std::vector<std::string> names;
  void* lib = OpenVulkanLibrary();
  if (!lib) {
    return names;
  }
  auto get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(VulkanSymbol(lib, "vkGetInstanceProcAddr"));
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
  CloseVulkanLibrary(lib);
  return names;
}
