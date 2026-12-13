// Backbreaker's own settings (scope "backbreaker"), stored in backbreaker.toml like the SDK settings:
//
//   [backbreaker]
//   aspect_ratio = '21:9'   # 16:9 (original), 21:9, 32:9 or any W:H such as 3440:1440; needs a restart
//   fov = 1.15              # 1 = original view, higher zooms out; applies at once
//   camera_smoothing = true # experimental: smooth 30 Hz camera at high frame rates; applies at once
#pragma once

#include <string>

#include <rex/setting.h>

class BackbreakerSettings final : public rex::SettingOwner {
 public:
  BackbreakerSettings() : SettingOwner("backbreaker") {}

  REX_SETTING(std::string, aspect_ratio, "16:9",
              "Picture shape the game renders at: 16:9 (original), 21:9, 32:9 or W:H",
              rex::kRequiresRestart);
  REX_SETTING(f64, fov, 1.0, "Field of view: 1 is the original view, higher zooms out",
              rex::Range{0.75, 1.5});
  REX_SETTING(bool, camera_smoothing, false,
              "Experimental: blend the 30 Hz gameplay camera between updates (players still step)");
  REX_SETTING(std::string, perf_overlay, "off",
              "Performance overlay in the corner: off, minimal, detailed or full");
  REX_SETTING(std::string, button_prompts, "original",
              "Button prompt icons: original, xbox (modern), playstation, switch or keyboard. Built from "
              "the game's own files by tools/make_prompts.py and mounted as the title update. Applied at "
              "the next start",
              rex::kRequiresRestart);
  REX_SETTING(bool, frame_generation, false,
              "Frame generation with afmf-linux (AMD Fluid Motion Frames style, 2x shown frame rate). "
              "Applied at the next start",
              rex::kRequiresRestart);
  REX_SETTING(std::string, menu_theme, "navy",
              "Look of the F1 menu and the performance overlay: navy (launcher) or dark (ImGui DarkStyle)");
};

BackbreakerSettings& GetBackbreakerSettings();

// "21:9" -> 2.3889 (21:9 means the 43:18 of 3440x1440 / 2560x1080 monitors), "W:H" -> W/H,
// anything unreadable -> 16:9.
double ParseAspectRatio(const std::string& text);

// Back buffer size for an aspect ratio, starting from the game's 1280x720: width = height * aspect
// (multiple of 8), height lowered in steps of 8 until the frame fits the console's EDRAM without
// tiling (about 1600x720 pixels). 16:9 gives 1280x720, 21:9 gives 1648x688.
void BackBufferSize(double aspect, unsigned& width, unsigned& height);
