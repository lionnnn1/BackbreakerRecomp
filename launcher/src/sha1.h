// Small self-contained SHA-1 (used only to recognise the user's default.xex, not for security).
#pragma once

#include <filesystem>
#include <string>

// Lower-case hex SHA-1 of a file, or an empty string when it cannot be read.
std::string Sha1File(const std::filesystem::path& file);
