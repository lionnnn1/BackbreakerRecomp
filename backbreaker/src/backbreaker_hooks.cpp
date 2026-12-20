// backbreaker - ReXGlue Recompiled Project
//
// Game patches (hooks on recompiled guest functions). Found by reverse engineering the loaded image:
//
//   sub_82554C20  device setup: fills D3DPRESENT_PARAMETERS with a 1280x720 back buffer, stores the
//                 screen size in a global at 0x82980BD0 and calls sub_8234F528 with the parameters in
//                 r7 (return address 0x82554DFC). sub_8234F528 is also called from elsewhere with other
//                 arguments (r7 = 0), so only that call is touched.
//   sub_82154FA0  perspective matrix: (r3 = out 4x4, f1 = horizontal FOV in radians, f2 = aspect,
//                 f3 = near, f4 = far). m00 = cot(f1 * 0.5), m11 = m00 * aspect: the FOV is horizontal.
//   0x822CC5B4    sub_822CC3D0 picks a 1920x1080 render-target set when the back buffer is wider than
//                 1280 (unused in retail); keep the standard 1152x640 set.
//
// Ultrawide: the back buffer gets the chosen aspect ratio (BackBufferSize), the screen-size global is
// left at 1280x720 (the menus' selection boxes depend on it), main.cpp sets the video mode and
// gpu.xenos.present_aspect to the same size, and the main camera keeps its vertical view and widens horizontally (Hor+). FOV scales both.

#include <algorithm>
#include <atomic>
#include <vector>
#include "portable.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <cstdlib>
#include <cstring>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "backbreaker_settings.h"
#include "patch_pack.h"
#include "prompt_devices.h"
#include "generated/default/backbreaker_funcs.h"

REX_EXTERN(__imp__sub_8234F528);
REX_EXTERN(__imp__sub_82154FA0);

BackbreakerSettings& GetBackbreakerSettings() {
  static BackbreakerSettings settings;
  return settings;
}

double ParseAspectRatio(const std::string& text) {
  if (text == "21:9") return 43.0 / 18.0;
  double w = 0, h = 0;
  if (std::sscanf(text.c_str(), "%lf:%lf", &w, &h) == 2 && w > 0 && h > 0) {
    const double ratio = w / h;
    if (ratio >= 1.0 && ratio <= 4.0) return ratio;
  }
  return 16.0 / 9.0;
}

void BackBufferSize(double aspect, unsigned& width, unsigned& height) {
  if (std::fabs(aspect - 16.0 / 9.0) <= 0.01) {
    width = 1280;
    height = 720;
    return;
  }
  const char* max_env = std::getenv("BB_MAXPIXELS");  // developer override
  const unsigned max_pixels = max_env ? static_cast<unsigned>(std::atof(max_env)) : 1600 * 720;
  height = 720;
  for (;;) {
    width = (static_cast<unsigned>(std::lround(height * aspect)) + 7) & ~7u;
    if (width * height <= max_pixels || height <= 480) break;
    height -= 8;
  }
}

namespace {

u32 LoadBE32(const u8* base, u32 addr) {
  u32 v;
  std::memcpy(&v, base + addr, 4);
  return __builtin_bswap32(v);
}
void StoreBE32(u8* base, u32 addr, u32 v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + addr, &v, 4);
}
float LoadBEF(const u8* base, u32 addr) {
  const u32 v = LoadBE32(base, addr);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void StoreBEF(u8* base, u32 addr, float f) {
  u32 v;
  std::memcpy(&v, &f, 4);
  StoreBE32(base, addr, v);
}

constexpr double kWide = 16.0 / 9.0;
constexpr u32 kDeviceSetupReturn = 0x82554DFC;

// Aspect ratio of the back buffer the game actually got (set at device creation).
std::atomic<float> g_render_aspect{static_cast<float>(kWide)};
// Guest address of the game's Direct3D device (written by sub_8234F528 through r8).
std::atomic<u32> g_device{0};
std::atomic<u32> g_render_thread{0};  // r13 of the thread that created the device

bool Widened() { return std::fabs(g_render_aspect.load() - kWide) > 0.01; }

}  // namespace

REX_HOOK_RAW(sub_8234F528) {
  const double aspect = ParseAspectRatio(GetBackbreakerSettings().aspect_ratio.Get());
  if (std::fabs(aspect - kWide) > 0.01 && static_cast<u32>(ctx.lr) == kDeviceSetupReturn && ctx.r7.u32 != 0) {
    const u32 params = ctx.r7.u32;
    const u32 old_width = LoadBE32(base, params);
    const u32 old_height = LoadBE32(base, params + 4);
    unsigned width = 0, height = 0;
    BackBufferSize(aspect, width, height);
    REXLOG_INFO("backbreaker: back buffer {}x{} -> {}x{} (aspect {:.4f})", old_width, old_height, width, height,
                aspect);
    StoreBE32(base, params + 0, width);
    StoreBE32(base, params + 4, height);
    g_render_aspect = static_cast<float>(width) / static_cast<float>(height);
  }
  const bool device_setup = static_cast<u32>(ctx.lr) == kDeviceSetupReturn && ctx.r8.u32 != 0;
  const u32 device_out = ctx.r8.u32;
  __imp__sub_8234F528(ctx, base);
  if (device_setup) {
    g_device = LoadBE32(base, device_out);
    g_render_thread = ctx.r13.u32;
    REXLOG_INFO("backbreaker: device at {:08X}", g_device.load());
  }
}

// Perspective matrix: keep the vertical view, widen horizontally to the render aspect, apply FOV.
REX_HOOK_RAW(sub_82154FA0) {
  const u32 out = ctx.r3.u32;
  const double game_aspect = ctx.f2.f64;
  const u32 caller = static_cast<u32>(ctx.lr);
  const double fov_radians = ctx.f1.f64;
  __imp__sub_82154FA0(ctx, base);
  // Developer: BB_CAMDUMP=path records the camera table (0x82BBD3A0, 4 x 256 bytes) once per gameplay
  // projection, as [u64 steady ns][1024 bytes guest memory] records, to find the camera bob fields.
  static FILE* cam_dump = [] {
    const char* path = std::getenv("BB_CAMDUMP");
    return path ? std::fopen(path, "wb") : nullptr;
  }();
  if (cam_dump && caller == 0x822CAF00) {
    const unsigned long long now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::steady_clock::now().time_since_epoch()).count();
    std::fwrite(&now, sizeof(now), 1, cam_dump);
    std::fwrite(base + 0x82BBD3A0u, 1, 1024, cam_dump);
    std::fflush(cam_dump);
  }
  static const bool log_projections = std::getenv("BB_PROJLOG") != nullptr;  // developer switch
  if (log_projections) {
    // Log each distinct (caller, angle, aspect) once, to tell the cameras apart.
    static std::mutex mutex;
    static std::set<std::tuple<u32, int, int>> seen;
    const auto key = std::make_tuple(caller, static_cast<int>(fov_radians * 57.29578 * 10),
                                     static_cast<int>(game_aspect * 1000));
    std::lock_guard lock(mutex);
    if (seen.size() < 200 && seen.insert(key).second) {
      REXLOG_INFO("backbreaker: projection caller {:08X} fov {:.1f} deg aspect {:.3f}", caller,
                  fov_radians * 57.29578, game_aspect);
    }
  }
  if (std::fabs(game_aspect - kWide) >= 0.01) {
    return;  // not the main 16:9 camera (4:3 paths, special views)
  }
  // FOV only for the gameplay/replay camera (its angle animates, 50-100 deg). The main menu's 3D
  // tile ribbon (caller 0x821555F0, 54 deg) and other fixed views keep their framing; they are only
  // widened for ultrawide.
  constexpr u32 kGameplayCamera = 0x822CAF00;
  const float fov = caller == kGameplayCamera ? static_cast<float>(GetBackbreakerSettings().fov.Get()) : 1.0f;
  if (fov == 1.0f && !Widened()) {
    return;
  }
  const float m11 = LoadBEF(base, out + 20) / (fov > 0.1f ? fov : 1.0f);
  StoreBEF(base, out + 20, m11);
  StoreBEF(base, out + 0, m11 / g_render_aspect.load());
}

// The main menu's ACHIEVEMENTS entry: sub_8289B540 = XShowAchievementsUI(player). 0 = the screen is shown.
void ShowAchievements();  // main.cpp
REX_HOOK_RAW(sub_8289B540) {
  (void)base;
  REXLOG_INFO("backbreaker: achievements screen asked for by player {}", ctx.r3.u32 + 1);
  ShowAchievements();
  ctx.r3.u64 = 0;
}

REX_MIDASM_HOOK(KeepStandardTargets, (PPCRegister& width)) {
  if (width.u32 > 1280 && Widened()) {
    width.u64 = 1280;
  }
}
REX_MIDASM_AT(KeepStandardTargets, 0x822CC5B4, before, r11);


// Full-screen videos. sub_827A31C8 (movie player setup, once per video) stores the target size
// (+132/+136, taken from the device's back buffer: our widened 1648x688) and an aspect correction
// (+140) = video-mode aspect / target aspect; sub_827A3610 then fits the video into the target
// with side or top bars. But the game swaps every frame through a 1280x720 front buffer that the
// presenter stretches to the widened shape, and the videos are drawn straight into it. So give the
// player the real 1280x720 target and a correction of (widened aspect / 16:9): the video ends up
// centred with side bars and keeps its 16:9 shape on screen.
REX_MIDASM_HOOK(MovieTarget, (u8* player, PPCRegister& factor)) {
  static const bool off = std::getenv("BB_NOMOVIEFIX") != nullptr;  // developer switch
  REXLOG_INFO("backbreaker: full-screen quad setup (movie fix {})", off || !Widened() ? "off" : "on");
  if (!Widened() || !player || off) {
    return;
  }
  StoreBEF(player, 132, 1280.0f);
  StoreBEF(player, 136, 720.0f);
  factor.f64 = g_render_aspect.load() / kWide;
}
REX_MIDASM_AT(MovieTarget, 0x827A3280, before, r31, f12);

// 2D menus / HUD. sub_82555788 builds the matrix the 2D draw functions (sub_82551FC8, sub_82552438,
// sub_82555378) hand to their shader: diag(-1, W/H, 1, 1) at 0x82D01FB0, with W/H the 1280x720
// layout size. The layout is centred on 0, so scaling the x entry by 16:9 / widened aspect draws
// the 2D layer at its real shape in a centred 16:9 area instead of stretched across the screen.
REX_EXTERN(__imp__sub_82555788);
// Set while a 2D rectangle that spans the whole layout width is drawn (backgrounds, cinematic
// bars, the menu ribbon): those keep filling the screen.
thread_local bool g_ui_full_width = false;
thread_local char g_draw_kind = '?';
thread_local u32 g_draw_caller = 0;
constexpr u32 kUiMatrix = 0x82D01FB0;
// The matrix stays in memory after a 2D draw and other code (the crowd) reuses it: put the
// original x entry back once each 2D draw function returns.
void RestoreUiMatrix(u8* base) { StoreBEF(base, kUiMatrix, -1.0f); }
REX_HOOK_RAW(sub_82555788) {
  __imp__sub_82555788(ctx, base);
  // The same 2D path also paints into textures (crowd sprites, jersey numbers, button labels):
  // only squeeze when the current render target is the 1280x720 screen layer. Device+0x3220/+0x3224
  // hold the current render-target width/height as floats (found by diffing the device during a
  // 512x512 texture draw and a full-screen draw).
  static const bool off = std::getenv("BB_NOUICENTER") != nullptr;  // developer switch
  const u32 device = g_device.load();
  float rt_width = 0.0f, rt_height = 0.0f;
  if (device) {
    rt_width = LoadBEF(base, device + 0x3220);
    rt_height = LoadBEF(base, device + 0x3224);
  }
  const bool screen_target = rt_width >= 1279.0f && rt_width <= 1281.0f && rt_height >= 719.0f && rt_height <= 721.0f;
  if (std::getenv("BB_UILOG")) {
    static std::mutex mutex;
    static std::set<std::tuple<char, u32, int, int>> seen;
    std::lock_guard lock(mutex);
    if (seen.size() < 500 &&
        seen.insert({g_draw_kind, g_draw_caller, static_cast<int>(rt_width), static_cast<int>(rt_height)}).second) {
      REXLOG_INFO("backbreaker: 2D draw {} from {:08X} into {}x{} target{} (thread {})", g_draw_kind, g_draw_caller,
                  rt_width, rt_height, g_ui_full_width ? " full-width" : "", ctx.r13.u32);
    }
  }
  // Only the render thread draws the screen layer; other threads paint textures while the device's
  // render-target fields describe the render thread's target.
  const bool render_thread = ctx.r13.u32 == g_render_thread.load();
  if (Widened() && !off && screen_target && render_thread && !g_ui_full_width) {
    StoreBEF(base, kUiMatrix, static_cast<float>(-kWide / g_render_aspect.load()));
  }
}

// sub_823432E8(device r3, RECT* r4) = SetScissorRect (left, top, right, bottom ints in render-target
// pixels; stored packed y<<16|x at device+0x28C4/+0x28C8). The menus clip lists and text with it
// (a chooser shows only its current entry). When the 2D layer is centred, the clip rectangle must be
// squeezed the same way or neighbouring entries and clipped text spill out ("outside the box").
REX_EXTERN(__imp__sub_823432E8);
REX_HOOK_RAW(sub_823432E8) {
  static const bool off = std::getenv("BB_NOUICENTER") != nullptr;
  const u32 device = ctx.r3.u32;
  const u32 rect = ctx.r4.u32;
  const bool render_thread = ctx.r13.u32 == g_render_thread.load();
  bool changed = false;
  u32 left = 0, right = 0;
  if (Widened() && !off && rect && render_thread && device == g_device.load()) {
    const float rt_width = LoadBEF(base, device + 0x3220), rt_height = LoadBEF(base, device + 0x3224);
    left = LoadBE32(base, rect);
    right = LoadBE32(base, rect + 8);
    const int l = static_cast<int>(left), r = static_cast<int>(right);
    const bool screen_target = rt_width >= 1279.0f && rt_width <= 1281.0f && rt_height >= 719.0f && rt_height <= 721.0f;
    if (std::getenv("BB_UILOG")) {
      static std::mutex mutex;
      static std::set<std::tuple<int, int, int, int>> seen;
      std::lock_guard lock(mutex);
      const int t = static_cast<int>(LoadBE32(base, rect + 4)), b = static_cast<int>(LoadBE32(base, rect + 12));
      if (seen.size() < 300 && seen.insert({l, t, r, b}).second)
        REXLOG_INFO("backbreaker: scissor {},{} - {},{} in {}x{} from {:08X}", l, t, r, b, rt_width, rt_height,
                    static_cast<u32>(ctx.lr));
    }
    if (screen_target && !(l <= 0 && r >= 1280)) {
      const double k = kWide / g_render_aspect.load();
      StoreBE32(base, rect, static_cast<u32>(static_cast<int>(std::floor(640.0 + (l - 640) * k))));
      StoreBE32(base, rect + 8, static_cast<u32>(static_cast<int>(std::ceil(640.0 + (r - 640) * k))));
      changed = true;
    }
  }
  __imp__sub_823432E8(ctx, base);
  if (changed) {
    // The RECT belongs to the caller: put it back. The device also keeps a copy (+12852: left, top,
    // right, bottom) that the game reads back and sets again (sub_82146284 -> ...62AC): keep the
    // game's own numbers there too, or the second set squeezes twice. Only the packed hardware
    // fields (+0x28C4/+0x28C8) hold the centred rectangle.
    StoreBE32(base, rect, left);
    StoreBE32(base, rect + 8, right);
    StoreBE32(base, device + 12852, left);
    StoreBE32(base, device + 12860, right);
  }
}

REX_EXTERN(__imp__sub_82551FC8);
REX_EXTERN(__imp__sub_82552438);
REX_EXTERN(__imp__sub_82555378);
REX_HOOK_RAW(sub_82551FC8) {
  g_draw_kind = 'A';
  g_draw_caller = static_cast<u32>(ctx.lr);
  __imp__sub_82551FC8(ctx, base);
  RestoreUiMatrix(base);
}
REX_HOOK_RAW(sub_82552438) {
  g_draw_kind = 'B';
  g_draw_caller = static_cast<u32>(ctx.lr);
  __imp__sub_82552438(ctx, base);
  RestoreUiMatrix(base);
}
// sub_82555C70(r3 = texture, r4 = owner, r5 = path, ...) loads a TGA image; texture +4 / +8 = width /
// height, which menus use as the size to draw it at. Our button images have more pixels than the game's
// own: give the original size (the picture on the GPU keeps all its pixels).
namespace {
std::vector<std::string>& SharpImages() {
  static std::vector<std::string> names;
  return names;
}
int g_image_sharpness = 1;
std::string PlainPath(std::string path) {
  for (char& c : path) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return path;
}
}  // namespace
void SetSharpImages(std::vector<std::string> names, int sharpness) {
  g_image_sharpness = sharpness;
  for (std::string& name : names) name = PlainPath(std::move(name));
  SharpImages() = std::move(names);
}
REX_EXTERN(__imp__sub_82555C70);
REX_EXTERN(__imp__sub_825A1DB0);
// A picture the game draws at its pixel size is loaded at the sharpness scale: give the game its original size.
void ScaleSharpSize(u8* base, u32 texture, const std::string& path) {
  for (const std::string& name : SharpImages()) {
    if (!path.ends_with(name)) continue;
    for (const u32 at : {texture + 4, texture + 8}) {
      const u32 size = LoadBE32(base, at) / g_image_sharpness;
      StoreBE32(base, at, size);
    }
    break;
  }
}

// Automatic button prompts (set "auto"). Each button picture the game loads is remembered with its texture;
// when the device changes, every texture is loaded again with the picture of that device. The game's own
// loader is used the way the game uses it (path mode: r7 = r8 = r9 = 0).
struct PromptIcon {
  u32 owner;
  u32 type;
  std::string name;  // lowercase, as the game names it
};
std::mutex g_icons_mutex;
std::map<u32, PromptIcon> g_icons;  // texture -> picture
// The game's allocator (used for the names) may only be called once the game runs its menus: called during the
// start-up, it returns memory the game is still using. Set by the menu hook; until then no names are made.
bool g_names_ready = false;

// A copy of a string in guest memory, from the game's allocator. Keeps the registers r3 to r7. Returns 0 when
// the allocator has no memory yet (early in the start-up, before the game's heap is set up): callers then skip it.
u32 GuestString(PPCContext& ctx, u8* base, const std::string& text) {
  static std::mutex mutex;
  static std::map<std::string, u32> cache;
  std::lock_guard lock(mutex);
  if (const auto found = cache.find(text); found != cache.end()) return found->second;
  const u32 saved[5] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32};
  ctx.r3.u32 = static_cast<u32>(text.size() + 1);
  ctx.r4.u32 = 0x82D00000u + 12656;  // the arguments the game's loader gives this allocator
  ctx.r5.u32 = 0x82070000u - 18252;
  ctx.r6.u32 = 0x82070000u - 18232;
  ctx.r7.u32 = 570;
  __imp__sub_825A1DB0(ctx, base);
  const u32 at = ctx.r3.u32;
  if (at != 0) std::memcpy(base + at, text.c_str(), text.size() + 1);
  ctx.r3.u32 = saved[0];
  ctx.r4.u32 = saved[1];
  ctx.r5.u32 = saved[2];
  ctx.r6.u32 = saved[3];
  ctx.r7.u32 = saved[4];
  if (at != 0) cache.emplace(text, at);
  return at;
}

// Loads a picture into a texture, the way the game does (path mode). Keeps r3 to r9.
void LoadIcon(PPCContext& ctx, u8* base, u32 texture, const PromptIcon& icon, const std::string& name) {
  const u32 path = GuestString(ctx, base, name);
  if (path == 0) return;  // no memory for the name yet: the picture stays as it is
  const u32 saved[7] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32};
  ctx.r3.u32 = texture;
  ctx.r4.u32 = icon.owner;
  ctx.r5.u32 = path;
  ctx.r6.u32 = icon.type;
  ctx.r7.u32 = 0;
  ctx.r8.u32 = 0;
  ctx.r9.u32 = 0;
  __imp__sub_82555C70(ctx, base);
  ScaleSharpSize(base, texture, icon.name);  // this call skips the hook, which does it for the game's own loads
  ctx.r3.u32 = saved[0];
  ctx.r4.u32 = saved[1];
  ctx.r5.u32 = saved[2];
  ctx.r6.u32 = saved[3];
  ctx.r7.u32 = saved[4];
  ctx.r8.u32 = saved[5];
  ctx.r9.u32 = saved[6];
}

// Before the game's loader runs for a button picture: remember it, and load the picture for the device in use.
void PromptRedirect(PPCContext& ctx, u8* base, u32 texture, const std::string& lower_path) {
  if (!PromptHasVariants(lower_path)) return;
  {
    std::lock_guard lock(g_icons_mutex);
    g_icons.try_emplace(texture, PromptIcon{ctx.r4.u32, ctx.r6.u32, lower_path});
  }
  if (!g_names_ready) return;
  const std::string variant = PromptVariant(lower_path);
  if (variant.empty()) return;  // the game's own (Xbox) picture
  if (const u32 path = GuestString(ctx, base, variant)) ctx.r5.u32 = path;  // else the game loads its own picture
}

// Once per device change (per frame, on the menu hook): reload every remembered picture for the new device.
void RefreshPromptIcons(PPCContext& ctx, u8* base) {
  const bool first = !g_names_ready;  // the first menu frame: pictures loaded before it were not switched
  g_names_ready = true;
  if (!TakePromptDeviceChange() && !first) return;
  std::vector<std::pair<u32, PromptIcon>> icons;
  {
    std::lock_guard lock(g_icons_mutex);
    icons.assign(g_icons.begin(), g_icons.end());
  }
  for (const auto& [texture, icon] : icons) {
    const std::string variant = PromptVariant(icon.name);
    LoadIcon(ctx, base, texture, icon, variant.empty() ? icon.name : variant);
  }
  REXLOG_INFO("prompt icons: {} pictures for the {}", icons.size(), PromptDeviceName());
}

REX_HOOK_RAW(sub_82555C70) {
  const u32 texture = ctx.r3.u32;
  const std::string path = ctx.r5.u32 ? PlainPath(reinterpret_cast<const char*>(base + ctx.r5.u32)) : std::string();
  // Automatic button prompts (set "auto"): a keyboard picture when the keyboard was used last (prompt_devices.cpp).
  PromptRedirect(ctx, base, texture, path);
  __imp__sub_82555C70(ctx, base);
  // Developer (BB_PROMPTLOG=1): log the button / control images as they load, with the texture they fill.
  static const bool prompt_log = std::getenv("BB_PROMPTLOG") != nullptr;
  if (prompt_log && (path.find("button") != std::string::npos || path.find("control") != std::string::npos ||
                     path.find("thumbstick") != std::string::npos || path.find("dpad") != std::string::npos)) {
    REXLOG_INFO("prompt load: texture {:08X} path {}", texture, path);
  }
  ScaleSharpSize(base, texture, path);
}
// The player select / edit screen renders its 3D players into one wide picture (sub_821AE530, made
// for the 16:9 layout) and sub_82175DE0 draws that picture over the menu. It spans the layout like a
// background does, but it must be centred with the boxes around it, or the players get stretched.
thread_local bool g_player_picture = false;
REX_EXTERN(__imp__sub_82175DE0);
REX_HOOK_RAW(sub_82175DE0) {
  g_player_picture = true;
  __imp__sub_82175DE0(ctx, base);
  g_player_picture = false;
}
// sub_82555378(..., f1 = x0, f2 = y0, f3 = x1, f4 = y1) in 1280x720 layout units.
REX_HOOK_RAW(sub_82555378) {
  g_draw_kind = 'C';
  g_draw_caller = static_cast<u32>(ctx.lr);
  g_ui_full_width = !g_player_picture && ctx.f1.f64 <= 0.5 && ctx.f3.f64 >= 1279.0;
  if (std::getenv("BB_DEVDUMP") && g_device.load()) {
    // Developer: dump the device struct once for a texture-sized rect and once for a full-screen one.
    static std::atomic<int> dumped{0};
    const bool tex = ctx.f2.f64 == 0.0 && (ctx.f3.f64 == 512.0 || ctx.f3.f64 == 128.0 || ctx.f3.f64 == 64.0) &&
                     ctx.f3.f64 == ctx.f4.f64;
    const bool screen = ctx.f2.f64 == 0.0 && ctx.f3.f64 == 1280.0 && ctx.f4.f64 == 720.0;
    const int bit = tex ? 1 : screen ? 2 : 0;
    if (bit && !(dumped.fetch_or(bit) & bit)) {
      char path[128];
      std::snprintf(path, sizeof(path), "/tmp/claude-1000/s/880752521181/scratchpad/dev_%s_%d.bin",
                    tex ? "tex" : "screen", static_cast<int>(ctx.f3.f64));
      if (FILE* f = std::fopen(path, "wb")) {
        std::fwrite(base + g_device.load(), 1, 0x4000, f);
        std::fclose(f);
      }
      REXLOG_INFO("backbreaker: dumped device for {}", path);
    }
  }
  __imp__sub_82555378(ctx, base);
  g_ui_full_width = false;
  RestoreUiMatrix(base);
}

// ---------------------------------------------------------------------------------------------
// Camera smoothing (experiment, BB_CAMSMOOTH=1). The gameplay camera (table 0x82BBD3A0, camera 0:
// +0..+60 = 4x4 world matrix, rows right/up/forward/position, +64..+124 = a copy) is only updated
// at the 30 Hz game tick, so above 30 fps the view moves in uneven steps. While the scene is drawn
// (sub_822CADE8) show a blend of the last two tick cameras, one tick behind, then put the real
// values back so game logic never sees the blend.
REX_EXTERN(__imp__sub_822CADE8);
namespace {
constexpr u32 kCamera = 0x82BBD3A0;
struct CameraState {
  float truth[16]{};     // last real matrix seen
  float previous[16]{};  // the tick before it
  double truth_time = 0, previous_time = 0;
  bool valid = false;
};
double NowSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void ReadMatrix(u8* base, u32 addr, float* m) {
  for (int i = 0; i < 16; ++i) m[i] = LoadBEF(base, addr + i * 4);
}
void WriteMatrix(u8* base, u32 addr, const float* m) {
  for (int i = 0; i < 16; ++i) StoreBEF(base, addr + i * 4, m[i]);
}
void Normalize(float* v) {
  const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (len > 1e-6f) { v[0] /= len; v[1] /= len; v[2] /= len; }
}
void RemoveComponent(float* v, const float* axis) {
  const float d = v[0] * axis[0] + v[1] * axis[1] + v[2] * axis[2];
  for (int i = 0; i < 3; ++i) v[i] -= d * axis[i];
}
}  // namespace

// Developer: BB_OBJSCAN=path. Once gameplay has run 3 s (camera FOV 90-99), scan guest memory for 4x4
// matrices (w column 0,0,0,1, unit rotation rows) whose position is within 15 units of the camera, then
// record their positions every frame for 10 s: [u64 ns][3 floats camera][n x 3 floats], after a header
// [u32 n][n x u32 guest address]. Used to find the character transforms.
void ObjectScan(u8* base) {
  static FILE* out = [] {
    const char* path = std::getenv("BB_OBJSCAN");
    return path ? std::fopen(path, "wb") : nullptr;
  }();
  if (!out) return;
  static std::vector<u32> found;
  static double gameplay_since = 0, recording_since = 0;
  static bool done = false;
  if (done) return;
  const double now = NowSeconds();
  const float fov = LoadBEF(base, kCamera + 140);
  float cam[3] = {LoadBEF(base, kCamera + 48), LoadBEF(base, kCamera + 52), LoadBEF(base, kCamera + 56)};
  if (found.empty()) {
    if (!(fov > 90.0f && fov < 99.0f)) { gameplay_since = 0; return; }
    if (gameplay_since == 0) gameplay_since = now;
    if (now - gameplay_since < 3.0) return;
    std::vector<u8> chunk(1 << 16);
    const std::pair<u64, u64> ranges[] = {{0x40000000ull, 0x80000000ull}, {0xA0000000ull, 0xC0000000ull}};
    for (auto [lo, hi] : ranges) {
      for (u64 a = lo; a < hi && found.size() < 60000; a += chunk.size()) {
        if (!portable::SafeRead(chunk.data(), base + a, chunk.size())) continue;
        for (size_t o = 0; o + 64 <= chunk.size(); o += 16) {
          auto f = [&](int i) {
            u32 v; std::memcpy(&v, &chunk[o + i * 4], 4); v = __builtin_bswap32(v);
            float r; std::memcpy(&r, &v, 4); return r;
          };
          if (f(15) != 1.0f || f(3) != 0.0f || f(7) != 0.0f || f(11) != 0.0f) continue;
          bool unit = true;
          for (int r = 0; r < 3 && unit; ++r) {
            const float l = f(r * 4) * f(r * 4) + f(r * 4 + 1) * f(r * 4 + 1) + f(r * 4 + 2) * f(r * 4 + 2);
            unit = l > 0.8f && l < 1.2f;
          }
          if (!unit) continue;
          const float dx = f(12) - cam[0], dz = f(14) - cam[2], y = f(13);
          if (std::fabs(dx) < 60 && std::fabs(dz) < 60 && y > -1 && y < 6) found.push_back(static_cast<u32>(a + o));
        }
      }
    }
    // Pointer scan: bone blocks = runs of >= 20 matrices 64 bytes apart. Look for big-endian words
    // pointing at [block start - 0x100, block start] and dump 0x400 bytes around each holder.
    {
      std::vector<std::pair<u32, u32>> blocks;  // start, count
      for (size_t i = 0; i < found.size();) {
        size_t j = i;
        while (j + 1 < found.size() && found[j + 1] - found[j] == 64) ++j;
        if (j - i + 1 >= 20) blocks.push_back({found[i], static_cast<u32>(j - i + 1)});
        i = j + 1;
      }
      std::string ptr_path = std::string(std::getenv("BB_OBJSCAN")) + ".ptr";
      FILE* pf = std::fopen(ptr_path.c_str(), "wb");
      u32 hits = 0;
      const std::pair<u64, u64> pranges[] = {{0x40000000ull, 0x80000000ull}, {0x82000000ull, 0x84000000ull},
                                             {0xA0000000ull, 0xC0000000ull}};
      for (auto [lo, hi] : pranges) {
        for (u64 a = lo; a < hi && hits < 2000; a += chunk.size()) {
          if (!portable::SafeRead(chunk.data(), base + a, chunk.size())) continue;
          for (size_t o = 0; o + 4 <= chunk.size(); o += 4) {
            u32 v; std::memcpy(&v, &chunk[o], 4); v = __builtin_bswap32(v);
            for (auto [start, count] : blocks) {
              if (v + 0x100 >= start && v <= start + count * 64) {
                const u32 holder = static_cast<u32>(a + o);
                u8 around[0x400];
                if (!portable::SafeRead(around, base + holder - 0x200, sizeof(around)))
                  std::memset(around, 0, sizeof(around));
                std::fwrite(&holder, 4, 1, pf); std::fwrite(&v, 4, 1, pf); std::fwrite(&start, 4, 1, pf);
                std::fwrite(around, 1, sizeof(around), pf);
                ++hits;
                break;
              }
            }
          }
        }
      }
      if (pf) std::fclose(pf);
      // Keep recording only the bone-block matrices.
      std::vector<u32> members;
      for (auto [start, count] : blocks)
        for (u32 i = 0; i < count; ++i) members.push_back(start + i * 64);
      found.swap(members);
      REXLOG_INFO("backbreaker: pointer scan: {} bone blocks, {} pointers", blocks.size(), hits);
    }
    const u32 n = static_cast<u32>(found.size());
    std::fwrite(&n, 4, 1, out);
    std::fwrite(found.data(), 4, n, out);
    REXLOG_INFO("backbreaker: object scan found {} matrices near the camera", n);
    recording_since = now;
    if (n == 0) { done = true; std::fclose(out); }
    return;
  }
  const unsigned long long ns = static_cast<unsigned long long>(now * 1e9);
  std::fwrite(&ns, 8, 1, out);
  std::fwrite(cam, 4, 3, out);
  for (u32 a : found) {
    float p[3] = {LoadBEF(base, a + 48), LoadBEF(base, a + 52), LoadBEF(base, a + 56)};
    std::fwrite(p, 4, 3, out);
  }
  if (now - recording_since > 10.0) {
    done = true;
    std::fclose(out);
    REXLOG_INFO("backbreaker: object scan recording finished");
  }
}

// Experiment (BB_CHARSMOOTH=1): character smoothing. The skinning palettes (20 bone world matrices
// per block, blocks 0x550 apart) live in a small pool near 0x475F0000 and change only at the 30 Hz
// tick. At every tick the pool is copied; while the scene is drawn, every matrix in it is replaced
// by the blend of the last two ticks, and the real values are put back after the draw.
struct PoolBlend {
  u32 lo = 0x475E0000, hi = 0x47610000;
  std::vector<u8> truth, previous, current, blended;
  std::vector<u32> written;  // offsets of blended matrices
  double truth_time = 0, previous_time = 0;
  bool valid = false;
  bool active = false;  // blended values are in guest memory now
};

namespace {
float BEF(const u8* p) {
  u32 v;
  std::memcpy(&v, p, 4);
  v = __builtin_bswap32(v);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void PutBEF(u8* p, float f) {
  u32 v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
bool LooksLikeMatrix(const u8* p) {
  if (BEF(p + 60) != 1.0f || BEF(p + 12) != 0.0f || BEF(p + 28) != 0.0f || BEF(p + 44) != 0.0f) return false;
  for (int r = 0; r < 3; ++r) {
    const float x = BEF(p + r * 16), y = BEF(p + r * 16 + 4), z = BEF(p + r * 16 + 8);
    const float l = x * x + y * y + z * z;
    if (!(l > 0.8f && l < 1.2f)) return false;
  }
  return true;
}
bool ReadGuest(u8* base, u32 addr, std::vector<u8>& out) {
  return portable::SafeRead(out.data(), base + addr, out.size());
}
}  // namespace

void PoolApply(u8* base, PoolBlend& pool) {
  pool.active = false;
  if (pool.current.empty()) {
    if (const char* range = std::getenv("BB_POOL")) {
      unsigned lo = 0, hi = 0;
      if (std::sscanf(range, "%x-%x", &lo, &hi) == 2 && hi > lo) {
        pool.lo = lo;
        pool.hi = hi;
      }
    }
    const size_t size = pool.hi - pool.lo;
    pool.truth.resize(size);
    pool.previous.resize(size);
    pool.current.resize(size);
    pool.blended.resize(size);
    REXLOG_INFO("backbreaker: character smoothing on pool {:08X}-{:08X}", pool.lo, pool.hi);
  }
  if (!ReadGuest(base, pool.lo, pool.current)) {
    pool.valid = false;
    return;
  }
  const double now = NowSeconds();
  // A new tick = any bone matrix changed (other data in the pool may change every frame).
  bool changed = !pool.valid;
  for (size_t o = 0; !changed && o + 64 <= pool.current.size();) {
    if (LooksLikeMatrix(&pool.current[o])) {
      changed = std::memcmp(&pool.current[o], &pool.truth[o], 64) != 0;
      o += 64;
    } else {
      o += 16;
    }
  }
  if (changed) {
    pool.previous.swap(pool.truth);
    if (!pool.valid) pool.previous = pool.current;
    pool.previous_time = pool.valid ? pool.truth_time : now;
    pool.truth = pool.current;
    pool.truth_time = now;
    pool.valid = true;
  }
  const double tick = pool.truth_time - pool.previous_time;
  static const bool lift = std::getenv("BB_POOLTEST") != nullptr;
  if (!lift && (tick <= 0.004 || tick > 0.1)) return;
  const float alpha = static_cast<float>(std::clamp((now - pool.truth_time) / tick, 0.0, 1.0));
  if (!lift && alpha >= 1.0f) return;
  pool.blended = pool.truth;
  pool.written.clear();
  const size_t size = pool.truth.size();
  for (size_t o = 0; o + 64 <= size;) {
    const u8* t = &pool.truth[o];
    const u8* p = &pool.previous[o];
    if (!LooksLikeMatrix(t) || !LooksLikeMatrix(p)) {
      o += 16;
      continue;
    }
    float a[16], b[16], m[16];
    for (int i = 0; i < 16; ++i) {
      a[i] = BEF(p + i * 4);
      b[i] = BEF(t + i * 4);
    }
    const float jump = std::fabs(b[12] - a[12]) + std::fabs(b[13] - a[13]) + std::fabs(b[14] - a[14]);
    static const bool lift_test = std::getenv("BB_POOLTEST") != nullptr;  // diagnostic: lift everything 1 unit
    if (lift_test) {
      std::memcpy(m, b, sizeof(m));
      m[13] += 1.0f;
      for (int i = 0; i < 16; ++i) PutBEF(&pool.blended[o + i * 4], m[i]);
      pool.written.push_back(static_cast<u32>(o));
    } else if (jump < 3.0f) {
      for (int i = 0; i < 16; ++i) m[i] = a[i] + (b[i] - a[i]) * alpha;
      float* right = m;
      float* up = m + 4;
      float* forward = m + 8;
      Normalize(forward);
      RemoveComponent(right, forward);
      Normalize(right);
      RemoveComponent(up, forward);
      RemoveComponent(up, right);
      Normalize(up);
      for (int i = 0; i < 16; ++i) PutBEF(&pool.blended[o + i * 4], m[i]);
      pool.written.push_back(static_cast<u32>(o));
    }
    o += 64;
  }
  static double last_log = 0;
  if (now - last_log > 2.0) {
    last_log = now;
    REXLOG_INFO("backbreaker: character smoothing: {} matrices blended, tick {:.1f} ms", pool.written.size(), tick * 1000.0);
  }
  if (pool.written.empty()) return;
  for (u32 o : pool.written) std::memcpy(base + pool.lo + o, &pool.blended[o], 64);
  pool.active = true;
}

void PoolRestore(u8* base, PoolBlend& pool) {
  if (!pool.active) return;
  pool.active = false;
  // Put the real matrices back unless the game wrote new ones during the draw.
  for (u32 o : pool.written) {
    u8* g = base + pool.lo + o;
    if (std::memcmp(g, &pool.blended[o], 64) == 0) std::memcpy(g, &pool.truth[o], 64);
  }
}

void CameraDraw(PPCContext& ctx, u8* base);

REX_HOOK_RAW(sub_822CADE8) {
  ObjectScan(base);
  CameraDraw(ctx, base);
}

// sub_822CC1A8 = the frame's scene render (calls sub_822CADE8 among other passes). The character
// experiment wraps all of it.
REX_EXTERN(__imp__sub_822CC1A8);
REX_HOOK_RAW(sub_822CC1A8) {
  static const bool characters = std::getenv("BB_POOLSMOOTH") != nullptr;  // experiment (ruled out: the pool is not drawn)
  static PoolBlend pool;
  static double last = 0;
  static int calls = 0;
  ++calls;
  if (characters && NowSeconds() - last > 2.0) {
    REXLOG_INFO("backbreaker: scene render {:.1f} calls/s", calls / (last ? NowSeconds() - last : 1.0));
    last = NowSeconds();
    calls = 0;
  }
  if (characters) PoolApply(base, pool);
  __imp__sub_822CC1A8(ctx, base);
  if (characters) PoolRestore(base, pool);
}

void CameraDraw(PPCContext& ctx, u8* base) {
  static const bool forced = std::getenv("BB_CAMSMOOTH") != nullptr;  // developer switch
  static CameraState state;
  const bool enabled = forced || GetBackbreakerSettings().camera_smoothing.Get();
  if (!enabled) state.valid = false;
  if (!enabled) {
    __imp__sub_822CADE8(ctx, base);
    return;
  }
  const double now = NowSeconds();
  float current[16];
  ReadMatrix(base, kCamera, current);
  if (!state.valid || std::memcmp(current, state.truth, sizeof(current)) != 0) {
    std::memcpy(state.previous, state.valid ? state.truth : current, sizeof(current));
    state.previous_time = state.valid ? state.truth_time : now;
    std::memcpy(state.truth, current, sizeof(current));
    state.truth_time = now;
    state.valid = true;
  }
  const double tick = state.truth_time - state.previous_time;
  const float jump = std::fabs(state.truth[12] - state.previous[12]) + std::fabs(state.truth[13] - state.previous[13]) +
                     std::fabs(state.truth[14] - state.previous[14]);
  // Only blend steady camera motion: skip camera cuts, long pauses and per-frame updates.
  if (tick <= 0.004 || tick > 0.1 || jump > 3.0f) {
    __imp__sub_822CADE8(ctx, base);
    return;
  }
  const float alpha = static_cast<float>(std::clamp((now - state.truth_time) / tick, 0.0, 1.0));
  float blended[16];
  for (int i = 0; i < 16; ++i) blended[i] = state.previous[i] + (state.truth[i] - state.previous[i]) * alpha;
  // Re-orthonormalise the rotation rows (forward first, then right, then up).
  float* right = blended;
  float* up = blended + 4;
  float* forward = blended + 8;
  Normalize(forward);
  RemoveComponent(right, forward);
  Normalize(right);
  RemoveComponent(up, forward);
  RemoveComponent(up, right);
  Normalize(up);
  WriteMatrix(base, kCamera, blended);
  WriteMatrix(base, kCamera + 64, blended);
  __imp__sub_822CADE8(ctx, base);
  // Put the real camera back unless the game wrote a new one meanwhile.
  float after[16];
  ReadMatrix(base, kCamera, after);
  if (std::memcmp(after, blended, sizeof(after)) == 0) {
    WriteMatrix(base, kCamera, state.truth);
  }
  ReadMatrix(base, kCamera + 64, after);
  if (std::memcmp(after, blended, sizeof(after)) == 0) {
    WriteMatrix(base, kCamera + 64, state.truth);
  }
}

// ---------------------------------------------------------------------------------------------
// Menu input. Every frame the game sends a short queue of menu events (entries of 8 bytes [event][kind]
// at 0x82CCC968, count at 0x82CCCA90; gameplay does not use it). Event +8 = input: 0-3 = d-pad up, down,
// left, right, 16-19 = left stick up, down, left, right. A key bound to both the d-pad and the left stick
// (arrow keys for moving and for menus) sends both at once and the menu moved two rows: send one.
REX_EXTERN(__imp__sub_82527AC0);
void MenuMouseFrame(PPCContext& ctx, u8* base);  // menu_mouse.cpp: adds events for mouse clicks
float MenuRenderAspect() { return g_render_aspect.load(); }

REX_HOOK_RAW(sub_82527AC0) {
  constexpr u32 kQueue = 0x82CCC968, kCount = 0x82CCCA90;
  RefreshPromptIcons(ctx, base);
  MenuMouseFrame(ctx, base);
  const u32 count = LoadBE32(base, kCount);
  if (count > 1 && count <= 16) {
    auto word = [&](u32 entry, u32 offset) { return LoadBE32(base, LoadBE32(base, kQueue + 8 * entry) + offset); };
    u32 kept = 0;
    for (u32 i = 0; i < count; ++i) {
      const u32 input = word(i, 8);
      bool twin = false;
      for (u32 j = 0; j < count && input >= 16 && input <= 19 && !twin; ++j) {
        twin = word(j, 8) == input - 16 && word(j, 0) == word(i, 0) && word(j, 4) == word(i, 4);  // +0, +4 = the pad
      }
      if (twin) continue;
      if (kept != i) {
        StoreBE32(base, kQueue + 8 * kept, LoadBE32(base, kQueue + 8 * i));
        StoreBE32(base, kQueue + 8 * kept + 4, LoadBE32(base, kQueue + 8 * i + 4));
      }
      ++kept;
    }
    StoreBE32(base, kCount, kept);
  }
  __imp__sub_82527AC0(ctx, base);
}
