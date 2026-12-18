// backbreaker launcher / game - key names for the hid.keybind_* settings.
#pragma once

#include <string>

#include <SDL3/SDL_scancode.h>

// Key names the game's settings accept (ReXGlue ParseVirtualKey), from SDL scancodes (key position,
// so they match the physical keys the game reads). Empty for keys the game has no name for.
std::string GameKeyName(SDL_Scancode sc);
