// backbreaker - mouse in the menus.
//
// The game has no mouse support, but every frame its UI sends a short queue of input events to the menu
// on screen (sub_82527AC0, hooked in backbreaker_hooks.cpp). MenuMouseFrame runs just before that: it
// turns the pointer into a position on the game's 1280x720 menu layout, lets the menu under it move the
// selection (pc_settings.cpp for the PC SETTINGS pages) and adds the pad events a click stands for
// (left click = A or left / right on a value, right click = B), so sounds and animations are the game's.
//
// Event (28+ bytes): +0 player, +4 device type 1, +8 input (0-3 d-pad up, down, left, right, 4 A, 5 B),
// +12 phase (2 pressed, 3 held, 4 released), +16 value (float). Queue: entries [event][kind] at
// 0x82CCC968 (kind 1 for directions; buttons 3 pressed, 4 held, 5 released), count at 0x82CCCA90, room for 16. The menu on screen: 0x82CCC60C.

#include <atomic>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <initializer_list>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/settings_registry.h>

#include "generated/default/backbreaker_funcs.h"
#include "menu_mouse.h"

float MenuRenderAspect();  // backbreaker_hooks.cpp: the widened picture's aspect ratio
bool MenuMouseBlocked();   // main.cpp: the F1 menu (or a prompt) has the input
bool TestMouse(float& x, float& y, bool& inside, u32& buttons, float& wheel);  // test_driver.cpp

namespace {

constexpr u32 kQueue = 0x82CCC968, kQueueCount = 0x82CCCA90, kQueueSize = 16, kMenuOnScreen = 0x82CCC60C;
constexpr u32 kPressed = 2, kReleased = 4;
constexpr int kPadA = 100, kPadX = 101, kPadY = 102;  // press it on the pad itself instead of adding an event

std::atomic<u32> g_pad_button{0};
// Until when it is held (SDL_GetTicks). A time, not a frame count: the screen may be gone before the release.
std::atomic<u64> g_pad_until{0};

u32 BE32(const u8* base, u32 addr) {
  u32 v;
  std::memcpy(&v, base + addr, 4);
  return __builtin_bswap32(v);
}
void PutBE32(u8* base, u32 addr, u32 v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + addr, &v, 4);
}

std::atomic<float> g_wheel{0};

bool SDLCALL WatchWheel(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_MOUSE_WHEEL) {
    const float y = event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event->wheel.y : event->wheel.y;
    g_wheel.fetch_add(y, std::memory_order_relaxed);
  }
  return true;
}

// Window point (0-1) -> the 1280x720 layout. The picture keeps its shape with bars, or fills the window
// (gpu.xenos.present_letterbox); the menus are a centred 16:9 area of a widened picture.
void ToLayout(float u, float v, float window_aspect, float& x, float& y) {
  const float aspect = MenuRenderAspect();
  auto letterbox = REX_SETTINGS().Find("gpu.xenos.present_letterbox");
  if (!letterbox || (*letterbox)->GetText() != "false") {
    if (window_aspect > aspect) {
      u = 0.5f + (u - 0.5f) * window_aspect / aspect;
    } else {
      v = 0.5f + (v - 0.5f) * aspect / window_aspect;
    }
  }
  x = 640.0f + (u - 0.5f) * 1280.0f * aspect / (16.0f / 9.0f);
  y = v * 720.0f;
}

struct Pointer {
  float x = 0, y = 0;
  bool inside = false;
  u32 buttons = 0;
  float wheel = 0;
};

Pointer ReadPointer() {
  Pointer p;
  float u = 0, v = 0, window_aspect = 43.0f / 18.0f;
  if (SDL_Window* window = SDL_GetMouseFocus()) {
    int w = 0, h = 0;
    if (SDL_GetWindowSize(window, &w, &h) && w > 0 && h > 0) {
      float px = 0, py = 0;
      p.buttons = SDL_GetMouseState(&px, &py);
      u = px / static_cast<float>(w);
      v = py / static_cast<float>(h);
      window_aspect = static_cast<float>(w) / static_cast<float>(h);
      p.inside = true;
    }
  }
  p.wheel = g_wheel.exchange(0, std::memory_order_relaxed);
  TestMouse(u, v, p.inside, p.buttons, p.wheel);
  if (p.inside) ToLayout(u, v, window_aspect, p.x, p.y);
  return p;
}

// Our events in game memory: a few, reused in turn (the game reads them within the frame).
u32 NewEvent() {
  static u32 block = 0, next = 0;
  if (!block) {
    auto* memory = REX_GUEST_MEMORY();
    if (!memory) return 0;
    auto made = memory->Allocate(4096, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
    if (!made) return 0;
    block = *made;
  }
  return block + 64 * (next++ % 8);
}

void Send(u8* base, int input, u32 phase) {
  const u32 count = BE32(base, kQueueCount);
  const u32 event = count < kQueueSize ? NewEvent() : 0;
  if (!event) return;
  std::memset(base + event, 0, 64);
  PutBE32(base, event + 4, 1);
  PutBE32(base, event + 8, static_cast<u32>(input));
  PutBE32(base, event + 12, phase);
  if (phase == kPressed) {
    PutBE32(base, event + 16, 0x3F800000);
    PutBE32(base, event + 20, 0x01000000);
  }
  PutBE32(base, kQueue + 8 * count, event);
  PutBE32(base, kQueue + 8 * count + 4, input < 4 ? 1 : phase == kPressed ? 3 : 5);
  PutBE32(base, kQueueCount, count + 1);
}

// The mouse buttons can also be bound to pad buttons (keyboard and mouse play): drop those presses, or a
// right click bound to B would go back twice.
// `ours` = how many of our own events are at the end of the queue.
void DropButtonEvents(u8* base, u32 ours) {
  const u32 count = BE32(base, kQueueCount);
  u32 kept = 0;
  for (u32 i = 0; i < count && count <= kQueueSize; ++i) {
    const u32 event = BE32(base, kQueue + 8 * i), kind = BE32(base, kQueue + 8 * i + 4);
    const u32 input = BE32(base, event + 8);
    if (input >= 4 && input <= 15 && i + ours < count) continue;
    PutBE32(base, kQueue + 8 * kept, event);
    PutBE32(base, kQueue + 8 * kept + 4, kind);
    ++kept;
  }
  if (count <= kQueueSize) PutBE32(base, kQueueCount, kept);
}

// ---------------------------------------------------------------------------------------------
// The game's own menus.

u32 CallGuest(PPCContext& ctx, u8* base, void (*fn)(PPCContext&, u8*), std::initializer_list<u32> args) {
  const PPCContext saved = ctx;
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5};
  int i = 0;
  for (u32 a : args) regs[i++]->u64 = static_cast<u64>(static_cast<i64>(static_cast<i32>(a)));
  fn(ctx, base);
  const u32 result = ctx.r3.u32;
  ctx = saved;
  return result;
}

bool InHeap(u32 addr) { return addr >= 0x40000000u && addr < 0x50000000u; }

// Id of an element ("B_Mid", without its "Scene|" part) or scene.
std::string Id(const u8* base, u32 object) {
  const u32 desc = BE32(base, object + 4);
  const u32 name = InHeap(desc) ? BE32(base, desc + 80) : 0;
  std::string out;
  if (InHeap(name) || (name >= 0x82000000u && name < 0x83000000u)) {
    for (u32 i = 0; i < 64 && base[name + i]; ++i) out += static_cast<char>(base[name + i]);
  }
  const size_t bar = out.find('|');
  return bar == std::string::npos ? out : out.substr(bar + 1);
}

struct Rect {
  float x, y, w, h;
  bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
Rect RectOf(const u8* base, u32 element) {
  const u32 data = BE32(base, element + 36);
  auto f = [&](u32 offset) {
    const u32 bits = BE32(base, data + offset);
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
  };
  return {f(16), f(20), f(64), f(68)};
}

constexpr u32 kListClass = 0x82068B98;  // vtable of XuiCommonList (menu lists and choosers)

u32 g_pause_dropdown = 0;  // the pause menu's list object (class PauseDropdownControl)
constexpr u32 kPauseIndex = 0x82A6358C;
constexpr float kPauseTop = 237, kPauseRowH = 39;

// Lists are moved with up / down events, one every other frame, until the wanted entry is reached.
struct Walk {
  u32 scene = 0;
  int target = -1;
  bool click = false;  // then press A
  int tries = 0;
};
Walk g_walk;

int WalkStep(u32 scene, int index, int count) {
  if (g_walk.scene != scene || g_walk.target < 0 || g_walk.target >= count) {
    g_walk = {};
    return kMouseNothing;
  }
  if (index == g_walk.target) {
    const bool click = g_walk.click;
    g_walk = {};
    return click ? 4 : kMouseNothing;
  }
  if (++g_walk.tries > 2 * count) {
    g_walk = {};
    return kMouseNothing;
  }
  return index < g_walk.target ? 1 : 0;
}

int ListMouse(u32 scene, const MenuMouse& m, const Rect& first_row, int index, int count) {
  const int row = static_cast<int>(std::floor((m.y - first_row.y) / first_row.h));
  const bool over = m.x >= first_row.x && m.x < first_row.x + first_row.w && row >= 0 && row < count;
  if (over && (m.moved || m.click)) g_walk = {scene, row, m.click || (g_walk.click && g_walk.target == row), 0};
  if (m.wheel != 0 && g_walk.target < 0) return m.wheel > 0 ? 0 : 1;
  return WalkStep(scene, index, count);
}

int GameMenuMouse(PPCContext& ctx, u8* base, u32 scene, const MenuMouse& m) {
  PPCFunc* get_focus = rex::ppc::ResolveFunction(BE32(base, BE32(base, scene) + 124));
  const u32 focus = get_focus ? CallGuest(ctx, base, get_focus, {scene}) : 0;
  if (!focus) return kMouseNotOurs;
  const std::string id = Id(base, focus), scene_id = Id(base, scene);

  if (id == "C_PauseDropdown") {
    if (!g_pause_dropdown) return kMouseNothing;
    const int count = static_cast<int>(std::min<u32>(BE32(base, g_pause_dropdown + 2600), 17));
    const Rect dropdown = RectOf(base, focus);
    return ListMouse(scene, m, {dropdown.x, kPauseTop, dropdown.w, kPauseRowH},
                     static_cast<int>(BE32(base, kPauseIndex)), count);
  }
  if (BE32(base, focus) == kListClass && id == "L_Menu") {  // UIMenuList%Large
    const u32 list = BE32(base, focus + 44);
    const Rect r = RectOf(base, focus);
    return list ? ListMouse(scene, m, {r.x, r.y, r.w, 70.0f}, static_cast<int>(BE32(base, list + 296)),
                            static_cast<int>(BE32(base, list + 292)))
                : kMouseNothing;
  }
  if (BE32(base, focus) == kListClass && id == "L_ChallengeMenu") {
    // Four tiles of a longer list; +296 is the selected tile's place on screen (0-3). The game scrolls
    // before the edge is reached, so pointing would keep it moving: a click on another tile selects it
    // (one press per tile), a click on the selected one opens it.
    static int steps = 0;
    const u32 list = BE32(base, focus + 44);
    if (!list) return kMouseNothing;
    if (m.click) {
      const int row = static_cast<int>(std::floor((m.y - 136.0f) / 105.5f));
      if (m.x < 95 || m.x > 319 || row < 0 || row > 3) return kMouseNothing;
      steps = row - static_cast<int>(BE32(base, list + 296));
      if (steps == 0) return 4;
    } else if (steps == 0) {
      return m.wheel > 0 ? 0 : m.wheel < 0 ? 1 : kMouseNothing;
    }
    if (steps > 0) return --steps, 1;
    return ++steps, 0;
  }
  if (scene_id == "animScene1") {  // the title ribbon: the selected tile is in the middle
    if (!m.click || m.y < 215 || m.y > 530) return m.wheel > 0 ? 2 : m.wheel < 0 ? 3 : kMouseNothing;
    return m.x < 430 ? 2 : m.x > 850 ? 3 : 4;
  }
  // Everything else: the elements linked by the pad's up / down / left / right, from the focused one.
  std::vector<u32> elements{focus};
  for (size_t i = 0; i < elements.size() && elements.size() < 48; ++i) {
    for (u32 link : {20u, 24u, 28u, 32u}) {
      const u32 next = BE32(base, elements[i] + link);
      if (InHeap(next) && std::find(elements.begin(), elements.end(), next) == elements.end()) elements.push_back(next);
    }
  }
  // A screen with nothing to choose ("A continue"): a click anywhere goes on. These read the pad itself.
  if (elements.size() == 1 && BE32(base, focus) != kListClass && id.rfind("B_", 0) != 0) {
    if (!m.click) return kMouseNothing;
    if (scene_id == "S_WaveFailure" && m.y > 625 && m.y < 680) {  // its prompts: replay, tips, continue
      if (m.x > 95 && m.x < 325) return kPadX;
      if (m.x > 555 && m.x < 730) return kPadY;
    }
    return kPadA;
  }
  for (u32 element : elements) {
    const bool usable = base[BE32(base, element + 36) + 133] != 0;
    Rect r = RectOf(base, element);
    const bool chooser = BE32(base, element) == kListClass && r.h < 80;
    const float value_x = r.x, value_w = r.w;
    if (chooser) {  // an options row: its label is to the left
      float left = std::min(r.x, 220.0f), right = r.x + r.w;
      if (scene_id == "S_ControllerSelect") {  // the player edit rows; player 2's are on the right half
        left = r.x < 640 ? 95.0f : r.x;
        right = r.x < 640 ? 430.0f : right;
      }
      r.x = left;
      r.w = right - left;
    }
    if (!usable || !r.Has(m.x, m.y)) continue;
    if ((m.moved || m.click) && element != focus) {
      CallGuest(ctx, base, sub_82529EC0, {element, 0xFFFFFFFFu});
      CallGuest(ctx, base, sub_82536E40, {8});  // the "moved" sound
    }
    if (!m.click) break;
    if (!chooser) return 4;
    if (m.x >= value_x + value_w) return 3;
    return m.x >= value_x && m.x < value_x + value_w / 2 ? 2 : 3;
  }
  if (m.wheel != 0) return m.wheel > 0 ? 0 : 1;
  return kMouseNothing;
}

}  // namespace

// The pause menu's list works through its own events here (r3 = the list object).
REX_EXTERN(__imp__sub_8217C7E0);
REX_HOOK_RAW(sub_8217C7E0) {
  g_pause_dropdown = ctx.r3.u32;
  __imp__sub_8217C7E0(ctx, base);
}

// The instant replay: no menu on screen, it reads the pad. Match stages are entered and left through these two
// functions (r4 = stage, 15 = MATCH_STAGE_INSTANT_REPLAY).
namespace {
constexpr u32 kStageInstantReplay = 15;
std::atomic<bool> g_in_replay{false};

// The pad button (test_driver.cpp bits: 0x10000 LT, 0x20000 RT) of the prompt at this place; elsewhere X, which
// hides or shows the prompts.
u32 ReplayPrompt(float x, float y) {
  const int row = y >= 544 && y < 586 ? 0 : y >= 586 && y < 629 ? 1 : y >= 629 && y < 673 ? 2 : -1;
  if (row >= 0 && x >= 100 && x < 430) {
    if (row == 0) return x < 260 ? 0x100u : 0x200u;  // change camera: LB / RB
    return row == 1 ? 0x4000u : 0x1000u;             // hide controls X, exit replay A
  }
  if (row >= 0 && x >= 1030 && x < 1190) return row == 0 ? 0x10000u : row == 1 ? 0x20000u : 0x8000u;
  return 0x4000u;
}

void ReplayMouse(const Pointer& now, u32 pressed) {
  static bool winding = false;  // rewind / forward last as long as the button is held
  if (pressed & SDL_BUTTON_RMASK) {
    g_pad_button = 0x1000u;  // leave the replay
  } else if (pressed & SDL_BUTTON_LMASK) {
    g_pad_button = ReplayPrompt(now.x, now.y);
  } else if (!winding || !(now.buttons & SDL_BUTTON_LMASK)) {
    winding = false;
    return;
  }
  winding = (g_pad_button & 0x30000u) != 0;
  g_pad_until = SDL_GetTicks() + 120;
}
}  // namespace

REX_EXTERN(__imp__sub_821EA7A8);
REX_HOOK_RAW(sub_821EA7A8) {
  if (ctx.r4.u32 == kStageInstantReplay) g_in_replay = true;
  __imp__sub_821EA7A8(ctx, base);
}
REX_EXTERN(__imp__sub_821ECB98);
REX_HOOK_RAW(sub_821ECB98) {
  if (ctx.r4.u32 == kStageInstantReplay) g_in_replay = false;
  __imp__sub_821ECB98(ctx, base);
}

// Pad buttons to add for player 1 (called by the pad hook in test_driver.cpp).
u32 MenuMousePadButtons() { return SDL_GetTicks() < g_pad_until.load(std::memory_order_relaxed) ? g_pad_button.load() : 0u; }

// True while a mouse button that was pressed in a menu is down (and just after): the pad buttons bound to
// the mouse must not reach the menu as well. Some screens read the pad itself ("WAVE FAILED": X = replay).
bool MenuMouseHidesPad(const u8* base, bool test, u32 test_buttons) {
  static std::atomic<u64> until{0};
  static std::atomic<bool> held{false};
  const bool down = (test ? test_buttons : static_cast<u32>(SDL_GetMouseState(nullptr, nullptr))) != 0;
  const u64 now = SDL_GetTicks();
  if (!down) {
    held = false;
  } else if (held || g_in_replay || BE32(base, kMenuOnScreen)) {
    held = true;
    until = now + 100;
  }
  return now < until;
}

void MenuMouseFrame(PPCContext& ctx, u8* base) {
  static const bool watching = SDL_AddEventWatch(WatchWheel, nullptr);
  (void)watching;
  static Pointer last;
  static int sent = -1;   // an input pressed last frame: release it
  static int settle = 0;  // frames after a click during which bound buttons are dropped
  static MenuMouse mouse;  // clicks wait here for the frame after a release
  static bool back = false;
  const bool released = sent >= 0;
  if (released) {
    Send(base, sent, kReleased);
    sent = -1;
  }
  const u32 scene = BE32(base, kMenuOnScreen);
  const Pointer now = ReadPointer();
  const u32 pressed = now.buttons & ~last.buttons;
  const bool moved = now.inside && (!last.inside || std::fabs(now.x - last.x) + std::fabs(now.y - last.y) > 0.5f);
  last = now;
  if (!scene && g_in_replay && now.inside && !MenuMouseBlocked()) ReplayMouse(now, pressed);
  if (!scene || !now.inside || MenuMouseBlocked() ||
      BE32(base, scene + 68) != 0) {  // +68: between two menus, the game sends no input either
    mouse = {};
    back = false;
    return;
  }
  mouse.x = now.x;
  mouse.y = now.y;
  mouse.moved |= moved;
  mouse.click |= (pressed & SDL_BUTTON_LMASK) != 0;
  mouse.wheel += now.wheel;
  back |= (pressed & SDL_BUTTON_RMASK) != 0;
  if (now.buttons) settle = 3;
  if (MenuMousePadButtons()) return;
  if (released) {
    if (settle > 0) DropButtonEvents(base, 1);
    return;
  }
  int input = PcSettingsMouse(ctx, base, scene, mouse);
  if (input == kMouseNotOurs) input = GameMenuMouse(ctx, base, scene, mouse);
  if (input >= kPadA) {
    g_pad_button = input == kPadA ? 0x1000u : input == kPadX ? 0x4000u : 0x8000u;
    g_pad_until = SDL_GetTicks() + 120;
    settle = 0;
    mouse = {};
    return;
  }
  if (settle > 0 && input != kMouseNotOurs) {
    --settle;
    DropButtonEvents(base, 0);
  }
  if (input >= 0) {
    sent = input;
  } else if (back && input == kMouseNothing) {
    sent = 5;  // B
  }
  if (sent >= 0) Send(base, sent, kPressed);
  mouse = {};
  back = false;
}
