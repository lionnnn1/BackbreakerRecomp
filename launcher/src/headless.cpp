#include "headless.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "install.h"
#include "platform.h"

namespace fs = std::filesystem;

namespace {

constexpr int kNoGameFiles = 3;  // named in recomplauncher.json (exit_codes)

void Say(const std::string& line) {
  std::printf("%s\n", line.c_str());
  std::fflush(stdout);
}

void SayProgress(double progress, const std::string& text) {
  char number[16];
  std::snprintf(number, sizeof(number), "%.2f", progress);
  Say(std::string("progress ") + number + " " + text);
}

int Prepare(const std::string& source) {
  const ProjectPaths paths = FindProjectPaths();
  // The installer moves a complete, checked folder into place: one that passes the check is done.
  if (CheckGameFolder(paths.game_dir).empty()) {
    SayProgress(1, "Already built");
    return 0;
  }
  if (source.empty()) {
    Say("The game files are missing. Choose your copy of Backbreaker: Vengeance again.");
    return kNoGameFiles;
  }
  Installer installer(paths.root, paths.game_dir, paths.logs_dir);
  installer.Start(source);
  std::string last_step;
  double last_progress = -1;
  while (installer.Running()) {
    const InstallSnapshot now = installer.Snapshot();
    const double progress = now.progress < 0 ? 0 : now.progress;
    if (now.step != last_step || progress >= last_progress + 0.02) {
      SayProgress(progress, now.step);
      last_step = now.step;
      last_progress = progress;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  const InstallSnapshot result = installer.Snapshot();
  if (result.state == InstallSnapshot::State::kDone) {
    SayProgress(1, "Game files ready");
    return 0;
  }
  Say(result.wrong_copy ? "wrong-input game " + result.detail : result.detail);
  return 1;
}

int Play(const std::vector<std::string>& args) {
  const ProjectPaths paths = FindProjectPaths();
  std::error_code ec;
  if (!fs::exists(paths.game_dir / "default.xex", ec)) {
    Say("The game files are missing: install them first.");
    return kNoGameFiles;
  }
  std::string error;
  const int code = RunGame(paths, args, error);
  if (!error.empty()) Say(error);
  return code;
}

}  // namespace

std::optional<int> RunHeadless(int argc, char** argv) {
  bool prepare = false;
  std::string source;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--play") return Play({argv + i + 1, argv + argc});
    if (arg == "--prepare") prepare = true;
    else if (arg.starts_with("--game=")) source = arg.substr(7);
    else if (arg == "--game" && i + 1 < argc) source = argv[++i];
  }
  if (prepare) return Prepare(source);
  return std::nullopt;
}
