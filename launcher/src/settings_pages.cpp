#include "settings_pages.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include <toml++/toml.hpp>

namespace {

float S(float v) { return v * g_ui.s; }

}  // namespace

bool SameText(const std::string& a, const std::string& b) {
  char* end_a = nullptr;
  char* end_b = nullptr;
  const double da = std::strtod(a.c_str(), &end_a);
  const double db = std::strtod(b.c_str(), &end_b);
  if (!a.empty() && !b.empty() && *end_a == '\0' && *end_b == '\0') {
    return da == db;
  }
  return a == b;
}

const KeyBind kKeyBinds[17] = {
    {"hid.keybind_lstick_up", "Move up"},
    {"hid.keybind_lstick_down", "Move down"},
    {"hid.keybind_lstick_left", "Move left"},
    {"hid.keybind_lstick_right", "Move right"},
    {"hid.keybind_right_trigger|hid.keybind_left_trigger", "Sprint (RT / LT)"},
    {"hid.keybind_a", "Jump / Hurdle (A)"},
    {"hid.keybind_b", "Dive / Tackle (B)"},
    {"hid.keybind_x", "Shoulder barge (X)"},
    {"hid.keybind_y", "Slide (Y)"},
    {"hid.keybind_left_shoulder|hid.keybind_right_shoulder", "Showboat (LB / RB)"},
    {"hid.keybind_left_shoulder&hid.keybind_right_shoulder", "Super showboat (LB + RB)"},
    {"hid.keybind_rstick_up&left", "Juke left"},
    {"hid.keybind_rstick_up&right", "Juke right"},
    {"hid.keybind_rstick_down&left", "Spin left"},
    {"hid.keybind_rstick_down&right", "Spin right"},
    {"hid.keybind_start", "Pause (Start)"},
    {"hid.keybind_back", "Back"},
};

const std::vector<std::string>& UnlistedKeySettings() {
  static const std::vector<std::string> kNames = {
      "hid.keybind_lstick_press", "hid.keybind_rstick_press", "hid.keybind_dpad_up",    "hid.keybind_dpad_down",
      "hid.keybind_dpad_left",    "hid.keybind_dpad_right",   "hid.keybind_guide"};
  return kNames;
}

namespace {

const std::string kRightStick = "hid.keybind_rstick_";

std::vector<std::string> KeyList(const std::string& keys) {
  std::vector<std::string> out;
  for (size_t start = 0; start <= keys.size();) {
    const size_t end = std::min(keys.find(',', start), keys.size());
    std::string key = keys.substr(start, end - start);
    key.erase(0, key.find_first_not_of(' '));
    key.erase(key.find_last_not_of(' ') + 1);
    if (!key.empty() && std::find(out.begin(), out.end(), key) == out.end()) out.push_back(key);
    start = end + 1;
  }
  return out;
}

std::string JoinKeys(const std::vector<std::string>& keys) {
  std::string out;
  for (const std::string& key : keys) out += (out.empty() ? "" : ",") + key;
  return out;
}

bool HasKey(const std::vector<std::string>& keys, const std::string& key) {
  return std::find(keys.begin(), keys.end(), key) != keys.end();
}

}  // namespace

std::vector<std::string> BindingSettings(const std::string& binding) {
  const size_t at = binding.find_first_of("&|");
  if (at == std::string::npos) return {binding};
  const std::string second = binding.substr(at + 1);
  return {binding.substr(0, at), second.starts_with("hid.") ? second : kRightStick + second};
}

std::string KeysOf(const GameConfig& config, const std::string& binding) {
  const auto settings = BindingSettings(binding);
  if (settings.size() == 1) return config.Get(binding);
  const auto a = KeyList(config.Get(settings[0])), b = KeyList(config.Get(settings[1]));
  std::vector<std::string> out;
  if (binding.find('&') != std::string::npos) {
    for (const std::string& key : a)
      if (HasKey(b, key)) out.push_back(key);
  } else {  // in turns, so that writing them back (KeyChanges) keeps each where it was
    for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
      if (i < a.size() && !HasKey(b, a[i])) out.push_back(a[i]);
      if (i < b.size() && !HasKey(a, b[i])) out.push_back(b[i]);
    }
  }
  return JoinKeys(out);
}

std::vector<std::pair<std::string, std::string>> KeyChanges(const GameConfig& config, const std::string& binding,
                                                            const std::string& keys) {
  const auto settings = BindingSettings(binding);
  if (settings.size() == 1) return {{binding, keys}};
  std::vector<std::string> group = settings;  // the settings whose keys must not overlap by accident
  if (binding.starts_with(kRightStick))
    group = {kRightStick + "up", kRightStick + "down", kRightStick + "left", kRightStick + "right"};
  const bool both = binding.find('&') != std::string::npos;
  const auto before = KeyList(KeysOf(config, binding)), after = KeyList(keys);
  std::vector<std::pair<std::string, std::string>> out;
  for (const std::string& setting : group) {
    std::vector<std::string> now;
    if (setting == settings[0] || setting == settings[1]) {
      for (size_t i = 0; i < after.size(); ++i)  // either: the second key goes to the second setting
        if (both || (i == 1) == (setting == settings[1])) now.push_back(after[i]);
    }
    for (const std::string& key : KeyList(config.Get(setting)))
      if (!HasKey(before, key) && !HasKey(after, key)) now.push_back(key);
    out.emplace_back(setting, JoinKeys(now));
  }
  return out;
}

void LauncherSettings::Load(const std::filesystem::path& file) {
  try {
    const toml::table t = toml::parse_file(file.string());
    close_on_launch = t["close_on_launch"].value_or(false);
    extra_args = t["extra_args"].value_or(std::string());
  } catch (...) {
  }
}

bool LauncherSettings::Save(const std::filesystem::path& file) const {
  toml::table t;
  t.insert("close_on_launch", close_on_launch);
  t.insert("extra_args", extra_args);
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file);
  out << "# Backbreaker launcher settings (not read by the game)\n" << t << "\n";
  return static_cast<bool>(out);
}

const std::vector<std::string>& SettingsPages::Tabs() {
  static const std::vector<std::string> kTabs = {"Graphics", "Audio",        "Gameplay", "Controls",
                                                 "Keyboard", "Gamepad",      "Split-screen", "Network",
                                                 "Advanced", "Profiles",     "Achievements"};
  return kTabs;
}

SettingsPages::SettingsPages(SettingsHost& host) : host_(host), config_(host.Config()) {}

void SettingsPages::OpenTab(int tab, int row) {
  tab_ = std::clamp(tab, 0, static_cast<int>(Tabs().size()) - 1);
  focus_[tab_] = row;
}

void SettingsPages::SetStatus(const std::string& text) {
  status_ = text;
  status_time_ = host_.Ticks();
}

void SettingsPages::Save() {
  // What the file said before this save, to tell the host what changed.
  GameConfig before{config_.file()};
  std::string err;
  before.Load(err);
  std::vector<std::string> changed;
  for (const std::string& name : GameConfig::KnownNames()) {
    if (!SameText(before.Get(name), config_.Get(name))) changed.push_back(name);
  }
  if (config_.Save(err)) {
    SetStatus("Saved");
    error_.clear();
    host_.OnSaved(changed);
  } else {
    error_ = err;
  }
}

std::string SettingsPages::DefaultOf(const char* name) {
  // Get() falls back to the default once the key is gone, so read it from an empty config.
  GameConfig empty{std::filesystem::path()};
  return empty.Get(name);
}

void SettingsPages::ResetSettings(std::initializer_list<const char*> names, const char* message) {
  for (const char* name : names) config_.Set(name, DefaultOf(name));
  Save();
  SetStatus(message);
}

bool SettingsPages::SettingChoice(RowList& rows, const char* label, const char* name, std::vector<Option> options,
                                  const char* help, bool enabled) {
  const std::string current = config_.Get(name);
  int index = -1;
  for (size_t i = 0; i < options.size(); ++i) {
    if (SameText(options[i].value, current)) index = static_cast<int>(i);
  }
  if (index < 0) {
    options.insert(options.begin(), {current, "Custom (" + current + ")"});
    index = 0;
  }
  std::vector<std::string> labels;
  for (const Option& o : options) labels.push_back(o.label);
  if (rows.Choice(label, labels, &index, help, enabled)) {
    config_.Set(name, options[index].value);
    Save();
    return true;
  }
  return false;
}

bool SettingsPages::SettingToggle(RowList& rows, const char* label, const char* name, const char* help) {
  bool v = config_.GetBool(name);
  if (rows.Toggle(label, &v, help)) {
    config_.SetBool(name, v);
    Save();
    return true;
  }
  return false;
}

void SettingsPages::DrawFooter(const std::vector<std::pair<const char*, const char*>>& hints) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  ImVec2 pos(S(34.0f), size.y - S(50.0f));
  for (const auto& [key, label] : hints) {
    KeyHint(list, pos, key, label);
  }
  // Messages in the middle: errors stay, "Saved" fades.
  const float msg_x = pos.x + S(20.0f);
  if (!error_.empty()) {
    DrawText(list, ImVec2(msg_x, pos.y + S(3.0f)), fsize::kSmall, theme::kBad, error_.c_str());
  } else if (!status_.empty() && host_.Ticks() < status_time_ + 2500) {
    DrawText(list, ImVec2(msg_x, pos.y + S(3.0f)), fsize::kSmall, theme::kGood, status_.c_str());
  }
  // Controller status on the right.
  const bool pad = host_.HasController();
  const char* text = pad ? "Controller connected" : "No controller";
  const ImVec2 ts = TextSize(fsize::kSmall, text);
  const float x = size.x - S(32.0f) - ts.x;
  list->AddCircleFilled(ImVec2(x - S(14.0f), pos.y + S(13.0f)), S(5.0f), pad ? theme::kGood : theme::kTextDim);
  DrawText(list, ImVec2(x, pos.y + S(13.0f) - ts.y * 0.5f), fsize::kSmall, theme::kTextDim, text);
}

// "< Back" and the title. True when Back was chosen.
bool SettingsPages::DrawHeader(const char* title) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 pos(S(26.0f), S(16.0f));
  const ImVec2 back_size = TextSize(fsize::kBody - 1.0f, "<  Back");
  ImGui::SetCursorScreenPos(pos);
  const bool clicked = ImGui::InvisibleButton("##back", ImVec2(back_size.x + S(12.0f), S(32.0f)));
  DrawText(list, ImVec2(pos.x + S(4.0f), pos.y + (S(32.0f) - back_size.y) * 0.5f), fsize::kBody - 1.0f,
           ImGui::IsItemHovered() ? theme::kText : IM_COL32(200, 210, 228, 255), "<  Back");
  const ImVec2 ts = TextSize(fsize::kBody + 1.0f, title);
  DrawText(list, ImVec2(S(156.0f), pos.y + (S(32.0f) - ts.y) * 0.5f), fsize::kBody + 1.0f, theme::kText, title);
  return (clicked || g_ui.nav.back) && !Capturing();
}

bool SettingsPages::DrawAchievementsPage() {
  if (DrawHeader("Backbreaker: Vengeance")) return true;
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float width = std::min(size.x - S(60.0f), S(1080.0f)), left = (size.x - width) * 0.5f;
  const ImVec2 panel_min(left, S(63.0f)), panel_max(left + width, size.y - S(72.0f));
  list->AddRectFilled(panel_min, panel_max, theme::kPanel, S(22.0f));
  list->AddRect(panel_min, panel_max, theme::kPanelBorder, S(22.0f), 0, std::max(1.0f, S(1.0f)));
  DrawText(list, ImVec2(panel_min.x + S(44.0f), panel_min.y + S(22.0f)), fsize::kTitle, theme::kText, "Achievements");
  const float top = panel_min.y + S(78.0f);
  ImGui::SetCursorScreenPos(ImVec2(panel_min.x + S(40.0f), top));
  constexpr int kTab = 10;
  rows_[kTab].Begin("rows", &focus_[kTab], ImVec2(width - S(80.0f), panel_max.y - S(22.0f) - top));
  DrawAchievementRows(rows_[kTab]);
  rows_[kTab].End();
  DrawFooter({{"Up", ""}, {"Down", "Scroll"}, {host_.HasController() ? "B" : "Esc", "Back to game"}});
  return false;
}

bool SettingsPages::Draw(const char* title) {
  if (!lists_loaded_) {
    monitors_ = host_.Monitors();
    gpus_ = host_.VideoDevices();
    lists_loaded_ = true;
  }
  if (!launcher_settings_loaded_) {
    launcher_settings_.Load(host_.LauncherSettingsFile());
    launcher_settings_loaded_ = true;
  }
  if (DrawHeader(title)) return true;
  const std::vector<std::string>& tabs = Tabs();
  const int tab_count = static_cast<int>(tabs.size());
  if (g_ui.nav.tab_prev) tab_ = (tab_ + tab_count - 1) % tab_count;
  if (g_ui.nav.tab_next) tab_ = (tab_ + 1) % tab_count;
  TabList("tabs", tabs, &tab_, ImVec2(S(20.0f), S(70.0f)), S(272.0f));

  const ImVec2 size = ImGui::GetIO().DisplaySize;
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 panel_min(S(315.0f), S(63.0f));
  const ImVec2 panel_max(size.x - S(16.0f), size.y - S(72.0f));
  list->AddRectFilled(panel_min, panel_max, theme::kPanel, S(22.0f));
  list->AddRect(panel_min, panel_max, theme::kPanelBorder, S(22.0f), 0, std::max(1.0f, S(1.0f)));
  DrawText(list, ImVec2(panel_min.x + S(44.0f), panel_min.y + S(22.0f)), fsize::kTitle, theme::kText,
           tabs[tab_].c_str());

  float top = panel_min.y + S(78.0f);
  const char* notice = nullptr;
  if (!host_.InGame() && host_.GameRunning()) notice = "The game is running: changes apply the next time it starts.";
  if (host_.InGame() && host_.RestartPending())
    notice = "Some changes apply after a restart (Advanced > Restart game).";
  if (notice) {
    DrawText(list, ImVec2(panel_min.x + S(44.0f), top - S(6.0f)), fsize::kSmall, theme::kWarn, notice);
    top += S(24.0f);
  }
  const float panel_w = panel_max.x - panel_min.x;
  const float rows_w = std::min(panel_w * 0.64f, S(860.0f));
  const ImVec2 rows_min(panel_min.x + S(40.0f), top);
  const ImVec2 rows_size(rows_w, panel_max.y - S(22.0f) - top);
  const float help_x = rows_min.x + rows_w + S(26.0f);
  list->AddLine(ImVec2(help_x - S(12.0f), panel_min.y + S(24.0f)), ImVec2(help_x - S(12.0f), panel_max.y - S(24.0f)),
                theme::kRowLine, std::max(1.0f, S(1.0f)));

  ImGui::SetCursorScreenPos(rows_min);
  RowList& rows = rows_[tab_];
  rows.Begin("rows", &focus_[tab_], rows_size);
  switch (tab_) {
    case 0: DrawGraphicsRows(rows); break;
    case 1: DrawAudioRows(rows); break;
    case 2: DrawGameplayRows(rows); break;
    case 3: DrawControlsRows(rows); break;
    case 4: DrawKeyboardRows(rows); break;
    case 5: DrawGamepadRows(rows); break;
    case 6: DrawSplitScreenRows(rows); break;
    case 7: DrawNetworkRows(rows); break;
    case 8: DrawAdvancedRows(rows); break;
    case 9: DrawProfileRows(rows); break;
    case 10: DrawAchievementRows(rows); break;
    default: break;
  }
  rows.End();

  // Help for the focused row in the right column.
  const float help_w = panel_max.x - S(32.0f) - help_x;
  if (help_w > S(120.0f) && !rows.FocusedHelp().empty()) {
    ImGui::SetCursorScreenPos(ImVec2(help_x, top + S(8.0f)));
    ImGui::PushFont(g_ui.font, S(fsize::kBody - 2.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(176, 188, 210, 255));
    ImGui::PushTextWrapPos(help_x + help_w);
    ImGui::TextUnformatted(rows.FocusedHelp().c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }

  if (host_.InGame())
    DrawFooter({{"Q", ""}, {"E", "Tabs"}, {"Enter", "Select"}, {"Esc", "Back to game"}, {"F1", "Close"}});
  else
    DrawFooter({{"Q", ""}, {"E", "Tabs"}, {"Enter", "Select"}, {"Esc", "Back"}});
  return false;
}

// ---- Graphics -------------------------------------------------------------------------------

void SettingsPages::DrawGraphicsRows(RowList& rows) {
  SettingChoice(rows, "Language", "kernel.user_language",
                {{"0", "Auto (system)"}, {"1", "English"}, {"2", "Japanese"}, {"3", "German"}, {"4", "French"},
                 {"5", "Spanish"}, {"6", "Italian"}, {"7", "Korean"}, {"8", "Chinese (Traditional)"},
                 {"9", "Portuguese"}, {"10", "Chinese (Simplified)"}, {"11", "Polish"}, {"12", "Russian"}},
                "The language the game is told the console uses. Not tested: a language the game has no "
                "text for falls back to English. Applies at the next start of the game.");

  // Display mode: two settings.
  const bool fullscreen = config_.GetBool("ui.fullscreen");
  const bool exclusive = config_.GetBool("ui.fullscreen_exclusive");
  int mode = fullscreen ? (exclusive ? 2 : 1) : 0;
  if (rows.Choice("Display mode", {"Windowed", "Fullscreen", "Fullscreen (exclusive)"}, &mode,
                  "Fullscreen covers the chosen monitor with a borderless window (recommended). "
                  "Exclusive asks the compositor for direct control of the screen.")) {
    config_.SetBool("ui.fullscreen", mode != 0);
    config_.SetBool("ui.fullscreen_exclusive", mode == 2);
    Save();
  }

  // Window size: only for windowed mode.
  const int ww = config_.GetInt("ui.window_width");
  const int wh = config_.GetInt("ui.window_height");
  if (mode != 0) {
    rows.Info("Window size", "Fills the screen", nullptr);
  } else {
    static const int kSizes[][2] = {{0, 0},       {1280, 720},  {1600, 900}, {1920, 1080},
                                    {2560, 1440}, {3440, 1440}, {3840, 2160}};
    std::vector<std::string> labels;
    int index = -1;
    for (int i = 0; i < 7; ++i) {
      labels.push_back(i == 0 ? std::string("Default (1280x720)")
                              : std::to_string(kSizes[i][0]) + "x" + std::to_string(kSizes[i][1]));
      if (kSizes[i][0] == ww && kSizes[i][1] == wh) index = i;
    }
    if (index < 0) {
      labels.insert(labels.begin(), "Custom (" + std::to_string(ww) + "x" + std::to_string(wh) + ")");
    }
    int shown = index < 0 ? 0 : index;
    const int offset = index < 0 ? 1 : 0;
    if (rows.Choice("Window size", labels, &shown, "Size of the game window in windowed mode.")) {
      const int pick = shown - offset;
      if (pick >= 0) {
        config_.SetInt("ui.window_width", kSizes[pick][0]);
        config_.SetInt("ui.window_height", kSizes[pick][1]);
        Save();
      }
    }
  }

  std::vector<Option> monitors = {{"0", "Follow mouse cursor"}};
  for (const Option& m : monitors_) monitors.push_back(m);
  const int saved_monitor = config_.GetInt("ui.monitor");
  if (saved_monitor > static_cast<int>(monitors_.size())) {
    monitors.push_back({std::to_string(saved_monitor), std::to_string(saved_monitor) + ": not connected"});
  }
  SettingChoice(rows, "Monitor", "ui.monitor", monitors,
                "Which screen the game opens on. 'Follow mouse cursor' opens it on the screen the mouse "
                "is on. Numbers are in the order the game sees the displays.");

  std::vector<Option> gpus = {{"-1", "Auto (fastest)"}};
  for (size_t i = 0; i < gpus_.size(); ++i) gpus.push_back({std::to_string(i), gpus_[i]});
  SettingChoice(rows, "Video device", "gpu.vulkan.device", gpus,
                "The graphics card the game renders on (Vulkan). Auto picks the best one. Applies at the "
                "next start of the game.");

  SettingChoice(rows, "Aspect ratio", "backbreaker.aspect_ratio",
                {{"16:9", "16:9 (original)"}, {"21:9", "21:9 ultrawide"}, {"32:9", "32:9 super ultrawide"}},
                "The shape of the picture the game renders. Ultrawide shows more of the field at the sides "
                "instead of stretching (the 3D view is widened; menus and HUD keep their layout). 21:9 is "
                "verified on a 3440x1440 screen. Applies at the next start of the game.");

  SettingChoice(rows, "Bars", "gpu.xenos.present_letterbox",
                {{"true", "Keep shape (black bars)"}, {"false", "Stretch to fill"}},
                "When the picture's shape does not match the screen (for example 16:9 on an ultrawide), "
                "keep its shape with black bars, or stretch it to fill.");

  // Render resolution: x and y scale together.
  const int scale = config_.GetInt("gpu.resolution_scale_x");
  std::vector<std::string> res = {"1280x720 (1x)", "2560x1440 (2x)", "3840x2160 (3x)"};
  int res_index = scale - 1;
  int res_offset = 0;
  if (res_index < 0 || res_index > 2) {
    res.insert(res.begin(), std::to_string(1280 * scale) + "x" + std::to_string(720 * scale) + " (" +
                                std::to_string(scale) + "x, too high)");
    res_index = 0;
    res_offset = 1;
  }
  if (rows.Choice("Render resolution", res, &res_index,
                  "The resolution the game draws at internally (its original is 1280x720). 2x is sharp and "
                  "verified. 3x is experimental. 4x breaks level loading, so it is not offered. Applies at "
                  "the next start of the game.")) {
    const int pick = res_index - res_offset;
    if (pick >= 0) {
      config_.SetInt("gpu.resolution_scale_x", pick + 1);
      config_.SetInt("gpu.resolution_scale_y", pick + 1);
      Save();
    }
  }

  // FPS limit: vsync + vblank rate (the game presents every 2 vblanks, so fps = vblank_rate / 2).
  const bool vsync = config_.GetBool("gpu.vsync");
  const int fps = static_cast<int>(config_.GetFloat("gpu.vblank_rate") / 2.0 + 0.5);
  static const int kFps[] = {30, 60, 90, 120, 144};
  std::vector<std::string> fps_labels = {"30", "60", "90", "120", "144", "Unlimited"};
  int fps_index = -1;
  if (!vsync) {
    fps_index = 5;
  } else {
    for (int i = 0; i < 5; ++i) {
      if (kFps[i] == fps) fps_index = i;
    }
  }
  int fps_offset = 0;
  if (fps_index < 0) {
    fps_labels.insert(fps_labels.begin(), std::to_string(fps) + " (custom)");
    fps_index = 0;
    fps_offset = 1;
  }
  if (rows.Choice("FPS limit", fps_labels, &fps_index,
                  "30 is the default and the recommended setting: the game animates players 30 times a "
                  "second, so above 30 the camera moves more often than the players and they appear to "
                  "shake or step. For a smoother picture keep 30 and turn on Frame generation (shown at 60). "
                  "Rates that do not divide your monitor's refresh rate need variable refresh (VRR) to look "
                  "even. Unlimited can break texture streaming and intro videos.")) {
    const int pick = fps_index - fps_offset;
    if (pick == 5) {
      config_.SetBool("gpu.vsync", false);
    } else if (pick >= 0) {
      config_.SetBool("gpu.vsync", true);
      config_.Set("gpu.vblank_rate", std::to_string(kFps[pick] * 2));
    }
    Save();
  }

  if (!vsync || fps > 30) {
    rows.Warning("Warning: above 30 fps", "Players will shake / step");
  }

  bool vsync_toggle = vsync;
  if (rows.Toggle("Vertical sync", &vsync_toggle,
                  "Wait for the screen before showing each frame. Off is the same as an unlimited FPS "
                  "limit.")) {
    config_.SetBool("gpu.vsync", vsync_toggle);
    Save();
  }

  SettingChoice(rows, "Anisotropic filtering", "gpu.anisotropic_override",
                {{"-1", "Game default"}, {"0", "Off"}, {"1", "1x"}, {"2", "2x"}, {"3", "4x"}, {"4", "8x"},
                 {"5", "16x"}},
                "Keeps textures sharp at steep angles, such as the field towards the horizon. 16x costs "
                "very little on a modern GPU.");

#ifndef _WIN32  // afmf-linux is a Linux Vulkan layer
  if (host_.AfmfInstalled()) {
    SettingToggle(rows, "Frame generation (AFMF)", "backbreaker.frame_generation",
                  "Adds a generated frame between every two real ones (afmf-linux, 2x). Best with FPS limit "
                  "30: the players then move smoothly at 60 shown frames. At higher limits the game repeats "
                  "poses, so it helps less. Adds a little input lag and may smear the HUD. Applies at the "
                  "next start of the game.");
  } else {
    rows.Info("Frame generation (AFMF)", "afmf-linux not installed", nullptr);
  }
#endif

  SettingChoice(rows, "FPS counter", "backbreaker.perf_overlay",
                {{"off", "Off"}, {"minimal", "Minimal (fps)"}, {"detailed", "Detailed (fps, frame time)"},
                 {"full", "Full (graph and settings)"}},
                "A small performance overlay in the top-left corner of the game.");

  SettingChoice(rows, "In-game menu theme", "backbreaker.menu_theme",
                {{"navy", "Navy (like this launcher)"}, {"dark", "Dark (ImGui DarkStyle)"}},
                "The look of the FPS counter and the game's other small panels. Dark is the \"DarkStyle\" "
                "shared in Dear ImGui's style thread (github.com/ocornut/imgui/issues/707).");

  SettingChoice(rows, "Anti-aliasing", "gpu.xenos.swap_post_effect",
                {{"none", "Off"}, {"fxaa", "FXAA"}, {"fxaa_extreme", "FXAA (extreme)"}},
                "Smooths jagged edges after the frame is drawn. FXAA is verified.");

  if (rows.Action("Restore defaults", "Reset graphics",
                  "Puts every graphics setting on this page back to the game's default (30 fps, 1x, "
                  "fullscreen).")) {
    ResetSettings({"kernel.user_language", "ui.fullscreen", "ui.fullscreen_exclusive", "ui.window_width",
                   "ui.window_height", "ui.monitor", "gpu.vulkan.device", "gpu.xenos.present_letterbox",
                   "backbreaker.aspect_ratio", "gpu.resolution_scale_x", "gpu.resolution_scale_y", "gpu.vsync",
                   "gpu.vblank_rate", "gpu.anisotropic_override", "gpu.xenos.swap_post_effect",
                   "backbreaker.perf_overlay", "backbreaker.frame_generation", "backbreaker.menu_theme"},
                  "Graphics settings reset");
  }
}

// ---- Audio, Gameplay, Controls ----------------------------------------------------------------

void SettingsPages::DrawAudioRows(RowList& rows) {
  std::vector<Option> volume;
  for (int pct = 0; pct <= 200; pct += 10) {
    char value[16];
    std::snprintf(value, sizeof(value), "%.1f", pct / 100.0);
    volume.push_back({value, std::to_string(pct) + "%"});
  }
  SettingChoice(rows, "Volume", "apu.gain", volume,
                "Overall game volume. 100% is the game's own level; above 100% can clip.");
  SettingToggle(rows, "Mute", "apu.mute", "Silences the game.");
  SettingToggle(rows, "Mute when in background", "apu.mute_unfocused",
                "Silences the game while its window is not focused.");
}

void SettingsPages::DrawGameplayRows(RowList& rows) {
  SettingChoice(rows, "Field of view", "backbreaker.fov",
                {{"0.75", "0.75x (zoomed in)"}, {"0.85", "0.85x"}, {"1", "1x (original)"}, {"1.1", "1.1x"},
                 {"1.2", "1.2x"}, {"1.3", "1.3x"}, {"1.4", "1.4x"}, {"1.5", "1.5x (widest)"}},
                "How much of the field the gameplay and replay camera shows. Higher zooms out. Menus are "
                "not affected. Applies at once.");

  SettingToggle(rows, "Camera smoothing (experimental)", "backbreaker.camera_smoothing",
                "The game moves its camera only 30 times a second. This blends the camera between those "
                "updates, so turning looks smooth at 60 fps and above. Experimental: players still move "
                "30 times a second, so your player shakes slightly on screen. Applies at once.");

  if (rows.Action("Restore defaults", "Reset gameplay", "Puts the gameplay settings back to the original.")) {
    ResetSettings({"backbreaker.fov", "backbreaker.camera_smoothing"}, "Gameplay settings reset");
  }
}

void SettingsPages::DrawControlsRows(RowList& rows) {
  SettingChoice(rows, "Button prompts", "backbreaker.button_prompts",
                {{"original", "Original (Xbox 360)"}, {"xbox", "Xbox (modern)"}, {"playstation", "PlayStation"},
                 {"switch", "Switch"}, {"keyboard", "Keyboard (your keys)"}},
                "The button icons the game shows. PlayStation shows cross, circle, square, triangle and "
                "L1/R1/L2/R2; Switch shows its letters in the same positions (the bottom button is B). "
                "Keyboard shows the keys you set on the Keyboard page. Built from the game's own images "
                "when the game starts.");
  SettingToggle(rows, "Vibration", "hid.vibration", "Lets the game rumble your controller.");
  SettingToggle(rows, "Guide button to the game", "hid.guide_button",
                "Passes the Xbox guide button on to the game. Off: the button does nothing in game.");
  SettingToggle(rows, "Input in the background", "hid.background_input",
                "Lets the controller drive the game while its window is not focused.");
  SettingToggle(rows, "All controllers are player 1", "hid.shared_pads",
                "Every connected controller controls player 1. Handy when a second pad should not "
                "become player 2. Applies at the next start of the game.");
  if (rows.Action("Restore defaults", "Reset controls", "Puts the settings on this page back to the original.")) {
    ResetSettings({"backbreaker.button_prompts", "hid.vibration", "hid.guide_button", "hid.background_input",
                   "hid.shared_pads"},
                  "Control settings reset");
  }
}

// ---- Keyboard ---------------------------------------------------------------------------------

// The simple keyboard layout designed for Backbreaker's moves (from the in-game controls screen:
// LS move, RT sprint, A jump, X barge, B tackle, Y slide, LB/RB showboat, LB+RB super showboat,
// RS up-left/up-right juke, RS down-left/down-right spin). One key on two stick directions gives a
// diagonal, so Q/E juke and Z/X spin. The mouse does not move the right stick here (mouse wobble
// would trigger jukes); the buttons are used instead.
const std::vector<std::pair<const char*, const char*>>& SimpleKeyboardLayout() {
  static const std::vector<std::pair<const char*, const char*>> kLayout = {
      {"hid.keybind_lstick_up", "W"},           {"hid.keybind_lstick_down", "S"},
      {"hid.keybind_lstick_left", "A"},         {"hid.keybind_lstick_right", "D"},
      {"hid.keybind_right_trigger", "Shift"},   {"hid.keybind_left_trigger", "G"},
      {"hid.keybind_a", "Space,Return"},        {"hid.keybind_x", "LMB,R"},
      {"hid.keybind_b", "RMB,F,Backspace"},     {"hid.keybind_y", "C,Control"},
      {"hid.keybind_left_shoulder", "1,3"},     {"hid.keybind_right_shoulder", "2,3"},
      {"hid.keybind_rstick_up", "Q,E"},         {"hid.keybind_rstick_down", "Z,X"},
      {"hid.keybind_rstick_left", "Q,Z"},       {"hid.keybind_rstick_right", "E,X"},
      {"hid.keybind_start", "Escape,Tab"},      {"hid.keybind_back", "V"},
      {"hid.keybind_dpad_up", "Up"},            {"hid.keybind_dpad_down", "Down"},
      {"hid.keybind_dpad_left", "Left"},        {"hid.keybind_dpad_right", "Right"},
      {"hid.keybind_lstick_press", ""},         {"hid.keybind_rstick_press", ""},
      {"hid.keybind_guide", ""},
      {"hid.mnk_mode", "true"},                 {"hid.mnk_mouse", "false"},
  };
  return kLayout;
}

void SettingsPages::ApplySimpleKeyboardLayout() {
  for (const auto& [name, value] : SimpleKeyboardLayout()) config_.Set(name, value);
  Save();
  SetStatus("Backbreaker keyboard layout set");
}

void SettingsPages::SetKeys(const char* binding, const std::string& keys) {
  for (const auto& [name, value] : KeyChanges(config_, binding, keys)) config_.Set(name, value);
  Save();
}

void SettingsPages::FinishCapture(const std::string& key_name) {
  if (!capture_) return;
  error_.clear();
  std::string value = key_name;
  if (capture_add_) {
    const std::string current = KeysOf(config_, capture_);
    if (!current.empty()) value = current + "," + key_name;
  }
  SetKeys(capture_, value);
  capture_ = nullptr;
  ignore_accept_until_ = host_.Ticks() + 200;  // the bound key must not also press the row
}

void SettingsPages::CancelCapture() {
  capture_ = nullptr;
  SetStatus("Binding unchanged");
  ignore_accept_until_ = host_.Ticks() + 200;
}

void SettingsPages::DrawKeyboardRows(RowList& rows) {
  if (rows.Action("Simple layout", "Use Backbreaker layout",
                  "Sets keys made for this game: WASD move, Shift sprint, Space jump, left mouse or R "
                  "barge, right mouse or F tackle, C or Ctrl slide, Q/E juke left/right, Z/X spin "
                  "left/right, 1 or 2 showboat, 3 super showboat, Esc pause, arrow "
                  "keys in menus, Enter confirm, Backspace back. Turns keyboard play on and mouse-look off. "
                  "Each key can still be changed below.") &&
      !Capturing()) {
    ApplySimpleKeyboardLayout();
  }
  SettingToggle(rows, "Keyboard and mouse as a controller", "hid.mnk_mode",
                "Plays with keyboard and mouse: the keys below press the pad's buttons and sticks. A real "
                "controller keeps working too. Backbreaker is made for a pad; this is for when none is around.");
  SettingToggle(rows, "Mouse moves the right stick", "hid.mnk_mouse",
                "Moving the mouse tilts the right stick (the jukes and the camera). The mouse is captured "
                "while the game has focus.");
  SettingChoice(rows, "Mouse sensitivity", "hid.mnk_sensitivity",
                {{"0.25", "0.25x"}, {"0.5", "0.5x"}, {"0.75", "0.75x"}, {"1", "1x (default)"}, {"1.5", "1.5x"},
                 {"2", "2x"}, {"3", "3x"}, {"4", "4x"}},
                "How far the right stick tilts for a mouse movement.");
  const bool waiting_any = capture_ != nullptr;
  for (const KeyBind& bind : kKeyBinds) {
    const bool waiting = capture_ == bind.setting;
    std::string keys = KeysOf(config_, bind.setting);
    if (keys.empty()) keys = "(none)";
    for (char& c : keys)
      if (c == ',') c = '/';
    const std::string shown = waiting ? "Press a key..." : keys;
    if (rows.Action(bind.label, shown.c_str(),
                    "Enter: replace with the next key or mouse button you press (Esc cancels). Right "
                    "arrow: add a second key. Left arrow: clear. Hold Shift/Ctrl/Alt for a combination.") &&
        !waiting_any && host_.Ticks() > ignore_accept_until_) {
      capture_ = bind.setting;
      capture_add_ = false;
    }
    if (rows.LastRowFocused() && !waiting_any) {
      if (g_ui.nav.right) {
        capture_ = bind.setting;
        capture_add_ = true;
      } else if (g_ui.nav.left) {
        SetKeys(bind.setting, "");
      }
    }
  }
  if (rows.Action("Restore defaults", "Reset keys", "Puts every key binding back to the original layout.") &&
      !waiting_any) {
    for (const KeyBind& bind : kKeyBinds)
      for (const std::string& name : BindingSettings(bind.setting)) config_.Set(name, DefaultOf(name.c_str()));
    for (const std::string& name : UnlistedKeySettings()) config_.Set(name, DefaultOf(name.c_str()));
    ResetSettings({"hid.mnk_mode", "hid.mnk_mouse", "hid.mnk_sensitivity"}, "Keyboard settings reset");
  }
}

// ---- Gamepad, Split-screen --------------------------------------------------------------------

void SettingsPages::DrawGamepadRows(RowList& rows) {
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  if (count == 0) rows.Info("Connected controllers", "None found", nullptr);
  for (int i = 0; i < count; ++i) {
    const char* name = SDL_GetGamepadNameForID(ids[i]);
    const std::string label = "Controller " + std::to_string(i + 1);
    rows.Info(label.c_str(), name ? name : "Unknown controller", nullptr);
  }
  SDL_free(ids);
  const std::vector<Option> deadzones = {{"0", "Off (default)"}, {"0.05", "5%"}, {"0.1", "10%"},
                                         {"0.15", "15%"},        {"0.2", "20%"}, {"0.25", "25%"},
                                         {"0.3", "30%"}};
  SettingChoice(rows, "Left stick deadzone", "hid.left_stick_deadzone", deadzones,
                "Ignores small left-stick movements. Raise it if your player creeps without you touching the "
                "stick (a worn controller).");
  SettingChoice(rows, "Right stick deadzone", "hid.right_stick_deadzone", deadzones,
                "Ignores small right-stick movements (jukes and spins). Raise it if moves trigger on their own.");
  SettingToggle(rows, "Vibration", "hid.vibration", "Lets the game rumble your controller.");
  if (rows.Action("Restore defaults", "Reset gamepad", "Puts the deadzones and vibration back to the original.")) {
    ResetSettings({"hid.left_stick_deadzone", "hid.right_stick_deadzone", "hid.vibration"},
                  "Gamepad settings reset");
  }
}

std::vector<SettingsPages::PadEntry> SettingsPages::ConnectedPads() {
  std::vector<PadEntry> pads;
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  for (int i = 0; i < count; ++i) {
    PadEntry pad;
    char text[16];
    std::snprintf(text, sizeof(text), "%04x:%04x", SDL_GetGamepadVendorForID(ids[i]),
                  SDL_GetGamepadProductForID(ids[i]));
    pad.id = text;
    if (SDL_Gamepad* open = SDL_GetGamepadFromID(ids[i])) {
      if (const char* serial = SDL_GetGamepadSerial(open); serial && *serial) pad.id += std::string(":") + serial;
    }
    const char* name = SDL_GetGamepadNameForID(ids[i]);
    pad.name = name ? name : "Controller";
    if (const size_t slash = pad.name.find(" / "); slash != std::string::npos) pad.name.resize(slash);
    if (pad.name.size() > 26) pad.name = pad.name.substr(0, 25) + "...";
    pads.push_back(std::move(pad));
  }
  SDL_free(ids);
  // Two pads of the same model without serials: number them.
  for (size_t i = 0; i < pads.size(); ++i) {
    int same = 0;
    for (size_t j = 0; j < i; ++j) same += pads[j].name == pads[i].name;
    if (same) pads[i].name += " #" + std::to_string(same + 1);
  }
  return pads;
}

// Same rules as the game (rexglue-sdk src/hid/assignment.cpp): the keyboard on player 2-4 takes that
// player; listed pads take their players; the rest fill free players in connection order.
// Returns, per player, the index into pads (-1 none). Player 1 may also have the keyboard.
std::array<int, 4> SettingsPages::AssignPads(const std::vector<PadEntry>& pads, const std::vector<std::string>& order,
                                             int mnk_player /* 0-3, -1 = keyboard off */) {
  (void)mnk_player;
  std::array<int, 4> slot{-1, -1, -1, -1};
  std::array<bool, 4> taken{};
  std::vector<bool> placed(pads.size(), false);
  for (int player = 0; player < 4 && player < static_cast<int>(order.size()); ++player) {
    if (order[player].empty() || taken[player]) continue;
    int found = -1;
    for (int pass = 0; pass < 2 && found < 0; ++pass) {
      for (size_t i = 0; i < pads.size(); ++i) {
        if (placed[i]) continue;
        const bool match =
            pass == 0 ? pads[i].id == order[player] : pads[i].id.compare(0, 9, order[player], 0, 9) == 0;
        if (match) {
          found = static_cast<int>(i);
          break;
        }
      }
    }
    if (found >= 0) {
      slot[player] = found;
      placed[found] = true;
      taken[player] = true;
    }
  }
  for (size_t i = 0; i < pads.size(); ++i) {
    if (placed[i]) continue;
    int player = 0;
    while (player < 4 && taken[player]) ++player;
    if (player >= 4) break;
    slot[player] = static_cast<int>(i);
    taken[player] = true;
  }
  return slot;
}

std::vector<std::string> SettingsPages::SplitList(const std::string& text) {
  std::vector<std::string> out;
  std::string item;
  std::stringstream in(text);
  while (std::getline(in, item, ',')) {
    while (!item.empty() && item.front() == ' ') item.erase(0, 1);
    while (!item.empty() && item.back() == ' ') item.pop_back();
    out.push_back(item);
  }
  return out;
}

void SettingsPages::DrawSplitScreenRows(RowList& rows) {
  // Backbreaker has two local players.
  const bool shared = config_.GetBool("hid.shared_pads");
  const bool mnk = config_.GetBool("hid.mnk_mode");
  int mnk_setting = config_.GetInt("hid.mnk_player");
  if (mnk_setting != 1 && mnk_setting != 2) {  // an old 3/4 from before the game was known to be 2-player
    config_.Set("hid.mnk_player", "1");
    Save();
    mnk_setting = 1;
  }
  const int mnk_player = mnk ? mnk_setting - 1 : -1;
  const std::vector<PadEntry> pads = ConnectedPads();
  const std::array<int, 4> slot = AssignPads(pads, SplitList(config_.Get("hid.player_order")), mnk_player);

  if (shared) {
    rows.Info("Player 1", pads.empty() ? "No controller" : "Every controller", nullptr);
    rows.Info("Player 2", "Off (shared)", nullptr);
    rows.Info("Split-screen is blocked", "Turn off the option below", nullptr);
  } else {
    std::vector<std::string> options;
    for (const PadEntry& pad : pads) options.push_back(pad.name);
    const int none_option = static_cast<int>(options.size());
    for (int player = 0; player < 2; ++player) {
      const std::string label =
          "Player " + std::to_string(player + 1) + (player == mnk_player ? " (+ keyboard)" : "");
      if (player == mnk_player && slot[player] < 0) {  // no controller: the keyboard alone
        rows.Info(label.c_str(), "Keyboard and mouse", nullptr);
        continue;
      }
      int current = slot[player] >= 0 ? slot[player] : none_option;
      std::vector<std::string> shown = options;
      if (current == none_option) shown.push_back("Connect a controller");
      int chosen = current;
      if (rows.Choice(label.c_str(), shown, &chosen,
                      "Pick the controller for this player. Picking the other player's controller swaps "
                      "the two. Applies at the next start of the game.") &&
          chosen != current && chosen != none_option) {
        SetPlayer(player, chosen, pads, slot);
      }
    }
  }
  SettingToggle(rows, "Keyboard and mouse", "hid.mnk_mode",
                "Lets a player use the keyboard and mouse (keys are set on the Keyboard page).");
  bool on_p2 = mnk_setting == 2;
  if (rows.Toggle("Keyboard and mouse plays as player 2", &on_p2,
                  "Off: the keyboard plays as player 1, together with player 1's controller. On: the keyboard "
                  "plays as player 2, together with player 2's controller if there is one; without one, the "
                  "keyboard alone is player 2. Applies at the next start of the game.",
                  mnk && !shared)) {
    config_.Set("hid.mnk_player", on_p2 ? "2" : "1");
    Save();
  }
  SettingToggle(rows, "All controllers are player 1", "hid.shared_pads",
                "On: every controller drives player 1, so there is no player 2. Turn it off for split-screen. "
                "Applies at the next start of the game.");
  if (rows.Action("Player order", "Reset to automatic",
                  "Forgets the chosen order: players are numbered in the order controllers connect, and the "
                  "keyboard plays as player 1. Applies at the next start of the game.")) {
    config_.Set("hid.player_order", "");
    config_.Set("hid.mnk_player", "1");
    Save();
    SetStatus("Player order reset");
  }
  rows.Info("Second player", "Plays as a guest, no sign-in needed", nullptr);
}

// Puts a controller on a player (swapping with whoever had it) and writes hid.player_order.
void SettingsPages::SetPlayer(int player, int chosen, const std::vector<PadEntry>& pads, std::array<int, 4> slot) {
  {
    const int from = static_cast<int>(std::find(slot.begin(), slot.end(), chosen) - slot.begin());
    if (from < 4) slot[from] = slot[player];  // swap
    slot[player] = chosen;
  }
  // Write the order up to the last listed player.
  int last = -1;
  for (int p = 0; p < 4; ++p)
    if (slot[p] >= 0) last = p;
  std::string order;
  for (int p = 0; p <= last; ++p) {
    if (p) order += ",";
    if (slot[p] >= 0) order += pads[slot[p]].id;
  }
  config_.Set("hid.player_order", order);
  Save();
  SetStatus("Player order saved (applies at the next start)");
}

// ---- Network, Advanced, Profiles, Achievements ------------------------------------------------

void SettingsPages::DrawNetworkRows(RowList& rows) {
  rows.Info("Coming in a later step", "", nullptr);
  ImGui::PushFont(g_ui.font, S(fsize::kBody - 1.0f));
  ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(160, 172, 196, 255));
  ImGui::Dummy(ImVec2(1.0f, S(10.0f)));
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - S(20.0f));
  ImGui::TextUnformatted("Planned last: LAN or online play to replace Xbox Live. A research project.");
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

void SettingsPages::DrawAdvancedRows(RowList& rows) {
  const bool in_game = host_.InGame();
  const bool running = host_.GameRunning();
  rows.Info("Game", running ? (host_.Closing() ? "Closing..." : "Running") : "Not running", nullptr);
  if (in_game) {
    if (rows.Action("Restart the game", "Restart game",
                    "Closes and starts the game again, so settings that need a restart apply. Unsaved "
                    "progress is lost.")) {
      host_.RestartGame();
    }
    if (rows.Action("Close the game", "Quit game", "Quits the game. Unsaved progress is lost.")) {
      host_.CloseGame();
    }
  } else if (rows.Action("Close the game", running ? "Close game" : "Not running",
                         "Closes the game when it is stuck, frozen or crashed but still open. It is asked to "
                         "quit first; if it is still there after 3 seconds it is killed. Unsaved progress is "
                         "lost.") &&
             running && !host_.Closing()) {
    host_.CloseGame();
  }
  bool close_on_launch = launcher_settings_.close_on_launch;
  if (rows.Toggle("Close the launcher when the game starts", &close_on_launch,
                  "Quits the launcher as soon as the game is running.")) {
    launcher_settings_.close_on_launch = close_on_launch;
    if (launcher_settings_.Save(host_.LauncherSettingsFile())) SetStatus("Saved");
    else error_ = "Could not write " + host_.LauncherSettingsFile().string();
  }
  if (rows.Text("Extra launch options", &launcher_settings_.extra_args,
                "Extra options the launcher passes to the game on Play, separated by spaces, for example "
                "--backbreaker.fov=1.2 or --log.level=trace. Any game setting can be given as "
                "--section.name=value; it wins over the saved settings for that run. Click the box (or "
                "press Enter) and type; Enter or clicking elsewhere saves.")) {
    if (launcher_settings_.Save(host_.LauncherSettingsFile())) SetStatus("Saved");
    else error_ = "Could not write " + host_.LauncherSettingsFile().string();
  }
  if (rows.Action("Saves and achievements", "Open folder",
                  "The game's save files, achievement unlocks and shader cache (user/ next to the game).")) {
    host_.OpenFolder(host_.UserDir());
  }
  if (rows.Action("Settings file", "Open folder",
                  "The folder holding backbreaker.toml, the settings file shared by the launcher and the "
                  "game's F1 menu.")) {
    host_.OpenFolder(config_.file().parent_path());
  }
  if (rows.Action("Logs", "Open folder", "A log for every game start (run_<time>.log) and install.")) {
    host_.OpenFolder(host_.LogsDir());
  }
  if (rows.Action("Game files", "Open folder", "The installed game files (game/).")) {
    host_.OpenFolder(host_.GameDir());
  }
}

void SettingsPages::EnsureAchievements() {
  if (!achievements_loaded_) {
    achievements_error_.clear();
    achievements_.clear();
    host_.LoadAchievements(achievements_, achievements_error_);
    achievements_loaded_ = true;
  }
}

void SettingsPages::DrawProfileRows(RowList& rows) {
  if (!ImGui::IsAnyItemActive()) profile_name_edit_ = config_.Get("kernel.user_name");  // not typing: show the saved name
  std::string& name = profile_name_edit_;
  if (rows.Text("Profile name", &name,
                "Your gamertag: the name the game is told the signed-in player has (up to 15 characters). "
                "Saves and achievements stay with the profile when you rename it. Applies at the next start "
                "of the game. Click the name (or press Enter) and type; Enter or clicking elsewhere saves, Esc "
                "undoes.",
                290.0f)) {
    std::string clean;
    for (char c : name) {
      if (clean.size() >= 15) break;
      if (c >= 32 && c < 127) clean += c;
    }
    if (clean.empty()) clean = "User";
    config_.Set("kernel.user_name", clean);
    Save();
  }
  rows.Info("Profile ID", "B13EBABEBABEBABE", nullptr);
  EnsureAchievements();
  int got = 0, score = 0;
  for (const AchievementInfo& a : achievements_)
    if (a.unlocked) {
      ++got;
      score += a.gamerscore;
    }
  char summary[64];
  std::snprintf(summary, sizeof(summary), "%d of %d  ·  %d G", got, static_cast<int>(achievements_.size()), score);
  rows.Info("Achievements", summary, nullptr);
  std::error_code ec;
  const std::filesystem::path save_dir = host_.UserDir() / "B13EBABEBABEBABE/58410B39";
  const bool has_save = std::filesystem::exists(save_dir, ec);
  rows.Info("Game save", has_save ? "Present" : "None yet", nullptr);
  rows.Info("Players 2-4", "Not signed in (guests)", nullptr);
  if (rows.Action("Save files", "Open folder", "The profile's save folder.")) {
    host_.OpenFolder(has_save ? save_dir : host_.UserDir());
  }
}

void SettingsPages::DrawAchievementRows(RowList& rows) {
  EnsureAchievements();
  if (!achievements_error_.empty()) {
    rows.Info(achievements_error_.c_str(), "", nullptr);
    return;
  }
  int got = 0, score = 0, total = 0;
  for (const AchievementInfo& a : achievements_) {
    total += a.gamerscore;
    if (a.unlocked) {
      ++got;
      score += a.gamerscore;
    }
  }
  char summary[96];
  std::snprintf(summary, sizeof(summary), "%d of %d unlocked  ·  %d / %d G", got,
                static_cast<int>(achievements_.size()), score, total);
  rows.Info("Progress", summary, nullptr);
  // Unlocked first, then locked, in the game's order.
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float width = ImGui::GetContentRegionAvail().x;
  const float icon = S(56.0f), item_h = S(78.0f);
  for (int pass = 0; pass < 2; ++pass) {
    for (const AchievementInfo& a : achievements_) {
      if (a.unlocked != (pass == 0)) continue;
      const ImVec2 min = ImGui::GetCursorScreenPos();
      const ImVec2 max(min.x + width, min.y + item_h);
      ImGui::Dummy(ImVec2(width, item_h));
      list->AddLine(ImVec2(min.x, max.y), ImVec2(max.x, max.y), theme::kRowLine);
      const ImVec2 icon_min(min.x + S(4.0f), min.y + (item_h - icon) * 0.5f);
      const ImTextureRef tex = host_.Icon(a);
      if (tex._TexData || tex._TexID) {
        list->AddImage(tex, icon_min, ImVec2(icon_min.x + icon, icon_min.y + icon), ImVec2(0, 0), ImVec2(1, 1),
                       a.unlocked ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 70));
      } else {
        list->AddRectFilled(icon_min, ImVec2(icon_min.x + icon, icon_min.y + icon), theme::kBox, S(6.0f));
      }
      const float tx = icon_min.x + icon + S(16.0f);
      DrawText(list, ImVec2(tx, min.y + S(12.0f)), fsize::kBody, a.unlocked ? theme::kText : theme::kTextDim,
               a.label.c_str());
      DrawText(list, ImVec2(tx, min.y + S(42.0f)), fsize::kSmall, theme::kTextDim,
               (a.unlocked ? a.description : a.unachieved).c_str());
      char right[64];
      std::snprintf(right, sizeof(right), "%d G", a.gamerscore);
      const ImVec2 rs = TextSize(fsize::kBody, right);
      DrawText(list, ImVec2(max.x - rs.x - S(10.0f), min.y + S(12.0f)), fsize::kBody,
               a.unlocked ? theme::kGood : theme::kTextDim, right);
      const std::string when = a.unlocked ? a.unlocked_when : std::string("Locked");
      const ImVec2 ws = TextSize(fsize::kSmall, when.c_str());
      DrawText(list, ImVec2(max.x - ws.x - S(10.0f), min.y + S(44.0f)), fsize::kSmall, theme::kTextDim,
               when.c_str());
    }
  }
  // Keyboard / pad scrolling (the list has no focusable rows).
  if (g_ui.nav.down) ImGui::SetScrollY(ImGui::GetScrollY() + item_h);
  if (g_ui.nav.up) ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() - item_h));
}
