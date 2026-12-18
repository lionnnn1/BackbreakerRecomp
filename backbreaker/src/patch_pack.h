// The patch pack: a small archive (PatchPackedOutputX360.pkh/.pkd) the game reads on top of its own one
// (mounted as the title update, title.update_root). Built on the player's PC from their own game files:
// the button prompt images, drawn here, and the PC Settings pages with their text.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Files built into the program (resources/, see cmake/embed.cmake).
std::string_view EmbeddedPcSettingsSpec();  // pc_settings.toml
std::string_view EmbeddedPromptFont();      // DejaVuSans-Bold.ttf

// Builds the pack for a prompt set (original, xbox, playstation, switch, keyboard) into out_dir, unless
// the one there is up to date. game_dir = the extracted game, config = backbreaker.toml (key bindings
// for the keyboard set), sharpness = the pixels per side of the prompt images for each of the game's own:
// the render resolution, as the game shows them without smoothing when there are more. True when out_dir holds a pack made from these inputs; built = it was made now.
bool BuildPatchPack(const std::string& set, const std::filesystem::path& out_dir,
                    const std::filesystem::path& game_dir, const std::filesystem::path& config, int sharpness,
                    bool& built, std::string& error);

// The images in a pack made by BuildPatchPack, as the game names them (media\\ui\\...).
std::vector<std::string> PackImages(const std::filesystem::path& pack_dir);
// Tells the hook on sub_82555C70 which images have `sharpness` times the pixels: some menus draw an image at
// its size in pixels, so the game must be given the original size. Call before the game starts.
void SetSharpImages(std::vector<std::string> names, int sharpness);
