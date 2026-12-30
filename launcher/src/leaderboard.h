// Best scores per level, read from the game's own save (BBOPT39.SAV, read only; the game is never
// written to). Layout, found from media\minigame\Challenges.xml and the save (2026-12-30): challenge i
// (its position in that file) has its ID as a big-endian u32 at 0xBC + 173 * i, and its best score
// (the "challenge total" personal best) as a big-endian u32 at that offset + 9. The ID is checked
// before a score is trusted.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace leaderboard {

struct Level {
  int index;            // position in Challenges.xml (also the save slot number)
  const char* name;     // e.g. "Tackle Alley Single 2"
  std::uint32_t id;     // the challenge ID stored in the save
};

// The 50 single-player levels with a board: Tackle Alley 1-20, Vengeance 1-20, Elimination 1-10.
const std::vector<Level>& Levels();

// The best score per level index, from a save file. Only levels whose ID matches are returned (a
// score of 0 means not played yet). Empty when the file is missing or too short.
std::map<int, std::uint32_t> ReadBestScores(const std::filesystem::path& save_file);

// The scores as text for the heartbeat: "index:score;index:score;..." (levels with a score above 0 only).
std::string EncodeScores(const std::map<int, std::uint32_t>& scores);

// The reverse of EncodeScores. Anything malformed or for an unknown level is skipped.
std::map<int, std::uint32_t> DecodeScores(const std::string& text);

// The save file for profile B13EBABEBABEBABE, slot 00000001, under the launcher's user folder.
std::filesystem::path SaveFile(const std::filesystem::path& user_dir);

}  // namespace leaderboard
