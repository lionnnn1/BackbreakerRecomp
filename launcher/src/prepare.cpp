#include "prepare.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>

#include "sha1.h"

extern char** environ;

namespace fs = std::filesystem;

namespace {

fs::path FindOnPath(const std::string& name) {
  const char* path = std::getenv("PATH");
  if (!path) return {};
  std::stringstream ss(path);
  std::string dir;
  std::error_code ec;
  while (std::getline(ss, dir, ':')) {
    if (dir.empty()) continue;
    const fs::path candidate = fs::path(dir) / name;
    if (fs::exists(candidate, ec) && access(candidate.c_str(), X_OK) == 0) return candidate;
  }
  return {};
}

std::string Timestamp() {
  const std::time_t t = std::time(nullptr);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", std::localtime(&t));
  return buf;
}

// The last ninja progress "[n/m]" in the log, as n/m; < 0 when there is none yet.
double LastNinjaProgress(const fs::path& log, std::streamoff& read_from, double last) {
  std::ifstream in(log, std::ios::binary);
  in.seekg(read_from);
  std::string chunk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  read_from += static_cast<std::streamoff>(chunk.size());
  double result = last;
  for (size_t pos = chunk.find('['); pos != std::string::npos; pos = chunk.find('[', pos + 1)) {
    unsigned n = 0, m = 0;
    if (std::sscanf(chunk.c_str() + pos, "[%u/%u]", &n, &m) == 2 && m > 0 && n <= m) result = double(n) / m;
  }
  return result;
}

const char* kFlags = "-march=x86-64-v3";

}  // namespace

std::vector<std::string> SdkConfigureCommand(const fs::path& sdk_src, const fs::path& sdk_prefix) {
  return {"cmake", "-S", sdk_src.string(), "-B", (sdk_src / "out/build/opt").string(), "-G", "Ninja",
          "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
          std::string("-DCMAKE_C_FLAGS=") + kFlags, std::string("-DCMAKE_CXX_FLAGS=") + kFlags,
          "-DCMAKE_CXX_STANDARD=23", "-DCMAKE_INSTALL_PREFIX=" + sdk_prefix.string()};
}

Preparer::Preparer(ProjectPaths paths) : paths_(std::move(paths)) {}

Preparer::~Preparer() {
  if (worker_.joinable()) worker_.join();
}

std::vector<std::string> Preparer::MissingTools() {
  std::vector<std::string> missing;
  for (const char* tool : {"cmake", "ninja", "clang", "clang++", "ld.lld"}) {
    if (FindOnPath(tool).empty()) missing.push_back(tool);
  }
  return missing;
}

void Preparer::Start() {
  if (running_.exchange(true)) return;
  if (worker_.joinable()) worker_.join();
  {
    std::lock_guard lock(mutex_);
    snapshot_ = {InstallSnapshot::State::kRunning, "Starting", "", 0};
  }
  worker_ = std::thread([this] { Run(); });
}

InstallSnapshot Preparer::Snapshot() const {
  std::lock_guard lock(mutex_);
  return snapshot_;
}

void Preparer::Reset() {
  if (running_) return;
  std::lock_guard lock(mutex_);
  snapshot_ = {};
}

void Preparer::SetStep(const std::string& step, double from, double to) {
  range_from_ = from;
  range_to_ = to;
  std::lock_guard lock(mutex_);
  snapshot_.step = step;
  snapshot_.progress = from;
  std::ofstream(log_file_, std::ios::app) << "\n== " << step << "\n";
}

bool Preparer::Fail(const std::string& message) {
  std::lock_guard lock(mutex_);
  snapshot_.state = InstallSnapshot::State::kFailed;
  snapshot_.detail = message;
  snapshot_.progress = -1;
  return false;
}

bool Preparer::RunBuildTool(const std::vector<std::string>& args, const std::string& what) {
  {
    std::ofstream log(log_file_, std::ios::app);
    log << "$";
    for (const std::string& a : args) log << " " << a;
    log << "\n";
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 1, log_file_.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  posix_spawn_file_actions_adddup2(&actions, 1, 2);
  // The SDK's tools (rexglue) first on PATH, as the build expects.
  std::vector<std::string> env_strings;
  for (char** e = environ; *e; ++e) {
    if (std::strncmp(*e, "PATH=", 5) != 0) env_strings.emplace_back(*e);
  }
  const char* path = std::getenv("PATH");
  env_strings.push_back("PATH=" + (paths_.sdk_prefix / "bin").string() + (path ? std::string(":") + path : ""));
  std::vector<char*> envp;
  for (std::string& e : env_strings) envp.push_back(e.data());
  envp.push_back(nullptr);
  std::vector<std::string> copies = args;
  std::vector<char*> argv;
  for (std::string& a : copies) argv.push_back(a.data());
  argv.push_back(nullptr);
  pid_t pid = -1;
  const int rc = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) return Fail("Could not start " + args[0] + ": " + std::strerror(rc));
  std::error_code ec;
  std::streamoff read_from = static_cast<std::streamoff>(fs::file_size(log_file_, ec));
  double fraction = -1;
  int status = 0;
  for (;;) {
    const pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid) break;
    if (r < 0) return Fail("Lost track of " + args[0]);
    fraction = LastNinjaProgress(log_file_, read_from, fraction);
    if (fraction >= 0) {
      std::lock_guard lock(mutex_);
      snapshot_.progress = range_from_ + (range_to_ - range_from_) * fraction;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    return Fail(what + " failed. The last lines of " + log_file_.string() + " say what went wrong.");
  return true;
}

void Preparer::Run() {
  std::error_code ec;
  fs::create_directories(paths_.logs_dir, ec);
  log_file_ = paths_.logs_dir / ("prepare_" + Timestamp() + ".log");
  std::ofstream(log_file_) << "Preparing the game in " << paths_.project_dir.string() << "\n";
  bool ok = true;

  // 1. Everything the build needs.
  SetStep("Checking the build tools", 0, 0.02);
  const std::vector<std::string> missing = MissingTools();
  if (!missing.empty()) {
    std::string list;
    for (const std::string& m : missing) list += (list.empty() ? "" : ", ") + m;
    ok = Fail("The build tools are missing: " + list +
              ". Install clang (with lld), cmake and ninja from your distribution, then try again "
              "(Arch: pacman -S clang lld cmake ninja; Debian/Ubuntu: apt install clang lld cmake ninja-build).");
  }
  if (ok && !fs::exists(paths_.project_dir / "CMakeLists.txt", ec))
    ok = Fail("The game project is missing: " + paths_.project_dir.string());
  const bool sdk_installed = fs::exists(paths_.sdk_prefix / "lib/cmake/rexglue/rexglueConfig.cmake", ec);
  if (ok && !sdk_installed && !fs::exists(paths_.sdk_src / "CMakeLists.txt", ec))
    ok = Fail("The ReXGlue SDK is missing (" + paths_.sdk_src.string() +
              "). Get it first as described in docs/building.md.");
  if (ok && IsGameRunning()) ok = Fail("Close the game first: building replaces files it is using.");

  // 2. The user's own default.xex, checked again, into the project.
  if (ok) {
    SetStep("Checking your game files", 0.02, 0.04);
    const std::string problem = CheckGameFolder(paths_.game_dir);
    if (!problem.empty()) ok = Fail(problem);
  }
  if (ok) {
    const fs::path source = paths_.game_dir / "default.xex";
    const fs::path target = paths_.project_dir / "assets/default.xex";
    if (!fs::exists(target, ec) || Sha1File(target) != Sha1File(source)) {
      SetStep("Copying default.xex into the project", 0.04, 0.05);
      fs::create_directories(target.parent_path(), ec);
      fs::copy_file(source, target, fs::copy_options::overwrite_existing, ec);
      if (ec) ok = Fail("Could not copy default.xex: " + ec.message());
    }
  }

  // 3. The SDK (only once; it is the slow part of a first build).
  const double game_from = sdk_installed ? 0.05 : 0.45;
  if (ok && !sdk_installed) {
    const fs::path sdk_build = paths_.sdk_src / "out/build/opt";
    // Installing from a package may already have configured it (to build the extractor).
    if (!fs::exists(sdk_build / "CMakeCache.txt", ec)) {
      SetStep("Configuring the ReXGlue SDK", 0.05, 0.07);
      ok = RunBuildTool(SdkConfigureCommand(paths_.sdk_src, paths_.sdk_prefix), "Configuring the SDK");
    }
    if (ok) {
      SetStep("Building the ReXGlue SDK (first time only)", 0.07, game_from);
      ok = RunBuildTool({"cmake", "--build", sdk_build.string(), "--target", "install"}, "Building the SDK");
    }
  }

  // 4. The game: configure once, then build (codegen runs first, inside the build).
  if (ok && !fs::exists(paths_.build_dir / "CMakeCache.txt", ec)) {
    SetStep("Configuring the game project", game_from, game_from + 0.02);
    ok = RunBuildTool({"cmake", "-S", paths_.project_dir.string(), "-B", paths_.build_dir.string(), "-G", "Ninja",
                       "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
                       std::string("-DCMAKE_C_FLAGS=") + kFlags, std::string("-DCMAKE_CXX_FLAGS=") + kFlags,
                       "-Drexglue_DIR=" + (paths_.sdk_prefix / "lib/cmake/rexglue").string()},
                      "Configuring the game");
  }
  if (ok) {
    SetStep("Recompiling and building the game", game_from + 0.02, 1.0);
    ok = RunBuildTool({"cmake", "--build", paths_.build_dir.string()}, "Building the game");
  }
  if (ok && !fs::exists(paths_.game_binary, ec)) {
    // The first codegen run regenerates the build files; one more pass builds the generated code.
    ok = RunBuildTool({"cmake", "--build", paths_.build_dir.string()}, "Building the game");
    if (ok && !fs::exists(paths_.game_binary, ec)) ok = Fail("The build finished but the game was not created.");
  }
  if (ok) {
    std::lock_guard lock(mutex_);
    snapshot_.state = InstallSnapshot::State::kDone;
    snapshot_.progress = 1;
    snapshot_.detail = "The game is ready. Log: " + log_file_.string();
  }
  {
    std::ofstream log(log_file_, std::ios::app);
    const InstallSnapshot s = Snapshot();
    log << "\n" << (s.state == InstallSnapshot::State::kDone ? "OK: " : "FAILED: ") << s.detail << "\n";
  }
  running_ = false;
}
