#include "leaderboard.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>

namespace leaderboard {

namespace {

constexpr std::size_t kFirstRecord = 0xBC;
constexpr std::size_t kRecordSize = 173;
constexpr std::size_t kScoreOffset = 9;
constexpr std::size_t kMaxPayload = 4096;  // a friend's text is cut here; 50 levels take about 800 bytes

std::uint32_t ReadBigEndian(const std::vector<unsigned char>& data, std::size_t at) {
  return (std::uint32_t{data[at]} << 24) | (std::uint32_t{data[at + 1]} << 16) |
         (std::uint32_t{data[at + 2]} << 8) | std::uint32_t{data[at + 3]};
}

}  // namespace

const std::vector<Level>& Levels() {
  static const std::vector<Level> levels = {
#include "leaderboard_levels.inc"
  };
  return levels;
}

std::map<int, std::uint32_t> ReadBestScores(const std::filesystem::path& save_file) {
  std::map<int, std::uint32_t> scores;
  std::ifstream in(save_file, std::ios::binary);
  if (!in) return scores;
  const std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  for (const Level& level : Levels()) {
    const std::size_t at = kFirstRecord + kRecordSize * static_cast<std::size_t>(level.index);
    if (at + kScoreOffset + 4 > data.size()) continue;
    if (ReadBigEndian(data, at) != level.id) continue;  // not the record we expect: do not trust it
    scores[level.index] = ReadBigEndian(data, at + kScoreOffset);
  }
  return scores;
}

std::string EncodeScores(const std::map<int, std::uint32_t>& scores) {
  std::string out;
  for (const auto& [index, score] : scores) {
    if (score == 0) continue;
    out += std::to_string(index) + ":" + std::to_string(score) + ";";
  }
  return out;
}

std::map<int, std::uint32_t> DecodeScores(const std::string& text) {
  std::set<int> known;
  for (const Level& level : Levels()) known.insert(level.index);
  std::map<int, std::uint32_t> scores;
  const std::string clipped = text.substr(0, kMaxPayload);
  std::size_t pos = 0;
  while (pos < clipped.size()) {
    std::size_t end = clipped.find(';', pos);
    if (end == std::string::npos) end = clipped.size();
    const std::string item = clipped.substr(pos, end - pos);
    pos = end + 1;
    const std::size_t colon = item.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= item.size()) continue;
    long long index = 0, score = 0;
    bool ok = true;
    for (std::size_t i = 0; i < colon && ok; ++i) ok = item[i] >= '0' && item[i] <= '9';
    for (std::size_t i = colon + 1; i < item.size() && ok; ++i) ok = item[i] >= '0' && item[i] <= '9';
    if (!ok || colon > 4 || item.size() - colon - 1 > 10) continue;
    index = std::stoll(item.substr(0, colon));
    score = std::stoll(item.substr(colon + 1));
    if (score > 0xFFFFFFFFLL || !known.count(static_cast<int>(index))) continue;
    scores[static_cast<int>(index)] = static_cast<std::uint32_t>(score);
  }
  return scores;
}

std::filesystem::path SaveFile(const std::filesystem::path& user_dir) {
  return user_dir / "B13EBABEBABEBABE/58410B39/00000001/BBOPT39.SAV/BBOPT39.SAV";
}

}  // namespace leaderboard
