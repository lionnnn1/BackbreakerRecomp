// The game's achievement list (names, descriptions, gamerscore, icons) and which ones are unlocked.
// The list comes from the game's default.xex, extracted once with `rexglue init achievements` into
// launcher/cache/achievements/; the unlock state is the runtime's user/achievements/58410B39.toml.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct AchievementInfo {
  uint32_t id = 0;
  std::string label;
  std::string description;    // shown once unlocked
  std::string unachieved;     // shown while locked
  int gamerscore = 0;
  std::filesystem::path icon; // PNG, may be missing
  uint32_t image_id = 0;      // icon in the game's XDBF data (used in game)
  bool unlocked = false;
  std::string unlocked_when;  // local date and time, when unlocked
};

// Loads the list (extracting it first if needed). Returns false with an error message on failure.
bool LoadAchievements(const std::filesystem::path& cache_root, const std::filesystem::path& tool, const std::filesystem::path& game_dir,
                      const std::filesystem::path& user_dir, std::vector<AchievementInfo>& out,
                      std::string& error);
