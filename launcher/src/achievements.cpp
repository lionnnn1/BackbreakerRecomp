#include "achievements.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>

#include <ctime>

#include <toml++/toml.hpp>

extern char** environ;

namespace fs = std::filesystem;

namespace {

// Windows FILETIME (100 ns steps since 1601) to local "2026-12-12 21:05".
std::string FormatFiletime(int64_t filetime) {
  const int64_t unix_seconds = filetime / 10000000 - 11644473600LL;
  const std::time_t t = static_cast<std::time_t>(unix_seconds);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", std::localtime(&t));
  return buf;
}

bool Extract(const fs::path& tool, const fs::path& xex, const fs::path& out_dir, std::string& error) {
  std::error_code ec;
  fs::create_directories(out_dir, ec);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
  std::vector<std::string> args = {tool.string(), "init", "achievements", xex.string(), out_dir.string()};
  std::vector<char*> argv;
  for (std::string& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);
  pid_t pid = -1;
  const int rc = posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  int status = 0;
  if (rc != 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    error = "Could not read the achievement list from the game files.";
    return false;
  }
  return true;
}

}  // namespace

bool LoadAchievements(const fs::path& root, const fs::path& game_dir, const fs::path& user_dir,
                      std::vector<AchievementInfo>& out, std::string& error) {
  out.clear();
  std::error_code ec;
  const fs::path xex = game_dir / "default.xex";
  if (!fs::exists(xex, ec)) {
    error = "Install the game files to see the achievements.";
    return false;
  }
  const fs::path cache = root / "launcher/cache/achievements";
  const fs::path list = cache / "achievements.toml";
  // Extract again when the game files are newer than the cached list (a reinstall).
  if (!fs::exists(list, ec) || fs::last_write_time(xex, ec) > fs::last_write_time(list, ec)) {
    const fs::path tool = fs::exists(root / "bin/rexglue", ec) ? root / "bin/rexglue"  // package
                                                               : root / "rexglue-sdk/out/install/opt/bin/rexglue";
    if (!Extract(tool, xex, cache, error)) return false;
  }
  toml::table table;
  try {
    table = toml::parse_file(list.string());
  } catch (const toml::parse_error& e) {
    error = std::string("Achievement list unreadable: ") + e.what();
    return false;
  }
  if (const toml::array* items = table["achievements"].as_array()) {
    for (const toml::node& node : *items) {
      const toml::table* t = node.as_table();
      if (!t) continue;
      AchievementInfo a;
      a.id = static_cast<uint32_t>((*t)["id"].value_or(int64_t{0}));
      a.label = (*t)["label"].value_or(std::string());
      a.description = (*t)["description"].value_or(std::string());
      a.unachieved = (*t)["unachieved_description"].value_or(a.description);
      a.gamerscore = static_cast<int>((*t)["gamerscore"].value_or(int64_t{0}));
      const std::string icon = (*t)["icon_path"].value_or(std::string());
      if (!icon.empty()) a.icon = cache / icon;
      out.push_back(std::move(a));
    }
  }
  // Unlock state: [unlocked.<id>] filetime = ...
  const fs::path state = user_dir / "achievements/58410B39.toml";
  if (fs::exists(state, ec)) {
    try {
      const toml::table unlocked = toml::parse_file(state.string());
      if (const toml::table* u = unlocked["unlocked"].as_table()) {
        for (AchievementInfo& a : out) {
          if (const toml::table* entry = (*u)[std::to_string(a.id)].as_table()) {
            a.unlocked = true;
            if (auto ft = (*entry)["filetime"].value<int64_t>()) a.unlocked_when = FormatFiletime(*ft);
          }
        }
      }
    } catch (const toml::parse_error&) {
      // Leave everything locked rather than fail.
    }
  }
  return true;
}
