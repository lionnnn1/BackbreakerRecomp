// backbreaker - "PC SETTINGS" inside the game's own HELP & OPTIONS menu, drawn by the game.
//
// The menus are XUI scenes from the game's archive. patch_pack.cpp builds our scenes from
// the player's own files (a category list copied from HELP & OPTIONS, one page per category copied
// from the audio settings page) and puts them in the patch pack with our text; resources/pc_settings.toml
// lists the pages and rows for both sides. This file loads the scenes and runs them.
//
// Game functions used (found by reverse engineering):
//   sub_8214A528            start-up: preloads every menu scene through sub_82524C10(path)
//   sub_8251D810(name)      finds a loaded scene by its Id
//   sub_82186E60(cur, to,-1) go to a scene;  sub_82186EC8(cur, -1) back
//   sub_821746C8            HELP & OPTIONS input handler (class LockerRoomScene, also used by our
//                           category list): entry -> scene
//   BBUIAudioOptionsScene   the audio page's class, used by our pages: sub_82171AD0 init,
//                           sub_82172010 coming in, sub_82171D08 every frame, sub_821726D0 input,
//                           sub_821725C0 reload (pause menu only); method table at 0x820040E0
//                           (r3 = handler, r4 = scene, r5 = event: +8 type, 4 = select, 5 = back)
//   The game keeps ONE handler object per class, shared by every scene of that class.
//   element +44 -> +296     a list's current entry; sub_821557D8(list, entry, 1) sets it
//   element +36 -> +133     a label bar's "lit" flag; scene vtable +64 FindChild, +124 GetFocus

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include <rex/ppc/recompiled_code.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>

#include <SDL3/SDL.h>

#include "patch_pack.h"
#include "game_config.h"
#include "key_names.h"
#include "menu_mouse.h"
#include "settings_pages.h"
#include "generated/default/backbreaker_funcs.h"
#include "portable.h"

bool ApplyChangedSettings(GameConfig& config, const std::vector<std::string>& changed, std::string& error);
bool RestartPendingAfterChanges();
void PcSettingsAction(const std::string& action);    // main.cpp: "restart", "quit"
std::string TakeTestKey();                           // test_driver.cpp: "key <name>" script step
bool PcSettingsAvailable(const std::string& feature);  // main.cpp: "afmf"

REX_EXTERN(__imp__sub_8214A528);
REX_EXTERN(__imp__sub_821746C8);
REX_EXTERN(__imp__sub_82174790);
REX_EXTERN(__imp__sub_82171AD0);
REX_EXTERN(__imp__sub_82171D08);
REX_EXTERN(__imp__sub_821726D0);
REX_EXTERN(__imp__sub_82172010);
REX_EXTERN(__imp__sub_821725C0);
REX_EXTERN(__imp__sub_8217BA48);
REX_EXTERN(__imp__sub_8217B6A0);

namespace {

u32 BE32(const u8* base, u32 addr) {
  u32 v;
  std::memcpy(&v, base + addr, 4);
  return __builtin_bswap32(v);
}
void PutBE32(u8* base, u32 addr, u32 v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + addr, &v, 4);
}

// Calls a recompiled guest function with integer arguments; the caller's registers are kept.
u32 CallGuest(PPCContext& ctx, u8* base, void (*fn)(PPCContext&, u8*), std::initializer_list<u32> args) {
  PPCContext saved = ctx;
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8};
  int i = 0;
  for (u32 a : args) regs[i++]->u64 = static_cast<u64>(static_cast<i64>(static_cast<i32>(a)));
  fn(ctx, base);
  const u32 result = ctx.r3.u32;
  ctx = saved;
  return result;
}

// Guest copies of our strings (scene paths and Ids), kept for the whole run.
class GuestStrings {
 public:
  u32 Get(const std::string& text) {
    std::lock_guard lock(mutex_);
    for (const auto& [t, addr] : made_) {
      if (t == text) return addr;
    }
    const u32 size = static_cast<u32>(text.size()) + 1;
    if (block_ == 0 || used_ + size > kBlock) {
      auto* memory = REX_GUEST_MEMORY();
      if (!memory) return 0;
      auto block = memory->Allocate(kBlock, 4096, rex::kernel::GuestProtect::kReadWrite,
                                    rex::kernel::GuestHeap::kSystem);
      if (!block) return 0;
      block_ = *block;
      used_ = 0;
    }
    const u32 addr = block_ + used_;
    auto* memory = REX_GUEST_MEMORY();
    (void)memory->CopyTo(addr, std::as_bytes(std::span(text.c_str(), size)));
    used_ += (size + 3) & ~3u;
    made_.push_back({text, addr});
    return addr;
  }

 private:
  static constexpr u32 kBlock = 0x10000;
  std::mutex mutex_;
  u32 block_ = 0, used_ = 0;
  std::vector<std::pair<std::string, u32>> made_;
};
GuestStrings& Strings() {
  static GuestStrings strings;
  return strings;
}

// Name (Id) of a scene object: +4 = descriptor, descriptor +80 = the Id string.
std::string SceneName(const u8* base, u32 obj) {
  auto ok = [](u32 a) { return (a >= 0x40000000u && a < 0xA0000000u) || (a >= 0x82000000u && a < 0x83000000u); };
  if (!ok(obj)) return {};
  const u32 desc = BE32(base, obj + 4);
  if (!ok(desc)) return {};
  const u32 name = BE32(base, desc + 80);
  if (!ok(name)) return {};
  std::string out;
  for (u32 i = 0; i < 64 && base[name + i]; ++i) out += static_cast<char>(base[name + i]);
  return out;
}

// ---------------------------------------------------------------------------------------------
// The pages (resources/pc_settings.toml, built in; patch_pack.cpp makes the scenes from the same file)

// `needs` of the restart row: shown (and reachable) only while a changed setting waits for a restart.
constexpr const char* kRestartPending = "restart_pending";

struct SpecOption {
  std::string value;                                       // kind choice with `setting`
  std::vector<std::pair<std::string, std::string>> set;    // or several settings at once
};
struct SpecRow {
  std::string id, kind, setting;
  std::string action, needs;  // action rows; rows that need something installed
  bool numeric = false;       // slider: a value between the steps shows the nearest one
  std::vector<SpecOption> options;
  std::vector<std::pair<std::string, std::string>> enabled_if;
};
struct SpecPage {
  std::string id;
  std::vector<SpecRow> rows;
};

std::vector<std::pair<std::string, std::string>> Pairs(const toml::table* table) {
  std::vector<std::pair<std::string, std::string>> out;
  if (!table) return out;
  for (const auto& [key, node] : *table) {
    if (auto v = node.value<std::string>()) out.emplace_back(std::string(key.str()), *v);
  }
  return out;
}

const std::vector<SpecPage>& Pages() {
  static const std::vector<SpecPage> pages = [] {
    std::vector<SpecPage> out;
    toml::table spec;
    try {
      spec = toml::parse(EmbeddedPcSettingsSpec());
    } catch (const toml::parse_error& e) {
      REXLOG_WARN("pc settings: pc_settings.toml: {}", e.what());
      return out;
    }
    if (auto* list = spec["page"].as_array()) {
      for (const auto& page_node : *list) {
        const auto* page = page_node.as_table();
        if (!page) continue;
        SpecPage p;
        p.id = (*page)["id"].value_or(std::string());
        if (auto* rows = (*page)["row"].as_array()) {
          for (const auto& row_node : *rows) {
            const auto* row = row_node.as_table();
            if (!row) continue;
            SpecRow r;
            r.id = (*row)["id"].value_or(std::string());
            r.kind = (*row)["kind"].value_or(std::string());
            r.setting = (*row)["setting"].value_or(std::string());
            r.enabled_if = Pairs((*row)["enabled_if"].as_table());
            r.action = (*row)["action"].value_or(std::string());
            r.needs = (*row)["needs"].value_or(std::string());
            if (r.kind == "slider") {  // the same steps as patch_pack.cpp LoadSpec
              const double lo = (*row)["min"].value_or(0.0), hi = (*row)["max"].value_or(1.0),
                           step = (*row)["step"].value_or(0.1);
              const int count = static_cast<int>(std::lround((hi - lo) / step)) + 1;
              for (int k = 0; k < count && k < 200; ++k) {
                char text[32];
                std::snprintf(text, sizeof(text), "%.4f", std::round((lo + k * step) * 10000.0) / 10000.0);
                std::string value = text;
                while (value.back() == '0') value.pop_back();
                if (value.back() == '.') value.pop_back();
                r.options.push_back({value, {}});
              }
              r.numeric = true;
            }
            if (auto* options = (*row)["options"].as_array()) {
              for (const auto& o : *options) {
                const auto* opt = o.as_table();
                if (!opt) continue;
                SpecOption so;
                so.value = (*opt)["value"].value_or(std::string());
                so.set = Pairs((*opt)["set"].as_table());
                r.options.push_back(std::move(so));
              }
            }
            p.rows.push_back(std::move(r));
          }
        }
        SpecRow restart;  // the last row of every page (patch_pack.cpp adds it too)
        restart.id = "restart_apply";
        restart.kind = "action";
        restart.action = "restart";
        restart.needs = kRestartPending;
        p.rows.push_back(std::move(restart));
        out.push_back(std::move(p));
      }
    }
    REXLOG_INFO("pc settings: {} pages", out.size());
    return out;
  }();
  return pages;
}

// Scene names: S_PCSettings (categories) and S_PCSettings_<page>, with the menu background (title screen);
// S_PCSettingsPause and S_PCSettingsPause_<page> are the see-through copies for the pause menu.
constexpr const char* kCategoryScene = "S_PCSettings";
constexpr const char* kPauseCategoryScene = "S_PCSettingsPause";
bool IsCategoryScene(const std::string& name) { return name == kCategoryScene || name == kPauseCategoryScene; }

const SpecPage* FindPage(const std::string& scene_name) {
  for (const std::string prefix : {std::string(kCategoryScene) + "_", std::string(kPauseCategoryScene) + "_"}) {
    if (scene_name.rfind(prefix, 0) != 0) continue;
    for (const SpecPage& p : Pages()) {
      if (p.id == scene_name.substr(prefix.size())) return &p;
    }
  }
  return nullptr;
}

// Numbers compare as numbers ("1" == "1.0"), everything else as text.
bool SameValue(const std::string& a, const std::string& b) {
  if (a == b) return true;
  char *ea = nullptr, *eb = nullptr;
  const double da = std::strtod(a.c_str(), &ea), db = std::strtod(b.c_str(), &eb);
  return !a.empty() && !b.empty() && *ea == 0 && *eb == 0 && da == db;
}

std::string DefaultOf(const std::string& name) {
  GameConfig empty{std::filesystem::path()};
  return empty.Get(name);
}

GameConfig& Config() {
  static GameConfig config{REX_PATHS().config_file.Get()};
  static bool loaded = [] {
    std::string error;
    config.Load(error);
    return true;
  }();
  (void)loaded;
  std::string error;
  config.ReloadIfChanged(error);  // the launcher or F1 may have changed it
  return config;
}

int CurrentIndex(const SpecRow& row) {
  GameConfig& config = Config();
  if (row.kind == "toggle") return config.GetBool(row.setting) ? 1 : 0;
  if (row.numeric) {
    const double v = std::strtod(config.Get(row.setting).c_str(), nullptr);
    int best = 0;
    for (size_t i = 0; i < row.options.size(); ++i) {
      if (std::fabs(std::strtod(row.options[i].value.c_str(), nullptr) - v) <
          std::fabs(std::strtod(row.options[best].value.c_str(), nullptr) - v))
        best = static_cast<int>(i);
    }
    return best;
  }
  for (size_t i = 0; i < row.options.size(); ++i) {
    const SpecOption& o = row.options[i];
    if (!row.setting.empty()) {
      if (SameValue(o.value, config.Get(row.setting))) return static_cast<int>(i);
    } else {
      bool all = !o.set.empty();
      for (const auto& [name, value] : o.set) all = all && SameValue(value, config.Get(name));
      if (all) return static_cast<int>(i);
    }
  }
  return 0;
}

// The settings a row writes for an entry.
std::vector<std::pair<std::string, std::string>> ValuesFor(const SpecRow& row, int index) {
  if (row.kind == "toggle") return {{row.setting, index == 1 ? "true" : "false"}};
  if (index < 0 || index >= static_cast<int>(row.options.size())) return {};
  const SpecOption& o = row.options[index];
  if (!row.setting.empty()) return {{row.setting, o.value}};
  return o.set;
}

std::vector<std::string> RowSettings(const SpecRow& row) {
  std::vector<std::string> out;
  if (!row.setting.empty()) out = BindingSettings(row.setting);  // two for a juke / spin
  for (const SpecOption& o : row.options) {
    for (const auto& [name, value] : o.set) {
      if (std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    }
  }
  return out;
}

// Writes values to backbreaker.toml and applies them to the running game.
void Write(const std::vector<std::pair<std::string, std::string>>& values) {
  GameConfig& config = Config();
  std::vector<std::string> changed;
  for (const auto& [name, value] : values) {
    if (SameValue(config.Get(name), value)) continue;
    config.Set(name, value);
    changed.push_back(name);
  }
  if (changed.empty()) return;
  std::string error;
  if (!config.Save(error)) REXLOG_WARN("pc settings: saving: {}", error);
  if (!ApplyChangedSettings(config, changed, error)) REXLOG_WARN("pc settings: {}", error);
  for (const auto& name : changed) REXLOG_INFO("pc settings: {} = {}", name, config.Get(name));
}

// ---------------------------------------------------------------------------------------------
// Game UI calls

// Calls a guest function by its guest address (virtual methods).
u32 CallGuestAt(PPCContext& ctx, u8* base, u32 address, std::initializer_list<u32> args) {
  PPCFunc* fn = rex::ppc::ResolveFunction(address);
  return fn ? CallGuest(ctx, base, fn, args) : 0;
}

u32 FindChild(PPCContext& ctx, u8* base, u32 scene, const std::string& id) {
  const u32 name = Strings().Get(id);
  if (!scene || !name) return 0;
  return CallGuestAt(ctx, base, BE32(base, BE32(base, scene) + 64), {scene, name});
}

u32 FocusedElement(PPCContext& ctx, u8* base, u32 scene) {
  return CallGuestAt(ctx, base, BE32(base, BE32(base, scene) + 124), {scene});
}

// Shows entry `index` of a chooser without it counting as the player's change.
std::atomic<bool> g_setting_up{false};
void SetEntry(PPCContext& ctx, u8* base, u32 list, int index) {
  // As the game's Audio page does: clear bit 0x80 of the list's flags around the call.
  const u32 flags = BE32(base, list + 36) + 128;
  g_setting_up = true;
  PutBE32(base, flags, BE32(base, flags) & ~0x80u);
  CallGuest(ctx, base, sub_821557D8, {list, static_cast<u32>(index), 1});
  PutBE32(base, flags, BE32(base, flags) | 0x80u);
  g_setting_up = false;
}

// ---------------------------------------------------------------------------------------------
// The page on screen

struct ShownRow {
  u32 list = 0;
  u32 label = 0;
  const SpecRow* row = nullptr;
  int entry = 0;  // last entry seen, to notice the player's changes
  bool enabled = true;
};
// Every element that scrolls: the label bars (headers too), and choosers.
struct Mover {
  u32 element = 0;
  float base_y = 0;
  float row_y = 0;  // the row's label y (decides whether it is inside the window)
  int row = -1;     // index into ShownPage::rows, -1 for a header
  bool pinned = false;  // the restart row: stays at the bottom
};
struct ShownPage {
  u32 scene = 0;
  const SpecPage* page = nullptr;
  std::vector<ShownRow> rows;
  std::vector<Mover> movers;
  int focused = -1;  // index into rows
  float window_top = 0, window_bottom = 0, scroll = 0;
  bool scrolls = false;
};
ShownPage g_page;
u32 g_leaving_scene = 0;  // a page going away keeps updating during its transition

// Key capture: the row waiting for a key, and how.
struct Capture {
  int row = -1;      // index into g_page.rows
  bool add = false;  // add a second key instead of replacing
  bool armed = false;  // every key was up once since the capture started
  std::chrono::steady_clock::time_point started;
};
Capture g_capture;
// After a capture (or any key row change), menu input waits until every key is up again, so the key
// just bound does not also press the row or move the menu.
int g_wait_release = 0;  // frames with every key up still to go, 0 = not waiting

bool Ready(u8* base, u32 list) {
  const u32 data = BE32(base, list + 44);
  return data && BE32(base, data + 288);
}
int Entry(u8* base, u32 list) { return static_cast<int>(BE32(base, BE32(base, list + 44) + 296)); }

// Plays a menu sound event, e.g. "ROOT/Interface/FESelect" (the game's own menu sounds).
void PlaySound(PPCContext& ctx, u8* base, const char* event) {
  const u32 sounds = BE32(base, 0x82A61D98);
  const u32 name = Strings().Get(event);
  if (sounds && name) CallGuest(ctx, base, sub_8214A508, {sounds, name});
}

// An element's data (element +36): +16 x, +20 y, +64 width, +68 height, +72 opacity (floats).
float GetFloat(u8* base, u32 element, u32 offset) {
  const u32 bits = BE32(base, BE32(base, element + 36) + offset);
  float v;
  std::memcpy(&v, &bits, 4);
  return v;
}
void SetFloat(u8* base, u32 element, u32 offset, float value) {
  if (!element) return;
  u32 bits;
  std::memcpy(&bits, &value, 4);
  PutBE32(base, BE32(base, element + 36) + offset, bits);
}
void SetOpacity(u8* base, u32 element, float value) { SetFloat(base, element, 72, value); }

// The characters of the game text with this id ("TXT_..."), 0 when there is none.
u32 GameTextChars(PPCContext& ctx, u8* base, const char* text_id) {
  const u32 id = Strings().Get(text_id);
  const u32 text = id ? CallGuest(ctx, base, sub_825A8ED0, {id, 1}) : 0;
  const u32 string = text ? BE32(base, text + 4) : 0;
  return string ? string + 8 : 0;  // string object: 8 byte header, then UTF-16BE
}

// Plain ASCII text as UTF-16BE characters in game memory (capitals, at most `max` characters).
u32 PlainChars(const std::string& text, size_t max) {
  std::string wide;
  for (size_t i = 0; i < text.size() && i < max; ++i) {
    wide += '\0';
    wide += static_cast<char>(std::toupper(static_cast<unsigned char>(text[i])));
  }
  wide += '\0';  // with the string's own NUL: a UTF-16 terminator
  return Strings().Get(wide);
}

// Shows `chars` as every entry of a chooser, as the game does for its own computed entries
// (sub_82174BF8): entries are 144 bytes at data+288, count at +292, their string object at +120.
void SetEntriesText(PPCContext& ctx, u8* base, u32 list, u32 chars) {
  if (!chars) return;
  const u32 data = BE32(base, list + 44);
  const u32 entries = BE32(base, data + 288), count = BE32(base, data + 292);
  for (u32 i = 0; i < count; ++i) {
    const u32 string = BE32(base, entries + i * 144 + 120);
    if (string) CallGuest(ctx, base, sub_825A2888, {string, chars, 0xFFFFFFFFu});
  }
}

bool RowEnabled(const SpecRow& row) {
  if (row.needs == kRestartPending) return RestartPendingAfterChanges();
  if (!row.needs.empty() && !PcSettingsAvailable(row.needs)) return false;
  for (const auto& [name, value] : row.enabled_if) {
    if (!SameValue(Config().Get(name), value)) return false;
  }
  return true;
}

void UpdateEnabled() {
  for (ShownRow& r : g_page.rows) r.enabled = RowEnabled(*r.row);
}

// Rows that are a button (no value): reset and actions.
bool IsButton(const SpecRow& row) { return row.kind == "reset" || row.kind == "action"; }

// The keys of a key row as shown: "SPACE / RETURN", or NONE.
void ShowKeys(PPCContext& ctx, u8* base, const ShownRow& r) {
  if (r.row->kind != "key") return;
  if (g_capture.row >= 0 && &g_page.rows[g_capture.row] == &r) {
    SetEntriesText(ctx, base, r.list, GameTextChars(ctx, base, "TXT_PC_PRESS_KEY"));
    return;
  }
  std::string keys = KeysOf(Config(), r.row->setting), shown;
  size_t start = 0;
  while (start <= keys.size()) {
    size_t end = keys.find(',', start);
    if (end == std::string::npos) end = keys.size();
    const std::string one = keys.substr(start, end - start);
    if (!one.empty()) shown += (shown.empty() ? "" : " / ") + one;
    start = end + 1;
  }
  if (shown.empty()) {
    SetEntriesText(ctx, base, r.list, GameTextChars(ctx, base, "TXT_PC_NO_KEY"));
  } else {
    constexpr size_t kMax = 24;  // what fits between the arrows
    if (shown.size() > kMax) shown = shown.substr(0, kMax - 3) + "...";
    SetEntriesText(ctx, base, r.list, PlainChars(shown, kMax));
  }
}

// Every row's shown value, from the settings (after a reset or a layout change).
void RefreshRows(PPCContext& ctx, u8* base) {
  for (ShownRow& r : g_page.rows) {
    if (IsButton(*r.row)) continue;
    r.entry = r.row->kind == "key" ? 1 : CurrentIndex(*r.row);
    SetEntry(ctx, base, r.list, r.entry);
    ShowKeys(ctx, base, r);
  }
  UpdateEnabled();
}

constexpr float kFirstRowY = 188.0f;  // patch_pack.cpp kTop
constexpr float kGreyedOpacity = 0.4f;
constexpr float kHeaderOpacity = 0.55f;  // as patch_pack.cpp builds header rows

// Scrolls so the focused row (and a header right above it) is inside the window, then places and
// shows every row: rows outside the window are hidden, greyed rows dim. Runs every frame (the page's
// fade-in animates opacity).
void LayOut(u8* base) {
  const bool on_restart = g_page.focused >= 0 && g_page.rows[g_page.focused].row->needs == kRestartPending;
  if (g_page.scrolls && g_page.focused >= 0 && !on_restart) {
    float top = 1e9f, bottom = -1e9f;
    for (const Mover& mv : g_page.movers) {
      if (mv.row == g_page.focused) {
        top = std::min(top, mv.row_y);
        bottom = std::max(bottom, mv.row_y);
      }
    }
    const bool above = top - g_page.scroll < g_page.window_top;
    for (const Mover& mv : g_page.movers) {  // scrolling up, a header just above the focused row comes along
      if (above && mv.row == -1 && mv.row_y < top && top - mv.row_y < 60.0f) top = mv.row_y;
    }
    const float row_h = 46.0f;  // patch_pack.cpp kRowStep
    if (top - g_page.scroll < g_page.window_top) g_page.scroll = top - g_page.window_top;
    if (bottom + row_h - g_page.scroll > g_page.window_bottom) {
      // Down to the next row edge, so a whole row is at the top.
      const float wanted = bottom + row_h - g_page.window_bottom;
      float snapped = 1e9f;
      for (const Mover& mv : g_page.movers) {
        const float edge = mv.row_y - g_page.window_top;
        if (edge >= wanted - 0.5f) snapped = std::min(snapped, edge);
      }
      g_page.scroll = snapped < 1e9f ? snapped : wanted;
    }
    g_page.scroll = std::max(0.0f, g_page.scroll);
  }
  for (const Mover& mv : g_page.movers) {
    if (mv.pinned) {
      SetOpacity(base, mv.element, g_page.rows[mv.row].enabled ? 1.0f : 0.0f);
      continue;
    }
    const float y = mv.row_y - g_page.scroll;
    const bool inside = !g_page.scrolls || (y >= g_page.window_top - 1.0f && y + 40.0f <= g_page.window_bottom + 1.0f);
    if (g_page.scrolls) SetFloat(base, mv.element, 20, mv.base_y - g_page.scroll);
    float opacity = mv.row < 0 ? kHeaderOpacity : (g_page.rows[mv.row].enabled ? 1.0f : kGreyedOpacity);
    SetOpacity(base, mv.element, inside ? opacity : 0.0f);
  }
}

// Builds the page the first time its scene updates with its lists ready.
bool ShowPage(PPCContext& ctx, u8* base, u32 scene, const SpecPage& page) {
  ShownPage shown;
  shown.scene = scene;
  shown.page = &page;
  std::vector<std::pair<u32, int>> labels;  // label bar, row (-1 header)
  for (size_t i = 0; i < page.rows.size(); ++i) {
    const SpecRow& row = page.rows[i];
    const u32 label = FindChild(ctx, base, scene, "C_R" + std::to_string(i));
    if (row.kind == "header") {
      if (label) labels.push_back({label, -1});
      continue;
    }
    const u32 list = FindChild(ctx, base, scene, "L_R" + std::to_string(i));
    if (!list) {
      REXLOG_WARN("pc settings: {} has no L_R{}", page.id, i);
      continue;
    }
    if (!Ready(base, list)) return false;
    ShownRow r;
    r.list = list;
    r.label = label;
    r.row = &row;
    const int index = static_cast<int>(shown.rows.size());
    shown.rows.push_back(r);
    if (label) labels.push_back({label, index});
    shown.movers.push_back({list, GetFloat(base, list, 20), label ? GetFloat(base, label, 20) : 0, index,
                            row.needs == kRestartPending});
  }
  for (const auto& [label, row] : labels) {
    const float y = GetFloat(base, label, 20);
    const bool pinned = row >= 0 && shown.rows[row].row->needs == kRestartPending;
    shown.movers.push_back({label, y, y, row, pinned});
    if (pinned) shown.window_bottom = y;
  }
  if (!labels.empty()) {
    // The game keeps the scene when the page is left, rows still scrolled: count that back, so the
    // first row starts at its own place again.
    const float shifted = kFirstRowY - GetFloat(base, labels.front().first, 20);
    for (Mover& mv : shown.movers) {
      if (mv.pinned) continue;
      mv.base_y += shifted;
      mv.row_y += shifted;
    }
    float last = 0;
    shown.window_top = kFirstRowY;
    for (const Mover& mv : shown.movers) {
      if (mv.pinned) continue;
      last = std::max(last, mv.row_y);
    }
    shown.scrolls = last + 40.0f > shown.window_bottom + 1.0f;
  }
  g_page = std::move(shown);
  g_capture = {};
  RefreshRows(ctx, base);
  for (size_t i = 0; i < g_page.rows.size(); ++i) {
    if (!g_page.rows[i].enabled) continue;
    CallGuest(ctx, base, sub_82529EC0, {g_page.rows[i].list, 0xFFFFFFFFu});
    g_page.focused = static_cast<int>(i);
    break;
  }
  LayOut(base);
  REXLOG_INFO("pc settings: page {} shown ({} rows{})", page.id, g_page.rows.size(), g_page.scrolls ? ", scrolls" : "");
  return true;
}

void ResetPage(PPCContext& ctx, u8* base) {
  if (!g_page.page) return;
  std::vector<std::pair<std::string, std::string>> values;
  for (const SpecRow& row : g_page.page->rows) {
    for (const std::string& name : RowSettings(row)) values.emplace_back(name, DefaultOf(name));
  }
  if (g_page.page->id == "keys")
    for (const std::string& name : UnlistedKeySettings()) values.emplace_back(name, DefaultOf(name));
  Write(values);
  RefreshRows(ctx, base);
}

// ---------------------------------------------------------------------------------------------
// Key capture: the next key or mouse button pressed (SDL's keyboard and mouse state).

bool AnyInputDown() {
  int count = 0;
  const bool* keys = SDL_GetKeyboardState(&count);
  for (int i = 0; keys && i < count; ++i) {
    if (keys[i]) return true;
  }
  return SDL_GetMouseState(nullptr, nullptr) != 0;
}

// The key or mouse button newly down, as the game's settings name it ("" = none yet).
// Escape cancels: returns "\x1b".
std::string PressedKey() {
  if (std::string test = TakeTestKey(); !test.empty()) return test;  // test_driver.cpp script step
  int count = 0;
  const bool* keys = SDL_GetKeyboardState(&count);
  if (keys && SDL_SCANCODE_ESCAPE < count && keys[SDL_SCANCODE_ESCAPE]) return "\x1b";
  std::string modifier_only;
  for (int i = 0; keys && i < count; ++i) {
    if (!keys[i]) continue;
    const std::string name = GameKeyName(static_cast<SDL_Scancode>(i));
    if (name.empty()) continue;
    if (name == "Shift" || name == "Control" || name == "Alt") {
      modifier_only = name;  // Shift / Ctrl / Alt alone, unless another key comes with it
      continue;
    }
    const SDL_Keymod mods = SDL_GetModState();
    std::string out = name;
    if (mods & SDL_KMOD_ALT) out = "Alt+" + out;
    if (mods & SDL_KMOD_CTRL) out = "Ctrl+" + out;
    if (mods & SDL_KMOD_SHIFT) out = "Shift+" + out;
    return out;
  }
  const SDL_MouseButtonFlags mouse = SDL_GetMouseState(nullptr, nullptr);
  if (mouse & SDL_BUTTON_LMASK) return "LMB";
  if (mouse & SDL_BUTTON_RMASK) return "RMB";
  if (mouse & SDL_BUTTON_MMASK) return "MMB";
  if (mouse & SDL_BUTTON_X1MASK) return "Mouse4";
  if (mouse & SDL_BUTTON_X2MASK) return "Mouse5";
  return modifier_only;
}

constexpr int kReleaseFrames = 4;

void StartCapture(PPCContext& ctx, u8* base, int row, bool add) {
  g_capture = {row, add, false, std::chrono::steady_clock::now()};
  PlaySound(ctx, base, "ROOT/Interface/FESelect");
  ShowKeys(ctx, base, g_page.rows[row]);
  REXLOG_INFO("pc settings: waiting for a key for {}{}", g_page.rows[row].row->setting, add ? " (add)" : "");
}

// Keeps the focus on a key row and its chooser in the middle: the key being bound may also be the
// menu's up / down / left / right (keyboard as gamepad).
void PinRow(PPCContext& ctx, u8* base, ShownRow& r) {
  CallGuest(ctx, base, sub_82529EC0, {r.list, 0xFFFFFFFFu});
  if (Entry(base, r.list) != 1) SetEntry(ctx, base, r.list, 1);
  r.entry = 1;
}

// Runs every frame while a key row waits.
void UpdateCapture(PPCContext& ctx, u8* base) {
  ShownRow& r = g_page.rows[g_capture.row];
  PinRow(ctx, base, r);
  if (!g_capture.armed) {
    g_capture.armed = !AnyInputDown();
    return;
  }
  const std::string key = PressedKey();
  const bool timeout = std::chrono::steady_clock::now() - g_capture.started > std::chrono::seconds(6);
  if (key.empty() && !timeout) return;
  const int row = g_capture.row;
  const bool add = g_capture.add;
  g_capture = {};
  g_wait_release = kReleaseFrames;
  if (key.empty() || key == "\x1b") {
    REXLOG_INFO("pc settings: key binding unchanged");
  } else {
    std::string value = key;
    const std::string current = KeysOf(Config(), r.row->setting);
    if (add && !current.empty()) {  // a key the row already has is not added again
      const bool has = ("," + current + ",").find("," + key + ",") != std::string::npos;
      value = has ? current : current + "," + key;
    }
    Write(KeyChanges(Config(), r.row->setting, value));
    PlaySound(ctx, base, "ROOT/Interface/FESelect");
  }
  for (const ShownRow& shown : g_page.rows) ShowKeys(ctx, base, shown);  // a key may have left another row
  UpdateEnabled();
}

constexpr u32 kPcSettingsEntry = 2;  // HELP & OPTIONS: HOW TO PLAY, SETTINGS, PC SETTINGS, CONTROLS, CREDITS

// In a match (game state 4/5/6, as the game's own Audio page checks it) the menus are the pause menu's,
// which push and pop scenes directly (sub_8251CCF0 scene, 0, player / sub_8251CE08 player) instead of
// the front end's animated transitions (sub_82186E60 / sub_82186EC8).
bool InMatch(u8* base) {
  const u32 game = BE32(base, 0x82AEF538);
  if (!game) return false;
  const u32 state = BE32(base, game + 140);
  return state == 4 || state == 5 || state == 6;
}
u32 g_pause_player = 0xFFFFFFFFu;  // the player who opened PC SETTINGS from the pause menu

u32 FindScene(PPCContext& ctx, u8* base, const std::string& target) {
  const u32 name = Strings().Get(target);
  const u32 scene = name ? CallGuest(ctx, base, sub_8251D810, {name}) : 0;
  if (!scene) REXLOG_WARN("pc settings: scene {} is not loaded", target);
  return scene;
}

void GoTo(PPCContext& ctx, u8* base, u32 current_scene, const std::string& target) {
  const u32 scene = FindScene(ctx, base, target);
  if (!scene) return;
  if (InMatch(base)) {
    CallGuest(ctx, base, sub_8251CCF0, {scene, 0, g_pause_player});
  } else {
    CallGuest(ctx, base, sub_82186E60, {current_scene, scene, 0xFFFFFFFFu});
  }
}

void Back(PPCContext& ctx, u8* base, u32 current_scene) {
  if (InMatch(base)) {
    CallGuest(ctx, base, sub_8251CE08, {0xFFFFFFFFu});
  } else {
    CallGuest(ctx, base, sub_82186EC8, {current_scene, 0xFFFFFFFFu});
  }
}

}  // namespace

// Start-up scene preload: add ours after the game's.
REX_HOOK_RAW(sub_8214A528) {
  __imp__sub_8214A528(ctx, base);
  std::vector<std::string> paths;
  for (const std::string name : {"PCSettings", "PCSettingsPause"}) {
    paths.push_back("..\\Final_XUI\\LockerRoom\\" + name + ".xui");
    for (const SpecPage& page : Pages())
      paths.push_back("..\\Final_XUI\\LockerRoom\\Options\\" + name + "_" + page.id + ".xui");
  }
  for (const std::string& path : paths) {
    const u32 guest = Strings().Get(path);
    if (guest) CallGuest(ctx, base, sub_82524C10, {guest});
  }
  REXLOG_INFO("pc settings: {} scenes loaded", paths.size());
}

// HELP & OPTIONS on the title screen: our entry sits at kPcSettingsEntry; the game's entries after it
// are shifted down by one while its own handler runs.
// The game keeps ONE handler object per scene class (LockerRoomScene), holding its list at +4. The PC
// SETTINGS category scene uses that class too, so point the handler at the calling scene's list first.
static void PointHandlerAtList(PPCContext& ctx, u8* base, u32 handler, u32 scene) {
  if (const u32 menu = FindChild(ctx, base, scene, "L_Menu")) PutBE32(base, handler + 4, menu);
}

// LockerRoomScene: coming in (r5 1) selects the first entry.
REX_HOOK_RAW(sub_82174790) {
  PointHandlerAtList(ctx, base, ctx.r3.u32, ctx.r4.u32);
  __imp__sub_82174790(ctx, base);
}

// The PC SETTINGS category list is a copy of HELP & OPTIONS with the same class: an entry opens its page.
REX_HOOK_RAW(sub_821746C8) {
  PointHandlerAtList(ctx, base, ctx.r3.u32, ctx.r4.u32);
  const u32 menu = BE32(base, ctx.r3.u32 + 4);
  const u32 event = ctx.r5.u32;
  const u32 scene = ctx.r4.u32;
  const u32 list = menu ? BE32(base, menu + 44) : 0;
  if (std::getenv("BB_UITRACE"))
    REXLOG_INFO("pc settings: help event {} type {} index {}", SceneName(base, scene), event ? BE32(base, event + 8) : 0,
                list ? BE32(base, list + 296) : 0);
  if (event && BE32(base, event + 8) == 5 && InMatch(base) && IsCategoryScene(SceneName(base, scene))) {
    Back(ctx, base, scene);  // opened from the pause menu: back to it
    return;
  }
  if (list && event && BE32(base, event + 8) == 4) {
    const u32 index = BE32(base, list + 296);
    const std::string name = SceneName(base, scene);
    if (IsCategoryScene(name)) {
      if (index < Pages().size()) {
        g_leaving_scene = 0;
        GoTo(ctx, base, scene, name + "_" + Pages()[index].id);
      }
      return;
    }
    if (index == kPcSettingsEntry) {
      GoTo(ctx, base, scene, kCategoryScene);
      return;
    }
    if (index > kPcSettingsEntry) {
      PutBE32(base, list + 296, index - 1);
      __imp__sub_821746C8(ctx, base);
      PutBE32(base, list + 296, index);
      return;
    }
  }
  __imp__sub_821746C8(ctx, base);
}

// Our pages use the game's Audio page class, BBUIAudioOptionsScene. The game keeps one handler object per
// class, so for scenes named S_PCSettings_* its methods are replaced and never touch the handler (whose
// fields belong to the game's own Audio page) or the game's options save.
static const SpecPage* OurPage(u8* base, u32 scene) { return FindPage(SceneName(base, scene)); }

// init (r3 handler, r4 scene)
REX_HOOK_RAW(sub_82171AD0) {
  if (OurPage(base, ctx.r4.u32)) return;
  __imp__sub_82171AD0(ctx, base);
}

// coming in (r4 scene, r5): the page is built by the first update instead.
REX_HOOK_RAW(sub_82172010) {
  if (OurPage(base, ctx.r4.u32)) return;
  __imp__sub_82172010(ctx, base);
}

// in a match only (pause menu): reloads the three audio lists (r4 scene); our pages have none
REX_HOOK_RAW(sub_821725C0) {
  if (OurPage(base, ctx.r4.u32)) return;
  __imp__sub_821725C0(ctx, base);
}

// every frame while shown (r3 handler, r4 scene)
REX_HOOK_RAW(sub_82171D08) {
  const u32 scene = ctx.r4.u32;
  const SpecPage* page = OurPage(base, scene);
  if (!page) {
    __imp__sub_82171D08(ctx, base);
    return;
  }
  if (scene == g_leaving_scene) return;
  if (g_page.scene != scene && !ShowPage(ctx, base, scene, *page)) return;
  if (g_capture.row >= 0) {
    UpdateCapture(ctx, base);
    LayOut(base);
    return;
  }
  if (g_wait_release > 0) {
    g_wait_release = AnyInputDown() ? kReleaseFrames : g_wait_release - 1;
    if (g_page.focused >= 0 && g_page.rows[g_page.focused].row->kind == "key") {
      PinRow(ctx, base, g_page.rows[g_page.focused]);
      LayOut(base);
      return;
    }
  }
  u32 focused = FocusedElement(ctx, base, scene);
  // Focus moved onto a greyed-out row: carry on to the next usable row in the same direction.
  for (size_t i = 0; i < g_page.rows.size(); ++i) {
    if (g_page.rows[i].list != focused || g_page.rows[i].enabled || static_cast<int>(i) == g_page.focused) continue;
    const int step = static_cast<int>(i) > g_page.focused ? 1 : -1;
    int next = static_cast<int>(i) + step;
    while (next >= 0 && next < static_cast<int>(g_page.rows.size()) && !g_page.rows[next].enabled) next += step;
    if (next < 0 || next >= static_cast<int>(g_page.rows.size())) next = g_page.focused;
    if (next >= 0) {
      focused = g_page.rows[next].list;
      CallGuest(ctx, base, sub_82529EC0, {focused, 0xFFFFFFFFu});
    }
    break;
  }
  bool changed = false;
  for (size_t i = 0; i < g_page.rows.size(); ++i) {
    ShownRow& r = g_page.rows[i];
    if (r.list == focused) g_page.focused = static_cast<int>(i);
    if (r.label) base[BE32(base, r.label + 36) + 133] = r.list == focused ? 1 : 0;  // label bar lit
    const int entry = Entry(base, r.list);
    if (entry == r.entry) continue;
    if (IsButton(*r.row)) {
      r.entry = entry;
      continue;
    }
    if (r.row->kind == "key") {  // right: add a key, left: clear; the chooser goes back to the middle
      SetEntry(ctx, base, r.list, 1);
      r.entry = 1;
      if (entry == 2) {
        StartCapture(ctx, base, static_cast<int>(i), true);
      } else if (entry == 0) {
        Write(KeyChanges(Config(), r.row->setting, ""));
        ShowKeys(ctx, base, r);
        changed = true;
      }
      continue;
    }
    r.entry = entry;
    Write(ValuesFor(*r.row, entry));
    changed = true;
  }
  if (changed) UpdateEnabled();
  LayOut(base);
}

// input (r3 handler, r4 scene, r5 event: +8 type 4 = select, 5 = back)
REX_HOOK_RAW(sub_821726D0) {
  const u32 scene = ctx.r4.u32;
  if (!OurPage(base, scene)) {
    __imp__sub_821726D0(ctx, base);
    return;
  }
  const u32 event = ctx.r5.u32;
  if (!event) return;
  // While a key row waits for a key, and until the bound key is let go of, menu input is ignored.
  if (g_capture.row >= 0 || g_wait_release) return;
  const u32 type = BE32(base, event + 8);
  if (type == 5) {
    if (scene == g_page.scene) g_page = {};
    g_leaving_scene = scene;
    Back(ctx, base, scene);
    return;
  }
  if (type != 4 || scene != g_page.scene) return;
  const u32 focused = FocusedElement(ctx, base, scene);
  for (size_t i = 0; i < g_page.rows.size(); ++i) {
    const ShownRow& r = g_page.rows[i];
    if (r.list != focused || !r.enabled) continue;
    if (r.row->kind == "reset") {
      ResetPage(ctx, base);
      PlaySound(ctx, base, "ROOT/Interface/FESelect");
    } else if (r.row->kind == "key") {
      StartCapture(ctx, base, static_cast<int>(i), false);
    } else if (r.row->action == "keyboard_layout") {
      std::vector<std::pair<std::string, std::string>> values;
      for (const auto& [name, value] : SimpleKeyboardLayout()) values.emplace_back(name, value);
      Write(values);
      RefreshRows(ctx, base);
      PlaySound(ctx, base, "ROOT/Interface/FESelect");
    } else if (r.row->kind == "action") {
      PlaySound(ctx, base, "ROOT/Interface/FESelect");
      REXLOG_INFO("pc settings: action {}", r.row->action);
      PcSettingsAction(r.row->action);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Mouse (menu_mouse.cpp calls this every frame with the menu on screen).

namespace {
constexpr float kRowX = 220, kRowW = 840, kRowH = 42, kListX = 760, kListW = 290;  // patch_pack.cpp
constexpr float kArrowW = 60;  // the clickable ends of a key row's chooser
constexpr float kCategoryRowH = 70;  // UIMenuList%Large
void PlayMove(PPCContext& ctx, u8* base) { CallGuest(ctx, base, sub_82536E40, {8}); }  // the game's "moved" sound

// The usable row under the pointer, -1 for none.
int RowAt(const MenuMouse& m) {
  if (m.x < kRowX || m.x > kRowX + kRowW) return -1;
  for (const Mover& mv : g_page.movers) {
    if (mv.row < 0 || !g_page.rows[mv.row].enabled) continue;
    const float y = mv.pinned ? mv.row_y : mv.row_y - g_page.scroll;
    if (!mv.pinned && g_page.scrolls && (y < g_page.window_top - 1 || y + 40 > g_page.window_bottom + 1)) continue;
    if (m.y >= y && m.y < y + kRowH) return mv.row;
  }
  return -1;
}

void FocusRow(PPCContext& ctx, u8* base, int row) {
  if (row < 0 || row == g_page.focused) return;
  CallGuest(ctx, base, sub_82529EC0, {g_page.rows[row].list, 0xFFFFFFFFu});
  g_page.focused = row;
  PlayMove(ctx, base);
}

// Wheel: one row per notch; the selection goes along, to the row under the pointer or the nearest one.
void ScrollBy(PPCContext& ctx, u8* base, const MenuMouse& m, int rows) {
  if (!g_page.scrolls || rows == 0) return;
  std::vector<float> edges;
  float last = 0;
  for (const Mover& mv : g_page.movers) {
    if (mv.pinned) continue;
    edges.push_back(mv.row_y - g_page.window_top);
    last = std::max(last, mv.row_y);
  }
  std::sort(edges.begin(), edges.end());
  edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
  const float most = last + 46.0f - g_page.window_bottom;
  size_t end = 0;  // the first edge that shows the last row
  while (end + 1 < edges.size() && edges[end] < most - 0.5f) ++end;
  size_t at = 0;
  while (at < end && edges[at] < g_page.scroll - 0.5f) ++at;
  at = static_cast<size_t>(std::clamp<long>(static_cast<long>(at) - rows, 0, static_cast<long>(end)));
  if (std::fabs(edges[at] - g_page.scroll) < 0.5f) return;
  g_page.scroll = edges[at];
  int row = RowAt(m);
  if (row < 0) {
    float best = 1e9f;
    for (const Mover& mv : g_page.movers) {
      if (mv.row < 0 || mv.pinned || !g_page.rows[mv.row].enabled) continue;
      const float y = mv.row_y - g_page.scroll;
      if (y < g_page.window_top - 1 || y + 46.0f > g_page.window_bottom + 1) continue;
      const float away = std::fabs(static_cast<float>(mv.row - g_page.focused));
      if (away < best) best = away, row = mv.row;
    }
  }
  FocusRow(ctx, base, row);
}
}  // namespace

int PcSettingsMouse(PPCContext& ctx, u8* base, u32 scene, const MenuMouse& mouse) {
  if (IsCategoryScene(SceneName(base, scene))) {
    const u32 menu = FindChild(ctx, base, scene, "L_Menu");
    const u32 list = menu ? BE32(base, menu + 44) : 0;
    if (!list) return kMouseNothing;
    const float x = GetFloat(base, menu, 16), y = GetFloat(base, menu, 20), w = GetFloat(base, menu, 64);
    const int row = static_cast<int>(std::floor((mouse.y - y) / kCategoryRowH));
    if (mouse.x < x || mouse.x > x + w || row < 0 || row >= static_cast<int>(BE32(base, list + 292)))
      return kMouseNothing;
    if ((mouse.moved || mouse.click) && static_cast<int>(BE32(base, list + 296)) != row) {
      CallGuest(ctx, base, sub_821557D8, {menu, static_cast<u32>(row), 1});
      PlayMove(ctx, base);
    }
    return mouse.click ? 4 : kMouseNothing;
  }
  if (!OurPage(base, scene)) return kMouseNotOurs;
  if (scene != g_page.scene) return kMouseNothing;  // not built yet
  if (g_capture.row >= 0 || g_wait_release) return kMouseBusy;
  if (mouse.wheel != 0) {
    static float notches = 0;  // smooth wheels send parts of a notch
    notches += mouse.wheel;
    const int rows = static_cast<int>(notches);
    notches -= static_cast<float>(rows);
    ScrollBy(ctx, base, mouse, rows);
  }
  if (!mouse.moved && !mouse.click) return kMouseNothing;
  const int at = RowAt(mouse);
  if (at < 0) return kMouseNothing;
  FocusRow(ctx, base, at);
  if (!mouse.click) return kMouseNothing;
  const SpecRow& row = *g_page.rows[at].row;
  if (IsButton(row)) return 4;
  const float in_list = mouse.x - kListX;
  if (row.kind == "key") {  // the arrows: clear / add; anywhere else: press a key
    if (in_list >= 0 && in_list < kArrowW) return 2;
    if (in_list > kListW - kArrowW) return 3;
    return 4;
  }
  return in_list >= 0 && in_list < kListW / 2 ? 2 : 3;  // left half of the value: back, else on
}

// ---------------------------------------------------------------------------------------------
// Pause menu. Its list (class PauseDropdownControl) is built in code from a table of options at
// 0x829659E0: 16 bytes each = [id][text id string][handler: function, this offset]. HELP & OPTIONS
// (sub_8217BA48) refills the list with HOW TO PLAY (11), SETTINGS (12, the pause audio page) and
// CONTROLS (13). The list: dropdown +2464 = 17 entries of 8 bytes [u32 id][u8 shown][u8 enabled],
// +2600 = entry count, +2616 = the list element (vtable +92 = refresh). Selecting an entry calls its
// handler (sub_8217C7E0) with r3 = dropdown, r4 = the pause scene, r5 = player event value; the list
// index is in 0x82A6358C.
// PC SETTINGS uses id 0, the table's unused "INVALID" option: its text and handler are set to ours.
// The handler is sub_8217B6A0 (UNLOCK FULL GAME's, never shown with the full licence); the hook below
// tells the two apart by the selected entry's id.

namespace {
constexpr u32 kOptionTable = 0x829659E0;
constexpr u32 kPauseIndex = 0x82A6358C;
constexpr u32 kPcSettingsId = 0;
constexpr u32 kSettingsId = 12;
constexpr u32 kSharedHandler = 0x8217B6A0;

u32 PauseEntryId(u8* base, u32 dropdown, u32 index) { return BE32(base, dropdown + (index + 308) * 8); }
}  // namespace

REX_HOOK_RAW(sub_8217BA48) {
  const u32 dropdown = ctx.r3.u32;
  PPCContext saved = ctx;
  __imp__sub_8217BA48(ctx, base);
  const PPCContext after = ctx;
  ctx = saved;
  // Our option in the table (the static initialiser has run by now).
  const u32 text = Strings().Get("TXT_PC_SETTINGS");
  if (text) {
    PutBE32(base, kOptionTable + kPcSettingsId * 16 + 4, text);
    PutBE32(base, kOptionTable + kPcSettingsId * 16 + 8, kSharedHandler);
    PutBE32(base, kOptionTable + kPcSettingsId * 16 + 12, 0);
  }
  u32 count = BE32(base, dropdown + 2600);
  u32 at = count;
  for (u32 i = 0; i < count; ++i) {
    if (PauseEntryId(base, dropdown, i) == kSettingsId) at = i + 1;
  }
  if (text && count < 17) {
    for (u32 i = count; i > at; --i) {
      const u32 from = dropdown + 2464 + (i - 1) * 8, to = dropdown + 2464 + i * 8;
      std::memmove(base + to, base + from, 8);
    }
    const u32 entry = dropdown + 2464 + at * 8;
    PutBE32(base, entry, kPcSettingsId);
    base[entry + 4] = 1;
    base[entry + 5] = 1;
    PutBE32(base, dropdown + 2600, count + 1);
    const u32 list = BE32(base, dropdown + 2616);
    if (list) CallGuestAt(ctx, base, BE32(base, BE32(base, list) + 92), {list});
  }
  ctx = after;
}

REX_HOOK_RAW(sub_8217B6A0) {
  const u32 dropdown = ctx.r3.u32;
  const u32 index = BE32(base, kPauseIndex);
  if (index < 17 && PauseEntryId(base, dropdown, index) == kPcSettingsId) {
    g_pause_player = CallGuest(ctx, base, sub_82527188, {ctx.r5.u32});
    if (const u32 scene = FindScene(ctx, base, kPauseCategoryScene)) {
      REXLOG_INFO("pc settings: opened from the pause menu (player {})", static_cast<i32>(g_pause_player));
      CallGuest(ctx, base, sub_8251CCF0, {scene, 0, g_pause_player});
    }
    return;
  }
  __imp__sub_8217B6A0(ctx, base);
}
