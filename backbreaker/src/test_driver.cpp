// backbreaker - developer test driver (inert unless its environment variables are set).
//
// BB_PADSCRIPT="wait 25; a; wait 2; down; a; shot title; quit"
//   Plays a scripted controller on player 1 so menus can be tested without touching the real pads.
//   Steps (separated by ';'): wait <seconds> | <button> [hold seconds] | shot <name> | quit |
//   waitscene <scene> [timeout] | until <scene> <button> [timeout] (press every 2 s until pushed)
//   Buttons: a b x y up down left right start back lb rb lt rt l3 r3.
//   shot <name> saves the game's front buffer (what the game swaps to the screen, before the
//   presenter stretches it) to $BB_SHOTDIR/<name>.fb; tools/dev/fb2png.py converts it. Read from
//   guest memory, so it never captures another window.
// BB_UITRACE=1
//   Logs scene name lookups and scene pushes/pops of the game's menu system.
//
// The pad hook wraps sub_8289ACD8 (the game's XInputGetState: r3 user, r4 flags, r5 X_INPUT_STATE*),
// called from sub_825504D8 for every pad poll.

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <utility>
#include <thread>
#include <vector>

#include <rex/app/title_app.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <cstdio>
#include <mutex>
#include <condition_variable>

#include "generated/default/backbreaker_funcs.h"
#include "portable.h"

u32 MenuMousePadButtons();  // menu_mouse.cpp: a click on a "continue" screen
bool MenuMouseHidesPad(const u8* base, bool test, u32 test_buttons);  // menu_mouse.cpp

REX_EXTERN(__imp__sub_8289ACD8);
REX_EXTERN(__imp__sub_82186E60);
REX_EXTERN(__imp__sub_82186EC8);

namespace {

std::atomic<u32> g_script_buttons{0};

// Front buffer grab: the script thread sets g_shot_path and waits; the swap hook records the fetch
// constant of the frame being swapped, and one swap later (when the GPU has written it) dumps it.
std::mutex g_shot_mutex;
std::condition_variable g_shot_done;
std::string g_shot_path;
int g_shot_stage = 0;  // 0 idle, 1 requested, 2 recorded, 3 done
u32 g_shot_fetch[6];
std::atomic<u8*> g_guest_base{nullptr};  // guest memory base, taken from the pad hook

// Menu trace: the name of the last scene pushed or popped to (waitscene step, BB_UITRACE log).
std::mutex g_scene_mutex;
std::string g_scene_target;
int g_scene_serial = 0;

u32 BE32(const u8* base, u32 addr) {
  u32 v;
  std::memcpy(&v, base + addr, 4);
  return __builtin_bswap32(v);
}

// Name of a scene object: object +4 = descriptor, descriptor +80 = the scene's Id string.
std::string SceneName(const u8* base, u32 obj) {
  auto ok = [](u32 a) { return a >= 0x40000000u && a < 0xA0000000u; };
  if (!ok(obj)) return "?";
  const u32 desc = BE32(base, obj + 4);
  if (!ok(desc)) return "?";
  const u32 name = BE32(base, desc + 80);
  if (!ok(name) && !(name >= 0x82000000u && name < 0x83000000u)) return "?";
  std::string out;
  for (u32 i = 0; i < 64 && base[name + i]; ++i) out += static_cast<char>(base[name + i]);
  return out;
}

void TakeShot(const std::string& path) {
  std::unique_lock lock(g_shot_mutex);
  g_shot_path = path;
  g_shot_stage = 1;
  g_shot_done.wait_for(lock, std::chrono::seconds(5), [] { return g_shot_stage == 3; });
  g_shot_stage = 0;
}
std::atomic<bool> g_script_active{false};

u16 ButtonMask(const std::string& name) {
  static const struct {
    const char* name;
    u16 mask;
  } kButtons[] = {{"up", 0x0001},    {"down", 0x0002}, {"left", 0x0004}, {"right", 0x0008}, {"start", 0x0010},
                  {"back", 0x0020},  {"l3", 0x0040},   {"r3", 0x0080},   {"lb", 0x0100},    {"rb", 0x0200},
                  {"a", 0x1000},     {"b", 0x2000},    {"x", 0x4000},    {"y", 0x8000}};
  for (const auto& b : kButtons) {
    if (name == b.name) return b.mask;
  }
  return 0;
}

std::string Trim(std::string s) {
  const auto a = s.find_first_not_of(" \t\n");
  const auto b = s.find_last_not_of(" \t\n");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// "key <name>": one key press for the PC SETTINGS key capture (pc_settings.cpp asks with TakeTestKey).
std::mutex g_test_key_mutex;
std::string g_test_key;

// The scripted mouse ("mouse", "click", "rclick", "wheel" steps), read by menu_mouse.cpp.
struct {
  float x = 0, y = 0;
  bool inside = false;
  std::atomic<u32> buttons{0};
  std::atomic<float> wheel{0};
} g_test_mouse;

void RunScript(std::string script) {
  using namespace std::chrono;
  std::stringstream all(script);
  std::string step;
  const char* shot_dir = std::getenv("BB_SHOTDIR");
  while (std::getline(all, step, ';')) {
    std::stringstream words(Trim(step));
    std::string cmd;
    words >> cmd;
    if (cmd.empty()) continue;
    REXLOG_INFO("padscript: {}", Trim(step));
    if (cmd == "wait") {
      double s = 1;
      words >> s;
      std::this_thread::sleep_for(duration<double>(s));
    } else if (cmd == "shot") {
      std::string name;
      words >> name;
      TakeShot(std::string(shot_dir ? shot_dir : "/tmp") + "/" + name + ".fb");
    } else if (cmd == "until") {  // until <scene> <button> [timeout]: press every 2 s until pushed
      std::string name, button;
      double limit = 90;
      words >> name >> button >> limit;
      const auto until = steady_clock::now() + duration<double>(limit);
      for (;;) {
        {
          std::lock_guard lock(g_scene_mutex);
          if (g_scene_target == name) break;
        }
        if (steady_clock::now() > until) {
          REXLOG_WARN("padscript: until {} timed out", name);
          break;
        }
        g_script_buttons = ButtonMask(button);
        std::this_thread::sleep_for(milliseconds(120));
        g_script_buttons = 0;
        std::this_thread::sleep_for(milliseconds(1900));
      }
      std::this_thread::sleep_for(milliseconds(2500));
    } else if (cmd == "waitscene") {
      std::string name;
      double limit = 60;
      words >> name >> limit;
      const auto until = steady_clock::now() + duration<double>(limit);
      for (;;) {
        {
          std::lock_guard lock(g_scene_mutex);
          if (g_scene_target == name) break;
        }
        if (steady_clock::now() > until) {
          REXLOG_WARN("padscript: waitscene {} timed out", name);
          break;
        }
        std::this_thread::sleep_for(milliseconds(100));
      }
      std::this_thread::sleep_for(milliseconds(1500));  // let the transition finish
    } else if (cmd == "key") {
      std::string name;
      words >> name;
      std::lock_guard lock(g_test_key_mutex);
      g_test_key = name;
    } else if (cmd == "quit") {
      rex::app::RequestShutdown(0);
      return;
    } else if (cmd == "lt" || cmd == "rt") {
      double hold = 0.12;
      words >> hold;
      g_script_buttons = cmd == "lt" ? 0x10000u : 0x20000u;
      std::this_thread::sleep_for(duration<double>(hold));
      g_script_buttons = 0;
      std::this_thread::sleep_for(milliseconds(250));
    } else if (cmd == "mouse") {  // mouse <x> <y>: pointer at this fraction (0-1) of the window
      std::lock_guard lock(g_test_key_mutex);
      words >> g_test_mouse.x >> g_test_mouse.y;
      g_test_mouse.inside = true;
    } else if (cmd == "click" || cmd == "rclick") {
      // The Backbreaker key layout binds the left button to X and the right one to B: press those too.
      g_test_mouse.buttons = cmd == "click" ? 1u : 4u;  // SDL_BUTTON_LMASK / RMASK
      g_script_buttons = cmd == "click" ? 0x4000u : 0x2000u;
      std::this_thread::sleep_for(milliseconds(120));
      g_test_mouse.buttons = 0;
      g_script_buttons = 0;
      std::this_thread::sleep_for(milliseconds(250));
    } else if (cmd == "wheel") {  // wheel <n>: up is positive
      float n = 0;
      words >> n;
      g_test_mouse.wheel = g_test_mouse.wheel + n;
      std::this_thread::sleep_for(milliseconds(250));
    } else if (cmd == "arrow") {  // arrow up|down|left|right: d-pad and left stick at once, as one key bound to both
      std::string dir;
      double hold = 0.12;
      words >> dir >> hold;
      const u32 bit = ButtonMask(dir) & 0xF;
      g_script_buttons = bit | (bit << 20);
      std::this_thread::sleep_for(duration<double>(hold));
      g_script_buttons = 0;
      std::this_thread::sleep_for(milliseconds(250));
    } else if (u16 mask = ButtonMask(cmd)) {
      double hold = 0.12;
      words >> hold;
      g_script_buttons = mask;
      std::this_thread::sleep_for(duration<double>(hold));
      g_script_buttons = 0;
      std::this_thread::sleep_for(milliseconds(250));
    } else {
      REXLOG_WARN("padscript: unknown step '{}'", cmd);
    }
  }
}

struct ScriptStarter {
  ScriptStarter() {
    if (const char* script = std::getenv("BB_PADSCRIPT")) {
      g_script_active = true;
      std::thread(RunScript, std::string(script)).detach();
    }
  }
};

}  // namespace

void StartTestDriver() { static ScriptStarter starter; }

REX_HOOK_RAW(sub_8289ACD8) {
  const u32 user = ctx.r3.u32;
  const u32 state = ctx.r5.u32;
  __imp__sub_8289ACD8(ctx, base);
  g_guest_base.store(base, std::memory_order_relaxed);
  if (user != 0 || state == 0) return;
  const u32 mouse = MenuMousePadButtons();
  const bool script = g_script_active.load(std::memory_order_relaxed);
  const bool hide = MenuMouseHidesPad(base, script, g_test_mouse.buttons);
  if (!script && !mouse && !hide) return;
  const u32 buttons = hide ? mouse : g_script_buttons.load() | mouse;
  if (ctx.r3.u32 != 0) {  // no real pad on player 1: report a connected idle pad
    std::memset(base + state, 0, 16);
    ctx.r3.u64 = 0;
  }
  static u32 packet = 0x10000;
  u8* s = base + state;
  const u32 be_packet = __builtin_bswap32(++packet);
  std::memcpy(s, &be_packet, 4);
  u16 w;
  std::memcpy(&w, s + 4, 2);
  if (hide) {  // keep only the d-pad and the sticks
    w = static_cast<u16>(w & __builtin_bswap16(0x000F));
    s[6] = s[7] = 0;
  }
  w = __builtin_bswap16(static_cast<u16>(__builtin_bswap16(w) | (buttons & 0xFFFF)));
  std::memcpy(s + 4, &w, 2);
  if (buttons & 0x10000) s[6] = 255;
  if (buttons & 0x20000) s[7] = 255;
  // left stick (big-endian s16): +8 x, +10 y
  auto stick = [&](int at, i16 v) { s[at] = static_cast<u8>(static_cast<u16>(v) >> 8), s[at + 1] = static_cast<u8>(v); };
  if (buttons & 0x100000) stick(10, 32767);
  if (buttons & 0x200000) stick(10, -32768);
  if (buttons & 0x400000) stick(8, -32768);
  if (buttons & 0x800000) stick(8, 32767);
}

// Swap: sub_82354198 calls VdSwap at 0x82354458 with r4 = the front buffer's texture fetch constant
// (6 big-endian dwords on the guest stack).
REX_MIDASM_HOOK(TestShotSwap, (u8* fetch)) {
  if (!g_script_active.load(std::memory_order_relaxed) || !fetch) return;
  std::lock_guard lock(g_shot_mutex);
  if (g_shot_stage == 1) {
    for (int i = 0; i < 6; ++i) {
      u32 v;
      std::memcpy(&v, fetch + 4 * i, 4);
      g_shot_fetch[i] = __builtin_bswap32(v);
    }
    g_shot_stage = 2;
  } else if (g_shot_stage == 2) {
    const u32 pitch = ((g_shot_fetch[0] >> 22) & 0x1FF) * 32;
    const u32 address = g_shot_fetch[1] & 0xFFFFF000u;
    const u32 height = ((g_shot_fetch[2] >> 13) & 0x1FFF) + 1;
    const u32 bytes = ((pitch + 31) & ~31u) * ((height + 31) & ~31u) * 4;
    if (FILE* f = std::fopen(g_shot_path.c_str(), "wb")) {
      std::fwrite(g_shot_fetch, 4, 6, f);
      if (u8* guest = g_guest_base.load()) std::fwrite(guest + address, 1, bytes, f);
      std::fclose(f);
    }
    g_shot_stage = 3;
    g_shot_done.notify_all();
  }
}
REX_MIDASM_AT(TestShotSwap, 0x82354458, before, r4);

// Scene push (r3 = current scene, r4 = target scene, r5 = -1) and pop (r3 = current scene).
REX_HOOK_RAW(sub_82186E60) {
  static const bool trace = std::getenv("BB_UITRACE") != nullptr;
  const std::string from = SceneName(base, ctx.r3.u32), to = SceneName(base, ctx.r4.u32);
  if (trace) REXLOG_INFO("uitrace: push {} -> {} (lr {:08X})", from, to, static_cast<u32>(ctx.lr));
  {
    std::lock_guard lock(g_scene_mutex);
    g_scene_target = to;
    ++g_scene_serial;
  }
  __imp__sub_82186E60(ctx, base);
}

REX_HOOK_RAW(sub_82186EC8) {
  static const bool trace = std::getenv("BB_UITRACE") != nullptr;
  const std::string from = SceneName(base, ctx.r3.u32);
  if (trace) REXLOG_INFO("uitrace: pop {} (lr {:08X})", from, static_cast<u32>(ctx.lr));
  {
    std::lock_guard lock(g_scene_mutex);
    g_scene_target = "pop:" + from;
    ++g_scene_serial;
  }
  __imp__sub_82186EC8(ctx, base);
}

// The key a test script "pressed" for the key capture, once ("" = none).
std::string TakeTestKey() {
  std::lock_guard lock(g_test_key_mutex);
  return std::exchange(g_test_key, std::string());
}

// True while a test script runs: the real mouse is then ignored and these are used (x, y = fraction of the
// window, inside false until the script moved the mouse).
bool TestMouse(float& x, float& y, bool& inside, u32& buttons, float& wheel) {
  if (!g_script_active.load(std::memory_order_relaxed)) return false;
  std::lock_guard lock(g_test_key_mutex);
  x = g_test_mouse.x;
  y = g_test_mouse.y;
  inside = g_test_mouse.inside;
  buttons = g_test_mouse.buttons;
  wheel = g_test_mouse.wheel.exchange(0);
  return true;
}
