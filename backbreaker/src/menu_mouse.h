// backbreaker - mouse in the menus (menu_mouse.cpp), the part pc_settings.cpp handles.
#pragma once

#include <rex/ppc/hook.h>

struct MenuMouse {
  float x = 0, y = 0;  // on the game's 1280x720 menu layout
  bool moved = false;
  bool click = false;  // left button just pressed
  float wheel = 0;     // up is positive
};

constexpr int kMouseNothing = -1;
constexpr int kMouseNotOurs = -2;  // the menu on screen is not a PC SETTINGS one
constexpr int kMouseBusy = -3;     // a key row waits for a key: clicks are not for the menu

// Moves the selection to the row under the pointer. Returns the pad input a click stands for (2 left,
// 3 right, 4 A) or one of the values above.
int PcSettingsMouse(PPCContext& ctx, u8* base, u32 scene, const MenuMouse& mouse);
