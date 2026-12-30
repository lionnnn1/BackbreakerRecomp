# Backbreaker: Vengeance Recompilation

<a href="https://recomplauncher.com/game/backbreakerrecomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

An unofficial, fan-made native port of the Xbox 360 Arcade game *Backbreaker: Vengeance* (2010), made by static
recompilation with the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk). The game's PowerPC code is translated
to C++ and built as a native program for Linux and Windows, with a launcher, an in-game settings menu
and modern-PC extras.

> [!IMPORTANT]
> **This is an unofficial fan project.** It is not affiliated with, endorsed by, or connected to NaturalMotion,
> NaturalMotion Games, Zynga, Microsoft, or anyone else involved with the original game.
>
> **No game files or assets are included, here or in the releases.** You need your own, legally obtained copy of
> the game (see [Requirements](#requirements)); the launcher installs it from the files you provide. This
> repository holds only the port's own source code. The release downloads add the game's program code translated
> into a native PC program (that is what a recompilation is), but none of the game's data: no textures, models,
> sounds, music, levels or videos. Without your copy of the game it does nothing.

> [!WARNING]
> Do not ask for game files, and do not share them in issues or discussions: such posts are closed. Builds of this
> project are published only on this repository's Releases page; anything from elsewhere may not be what it claims.

## Screenshots

![Tackle Alley at 21:9 ultrawide](docs/screenshots/gameplay-21x9.jpg)

| Launcher | Achievements |
|---|---|
| ![Launcher home screen](docs/screenshots/launcher-home.png) | ![Launcher achievements page](docs/screenshots/launcher-achievements.png) |

## Requirements

- **Your own copy of *Backbreaker: Vengeance* for Xbox 360 (Xbox Live Arcade), the version this port is built for:**

  | | |
  |---|---|
  | Title ID | `58410B39` |
  | Media ID | `47A2F1BB` |
  | `default.xex` version | `0.0.0.2` (no title update) |
  | ArcadeInfo project version | `1.0.813.0` |
  | `default.xex` SHA-1 | `b873fd29646c0edee03b9ccad8c43ea0281700e2` |

  The launcher accepts the XBLA package (STFS), a zip of it, a disc image, or an already extracted folder, and checks
  the title ID, media ID, version and SHA-1 before installing. Other versions are not supported.
- **Linux:** x86-64 with a Vulkan 1.3 driver (Mesa RADV/ANV or NVIDIA) and glibc 2.38 or newer (Ubuntu 24.04,
  Fedora 39, Arch and similar or newer).
- **Windows:** Windows 10 or 11 (64-bit) with a Vulkan 1.3 or Direct3D 12 GPU. The Visual C++ runtime is included.
- **CPU:** Intel Core 4th gen (2013) or newer, or any AMD Ryzen.
- To build: clang (C++23), CMake 3.25+, Ninja, and the ReXGlue SDK v0.14.0 with this project's SDK changes
  ([`sdk_changes/`](sdk_changes)).

## Installation

1. Download the package for your system from the [Releases](https://github.com/lionnnn1/BackbreakerRecomp/releases)
   page (and, if you like, check it against its `.sha256` file):
   - **Linux:** `BackbreakerRecomp-x86_64.AppImage`. Make it executable (`chmod +x BackbreakerRecomp-x86_64.AppImage`,
     or Properties > Permissions in your file manager) and run it.
   - **Windows:** `BackbreakerRecomp-windows-x64.zip`. Extract it to a folder you can write to (not Program Files)
     and run `BackbreakerLauncher.exe`.
2. In the launcher choose **Install game files** and pick your copy of the game: the XBLA package (the file in
   `58410B39/000D0000/`), a zip of it, a disc image, or a folder of extracted files. You can also drag it onto the
   window. The launcher checks it (see [Requirements](#requirements)) and copies the game files into its own folder;
   your original is not changed.
3. Press **Play**. The first start prepares the shaders, so the first menus and levels can stutter briefly.

In game: **HELP & OPTIONS > PC SETTINGS**, or **F1** for an overlay with the same pages as the launcher's Settings.
F3 opens a debug overlay, F4 every runtime setting.

Where things are kept:

| | Linux (AppImage) | Windows |
|---|---|---|
| Game files | `~/.local/share/BackbreakerRecomp/game/` | `game\` next to the launcher |
| Settings (`backbreaker.toml`) | `~/.local/share/BackbreakerRecomp/` | `bin\` |
| Saves, achievements | `~/.local/share/BackbreakerRecomp/user/` | `bin\user\` |
| Logs (attach these when reporting a problem) | `~/.local/share/BackbreakerRecomp/logs/` | `logs\` |

Installed through [RecompLauncher](https://recomplauncher.com), all of these are in the `recompdata` folder inside the
game's folder instead.

To build it yourself instead, see [Building](#building).

## Features

- **Launcher**: installs the game from your package/folder, Settings pages (graphics, audio, gameplay, controls,
  keyboard, gamepad, split-screen, profiles, achievements, advanced), Play, close a stuck game.
- **PC SETTINGS in the game's own menus** (HELP & OPTIONS on the main menu and in the pause menu): display, graphics,
  performance, audio, controls, keys and system, in the game's own look.
- **Settings overlay (F1)**: the launcher's Settings pages, in game: every tab and option, changed live where
  the game allows it (the rest apply after a restart, which the menu offers). Keyboard, mouse or controller.
- **Native look by default**: 720p, 30 fps, no forced filtering, as on the console. Everything else is optional.
- **Ultrawide** (21:9, 32:9) with the 2D layer kept centred, and a field-of-view setting.
- **Button prompts** follow the device you used last: your keyboard keys (from the Keyboard page), or the controller
  pictures for the kind of pad you use (Xbox, PlayStation or Switch). They switch while you play, in menus and
  match screens, drawn at your render resolution.
- **Keyboard and mouse** with a layout made for the game, rebinding (jukes and spins on one key each) and a mouse
  pointer in the menus; local **split-screen** for two players with
  a free choice of who uses which controller or the keyboard.
- **Achievements** (stored locally), shown by the main menu's ACHIEVEMENTS button and the launcher, and a profile name.
- **Frame generation** (optional, Linux, with the separately installed afmf-linux layer) for a smooth 60 from 30 fps.
- **First-start shader preparation** with a progress screen.

The game never connects to Xbox Live or any other online service. The launcher's Friends page sends small messages
between your friends' launchers, over a VPN address (see Known limitations).

## Roadmap

Each version, with the work in it. Ticked versions are released. These are plans, not promises.

- [x] **0.1: first release.** The game runs natively on Linux and Windows: the launcher installs the game from your own
  files, the in-game F1 menu, 21:9 and field of view, fixed textures, audio and trial prompt, button icons from your
  own files, achievements and split-screen settings, and the AppImage and Windows packages.
- [x] **0.2: PC Settings in the game.** Seven settings pages from the title screen and the pause menu, rebinding of
  keys and buttons, mouse in the menus, achievements from the main menu, sharper icons, and the start-up hang fixed.
- [x] **0.2.1: RecompLauncher support.** Install and run the game from RecompLauncher.
- [x] **0.2.2: keyboard defaults** taken from the in-game controls screen.
- [x] **0.3: automatic button icons.** Keyboard and controller icons switch as you play, and controller icons follow
  the kind of pad (Xbox, PlayStation or Switch).
- [x] **0.4: friends and leaderboards.** Friends over a VPN (tested with Tailscale) show who is online, and a
  leaderboard per Tackle Alley, Vengeance and Supremacy level shows your best score next to your friends'. A lower-spec
  Linux build (glibc 2.35, no AVX2 needed) and a Windows build with the same CPU target.
- [ ] **0.5: online play.** Matches over the network in place of Xbox Live. Not started in the game yet.
- [ ] **0.6 to 1.0: new Vulkan renderer.** Replace the Xbox 360 graphics emulation, for better speed, more platforms and
  smoother player animation above 30 fps. 1.0 is the Vulkan release.

## Known limitations

- Players animate at a fixed 30 Hz (the game's own tick), so above 30 fps they appear to step; 30 fps (optionally
  with frame generation) is the default and recommended.
- The ARM64 build (Android handhelds through Termux) is experimental and does not yet reach full speed.
- No online play yet (the original used Xbox Live).
- Friends and leaderboards need a VPN that puts both PCs on one private network. Tailscale is the only one tested
  (two PCs). Radmin VPN is not detected automatically and is untested; public IP addresses are untested.
- The 0.4 Windows build has not been run on Windows yet. Reports from Windows players are welcome.

## Building

See [docs/building.md](docs/building.md).

## Licence

This project's own code is licensed under the MIT License (see [LICENSE](LICENSE)).
The ReXGlue SDK it builds on has its own licence (BSD 3-Clause). This project is provided as is, without any
warranty, and is not for sale.

*Backbreaker* is a trademark of NaturalMotion. Xbox, Xbox 360 and Xbox Live are trademarks of Microsoft. They are
used only to identify the game this port is for. All game content belongs to its respective owners.

## Credits

- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk): the static recompiler and runtime this port is built on.
- [Xenia](https://github.com/xenia-project/xenia): the Xbox 360 research project much of the SDK's runtime comes from.
- [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut: the launcher and in-game menus.
- **"Dark" theme of the in-game panels**: "DarkStyle", shared in Dear ImGui's style thread:
  https://github.com/ocornut/imgui/issues/707#issuecomment-4107169777
- [DejaVu Sans Bold](https://dejavu-fonts.github.io/): the lettering of the drawn button prompts
  ([licence](backbreaker/resources/DejaVuSans-LICENSE.txt)).
- [SDL](https://www.libsdl.org/) (windowing, input, audio), [toml++](https://github.com/marzer/tomlplusplus)
  (settings files), and the other libraries bundled with the SDK.
- [Mesa](https://mesa3d.org/) Turnip (Vulkan driver used by the ARM64 handheld package).
- NaturalMotion, for the original game.
