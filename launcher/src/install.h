// Installing the game files from the user's own copy: a zip/7z/rar archive, an Xbox Live Arcade
// package (STFS), a disc image (ISO/GDFX) or a folder of already-extracted files. Runs on a worker
// thread; the UI polls Snapshot().
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct InstallSnapshot {
  enum class State { kIdle, kRunning, kDone, kFailed };
  State state = State::kIdle;
  std::string step;     // what is happening now
  std::string detail;   // result text or the error
  double progress = -1; // 0..1, or < 0 when unknown
  bool wrong_copy = false;  // failed because the chosen file or folder is not the right game
};

class Installer {
 public:
  // root = project root (holds game/, logs/, rexglue-sdk/), game_dir = where the files go.
  Installer(std::filesystem::path root, std::filesystem::path game_dir, std::filesystem::path logs_dir);
  ~Installer();

  // Starts installing from a file or folder. Ignored while another install runs.
  void Start(const std::filesystem::path& source);
  InstallSnapshot Snapshot() const;
  bool Running() const { return running_.load(); }
  // Clears a finished result so the screen shows the choices again.
  void Reset();

 private:
  void Run(std::filesystem::path source);
  void SetStep(const std::string& step, double progress = -1);
  bool Fail(const std::string& message, bool wrong_copy = false);
  // Turns `source` into a folder of game files under `work` (extracting as needed). Returns the folder.
  bool Unpack(const std::filesystem::path& source, const std::filesystem::path& work, int depth,
              std::filesystem::path& out);
  bool RunTool(const std::vector<std::string>& args, const std::filesystem::path& watch_dir, uint64_t expected_bytes);

  std::filesystem::path root_, game_dir_, logs_dir_, log_file_;
  mutable std::mutex mutex_;
  InstallSnapshot snapshot_;
  std::atomic<bool> running_{false};
  std::thread worker_;
};

// Checks a folder of extracted files: default.xex must be an XEX2 image of Backbreaker (title 58410B39).
// Returns an empty string when it is good, otherwise what is wrong.
std::string CheckGameFolder(const std::filesystem::path& folder);
