#include "headless.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "friends.h"
#include "friends_store.h"
#include "install.h"
#include "leaderboard.h"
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

// --friends-check: prints this machine's Tailscale address and runs a two-instance presence test over
// 127.0.0.1 (no window, no game). Exit 0 when both sides see each other.
int FriendsCheck() {
  std::string self = "127.0.0.1";
  if (const auto t = friends::FindTailscale()) {
    std::printf("tailscale: %s on %s (%s)\n", t->address.c_str(), t->adapter.c_str(),
                t->by_name ? "adapter name" : "address range, a guess");
    self = t->address;  // test through the Tailscale interface itself
  } else {
    std::printf("tailscale: not found (testing over 127.0.0.1)\n");
  }
  friends::Presence a, b;
  std::string error;
  a.SetLocalPayload("1:500;2:70739;");
  if (!a.Start(18480, error) || !b.Start(18481, error)) {
    std::printf("presence start failed: %s\n", error.c_str());
    return 1;
  }
  a.SetFriends({{"b", self, 18481}});
  b.SetFriends({{"a", self, 18480}});
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(12);
  while (std::chrono::steady_clock::now() < until) {
    a.Tick();
    b.Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const bool ok = a.Online(self) && b.Online(self) && b.RemotePayload(self) == "1:500;2:70739;";
  std::printf("loopback presence (with scores): %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}

// --leaderboard-test <save file>: reads the best scores from a copy of BBOPT39.SAV, checks the text
// round trip used on the heartbeat, and checks that bad text is ignored. Reads only; writes nothing.
int LeaderboardTest(const std::string& save) {
  int failures = 0;
  auto check = [&](bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
  };
  check(leaderboard::Levels().size() == 50, "50 single-player levels");
  const auto scores = leaderboard::ReadBestScores(save);
  for (const auto& [index, score] : scores) {
    if (score == 0) continue;
    for (const auto& level : leaderboard::Levels()) {
      if (level.index == index) std::printf("  %s = %u\n", level.name, static_cast<unsigned>(score));
    }
  }
  const std::string text = leaderboard::EncodeScores(scores);
  std::map<int, std::uint32_t> played;  // the text carries played levels only
  for (const auto& [index, score] : scores) {
    if (score > 0) played[index] = score;
  }
  check(leaderboard::DecodeScores(text) == played, "encode and decode give the same played scores");
  check(leaderboard::DecodeScores("0:12;abc;99:5;1:x;;2:4294967296;1:7;").size() == 2,
        "bad items, unknown levels and too-big scores are ignored (levels 0 and 1 kept)");
  check(leaderboard::DecodeScores("1:7;").at(1) == 7, "a plain item decodes");
  check(leaderboard::ReadBestScores("/nonexistent/BBOPT39.SAV").empty(), "a missing save gives no scores");
  std::printf("%s\n", failures == 0 ? "all leaderboard checks passed" : "leaderboard checks FAILED");
  return failures == 0 ? 0 : 1;
}

// --friends-store-test <folder>: saves, reloads, removes and re-checks a friend list in <folder>/friends.toml.
int FriendsStoreTest(const std::string& folder) {
  const fs::path file = fs::path(folder) / "friends.toml";
  std::error_code ec;
  fs::remove(file, ec);
  int failures = 0;
  auto check = [&](bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
  };
  check(friends::LoadFriends(file).empty(), "missing file loads as an empty list");
  check(friends::IsIPv4("100.64.1.2") && !friends::IsIPv4("bob") && !friends::IsIPv4("100.1.2") &&
            !friends::IsIPv4("100.1.2.3:18480"), "address check accepts IPv4 and rejects names / ports");

  std::vector<friends::Friend> list = {{"Friend PC", "100.64.5.6", 18480}, {"Name \"quoted\"", "100.64.9.9", 18480}};
  std::string error;
  check(friends::SaveFriends(file, list, error), "save two friends");
  std::vector<friends::Friend> back = friends::LoadFriends(file);
  check(back.size() == 2 && back[0].name == "Friend PC" && back[0].address == "100.64.5.6" &&
            back[1].name == "Name \"quoted\"" && back[1].port == 18480,
        "reload gives the same two friends (quotes kept)");
  back.erase(back.begin());
  check(friends::SaveFriends(file, back, error), "save after removing one");
  check(friends::LoadFriends(file).size() == 1, "reload after removing gives one friend");
  check(friends::SaveFriends(file, {}, error) && friends::LoadFriends(file).empty(), "saving an empty list works");
  std::printf("%s\n", failures == 0 ? "all store checks passed" : "store checks FAILED");
  return failures == 0 ? 0 : 1;
}

std::optional<int> RunHeadless(int argc, char** argv) {
  bool prepare = false;
  std::string source;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--play") return Play({argv + i + 1, argv + argc});
    if (arg == "--friends-check") return FriendsCheck();
    if (arg == "--friends-store-test" && i + 1 < argc) return FriendsStoreTest(argv[i + 1]);
    if (arg == "--leaderboard-test" && i + 1 < argc) return LeaderboardTest(argv[i + 1]);
    if (arg == "--prepare") prepare = true;
    else if (arg.starts_with("--game=")) source = arg.substr(7);
    else if (arg == "--game" && i + 1 < argc) source = argv[++i];
  }
  if (prepare) return Prepare(source);
  return std::nullopt;
}
