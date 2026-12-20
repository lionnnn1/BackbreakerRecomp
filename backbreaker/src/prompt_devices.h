// Which device the player used last (keyboard, or the kind of pad), for the automatic button prompts.
#pragma once

#include <filesystem>
#include <string>

// Watches the SDL event stream (SDL_AddEventWatch: it sees every event and takes none). Call once at start.
void WatchPromptDevices();
// True once after each change of the device (also resolves a pad that was used since the last call); the
// caller then refreshes the button icons.
bool TakePromptDeviceChange();
// The device the pictures are for right now, for the log.
std::string PromptDeviceName();

// The pictures in the patch pack (see patch_pack.cpp: the Xbox ones under their names, the keyboard, PlayStation
// and Switch ones in folders kb\, ps\ and sw\). Call with the pack folder before the game starts.
void SetPromptPack(const std::filesystem::path& pack_dir);
// True when the pack has a device picture for this lowercase name, as the game passes it
// (e.g. media\ui\...\buttons\button_a.tga).
bool PromptHasVariants(const std::string& lower_path);
// The name of the picture for the device used last, or "" when the base name (Xbox pictures) is the one to show.
std::string PromptVariant(const std::string& lower_path);
