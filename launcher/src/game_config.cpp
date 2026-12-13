#include "game_config.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

namespace {

enum class Type { kBool, kInt, kFloat, kString };

struct Known {
  const char* name;
  Type type;
  const char* default_text;  // what the game uses when the file does not set it
};

// Defaults as the game sees them: the SDK default, or the title default baked into
// backbreaker_opt/src/main.cpp (OnConfigure) where that differs.
constexpr Known kKnown[] = {
    {"ui.fullscreen", Type::kBool, "true"},
    {"ui.fullscreen_exclusive", Type::kBool, "false"},
    {"ui.window_width", Type::kInt, "0"},
    {"ui.window_height", Type::kInt, "0"},
    {"ui.monitor", Type::kInt, "0"},
    {"gpu.vsync", Type::kBool, "true"},
    {"gpu.vblank_rate", Type::kFloat, "60"},  // title default: 30 fps (players animate at 30 Hz)
    {"gpu.resolution_scale_x", Type::kInt, "1"},
    {"gpu.resolution_scale_y", Type::kInt, "1"},
    {"gpu.anisotropic_override", Type::kInt, "-1"},  // title default: the game's own filtering
    {"gpu.xenos.swap_post_effect", Type::kString, "none"},
    {"gpu.xenos.present_letterbox", Type::kBool, "true"},
    {"gpu.vulkan.device", Type::kInt, "-1"},
    {"backbreaker.aspect_ratio", Type::kString, "16:9"},  // game patch (backbreaker_hooks.cpp)
    {"backbreaker.fov", Type::kFloat, "1"},
    {"backbreaker.camera_smoothing", Type::kBool, "false"},
    {"backbreaker.perf_overlay", Type::kString, "off"},
    {"backbreaker.menu_theme", Type::kString, "navy"},
    {"backbreaker.frame_generation", Type::kBool, "false"},
    {"backbreaker.button_prompts", Type::kString, "original"},
    {"hid.vibration", Type::kBool, "true"},
    {"hid.guide_button", Type::kBool, "false"},
    {"hid.background_input", Type::kBool, "false"},
    {"hid.shared_pads", Type::kBool, "false"},
    {"hid.left_stick_deadzone", Type::kFloat, "0"},
    {"hid.right_stick_deadzone", Type::kFloat, "0"},
    {"hid.mnk_mode", Type::kBool, "false"},
    {"hid.mnk_mouse", Type::kBool, "false"},
    {"hid.mnk_sensitivity", Type::kFloat, "1"},
    {"hid.player_order", Type::kString, ""},
    {"hid.mnk_player", Type::kInt, "1"},
    {"hid.keybind_a", Type::kString, "Semicolon,Space"},
    {"hid.keybind_b", Type::kString, "Quote,Backspace"},
    {"hid.keybind_x", Type::kString, "L"},
    {"hid.keybind_y", Type::kString, "P"},
    {"hid.keybind_left_shoulder", Type::kString, "1"},
    {"hid.keybind_right_shoulder", Type::kString, "3"},
    {"hid.keybind_left_trigger", Type::kString, "Q,I"},
    {"hid.keybind_right_trigger", Type::kString, "E,O"},
    {"hid.keybind_lstick_press", Type::kString, "F"},
    {"hid.keybind_rstick_press", Type::kString, "K"},
    {"hid.keybind_back", Type::kString, "Z,Tab"},
    {"hid.keybind_start", Type::kString, "X,Return"},
    {"hid.keybind_dpad_up", Type::kString, "Shift+Up"},
    {"hid.keybind_dpad_down", Type::kString, "Shift+Down"},
    {"hid.keybind_dpad_left", Type::kString, "Shift+Left"},
    {"hid.keybind_dpad_right", Type::kString, "Shift+Right"},
    {"hid.keybind_lstick_up", Type::kString, "W"},
    {"hid.keybind_lstick_down", Type::kString, "S"},
    {"hid.keybind_lstick_left", Type::kString, "A"},
    {"hid.keybind_lstick_right", Type::kString, "D"},
    {"hid.keybind_rstick_up", Type::kString, "Up"},
    {"hid.keybind_rstick_down", Type::kString, "Down"},
    {"hid.keybind_rstick_left", Type::kString, "Left"},
    {"hid.keybind_rstick_right", Type::kString, "Right"},
    {"hid.keybind_guide", Type::kString, ""},
    {"kernel.user_language", Type::kInt, "1"},
    {"kernel.user_name", Type::kString, "User"},
    {"apu.gain", Type::kFloat, "1"},
    {"apu.mute", Type::kBool, "false"},
    {"apu.mute_unfocused", Type::kBool, "false"},
};

const Known* FindKnown(const std::string& name) {
  for (const Known& k : kKnown) {
    if (name == k.name) {
      return &k;
    }
  }
  return nullptr;
}

std::vector<std::string> SplitDots(const std::string& name) {
  std::vector<std::string> parts;
  std::stringstream in(name);
  std::string part;
  while (std::getline(in, part, '.')) {
    parts.push_back(part);
  }
  return parts;
}

std::string FormatFloat(double value) {
  char text[64];
  std::snprintf(text, sizeof(text), "%.6g", value);
  return text;
}

std::string NodeText(const toml::node& node) {
  if (auto* b = node.as_boolean()) return b->get() ? "true" : "false";
  if (auto* i = node.as_integer()) return std::to_string(i->get());
  if (auto* f = node.as_floating_point()) return FormatFloat(f->get());
  if (auto* s = node.as_string()) return s->get();
  return {};
}

bool SameValue(const Known& k, const std::string& a, const std::string& b) {
  if (k.type == Type::kFloat || k.type == Type::kInt) {
    return std::strtod(a.c_str(), nullptr) == std::strtod(b.c_str(), nullptr);
  }
  return a == b;
}

// Removes empty tables left behind after a key was dropped.
void Prune(toml::table& table) {
  for (auto it = table.begin(); it != table.end();) {
    if (auto* child = it->second.as_table()) {
      Prune(*child);
      if (child->empty()) {
        it = table.erase(it);
        continue;
      }
    }
    ++it;
  }
}

}  // namespace

std::vector<std::string> GameConfig::KnownNames() {
  std::vector<std::string> names;
  for (const Known& k : kKnown) names.push_back(k.name);
  return names;
}

bool GameConfig::Load(std::string& error) {
  std::error_code ec;
  if (!std::filesystem::exists(file_, ec)) {
    root_ = toml::table{};
    loaded_time_ = {};
    return true;
  }
  try {
    root_ = toml::parse_file(file_.string());
  } catch (const toml::parse_error& e) {
    error = "Could not read " + file_.string() + ": " + std::string(e.description());
    return false;
  }
  loaded_time_ = std::filesystem::last_write_time(file_, ec);
  return true;
}

bool GameConfig::ReloadIfChanged(std::string& error) {
  std::error_code ec;
  const bool exists = std::filesystem::exists(file_, ec);
  const auto time = exists ? std::filesystem::last_write_time(file_, ec) : std::filesystem::file_time_type{};
  if (time == loaded_time_) {
    return false;
  }
  Load(error);
  return true;
}

bool GameConfig::Save(std::string& error) {
  Prune(root_);
  std::error_code ec;
  std::filesystem::create_directories(file_.parent_path(), ec);
  const std::filesystem::path temp = file_.string() + ".tmp";
  {
    std::ofstream out(temp, std::ios::trunc);
    if (!out) {
      error = "Could not write " + temp.string();
      return false;
    }
    out << root_ << "\n";
    if (!out) {
      error = "Could not write " + temp.string();
      return false;
    }
  }
  std::filesystem::rename(temp, file_, ec);
  if (ec) {
    error = "Could not replace " + file_.string() + ": " + ec.message();
    return false;
  }
  loaded_time_ = std::filesystem::last_write_time(file_, ec);
  return true;
}

std::string GameConfig::Get(const std::string& name) const {
  const toml::node* node = &root_;
  for (const std::string& part : SplitDots(name)) {
    const toml::table* table = node ? node->as_table() : nullptr;
    node = table ? table->get(part) : nullptr;
  }
  if (node && !node->is_table()) {
    return NodeText(*node);
  }
  const Known* k = FindKnown(name);
  return k ? k->default_text : std::string();
}

int GameConfig::GetInt(const std::string& name) const {
  return static_cast<int>(std::strtod(Get(name).c_str(), nullptr));
}

double GameConfig::GetFloat(const std::string& name) const {
  return std::strtod(Get(name).c_str(), nullptr);
}

void GameConfig::Set(const std::string& name, const std::string& text) {
  const Known* k = FindKnown(name);
  const std::vector<std::string> parts = SplitDots(name);
  if (parts.empty()) {
    return;
  }
  toml::table* table = &root_;
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    toml::node* child = table->get(parts[i]);
    if (!child || !child->is_table()) {
      table->insert_or_assign(parts[i], toml::table{});
      child = table->get(parts[i]);
    }
    table = child->as_table();
  }
  const std::string& key = parts.back();
  if (k && SameValue(*k, text, k->default_text)) {
    table->erase(key);
    return;
  }
  const Type type = k ? k->type : Type::kString;
  switch (type) {
    case Type::kBool:
      table->insert_or_assign(key, text == "true");
      break;
    case Type::kInt:
      table->insert_or_assign(key, static_cast<int64_t>(std::strtoll(text.c_str(), nullptr, 10)));
      break;
    case Type::kFloat:
      table->insert_or_assign(key, std::strtod(text.c_str(), nullptr));
      break;
    case Type::kString:
      table->insert_or_assign(key, text);
      break;
  }
}
