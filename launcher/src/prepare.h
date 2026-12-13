// "Prepare game": builds the native game from the user's own default.xex. Copies game/default.xex into
// the project's assets/, builds and installs the ReXGlue SDK when it is not installed yet, then
// configures and builds the game project (the build runs the recompiler, `rexglue codegen`, first).
// Nothing derived from the game exists before this step. Runs on a worker thread; the UI polls Snapshot().
#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "install.h"  // InstallSnapshot
#include "platform.h"

// The command that configures the SDK build (rexglue-sdk/out/build/opt, Release, AVX2, installed into
// sdk_prefix). Shared with the installer, which builds only the extractor tool from it.
std::vector<std::string> SdkConfigureCommand(const std::filesystem::path& sdk_src,
                                             const std::filesystem::path& sdk_prefix);

class Preparer {
 public:
  explicit Preparer(ProjectPaths paths);
  ~Preparer();

  void Start();
  InstallSnapshot Snapshot() const;
  bool Running() const { return running_.load(); }
  void Reset();

  // Tools the build needs that are not on PATH (empty when all are there).
  static std::vector<std::string> MissingTools();

 private:
  void Run();
  void SetStep(const std::string& step, double from, double to);
  bool Fail(const std::string& message);
  // Runs a command with its output in the log. Progress follows ninja's "[n/m]" lines, mapped into
  // the current step's range.
  bool RunBuildTool(const std::vector<std::string>& args, const std::string& what);

  ProjectPaths paths_;
  std::filesystem::path log_file_;
  double range_from_ = 0, range_to_ = 1;
  mutable std::mutex mutex_;
  InstallSnapshot snapshot_;
  std::atomic<bool> running_{false};
  std::thread worker_;
};
