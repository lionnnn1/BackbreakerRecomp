#include "install.h"

#include "prepare.h"  // SdkConfigureCommand
#include "sha1.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <vector>

extern char** environ;

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kTitleId = 0x58410B39;
constexpr uint32_t kMediaId = 0x47A2F1BB;
constexpr uint32_t kVersion = 0x00000002;  // 0.0.0.2: the Xbox Live Arcade release, no title update
constexpr const char* kXexSha1 = "b873fd29646c0edee03b9ccad8c43ea0281700e2";

uint32_t BE32(const unsigned char* p) { return (uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

std::string ReadMagic(const fs::path& file, size_t offset, size_t n) {
  std::ifstream in(file, std::ios::binary);
  std::string buf(n, '\0');
  in.seekg(static_cast<std::streamoff>(offset));
  if (!in.read(buf.data(), static_cast<std::streamsize>(n))) return {};
  return buf;
}

enum class Kind { kUnknown, kArchive, kStfs, kDisc };

Kind Classify(const fs::path& file) {
  const std::string m = ReadMagic(file, 0, 6);
  if (m.size() < 4) return Kind::kUnknown;
  if (m.compare(0, 4, "PK\x03\x04") == 0 || m.compare(0, 4, "Rar!") == 0 || m.compare(0, 4, "7z\xBC\xAF") == 0)
    return Kind::kArchive;
  if (m.compare(0, 4, "CON ") == 0 || m.compare(0, 4, "LIVE") == 0 || m.compare(0, 4, "PIRS") == 0)
    return Kind::kStfs;
  // Xbox 360 disc images: "MICROSOFT*XBOX*MEDIA" at 0x10000 (plain game partition) or further in
  // (full XGD2/XGD3 images).
  for (size_t off : {size_t(0x10000), size_t(0xFDA0000), size_t(0x2090000), size_t(0x18310000)}) {
    if (ReadMagic(file, off, 20) == "MICROSOFT*XBOX*MEDIA") return Kind::kDisc;
  }
  std::string ext = file.extension().string();
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (ext == ".iso" || ext == ".xiso") return Kind::kDisc;
  return Kind::kUnknown;
}

uint64_t FolderBytes(const fs::path& dir) {
  uint64_t total = 0;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (it->is_regular_file(ec)) total += it->file_size(ec);
  }
  return total;
}

// Finds default.xex at the top of `dir` or one/two levels down. Returns the folder holding it.
bool FindGameRoot(const fs::path& dir, fs::path& out) {
  std::error_code ec;
  if (fs::exists(dir / "default.xex", ec)) {
    out = dir;
    return true;
  }
  for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (it.depth() > 2) {
      it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(ec) && it->path().filename() == "default.xex") {
      out = it->path().parent_path();
      return true;
    }
  }
  return false;
}

std::string Timestamp() {
  const std::time_t t = std::time(nullptr);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", std::localtime(&t));
  return buf;
}

}  // namespace

std::string CheckGameFolder(const fs::path& folder) {
  std::error_code ec;
  const fs::path xex = folder / "default.xex";
  if (!fs::exists(xex, ec)) return "default.xex is missing.";
  std::ifstream in(xex, std::ios::binary);
  std::vector<unsigned char> head(0x10000);
  in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
  const size_t got = static_cast<size_t>(in.gcount());
  if (got < 0x18 || std::memcmp(head.data(), "XEX2", 4) != 0) return "default.xex is not an Xbox 360 program.";
  const uint32_t count = BE32(&head[0x14]);
  uint32_t title = 0, media = 0, version = 0;
  bool have_info = false;
  for (uint32_t i = 0; i < count && 0x18 + i * 8 + 8 <= got; ++i) {
    const uint32_t key = BE32(&head[0x18 + i * 8]);
    const uint32_t value = BE32(&head[0x18 + i * 8 + 4]);
    // Execution info: media ID, version, base version, title ID, ...
    if (key == 0x00040006 && value + 16 <= got) {
      media = BE32(&head[value]);
      version = BE32(&head[value + 4]);
      title = BE32(&head[value + 12]);
      have_info = true;
    }
  }
  char buf[200];
  if (!have_info) return "default.xex has no title information: it is damaged or not a retail game.";
  if (title != kTitleId) {
    std::snprintf(buf, sizeof(buf), "This is a different game (title %08X, Backbreaker is 58410B39).", title);
    return buf;
  }
  if (media != kMediaId) {
    std::snprintf(buf, sizeof(buf),
                  "This is a different release of Backbreaker (media ID %08X). Only the Xbox Live Arcade "
                  "release (media ID 47A2F1BB) is supported.",
                  media);
    return buf;
  }
  if (version != kVersion) {
    std::snprintf(buf, sizeof(buf),
                  "default.xex is version %u.%u.%u.%u; version 0.0.0.2 (the original, without a title update) "
                  "is needed.",
                  version >> 28, (version >> 24) & 15, (version >> 8) & 0xFFFF, version & 0xFF);
    return buf;
  }
  const std::string sha = Sha1File(xex);
  if (sha.empty()) return "default.xex could not be read.";
  if (sha != kXexSha1)
    return "default.xex is the right game and version but its contents differ (SHA-1 " + sha +
           "). It may be modified or damaged; extract it again from your original package.";
  if (!fs::exists(folder / "packedfilesx360", ec) || !fs::exists(folder / "media", ec))
    return "The folders media/ and packedfilesx360/ are missing: the copy is incomplete.";
  return {};
}

Installer::Installer(fs::path root, fs::path game_dir, fs::path logs_dir)
    : root_(std::move(root)), game_dir_(std::move(game_dir)), logs_dir_(std::move(logs_dir)) {}

Installer::~Installer() {
  if (worker_.joinable()) worker_.join();
}

void Installer::Start(const fs::path& source) {
  if (running_.exchange(true)) return;
  if (worker_.joinable()) worker_.join();
  {
    std::lock_guard lock(mutex_);
    snapshot_ = {InstallSnapshot::State::kRunning, "Starting", "", -1};
  }
  worker_ = std::thread([this, source] { Run(source); });
}

InstallSnapshot Installer::Snapshot() const {
  std::lock_guard lock(mutex_);
  return snapshot_;
}

void Installer::Reset() {
  if (running_) return;
  std::lock_guard lock(mutex_);
  snapshot_ = {};
}

void Installer::SetStep(const std::string& step, double progress) {
  std::lock_guard lock(mutex_);
  snapshot_.step = step;
  snapshot_.progress = progress;
}

bool Installer::Fail(const std::string& message) {
  std::lock_guard lock(mutex_);
  snapshot_.state = InstallSnapshot::State::kFailed;
  snapshot_.detail = message;
  snapshot_.progress = -1;
  return false;
}

// Runs a tool with its output in the install log; while it runs, progress = bytes in watch_dir / expected.
bool Installer::RunTool(const std::vector<std::string>& args, const fs::path& watch_dir, uint64_t expected_bytes) {
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 1, log_file_.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  posix_spawn_file_actions_adddup2(&actions, 1, 2);
  std::vector<std::string> copies = args;
  std::vector<char*> argv;
  for (std::string& a : copies) argv.push_back(a.data());
  argv.push_back(nullptr);
  pid_t pid = -1;
  const int rc = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) return Fail("Could not start " + args[0] + ": " + std::strerror(rc));
  int status = 0;
  for (;;) {
    const pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid) break;
    if (r < 0) return Fail("Lost track of " + args[0]);
    if (expected_bytes > 0) {
      const double p = static_cast<double>(FolderBytes(watch_dir)) / static_cast<double>(expected_bytes);
      std::lock_guard lock(mutex_);
      snapshot_.progress = std::min(0.99, p);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    return Fail(fs::path(args[0]).filename().string() + " failed; see " + log_file_.string());
  return true;
}

bool Installer::Unpack(const fs::path& source, const fs::path& work, int depth, fs::path& out) {
  std::error_code ec;
  if (depth > 3) return Fail("Too many nested archives.");
  if (fs::is_directory(source, ec)) {
    if (FindGameRoot(source, out)) return true;
    // A folder holding a package (e.g. 58410B39/000D0000/<hash>) or an archive/disc image.
    for (auto it = fs::recursive_directory_iterator(source, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
      if (it.depth() > 3) {
        it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(ec) && Classify(it->path()) != Kind::kUnknown) {
        return Unpack(it->path(), work, depth + 1, out);
      }
    }
    return Fail("No game files found in " + source.string() +
                " (expected default.xex, an Xbox Live Arcade package, a disc image or an archive).");
  }
  const uint64_t size = fs::file_size(source, ec);
  const fs::path dest = work / ("step" + std::to_string(depth));
  fs::create_directories(dest, ec);
  switch (Classify(source)) {
    case Kind::kArchive:
      SetStep("Extracting archive " + source.filename().string(), 0);
      if (!RunTool({"bsdtar", "-xf", source.string(), "-C", dest.string()}, dest, size)) return false;
      return Unpack(dest, work, depth + 1, out);
    case Kind::kStfs:
    case Kind::kDisc: {
      // The extractor is the SDK's rexglue tool: in a package bin/, else the installed SDK, else the
      // SDK build folder. In a fresh checkout none exists yet, so it is built here (the SDK build folder
      // is the one "Prepare game" uses later, so nothing is built twice).
      const fs::path sdk_src = root_ / "rexglue-sdk";
      const fs::path sdk_prefix = sdk_src / "out/install/opt";
      fs::path tool;
      for (const fs::path& candidate : {root_ / "bin/rexglue", sdk_prefix / "bin/rexglue", sdk_src / "out/linux-amd64/rexglue"}) {
        if (tool.empty() && fs::exists(candidate, ec)) tool = candidate;
      }
      if (tool.empty()) {
        if (!fs::exists(sdk_src / "CMakeLists.txt", ec))
          return Fail("The extractor needs the ReXGlue SDK, which is missing (" + sdk_src.string() +
                      "). Run tools/get_sdk.sh first, or install from a folder of extracted files.");
        const std::vector<std::string> missing = Preparer::MissingTools();
        if (!missing.empty()) {
          std::string list;
          for (const std::string& m : missing) list += (list.empty() ? "" : ", ") + m;
          return Fail("Building the extractor needs: " + list + ". Install clang, lld, cmake and ninja from your "
                      "distribution, or install from a folder of extracted files.");
        }
        const fs::path sdk_build = sdk_src / "out/build/opt";
        if (!fs::exists(sdk_build / "CMakeCache.txt", ec)) {
          SetStep("Preparing the extractor (first time only): configuring");
          if (!RunTool(SdkConfigureCommand(sdk_src, sdk_prefix), {}, 0)) return false;
        }
        SetStep("Preparing the extractor (first time only): building, about a minute");
        if (!RunTool({"cmake", "--build", sdk_build.string(), "--target", "rexglue"}, {}, 0)) return false;
        tool = sdk_src / "out/linux-amd64/rexglue";
        if (!fs::exists(tool, ec)) return Fail("The extractor was built but not found at " + tool.string());
      }
      SetStep("Extracting game package " + source.filename().string(), 0);
      if (!RunTool({tool.string(), "vfs", "dump", source.string(), dest.string()}, dest, size)) return false;
      if (!FindGameRoot(dest, out)) return Fail("The package held no default.xex.");
      return true;
    }
    case Kind::kUnknown:
      break;
  }
  return Fail("Not a recognised game file: " + source.filename().string());
}

void Installer::Run(fs::path source) {
  std::error_code ec;
  fs::create_directories(logs_dir_, ec);
  log_file_ = logs_dir_ / ("install_" + Timestamp() + ".log");
  {
    std::ofstream log(log_file_);
    log << "Installing from " << source.string() << "\n";
  }
  // Work folder next to game/ so the final move is a rename on the same disk. It is ours: clear it.
  const fs::path work = game_dir_.parent_path() / ".install_work";
  fs::remove_all(work, ec);
  fs::create_directories(work, ec);
  fs::path files;
  bool ok = Unpack(source, work, 0, files);
  if (ok) {
    SetStep("Checking the files");
    const std::string problem = CheckGameFolder(files);
    if (!problem.empty()) ok = Fail(problem);
  }
  if (ok) {
    SetStep("Installing into " + game_dir_.string());
    const fs::path staged = work / "game";
    // Files from a user's folder are copied, never moved; extracted ones are moved.
    const bool from_user_folder = files.string().rfind(work.string(), 0) != 0;
    if (from_user_folder) {
      SetStep("Copying the game files", 0);
      fs::copy(files, staged, fs::copy_options::recursive, ec);
    } else {
      fs::rename(files, staged, ec);
    }
    if (ec) ok = Fail("Could not prepare the files: " + ec.message());
    std::string backup;
    if (ok && fs::exists(game_dir_, ec)) {
      // Keep the old copy, never delete it.
      backup = game_dir_.string() + ".old-" + Timestamp();
      fs::rename(game_dir_, backup, ec);
      if (ec) ok = Fail("Could not move the old game folder aside: " + ec.message());
    }
    if (ok) {
      fs::rename(staged, game_dir_, ec);
      if (ec) ok = Fail("Could not move the files into place: " + ec.message());
    }
    if (ok) {
      std::lock_guard lock(mutex_);
      snapshot_.state = InstallSnapshot::State::kDone;
      snapshot_.progress = 1;
      snapshot_.detail = "Installed. " + (backup.empty() ? std::string() : "The previous copy was kept as " + backup + ".");
    }
  }
  fs::remove_all(work, ec);
  {
    std::ofstream log(log_file_, std::ios::app);
    const InstallSnapshot s = Snapshot();
    log << (s.state == InstallSnapshot::State::kDone ? "OK: " : "FAILED: ") << s.detail << "\n";
  }
  running_ = false;
}
