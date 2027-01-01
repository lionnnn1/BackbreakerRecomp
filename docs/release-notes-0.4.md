# Backbreaker: Vengeance Recompilation 0.4

A native PC port of Backbreaker: Vengeance (Xbox 360). You need your own copy of the game; the
launcher installs it from your files. No game files are in this download.

## What's new

- **Friends.** Home > Friends. Add a friend by name and their VPN address. The page shows whether
  each friend's launcher is online. Both of you need the VPN running and the launcher open on the
  Friends page.
- **Leaderboards.** Friends > Leaderboards. Pick a level (Tackle Alley 1-20, Vengeance 1-20, Supremacy
  1-10) and see your best score next to your friends' best scores.
  Scores come from your own save. Your best score for each level goes to your friends' launchers
  while both launchers are open on the Friends page; nothing goes to anyone else.
- **Lower requirements.** The Linux build runs on any 64-bit x86 CPU (no AVX2 needed) and needs
  glibc 2.35 or newer (Ubuntu 22.04, Debian 12 or newer). The Windows build uses the same CPU target
  (no AVX2). The GPU must support Vulkan on both systems.

## Not in 0.4

- **Online play over the internet.** The game's own online modes still need Xbox LIVE, which is not
  available. Friends in 0.4 only share presence and scores.
- **Friends over the public internet.** Not tested. Use a VPN (below).
- **Global leaderboards.** Leaderboards show your friends only.

## Requirements for Friends and Leaderboards

- **Tailscale** is needed for Friends and Leaderboards. It is the only VPN tested (two PCs, both on
  Tailscale). The address shown on the Friends page is the one to give your friend.
- **Radmin VPN** is not tested and not detected automatically; you would have to type the other PC's
  address by hand. Not confirmed to work.
- **Public IP addresses** (no VPN) are not tested.
- Without a VPN, the single-player game and the local leaderboards on your own PC still work.

## Notes

- Friends and leaderboards were tested on Windows 11 (Tailscale): no issues found. Please report anything you see.
- Your settings, saves and friend list stay in the launcher's data folder (Linux:
  ~/.local/share/BackbreakerRecomp).

## Coming

- **0.5:** online play (planned; the game's online side is not finished yet).
- **0.6 to 1.0:** Vulkan renderer work for performance and smoothness, released as 1.0.
