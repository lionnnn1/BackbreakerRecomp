// The friend list, saved as friends.toml in the launcher's data folder:
//   [[friend]]
//   name = "..."
//   address = "100.x.y.z"
//   port = 18480
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "friends.h"

namespace friends {

// A missing or unreadable file gives an empty list (the first run has none).
std::vector<Friend> LoadFriends(const std::filesystem::path& file);

// Writes to a temporary file first, so a crash cannot leave a half-written list.
bool SaveFriends(const std::filesystem::path& file, const std::vector<Friend>& list, std::string& error);

}  // namespace friends
