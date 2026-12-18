// The launcher without its window, for other launchers (RecompLauncher) and scripts:
//   --prepare --game=<package, archive or folder>   install the game files, printing "progress <0-1> <text>"
//   --play [game arguments]                          start the game and wait until it is closed
#pragma once

#include <optional>

// Runs one of the modes above and returns the exit code; nothing when the window should open.
std::optional<int> RunHeadless(int argc, char** argv);
