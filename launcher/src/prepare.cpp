#include "prepare.h"


#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>

#include "child_process.h"
#include "sha1.h"


namespace fs = std::filesystem;

namespace {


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
  ChildProcess child;
  std::string error;
  if (!StartProcess(args, log_file_, (paths_.sdk_prefix / "bin").string(), child, error)) return Fail(error);
  std::error_code ec;
  std::streamoff read_from = static_cast<std::streamoff>(fs::file_size(log_file_, ec));
  double fraction = -1;
  int code = 0;
  for (;;) {
    const int r = PollProcess(child, code);
    if (r == 1) break;
    if (r < 0) return Fail("Lost track of " + args[0]);
    fraction = LastNinjaProgress(log_file_, read_from, fraction);
    if (fraction >= 0) {
      std::lock_guard lock(mutex_);
      snapshot_.progress = range_from_ + (range_to_ - range_from_) * fraction;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  if (code != 0)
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
