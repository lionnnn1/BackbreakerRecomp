// Backbreaker: Vengeance launcher (Linux). Home screen (Play, Settings, Install, folders), a settings
// screen modelled on the community recomp launchers, and game start-up through run_backbreaker.sh.
// Settings are written to the game's own backbreaker.toml, the same file the in-game F1 menu saves.

#include <SDL3/SDL.h>
#ifdef _WIN32
#include <SDL3/SDL_main.h>  // provides WinMain for the windowed program
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <array>
#include <map>
#include <sstream>
#include <mutex>
#include <toml++/toml.hpp>
#include <string>
#include <vector>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include "game_config.h"
#include "install.h"
#include "prepare.h"
#include "achievements.h"
#include "platform.h"
#include "widgets.h"

namespace {

float S(float v) { return v * g_ui.s; }

struct Option {
  std::string value;
  std::string label;
};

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

// ---------------------------------------------------------------------------------------------
// Input: keyboard + gamepad -> NavInput, with key repeat for held gamepad directions.

enum class Dir { kNone, kUp, kDown, kLeft, kRight };

class InputState {
 public:
  void HandleEvent(const SDL_Event& e, NavInput& nav) {
    switch (e.type) {
      case SDL_EVENT_KEY_DOWN: {
        const bool repeat = e.key.repeat;
        switch (e.key.key) {
          case SDLK_UP: nav.up = true; break;
          case SDLK_DOWN: nav.down = true; break;
          case SDLK_LEFT: nav.left = true; break;
          case SDLK_RIGHT: nav.right = true; break;
          case SDLK_RETURN:
          case SDLK_KP_ENTER:
          case SDLK_SPACE: if (!repeat) nav.accept = true; break;
          case SDLK_ESCAPE:
          case SDLK_BACKSPACE: if (!repeat) nav.back = true; break;
          case SDLK_Q: if (!repeat) nav.tab_prev = true; break;
          case SDLK_E: if (!repeat) nav.tab_next = true; break;
          default: break;
        }
        break;
      }
      case SDL_EVENT_GAMEPAD_ADDED:
        if (SDL_Gamepad* pad = SDL_OpenGamepad(e.gdevice.which)) {
          pads_.push_back(pad);
        }
        break;
      case SDL_EVENT_GAMEPAD_REMOVED:
        for (auto it = pads_.begin(); it != pads_.end(); ++it) {
          if (SDL_GetGamepadID(*it) == e.gdevice.which) {
            SDL_CloseGamepad(*it);
            pads_.erase(it);
            break;
          }
        }
        dpad_ = stick_ = Dir::kNone;
        break;
      case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
      case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        const bool down = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        Dir d = Dir::kNone;
        switch (e.gbutton.button) {
          case SDL_GAMEPAD_BUTTON_DPAD_UP: d = Dir::kUp; break;
          case SDL_GAMEPAD_BUTTON_DPAD_DOWN: d = Dir::kDown; break;
          case SDL_GAMEPAD_BUTTON_DPAD_LEFT: d = Dir::kLeft; break;
          case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: d = Dir::kRight; break;
          case SDL_GAMEPAD_BUTTON_SOUTH: if (down) nav.accept = true; break;
          case SDL_GAMEPAD_BUTTON_EAST: if (down) nav.back = true; break;
          case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: if (down) nav.tab_prev = true; break;
          case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: if (down) nav.tab_next = true; break;
          default: break;
        }
        if (d != Dir::kNone) {
          if (down) {
            dpad_ = d;
          } else if (dpad_ == d) {
            dpad_ = Dir::kNone;
          }
        }
        break;
      }
      case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        const float v = e.gaxis.value / 32767.0f;
        if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) axis_x_ = v;
        if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) axis_y_ = v;
        constexpr float kOn = 0.6f;
        if (std::fabs(axis_x_) < kOn && std::fabs(axis_y_) < kOn) {
          stick_ = Dir::kNone;
        } else if (std::fabs(axis_y_) >= std::fabs(axis_x_)) {
          stick_ = axis_y_ < 0 ? Dir::kUp : Dir::kDown;
        } else {
          stick_ = axis_x_ < 0 ? Dir::kLeft : Dir::kRight;
        }
        break;
      }
      default:
        break;
    }
  }

  // Emits held-direction presses (first one at once, then repeating). Returns true while held.
  bool Update(NavInput& nav) {
    const Dir d = dpad_ != Dir::kNone ? dpad_ : stick_;
    const Uint64 now = SDL_GetTicks();
    if (d != held_) {
      held_ = d;
      if (d != Dir::kNone) {
        Emit(d, nav);
        repeat_at_ = now + 380;
      }
    } else if (d != Dir::kNone && now >= repeat_at_) {
      Emit(d, nav);
      repeat_at_ = now + 85;
    }
    return held_ != Dir::kNone;
  }

  bool HasController() const { return !pads_.empty(); }
  std::string ControllerName() const { return pads_.empty() ? "" : SDL_GetGamepadName(pads_.front()); }

 private:
  static void Emit(Dir d, NavInput& nav) {
    if (d == Dir::kUp) nav.up = true;
    if (d == Dir::kDown) nav.down = true;
    if (d == Dir::kLeft) nav.left = true;
    if (d == Dir::kRight) nav.right = true;
  }

  std::vector<SDL_Gamepad*> pads_;
  Dir dpad_ = Dir::kNone, stick_ = Dir::kNone, held_ = Dir::kNone;
  float axis_x_ = 0, axis_y_ = 0;
  Uint64 repeat_at_ = 0;
};

// ---------------------------------------------------------------------------------------------

struct DisplayInfo {
  int index;  // 1-based, in SDL order: the same numbering the game uses for ui.monitor
  std::string label;
  int width, height;
};

std::vector<DisplayInfo> ListDisplays() {
  std::vector<DisplayInfo> out;
  int count = 0;
  SDL_DisplayID* ids = SDL_GetDisplays(&count);
  for (int i = 0; i < count; ++i) {
    const char* name = SDL_GetDisplayName(ids[i]);
    const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(ids[i]);
    char label[256];
    if (mode) {
      std::snprintf(label, sizeof(label), "%d: %dx%d @ %.0f Hz", i + 1, mode->w, mode->h,
                    static_cast<double>(mode->refresh_rate));
    } else {
      std::snprintf(label, sizeof(label), "%d: %s", i + 1, name ? name : "Display");
    }
    out.push_back({i + 1, label, mode ? mode->w : 0, mode ? mode->h : 0});
    (void)name;
  }
  SDL_free(ids);
  return out;
}


// Key names the game's settings accept (ReXGlue ParseVirtualKey), from SDL scancodes (key position,
// so they match the physical keys the game reads).
std::string GameKeyName(SDL_Scancode sc) {
  if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return std::string(1, static_cast<char>('A' + (sc - SDL_SCANCODE_A)));
  if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return std::string(1, static_cast<char>('1' + (sc - SDL_SCANCODE_1)));
  if (sc == SDL_SCANCODE_0) return "0";
  if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return "F" + std::to_string(1 + (sc - SDL_SCANCODE_F1));
  if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) return "Numpad" + std::to_string(1 + (sc - SDL_SCANCODE_KP_1));
  switch (sc) {
    case SDL_SCANCODE_KP_0: return "Numpad0";
    case SDL_SCANCODE_GRAVE: return "Backtick";
    case SDL_SCANCODE_MINUS: return "Minus";
    case SDL_SCANCODE_EQUALS: return "Plus";
    case SDL_SCANCODE_COMMA: return "Comma";
    case SDL_SCANCODE_PERIOD: return "Period";
    case SDL_SCANCODE_SEMICOLON: return "Semicolon";
    case SDL_SCANCODE_SLASH: return "Slash";
    case SDL_SCANCODE_BACKSLASH: return "Backslash";
    case SDL_SCANCODE_LEFTBRACKET: return "LBracket";
    case SDL_SCANCODE_RIGHTBRACKET: return "RBracket";
    case SDL_SCANCODE_APOSTROPHE: return "Quote";
    case SDL_SCANCODE_RETURN: return "Return";
    case SDL_SCANCODE_KP_ENTER: return "NumpadEnter";
    case SDL_SCANCODE_SPACE: return "Space";
    case SDL_SCANCODE_TAB: return "Tab";
    case SDL_SCANCODE_BACKSPACE: return "Backspace";
    case SDL_SCANCODE_DELETE: return "Delete";
    case SDL_SCANCODE_INSERT: return "Insert";
    case SDL_SCANCODE_HOME: return "Home";
    case SDL_SCANCODE_END: return "End";
    case SDL_SCANCODE_PAGEUP: return "PageUp";
    case SDL_SCANCODE_PAGEDOWN: return "PageDown";
    case SDL_SCANCODE_LEFT: return "Left";
    case SDL_SCANCODE_RIGHT: return "Right";
    case SDL_SCANCODE_UP: return "Up";
    case SDL_SCANCODE_DOWN: return "Down";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "Shift";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "Control";
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return "Alt";
    case SDL_SCANCODE_KP_PLUS: return "NumpadPlus";
    case SDL_SCANCODE_KP_MINUS: return "NumpadMinus";
    case SDL_SCANCODE_KP_MULTIPLY: return "NumpadStar";
    case SDL_SCANCODE_KP_DIVIDE: return "NumpadSlash";
    case SDL_SCANCODE_CAPSLOCK: return "CapsLock";
    default: return {};
  }
}

// The 25 bindings of the keyboard-and-mouse pad (hid.keybind_*), in the order shown.
struct KeyBind {
  const char* setting;
  const char* label;
};
const KeyBind kKeyBinds[] = {
    {"hid.keybind_lstick_up", "Move up (left stick)"},   {"hid.keybind_lstick_down", "Move down (left stick)"},
    {"hid.keybind_lstick_left", "Move left (left stick)"}, {"hid.keybind_lstick_right", "Move right (left stick)"},
    {"hid.keybind_rstick_up", "Right stick up"},          {"hid.keybind_rstick_down", "Right stick down"},
    {"hid.keybind_rstick_left", "Right stick left"},      {"hid.keybind_rstick_right", "Right stick right"},
    {"hid.keybind_a", "A button"},                        {"hid.keybind_b", "B button"},
    {"hid.keybind_x", "X button"},                        {"hid.keybind_y", "Y button"},
    {"hid.keybind_left_trigger", "Left trigger (LT)"},    {"hid.keybind_right_trigger", "Right trigger (RT)"},
    {"hid.keybind_left_shoulder", "Left bumper (LB)"},    {"hid.keybind_right_shoulder", "Right bumper (RB)"},
    {"hid.keybind_lstick_press", "Left stick press"},     {"hid.keybind_rstick_press", "Right stick press"},
    {"hid.keybind_start", "Start"},                       {"hid.keybind_back", "Back"},
    {"hid.keybind_dpad_up", "D-pad up"},                  {"hid.keybind_dpad_down", "D-pad down"},
    {"hid.keybind_dpad_left", "D-pad left"},              {"hid.keybind_dpad_right", "D-pad right"},
    {"hid.keybind_guide", "Guide button"},
};

enum class Screen { kHome, kSettings, kInstall, kPrepare };

SDL_Window* g_window = nullptr;
SDL_Renderer* g_renderer = nullptr;

// The launcher's own settings (launcher/launcher.toml): not game settings.
struct LauncherSettings {
  bool close_on_launch = false;
  std::string extra_args;

  void Load(const std::filesystem::path& file) {
    try {
      const toml::table t = toml::parse_file(file.string());
      close_on_launch = t["close_on_launch"].value_or(false);
      extra_args = t["extra_args"].value_or(std::string());
    } catch (...) {
    }
  }
  bool Save(const std::filesystem::path& file) const {
    toml::table t;
    t.insert("close_on_launch", close_on_launch);
    t.insert("extra_args", extra_args);
    std::ofstream out(file);
    out << "# Backbreaker launcher settings (not read by the game)\n" << t << "\n";
    return static_cast<bool>(out);
  }
};
// File/folder dialog results arrive on another thread; the launcher picks them up when it polls.
std::mutex g_picked_mutex;
std::string g_picked;
void OnPicked(void*, const char* const* files, int) {
  if (files && files[0]) {
    std::lock_guard lock(g_picked_mutex);
    g_picked = files[0];
  }
}

const std::vector<std::string> kTabs = {"Graphics", "Audio",   "Gameplay", "Controls", "Keyboard", "Gamepad",
                                        "Split-screen", "Network", "Advanced", "Profiles", "Achievements"};

class Launcher {
 public:
  Launcher()
      : paths_(FindProjectPaths()),
        config_(paths_.config_file),
        installer_(paths_.root, paths_.game_dir, paths_.logs_dir),
        preparer_(paths_) {
    config_.Load(error_);
    launcher_settings_.Load(paths_.launcher_settings);
    displays_ = ListDisplays();
    gpus_ = ListVulkanDevices();
    game_running_ = IsGameRunning();
  }

  bool quit() const { return quit_; }
  // Test hook: BB_LAUNCHER_SCREEN=home|install|settings[:tab][:row]
  void OpenForTest(const std::string& spec) {
    if (spec.rfind("settings", 0) == 0) {
      screen_ = Screen::kSettings;
      int t = 0, r = 0;
      std::sscanf(spec.c_str(), "settings:%d:%d", &t, &r);
      tab_ = std::clamp(t, 0, static_cast<int>(kTabs.size()) - 1);
      focus_[tab_] = r;
    } else if (spec == "install") {
      screen_ = Screen::kInstall;
    } else if (spec == "prepare") {
      screen_ = Screen::kPrepare;
      if (std::getenv("BB_LAUNCHER_PREPARE_START")) preparer_.Start();
    }
    if (const char* source = std::getenv("BB_LAUNCHER_INSTALL_FROM")) installer_.Start(source);
  }
  InputState& input() { return input_; }
  // A file or folder dropped on the window: install from it.
  void Dropped(const char* path) {
    if (!path || installer_.Running() || game_running_) return;
    screen_ = Screen::kInstall;
    installer_.Start(path);
  }
  bool Installing() const { return installer_.Running() || preparer_.Running(); }

  // While a key binding waits for input, every key / mouse button / wheel event goes here.
  // Returns true when the event was used.
  bool CaptureEvent(const SDL_Event& e) {
    if (!capture_) return false;
    std::string name;
    switch (e.type) {
      case SDL_EVENT_KEY_DOWN:
        if (e.key.repeat) return true;
        if (e.key.scancode == SDL_SCANCODE_ESCAPE) {
          capture_ = nullptr;
          status_ = "Binding unchanged";
          status_time_ = SDL_GetTicks();
          return true;
        }
        name = GameKeyName(e.key.scancode);
        // Modifier held with another key: Shift+Up etc.
        if (!name.empty() && name != "Shift" && name != "Control" && name != "Alt") {
          if (e.key.mod & SDL_KMOD_ALT) name = "Alt+" + name;
          if (e.key.mod & SDL_KMOD_CTRL) name = "Ctrl+" + name;
          if (e.key.mod & SDL_KMOD_SHIFT) name = "Shift+" + name;
        }
        break;
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e.button.button == SDL_BUTTON_LEFT) name = "LMB";
        else if (e.button.button == SDL_BUTTON_RIGHT) name = "RMB";
        else if (e.button.button == SDL_BUTTON_MIDDLE) name = "MMB";
        else if (e.button.button == SDL_BUTTON_X1) name = "Mouse4";
        else if (e.button.button == SDL_BUTTON_X2) name = "Mouse5";
        break;
      case SDL_EVENT_MOUSE_WHEEL:
        name = e.wheel.y > 0 ? "WheelUp" : "WheelDown";
        break;
      case SDL_EVENT_KEY_UP:
      case SDL_EVENT_MOUSE_BUTTON_UP:
      case SDL_EVENT_TEXT_INPUT:
        return true;
      default:
        return false;
    }
    if (name.empty()) {
      error_ = "That key cannot be used by the game. Press another key, or Esc to cancel.";
      return true;
    }
    error_.clear();
    std::string value = name;
    if (capture_add_) {
      const std::string current = config_.Get(capture_);
      if (!current.empty()) value = current + "," + name;
    }
    config_.Set(capture_, value);
    Save();
    capture_ = nullptr;
    ignore_accept_until_ = SDL_GetTicks() + 200;  // the bound key must not also press the row
    return true;
  }
  void RefreshDisplays() { displays_ = ListDisplays(); }

  // Slow checks (game process, settings file changed by the game). Returns true if anything changed.
  bool Poll() {
    const Uint64 now = SDL_GetTicks();
    if (now < next_poll_) {
      return false;
    }
    next_poll_ = now + 500;
    ReapChildren();
    bool changed = installer_.Running() || preparer_.Running();
    {
      std::lock_guard lock(g_picked_mutex);
      if (!g_picked.empty()) {
        if (!installer_.Running() && !game_running_) installer_.Start(g_picked);
        g_picked.clear();
        changed = true;
      }
    }
    const bool running = IsGameRunning();
    if (running != game_running_) {
      game_running_ = running;
      changed = true;
      if (running) {
        if (launching_ && launcher_settings_.close_on_launch) quit_ = true;
        launching_ = false;
      } else {
        close_deadline_ = 0;
        achievements_loaded_ = false;  // the game may have unlocked some
      }
    }
    if (close_deadline_ && now > close_deadline_ && game_running_) {
      const int killed = CloseGame(true);
      close_deadline_ = 0;
      status_ = killed ? "The game did not quit; it was killed." : status_;
      status_time_ = now;
      changed = true;
    }
    if (launching_ && now > launch_time_ + 15000) {
      launching_ = false;
      error_ = "The game did not start. See the newest file in logs/.";
      changed = true;
    }
    std::string err;
    if (config_.ReloadIfChanged(err)) {
      changed = true;
      if (!err.empty()) error_ = err;
    }
    return changed;
  }

  void Draw() {
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##launcher", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    DrawBackground(ImGui::GetBackgroundDrawList(), io.DisplaySize);
    switch (screen_) {
      case Screen::kHome: DrawHome(); break;
      case Screen::kSettings: DrawSettings(); break;
      case Screen::kInstall: DrawInstall(); break;
      case Screen::kPrepare: DrawPrepare(); break;
    }
    ImGui::End();
  }

 private:
  // ---- common pieces ------------------------------------------------------------------------

  void Save() {
    std::string err;
    if (config_.Save(err)) {
      status_ = "Saved";
      status_time_ = SDL_GetTicks();
      error_.clear();
    } else {
      error_ = err;
    }
  }

  // A choice bound to one setting. A value not in the list (set by hand) is shown as an extra entry.
  bool SettingChoice(RowList& rows, const char* label, const char* name, std::vector<Option> options,
                     const char* help, bool enabled = true) {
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

  bool SettingToggle(RowList& rows, const char* label, const char* name, const char* help) {
    bool v = config_.GetBool(name);
    if (rows.Toggle(label, &v, help)) {
      config_.SetBool(name, v);
      Save();
      return true;
    }
    return false;
  }

  void DrawFooter(const std::vector<std::pair<const char*, const char*>>& hints) {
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
    } else if (!status_.empty() && SDL_GetTicks() < status_time_ + 2500) {
      DrawText(list, ImVec2(msg_x, pos.y + S(3.0f)), fsize::kSmall, theme::kGood, status_.c_str());
    }
    // Controller status on the right.
    const bool pad = input_.HasController();
    const char* text = pad ? "Controller connected" : "No controller";
    const ImVec2 ts = TextSize(fsize::kSmall, text);
    const float x = size.x - S(32.0f) - ts.x;
    list->AddCircleFilled(ImVec2(x - S(14.0f), pos.y + S(13.0f)), S(5.0f), pad ? theme::kGood : theme::kTextDim);
    DrawText(list, ImVec2(x, pos.y + S(13.0f) - ts.y * 0.5f), fsize::kSmall, theme::kTextDim, text);
  }

  bool HeaderBack(const char* title) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 pos(S(26.0f), S(16.0f));
    const ImVec2 back_size = TextSize(fsize::kBody - 1.0f, "<  Back");
    ImGui::SetCursorScreenPos(pos);
    const bool clicked = ImGui::InvisibleButton("##back", ImVec2(back_size.x + S(12.0f), S(32.0f)));
    DrawText(list, ImVec2(pos.x + S(4.0f), pos.y + (S(32.0f) - back_size.y) * 0.5f), fsize::kBody - 1.0f,
             ImGui::IsItemHovered() ? theme::kText : IM_COL32(200, 210, 228, 255), "<  Back");
    const ImVec2 ts = TextSize(fsize::kBody + 1.0f, title);
    DrawText(list, ImVec2(S(156.0f), pos.y + (S(32.0f) - ts.y) * 0.5f), fsize::kBody + 1.0f, theme::kText, title);
    return clicked;
  }

  std::string SettingsSummary() const {
    const int scale = config_.GetInt("gpu.resolution_scale_x");
    const bool vsync = config_.GetBool("gpu.vsync");
    const int fps = static_cast<int>(config_.GetFloat("gpu.vblank_rate") / 2.0 + 0.5);
    const std::string aa = config_.Get("gpu.xenos.swap_post_effect");
    char text[256];
    std::snprintf(text, sizeof(text), "%dx%d (%dx)  ·  %s  ·  %s  ·  %s", 1280 * scale, 720 * scale, scale,
                  vsync ? (std::to_string(fps) + " fps").c_str() : "Unlimited fps",
                  aa == "none" ? "No AA" : (aa == "fxaa" ? "FXAA" : "FXAA extreme"),
                  config_.GetBool("ui.fullscreen") ? "Fullscreen" : "Windowed");
    return text;
  }

  // ---- home -------------------------------------------------------------------------------

  // The strict check of the installed files (title, media ID, version, SHA-1). Hashing takes a moment,
  // so it runs again only when default.xex changes.
  struct GameFilesCheck {
    bool installed = false;  // default.xex exists
    bool ok = false;         // passed every check
    std::string problem;
  };
  const GameFilesCheck& CheckInstalledFiles() {
    std::error_code ec;
    const std::filesystem::path xex = paths_.game_dir / "default.xex";
    const bool exists = std::filesystem::exists(xex, ec);
    const auto stamp = exists ? std::filesystem::last_write_time(xex, ec) : std::filesystem::file_time_type{};
    const uintmax_t bytes = exists ? std::filesystem::file_size(xex, ec) : 0;
    if (!files_checked_ || exists != files_check_.installed || stamp != files_stamp_ || bytes != files_bytes_) {
      files_checked_ = true;
      files_stamp_ = stamp;
      files_bytes_ = bytes;
      files_check_.installed = exists;
      files_check_.problem = exists ? CheckGameFolder(paths_.game_dir) : "The game files are not installed yet.";
      files_check_.ok = files_check_.problem.empty();
    }
    return files_check_;
  }

  void DrawHome() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    std::error_code ec;
    const GameFilesCheck& files = CheckInstalledFiles();
    const bool have_files = files.ok;
    const bool have_build = std::filesystem::exists(paths_.game_binary, ec);
    const bool ready = have_files && have_build;

    DrawText(list, ImVec2(S(80.0f), S(90.0f)), fsize::kHuge, theme::kText, "Backbreaker: Vengeance");
    DrawText(list, ImVec2(S(84.0f), S(152.0f)), fsize::kBody, theme::kTextDim,
             
#ifdef _WIN32
             "Native Windows build  ·  ReXGlue static recompilation"
#else
             "Native Linux build  ·  ReXGlue static recompilation"
#endif
             );

    std::string play_label = "Play";
    bool play_enabled = ready && !game_running_ && !launching_;
    if (game_running_) play_label = "Game is running";
    else if (launching_) play_label = "Starting...";
    else if (!have_files) play_label = "Play (install the game files first)";
    else if (!have_build) play_label = "Play (prepare the game first)";

    // Until the user's game files pass the check, installing them is the first and only real step.
    enum Action { kPlay, kSettings, kInstall, kPrepare, kGameFolder, kLogsFolder, kQuit };
    struct Item {
      std::string label;
      bool enabled;
      Action action;
    };
    std::vector<Item> items;
    if (!have_files) items.push_back({"Install game files", true, kInstall});
    else if (!have_build) items.push_back({preparer_.Running() ? "Preparing the game..." : "Prepare game", true, kPrepare});
    items.push_back({play_label, play_enabled, kPlay});
    items.push_back({ready ? "Settings" : have_files ? "Settings (prepare the game first)" : "Settings (install the game first)", ready, kSettings});
    if (have_files) items.push_back({"Install game files", true, kInstall});
    items.push_back({"Open game folder", true, kGameFolder});
    items.push_back({"Open logs folder", true, kLogsFolder});
    items.push_back({"Quit", true, kQuit});
    if (home_ready_ != ready || home_files_ != have_files) {  // the list changed shape: start at the top
      home_ready_ = ready;
      home_files_ = have_files;
      home_focus_ = 0;
    }
    const int count = static_cast<int>(items.size());
    home_focus_ = std::clamp(home_focus_, 0, count - 1);
    if (g_ui.nav.up) home_focus_ = std::max(0, home_focus_ - 1);
    if (g_ui.nav.down) home_focus_ = std::min(count - 1, home_focus_ + 1);

    int activated = -1;
    const float item_h = S(62.0f);
    const float top = S(240.0f);
    for (int i = 0; i < count; ++i) {
      const ImVec2 min(S(70.0f), top + item_h * i);
      const ImVec2 max(min.x + S(470.0f), min.y + S(54.0f));
      ImGui::SetCursorScreenPos(min);
      ImGui::PushID(i);
      if (ImGui::InvisibleButton("item", ImVec2(max.x - min.x, max.y - min.y))) {
        home_focus_ = i;
        activated = i;
      }
      if (ImGui::IsItemHovered() && g_ui.mouse_moved) home_focus_ = i;
      ImGui::PopID();
      const bool focused = home_focus_ == i;
      if (focused) {
        list->AddRectFilled(min, max, theme::kTabSelected, S(10.0f));
        list->AddRectFilled(ImVec2(min.x + S(9.0f), min.y + S(15.0f)), ImVec2(min.x + S(12.0f), max.y - S(15.0f)),
                            theme::kAccent, S(1.5f));
      }
      const float fs = i == 0 ? fsize::kTitle - 2.0f : fsize::kBody + 3.0f;
      const ImVec2 ts = TextSize(fs, items[i].label.c_str());
      DrawText(list, ImVec2(min.x + S(28.0f), (min.y + max.y - ts.y) * 0.5f), fs,
               items[i].enabled ? theme::kText : theme::kTextDim, items[i].label.c_str());
    }
    if (g_ui.nav.accept) activated = home_focus_;
    if (activated >= 0 && items[activated].enabled) {
      error_.clear();
      switch (items[activated].action) {
        case kPlay: Play(); break;
        case kSettings: screen_ = Screen::kSettings; break;
        case kInstall: screen_ = Screen::kInstall; break;
        case kPrepare: screen_ = Screen::kPrepare; break;
        case kGameFolder: OpenFolder(paths_.data_dir); break;
        case kLogsFolder: OpenFolder(paths_.logs_dir); break;
        case kQuit: quit_ = true; break;
      }
    }

    // Status card.
    const ImVec2 card_min(std::max(S(620.0f), size.x - S(620.0f)), S(240.0f));
    const ImVec2 card_max(size.x - S(60.0f), card_min.y + S(330.0f));
    list->AddRectFilled(card_min, card_max, theme::kPanel, S(18.0f));
    list->AddRect(card_min, card_max, theme::kPanelBorder, S(18.0f), 0, std::max(1.0f, S(1.0f)));
    float y = card_min.y + S(24.0f);
    const float x = card_min.x + S(28.0f);
    DrawText(list, ImVec2(x, y), fsize::kBody + 3.0f, theme::kText, "Status");
    y += S(48.0f);
    auto status_line = [&](const char* name, bool good, const std::string& value) {
      list->AddCircleFilled(ImVec2(x + S(6.0f), y + S(11.0f)), S(5.0f), good ? theme::kGood : theme::kBad);
      DrawText(list, ImVec2(x + S(22.0f), y), fsize::kBody - 1.0f, theme::kText, name);
      DrawText(list, ImVec2(x + S(190.0f), y), fsize::kBody - 1.0f, theme::kTextDim, value.c_str());
      y += S(40.0f);
    };
    status_line("Game files", have_files,
                have_files ? "Installed and verified" : files.installed ? "Not usable (see Install)" : "Not installed");
    status_line("Game build", have_build, have_build ? "Ready (optimised)" : "Not prepared yet");
    status_line("Game", true, game_running_ ? "Running" : "Not running");
    y += S(8.0f);
    DrawText(list, ImVec2(x, y), fsize::kSmall, theme::kTextDim, "Current settings");
    y += S(26.0f);
    DrawText(list, ImVec2(x, y), fsize::kBody - 1.0f, theme::kText, SettingsSummary().c_str());

    DrawFooter({{"Enter", "Select"}});
  }

  void Play() {
    std::string err;
    if (LaunchGame(paths_, SplitArgs(launcher_settings_.extra_args), err) > 0) {
      launching_ = true;
      launch_time_ = SDL_GetTicks();
      status_ = "Starting the game (log: logs/run_<time>.log)";
      status_time_ = SDL_GetTicks();
    } else {
      error_ = err;
    }
  }

  // ---- settings ---------------------------------------------------------------------------

  void DrawSettings() {
    if (HeaderBack("Settings") || g_ui.nav.back) {
      screen_ = Screen::kHome;
      return;
    }
    const int tab_count = static_cast<int>(kTabs.size());
    if (g_ui.nav.tab_prev) tab_ = (tab_ + tab_count - 1) % tab_count;
    if (g_ui.nav.tab_next) tab_ = (tab_ + 1) % tab_count;
    TabList("tabs", kTabs, &tab_, ImVec2(S(20.0f), S(70.0f)), S(272.0f));

    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 panel_min(S(315.0f), S(63.0f));
    const ImVec2 panel_max(size.x - S(16.0f), size.y - S(72.0f));
    list->AddRectFilled(panel_min, panel_max, theme::kPanel, S(22.0f));
    list->AddRect(panel_min, panel_max, theme::kPanelBorder, S(22.0f), 0, std::max(1.0f, S(1.0f)));
    DrawText(list, ImVec2(panel_min.x + S(44.0f), panel_min.y + S(22.0f)), fsize::kTitle, theme::kText,
             kTabs[tab_].c_str());

    float top = panel_min.y + S(78.0f);
    if (game_running_) {
      DrawText(list, ImVec2(panel_min.x + S(44.0f), top - S(6.0f)), fsize::kSmall, theme::kWarn,
               "The game is running: changes apply the next time it starts.");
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
      case 8: DrawAdvancedRows(rows); break;
      case 9: DrawProfileRows(rows); break;
      case 10: DrawAchievementRows(rows); break;
      default: DrawPlannedRows(rows); break;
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

    DrawFooter({{"Q", ""}, {"E", "Tabs"}, {"Enter", "Select"}, {"Esc", "Back"}});
  }

  void DrawGraphicsRows(RowList& rows) {
    SettingChoice(rows, "Language", "kernel.user_language",
                  {{"0", "Auto (system)"}, {"1", "English"}, {"2", "Japanese"}, {"3", "German"}, {"4", "French"},
                   {"5", "Spanish"}, {"6", "Italian"}, {"7", "Korean"}, {"8", "Chinese (Traditional)"},
                   {"9", "Portuguese"}, {"10", "Chinese (Simplified)"}, {"11", "Polish"}, {"12", "Russian"}},
                  "The language the game is told the console uses. Not tested: a language the game has no "
                  "text for falls back to English.");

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
    for (const DisplayInfo& d : displays_) monitors.push_back({std::to_string(d.index), d.label});
    const int saved_monitor = config_.GetInt("ui.monitor");
    if (saved_monitor > static_cast<int>(displays_.size())) {
      monitors.push_back({std::to_string(saved_monitor), std::to_string(saved_monitor) + ": not connected"});
    }
    SettingChoice(rows, "Monitor", "ui.monitor", monitors,
                  "Which screen the game opens on. 'Follow mouse cursor' opens it on the screen the mouse "
                  "is on. Numbers are in the order the game sees the displays.");

    std::vector<Option> gpus = {{"-1", "Auto (fastest)"}};
    for (size_t i = 0; i < gpus_.size(); ++i) gpus.push_back({std::to_string(i), gpus_[i]});
    SettingChoice(rows, "Video device", "gpu.vulkan.device", gpus,
                  "The graphics card the game renders on (Vulkan). Auto picks the best one.");

    SettingChoice(rows, "Aspect ratio", "backbreaker.aspect_ratio",
                  {{"16:9", "16:9 (original)"}, {"21:9", "21:9 ultrawide"}, {"32:9", "32:9 super ultrawide"}},
                  "The shape of the picture the game renders. Ultrawide shows more of the field at the sides "
                  "instead of stretching (the 3D view is widened; menus and HUD keep their layout). 21:9 is "
                  "verified on a 3440x1440 screen.");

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
                    "verified. 3x is experimental. 4x breaks level loading, so it is not offered.")) {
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
    {
      std::error_code ec;
      const char* home = std::getenv("HOME");
      const bool afmf =
          std::filesystem::exists(std::filesystem::path(home ? home : "") /
                                      ".local/share/vulkan/implicit_layer.d/afmf-linux.json", ec) ||
          std::filesystem::exists("/usr/share/vulkan/implicit_layer.d/afmf-linux.json", ec) ||
          std::filesystem::exists("/etc/vulkan/implicit_layer.d/afmf-linux.json", ec);
      if (afmf) {
        SettingToggle(rows, "Frame generation (AFMF)", "backbreaker.frame_generation",
                      "Adds a generated frame between every two real ones (afmf-linux, 2x). Best with FPS limit "
                      "30: the players then move smoothly at 60 shown frames. At higher limits the game repeats "
                      "poses, so it helps less. Adds a little input lag and may smear the HUD. Applies at the "
                      "next start of the game.");
      } else {
        rows.Info("Frame generation (AFMF)", "afmf-linux not installed", nullptr);
      }
    }
#endif

    SettingChoice(rows, "FPS counter", "backbreaker.perf_overlay",
                  {{"off", "Off"}, {"minimal", "Minimal (fps)"}, {"detailed", "Detailed (fps, frame time)"},
                   {"full", "Full (graph and settings)"}},
                  "A small performance overlay in the top-left corner of the game. Can also be changed in "
                  "game with F1.");

    SettingChoice(rows, "In-game menu theme", "backbreaker.menu_theme",
                  {{"navy", "Navy (like this launcher)"}, {"dark", "Dark (ImGui DarkStyle)"}},
                  "The look of the F1 menu and the FPS counter. Dark is the \"DarkStyle\" shared in Dear "
                  "ImGui's style thread (github.com/ocornut/imgui/issues/707).");

    SettingChoice(rows, "Anti-aliasing", "gpu.xenos.swap_post_effect",
                  {{"none", "Off"}, {"fxaa", "FXAA"}, {"fxaa_extreme", "FXAA (extreme)"}},
                  "Smooths jagged edges after the frame is drawn. FXAA is verified.");

    if (rows.Action("Restore defaults", "Reset graphics",
                    "Puts every graphics setting on this page back to the game's default (60 fps, 1x, "
                    "fullscreen).")) {
      for (const char* name :
           {"kernel.user_language", "ui.fullscreen", "ui.fullscreen_exclusive", "ui.window_width",
            "ui.window_height", "ui.monitor", "gpu.vulkan.device", "gpu.xenos.present_letterbox",
            "backbreaker.aspect_ratio",
            "gpu.resolution_scale_x", "gpu.resolution_scale_y", "gpu.vsync", "gpu.vblank_rate",
            "gpu.anisotropic_override", "gpu.xenos.swap_post_effect", "backbreaker.perf_overlay", "backbreaker.frame_generation",
            "backbreaker.menu_theme"}) {
        config_.Set(name, DefaultOf(name));
      }
      Save();
      status_ = "Graphics settings reset";
    }
  }

  std::string DefaultOf(const char* name) {
    // Get() falls back to the default once the key is gone, so read it from an empty config.
    GameConfig empty{std::filesystem::path()};
    return empty.Get(name);
  }

  void DrawAudioRows(RowList& rows) {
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

  void DrawGameplayRows(RowList& rows) {
    SettingChoice(rows, "Field of view", "backbreaker.fov",
                  {{"0.75", "0.75x (zoomed in)"}, {"0.85", "0.85x"}, {"1", "1x (original)"}, {"1.1", "1.1x"},
                   {"1.2", "1.2x"}, {"1.3", "1.3x"}, {"1.4", "1.4x"}, {"1.5", "1.5x (widest)"}},
                  "How much of the field the gameplay and replay camera shows. Higher zooms out. Menus are "
                  "not affected. Can also be changed in game with F1.");

    SettingToggle(rows, "Camera smoothing (experimental)", "backbreaker.camera_smoothing",
                  "The game moves its camera only 30 times a second. This blends the camera between those "
                  "updates, so turning looks smooth at 60 fps and above. Experimental: players still move "
                  "30 times a second, so your player shakes slightly on screen. Applies at once; also in F1.");

    if (rows.Action("Restore defaults", "Reset gameplay", "Puts the gameplay settings back to the original.")) {
      for (const char* name : {"backbreaker.fov", "backbreaker.camera_smoothing"}) config_.Set(name, DefaultOf(name));
      Save();
      status_ = "Gameplay settings reset";
    }
  }

  void DrawControlsRows(RowList& rows) {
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
      for (const char* name : {"hid.vibration", "hid.guide_button", "hid.background_input", "hid.shared_pads"})
        config_.Set(name, DefaultOf(name));
      Save();
      status_ = "Control settings reset";
    }
  }

  // The simple keyboard layout designed for Backbreaker's moves (from the in-game controls screen:
  // LS move, RT sprint, A jump, X barge, B tackle, Y slide, LB/RB showboat, LB+RB super showboat,
  // RS up-left/up-right juke, RS down-left/down-right spin). One key on two stick directions gives a
  // diagonal, so Q/E juke and Z/X spin. The mouse does not move the right stick here (mouse wobble
  // would trigger jukes); the buttons are used instead.
  void ApplySimpleKeyboardLayout() {
    static const std::pair<const char*, const char*> kLayout[] = {
        {"hid.keybind_lstick_up", "W"},           {"hid.keybind_lstick_down", "S"},
        {"hid.keybind_lstick_left", "A"},         {"hid.keybind_lstick_right", "D"},
        {"hid.keybind_right_trigger", "Shift"},   {"hid.keybind_left_trigger", "G"},
        {"hid.keybind_a", "Space,Return"},        {"hid.keybind_x", "LMB,R"},
        {"hid.keybind_b", "RMB,F,Backspace"},     {"hid.keybind_y", "C,Control"},
        {"hid.keybind_left_shoulder", "1,3"},     {"hid.keybind_right_shoulder", "2,3"},
        {"hid.keybind_rstick_up", "T,Q,E"},       {"hid.keybind_rstick_down", "B,Z,X"},
        {"hid.keybind_rstick_left", "Q,Z"},       {"hid.keybind_rstick_right", "E,X"},
        {"hid.keybind_start", "Escape,Tab"},      {"hid.keybind_back", "V"},
        {"hid.keybind_dpad_up", "Up"},            {"hid.keybind_dpad_down", "Down"},
        {"hid.keybind_dpad_left", "Left"},        {"hid.keybind_dpad_right", "Right"},
        {"hid.keybind_lstick_press", ""},         {"hid.keybind_rstick_press", ""},
        {"hid.keybind_guide", ""},
        {"hid.mnk_mode", "true"},                 {"hid.mnk_mouse", "false"},
    };
    for (const auto& [name, value] : kLayout) config_.Set(name, value);
    Save();
    status_ = "Backbreaker keyboard layout set";
    status_time_ = SDL_GetTicks();
  }

  void DrawKeyboardRows(RowList& rows) {
    if (rows.Action("Simple layout", "Use Backbreaker layout",
                    "Sets keys made for this game: WASD move, Shift sprint, Space jump, left mouse or R "
                    "barge, right mouse or F tackle, C or Ctrl slide, Q/E juke left/right, Z/X spin "
                    "left/right, T/B right stick up/down, 1 or 2 showboat, 3 super showboat, Esc pause, arrow keys in menus, Enter "
                    "confirm, Backspace back. Turns keyboard play on and mouse-look off. Each key can still "
                    "be changed below.")) {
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
      std::string keys = config_.Get(bind.setting);
      if (keys.empty()) keys = "(none)";
      for (char& c : keys) if (c == ',') c = '/';
      const std::string shown = waiting ? "Press a key..." : keys;
      if (rows.Action(bind.label, shown.c_str(),
                      "Enter: replace with the next key or mouse button you press (Esc cancels). Right "
                      "arrow: add a second key. Left arrow: clear. Hold Shift/Ctrl/Alt for a combination.") &&
          !waiting_any && SDL_GetTicks() > ignore_accept_until_) {
        capture_ = bind.setting;
        capture_add_ = false;
      }
      if (rows.LastRowFocused() && !waiting_any) {
        if (g_ui.nav.right) {
          capture_ = bind.setting;
          capture_add_ = true;
        } else if (g_ui.nav.left) {
          config_.Set(bind.setting, "");
          Save();
        }
      }
    }
    if (rows.Action("Restore defaults", "Reset keys", "Puts every key binding back to the original layout.")) {
      for (const KeyBind& bind : kKeyBinds) config_.Set(bind.setting, DefaultOf(bind.setting));
      for (const char* name : {"hid.mnk_mode", "hid.mnk_mouse", "hid.mnk_sensitivity"}) config_.Set(name, DefaultOf(name));
      Save();
      status_ = "Keyboard settings reset";
    }
  }

  void DrawGamepadRows(RowList& rows) {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (count == 0) rows.Info("Connected controllers", "None found", nullptr);
    for (int i = 0; i < count; ++i) {
      const char* name = SDL_GetGamepadNameForID(ids[i]);
      const std::string label = "Controller " + std::to_string(i + 1);
      rows.Info(label.c_str(), name ? name : "Unknown controller", nullptr);
    }
    SDL_free(ids);
    const std::vector<Option> deadzones = {{"0", "Off (default)"}, {"0.05", "5%"},  {"0.1", "10%"},
                                           {"0.15", "15%"},        {"0.2", "20%"},  {"0.25", "25%"},
                                           {"0.3", "30%"}};
    SettingChoice(rows, "Left stick deadzone", "hid.left_stick_deadzone", deadzones,
                  "Ignores small left-stick movements. Raise it if your player creeps without you touching the "
                  "stick (a worn controller).");
    SettingChoice(rows, "Right stick deadzone", "hid.right_stick_deadzone", deadzones,
                  "Ignores small right-stick movements (jukes and spins). Raise it if moves trigger on their own.");
    SettingToggle(rows, "Vibration", "hid.vibration", "Lets the game rumble your controller.");
    if (rows.Action("Restore defaults", "Reset gamepad", "Puts the deadzones and vibration back to the original.")) {
      for (const char* name : {"hid.left_stick_deadzone", "hid.right_stick_deadzone", "hid.vibration"})
        config_.Set(name, DefaultOf(name));
      Save();
      status_ = "Gamepad settings reset";
    }
  }

  // A connected controller as the game identifies it for hid.player_order.
  struct PadEntry {
    std::string id;    // "vvvv:pppp" or "vvvv:pppp:serial"
    std::string name;  // shortened for display
  };

  static std::vector<PadEntry> ConnectedPads() {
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
  static std::array<int, 4> AssignPads(const std::vector<PadEntry>& pads, const std::vector<std::string>& order,
                                       int mnk_player /* 0-3, -1 = keyboard off */) {
    std::array<int, 4> slot{-1, -1, -1, -1};
    std::array<bool, 4> taken{};
    std::vector<bool> placed(pads.size(), false);
    for (int player = 0; player < 4 && player < static_cast<int>(order.size()); ++player) {
      if (order[player].empty() || taken[player]) continue;
      int found = -1;
      for (int pass = 0; pass < 2 && found < 0; ++pass) {
        for (size_t i = 0; i < pads.size(); ++i) {
          if (placed[i]) continue;
          const bool match = pass == 0 ? pads[i].id == order[player]
                                       : pads[i].id.compare(0, 9, order[player], 0, 9) == 0;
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

  static std::vector<std::string> SplitList(const std::string& text) {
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

  void DrawSplitScreenRows(RowList& rows) {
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
        const std::string label = "Player " + std::to_string(player + 1) +
                                  (player == mnk_player ? " (+ keyboard)" : "");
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
                    "keyboard alone is player 2. Applies at the next "
                    "start of the game.",
                    mnk && !shared)) {
      config_.Set("hid.mnk_player", on_p2 ? "2" : "1");
      Save();
    }
    SettingToggle(rows, "All controllers are player 1", "hid.shared_pads",
                  "On: every controller drives player 1, so there is no player 2. Turn it off for split-screen. "
                  "Applies at the next start of the game.");
    if (rows.Action("Player order", "Reset to automatic",
                    "Forgets the chosen order: players are numbered in the order controllers connect, and the "
                    "keyboard plays as player 1.")) {
      config_.Set("hid.player_order", "");
      config_.Set("hid.mnk_player", "1");
      Save();
      status_ = "Player order reset";
    }
    rows.Info("Second player", "Plays as a guest, no sign-in needed", nullptr);
  }

  // Puts a controller on a player (swapping with whoever had it) and writes hid.player_order.
  void SetPlayer(int player, int chosen, const std::vector<PadEntry>& pads, std::array<int, 4> slot) {
    {
      const int from = std::find(slot.begin(), slot.end(), chosen) - slot.begin();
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
    status_ = "Player order saved (applies at the next start)";
    status_time_ = SDL_GetTicks();
  }

  void DrawProfileRows(RowList& rows) {
    if (!ImGui::IsAnyItemActive()) profile_name_edit_ = config_.Get("kernel.user_name");  // not typing: show the saved name
    std::string& name = profile_name_edit_;
    if (rows.Text("Profile name", &name,
                  "Your gamertag: the name the game is told the signed-in player has (up to 15 characters). "
                  "Saves and achievements stay with the profile when you rename it. Applies at the next start "
                  "of the game. Click the name (or press Enter) and type; Enter or clicking elsewhere saves, Esc undoes.", 290.0f)) {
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
    if (!achievements_loaded_) {
      achievements_error_.clear();
      LoadAchievements(paths_.cache_dir, paths_.rexglue_tool, paths_.game_dir, paths_.user_dir, achievements_, achievements_error_);
      achievements_loaded_ = true;
    }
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
    const bool has_save = std::filesystem::exists(paths_.user_dir / "B13EBABEBABEBABE/58410B39", ec);
    rows.Info("Game save", has_save ? "Present" : "None yet", nullptr);
    rows.Info("Players 2-4", "Not signed in (guests)", nullptr);
    if (rows.Action("Save files", "Open folder", "The profile's save folder.")) {
      OpenFolder(has_save ? paths_.user_dir / "B13EBABEBABEBABE/58410B39" : paths_.user_dir);
    }
  }

  void DrawAdvancedRows(RowList& rows) {
    rows.Info("Game", game_running_ ? (close_deadline_ ? "Closing..." : "Running") : "Not running", nullptr);
    if (rows.Action("Close the game", game_running_ ? "Close game" : "Not running",
                    "Closes the game when it is stuck, frozen or crashed but still open. It is asked to quit "
                    "first; if it is still there after 3 seconds it is killed. Unsaved progress is lost.") &&
        game_running_ && !close_deadline_) {
      const int n = CloseGame(false);
      close_deadline_ = SDL_GetTicks() + 3000;
      status_ = n ? "Asking the game to quit..." : "No game process found";
      status_time_ = SDL_GetTicks();
    }
    bool close_on_launch = launcher_settings_.close_on_launch;
    if (rows.Toggle("Close the launcher when the game starts", &close_on_launch,
                    "Quits this launcher as soon as the game is running.")) {
      launcher_settings_.close_on_launch = close_on_launch;
      SaveLauncherSettings();
    }
    if (rows.Text("Extra launch options", &launcher_settings_.extra_args,
                  "Extra options passed to the game on Play, separated by spaces, for example "
                  "--backbreaker.fov=1.2 or --log.level=trace. Any game setting can be given as "
                  "--section.name=value; it wins over the saved settings for that run. Click the box (or "
                  "press Enter) and type; Enter or clicking elsewhere saves.")) {
      SaveLauncherSettings();
    }
    if (rows.Action("Saves and achievements", "Open folder",
                    "The game's save files, achievement unlocks and shader cache (user/ next to the game).")) {
      OpenFolder(paths_.user_dir);
    }
    if (rows.Action("Settings file", "Open folder",
                    "The folder holding backbreaker.toml, the settings file shared by this launcher and the "
                    "game's F1 menu.")) {
      OpenFolder(paths_.config_file.parent_path());
    }
    if (rows.Action("Logs", "Open folder", "A log for every game start (run_<time>.log) and install.")) {
      OpenFolder(paths_.logs_dir);
    }
    if (rows.Action("Game files", "Open folder", "The installed game files (game/).")) {
      OpenFolder(paths_.game_dir);
    }
  }

  void SaveLauncherSettings() {
    if (launcher_settings_.Save(paths_.launcher_settings)) {
      status_ = "Saved";
      status_time_ = SDL_GetTicks();
    } else {
      error_ = "Could not write " + paths_.launcher_settings.string();
    }
  }

  SDL_Texture* Icon(const std::filesystem::path& path) {
    auto it = icons_.find(path.string());
    if (it != icons_.end()) return it->second;
    SDL_Texture* texture = nullptr;
    if (SDL_Surface* surface = SDL_LoadPNG(path.string().c_str())) {
      texture = SDL_CreateTextureFromSurface(g_renderer, surface);
      SDL_DestroySurface(surface);
    }
    icons_[path.string()] = texture;
    return texture;
  }

  void DrawAchievementRows(RowList& rows) {
    if (!achievements_loaded_) {
      achievements_error_.clear();
      LoadAchievements(paths_.cache_dir, paths_.rexglue_tool, paths_.game_dir, paths_.user_dir, achievements_, achievements_error_);
      achievements_loaded_ = true;
    }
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
        if (SDL_Texture* tex = Icon(a.icon)) {
          list->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(tex)), icon_min,
                         ImVec2(icon_min.x + icon, icon_min.y + icon), ImVec2(0, 0), ImVec2(1, 1),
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

  void DrawPlannedRows(RowList& rows) {
    static const char* kPlans[] = {
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        "Planned last: LAN or online play to replace Xbox Live. A research project.",
        nullptr,
        nullptr,
        nullptr,
    };
    rows.Info(kPlans[tab_] ? "Coming in a later step" : "", "", nullptr);
    ImGui::PushFont(g_ui.font, S(fsize::kBody - 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(160, 172, 196, 255));
    ImGui::Dummy(ImVec2(1.0f, S(10.0f)));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - S(20.0f));
    ImGui::TextUnformatted(kPlans[tab_] ? kPlans[tab_] : "");
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }

  // ---- install ----------------------------------------------------------------------------

  void DrawInstall() {
    const InstallSnapshot job = installer_.Snapshot();
    const bool busy = job.state == InstallSnapshot::State::kRunning;
    if ((HeaderBack("Install game files") || g_ui.nav.back) && !busy) {
      if (job.state != InstallSnapshot::State::kIdle) installer_.Reset();
      screen_ = Screen::kHome;
      return;
    }
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const ImVec2 panel_min(S(60.0f), S(80.0f));
    const ImVec2 panel_max(size.x - S(60.0f), size.y - S(90.0f));
    list->AddRectFilled(panel_min, panel_max, theme::kPanel, S(22.0f));
    list->AddRect(panel_min, panel_max, theme::kPanelBorder, S(22.0f), 0, std::max(1.0f, S(1.0f)));
    const GameFilesCheck& files = CheckInstalledFiles();
    const bool have_files = files.ok;
    float y = panel_min.y + S(30.0f);
    const float x = panel_min.x + S(44.0f);
    DrawText(list, ImVec2(x, y), fsize::kTitle, theme::kText, "Install game files");
    y += S(58.0f);
    if (have_files) {
      DrawText(list, ImVec2(x, y), fsize::kBody, theme::kGood, "The game files are installed and verified.");
      y += S(32.0f);
    } else {
      ImGui::PushFont(g_ui.font, S(fsize::kBody));
      ImGui::SetCursorScreenPos(ImVec2(x, y));
      ImGui::PushTextWrapPos(panel_max.x - S(44.0f));
      ImGui::PushStyleColor(ImGuiCol_Text, theme::kBad);
      ImGui::TextUnformatted(files.problem.c_str());
      ImGui::PopStyleColor();
      ImGui::PopTextWrapPos();
      ImGui::PopFont();
      y = ImGui::GetCursorScreenPos().y + S(6.0f);
      DrawText(list, ImVec2(x, y), fsize::kSmall, theme::kTextDim,
               "Needed: Backbreaker: Vengeance, Xbox Live Arcade (title 58410B39, media ID 47A2F1BB), "
               "default.xex version 0.0.0.2 without a title update.");
      y += S(28.0f);
    }
    const std::string where = "Game folder: " + paths_.game_dir.string();
    DrawText(list, ImVec2(x, y), fsize::kBody - 1.0f, theme::kTextDim, where.c_str());
    y += S(50.0f);

    if (job.state == InstallSnapshot::State::kIdle) {
      DrawText(list, ImVec2(x, y), fsize::kBody - 1.0f, theme::kText,
               "Use your own copy of the game. Pick it below, or drag it onto this window.");
      y += S(44.0f);
      ImGui::SetCursorScreenPos(ImVec2(x - S(16.0f), y));
      install_rows_.Begin("install", &install_focus_, ImVec2(panel_max.x - x - S(30.0f), S(200.0f)));
      if (install_rows_.Action("Install from a file", "Choose file",
                               "A zip/7z/rar archive, an Xbox Live Arcade package (the file in "
                               "58410B39/000D0000/) or a disc image (.iso). It is extracted and checked; "
                               "the original file is not changed.") &&
          !game_running_) {
        const SDL_DialogFileFilter filters[] = {{"Game files", "zip;7z;rar;iso;xiso"}, {"All files", "*"}};
        SDL_ShowOpenFileDialog(OnPicked, nullptr, g_window, filters, 2, nullptr, false);
      }
      if (install_rows_.Action("Use a folder of extracted files", "Choose folder",
                               "A folder that already holds default.xex, media/ and packedfilesx360/ (or a "
                               "folder holding the package). The files are copied; your folder is not "
                               "changed.") &&
          !game_running_) {
        SDL_ShowOpenFolderDialog(OnPicked, nullptr, g_window, nullptr, false);
      }
      install_rows_.End();
      if (game_running_) {
        DrawText(list, ImVec2(x, y + S(200.0f)), fsize::kBody - 1.0f, theme::kWarn,
                 "Close the game before installing.");
      }
      if (have_files) {
        DrawText(list, ImVec2(x, panel_max.y - S(56.0f)), fsize::kSmall, theme::kTextDim,
                 "Installing again keeps the current files: the old game folder is renamed to game.old-<date>.");
      }
      DrawFooter({{"Enter", "Select"}, {"Esc", "Back"}});
      return;
    }

    // Running or finished.
    const ImU32 color = job.state == InstallSnapshot::State::kFailed ? theme::kBad
                        : job.state == InstallSnapshot::State::kDone ? theme::kGood
                                                                     : theme::kText;
    const char* head = job.state == InstallSnapshot::State::kFailed ? "Install failed"
                       : job.state == InstallSnapshot::State::kDone ? "Install complete"
                                                                    : job.step.c_str();
    DrawText(list, ImVec2(x, y), fsize::kBody + 2.0f, color, head);
    y += S(44.0f);
    if (busy) {
      const ImVec2 bar_min(x, y), bar_max(panel_max.x - S(44.0f), y + S(16.0f));
      list->AddRectFilled(bar_min, bar_max, theme::kBox, S(8.0f));
      double p = job.progress;
      if (p < 0) p = std::fmod(SDL_GetTicks() / 1500.0, 1.0);  // unknown: moving marker
      const float w = (bar_max.x - bar_min.x) * static_cast<float>(std::clamp(p, 0.02, 1.0));
      list->AddRectFilled(bar_min, ImVec2(bar_min.x + w, bar_max.y), theme::kAccent, S(8.0f));
      y += S(36.0f);
      DrawText(list, ImVec2(x, y), fsize::kSmall, theme::kTextDim, "This can take a minute. Please wait.");
      DrawFooter({});
      return;
    }
    ImGui::PushFont(g_ui.font, S(fsize::kBody - 1.0f));
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushTextWrapPos(panel_max.x - S(44.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, theme::kText);
    ImGui::TextUnformatted(job.detail.c_str());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    if (g_ui.nav.accept) {
      installer_.Reset();
      std::error_code build_ec;
      screen_ = job.state != InstallSnapshot::State::kDone ? Screen::kInstall
                : std::filesystem::exists(paths_.game_binary, build_ec) ? Screen::kHome
                                                                         : Screen::kPrepare;
    }
    DrawFooter({{"Enter", job.state == InstallSnapshot::State::kDone ? "Done" : "Try again"}, {"Esc", "Back"}});
  }

  // ---- prepare ----------------------------------------------------------------------------

  void DrawPrepare() {
    const InstallSnapshot job = preparer_.Snapshot();
    const bool busy = job.state == InstallSnapshot::State::kRunning;
    if (HeaderBack("Prepare game") || g_ui.nav.back) {
      // The build keeps running in the background when leaving this screen.
      if (!busy && job.state != InstallSnapshot::State::kIdle) preparer_.Reset();
      screen_ = Screen::kHome;
      return;
    }
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const ImVec2 panel_min(S(60.0f), S(80.0f));
    const ImVec2 panel_max(size.x - S(60.0f), size.y - S(90.0f));
    list->AddRectFilled(panel_min, panel_max, theme::kPanel, S(22.0f));
    list->AddRect(panel_min, panel_max, theme::kPanelBorder, S(22.0f), 0, std::max(1.0f, S(1.0f)));
    float y = panel_min.y + S(30.0f);
    const float x = panel_min.x + S(44.0f);
    const float wrap = panel_max.x - S(44.0f);
    auto paragraph = [&](const std::string& text, ImU32 color, float font) {
      ImGui::PushFont(g_ui.font, S(font));
      ImGui::SetCursorScreenPos(ImVec2(x, y));
      ImGui::PushTextWrapPos(wrap);
      ImGui::PushStyleColor(ImGuiCol_Text, color);
      ImGui::TextUnformatted(text.c_str());
      ImGui::PopStyleColor();
      ImGui::PopTextWrapPos();
      ImGui::PopFont();
      y = ImGui::GetCursorScreenPos().y + S(10.0f);
    };
    DrawText(list, ImVec2(x, y), fsize::kTitle, theme::kText, "Prepare game");
    y += S(58.0f);

    if (job.state == InstallSnapshot::State::kIdle) {
      const GameFilesCheck& files = CheckInstalledFiles();
      std::error_code ec;
      const bool have_build = std::filesystem::exists(paths_.game_binary, ec);
      paragraph("This builds the native game on your computer from your own default.xex: the recompiler "
                "translates the game's code to C++, which is then compiled. Nothing from the game is included "
                "with this project; everything is made here, from your files.",
                theme::kText, fsize::kBody - 1.0f);
      const bool sdk_ready =
          std::filesystem::exists(paths_.sdk_prefix / "lib/cmake/rexglue/rexglueConfig.cmake", ec);
      paragraph(sdk_ready ? "It takes a few minutes and needs about 500 MB of free space."
                          : "The first time it also builds the ReXGlue SDK, which takes longer and needs about "
                            "1.5 GB of free space in all.",
                theme::kTextDim, fsize::kBody - 1.0f);
      const std::vector<std::string> missing = Preparer::MissingTools();
      std::string blocker;
      if (!files.ok) blocker = "Install the game files first.";
      else if (!missing.empty()) {
        blocker = "Missing build tools:";
        for (const std::string& m : missing) blocker += " " + m;
        blocker += ". Install clang, lld, cmake and ninja from your distribution (Arch: pacman -S clang lld cmake "
                   "ninja; Debian/Ubuntu: apt install clang lld cmake ninja-build).";
      } else if (game_running_) blocker = "Close the game first.";
      if (!blocker.empty()) paragraph(blocker, theme::kBad, fsize::kBody - 1.0f);
      else if (have_build) paragraph("The game is already prepared. Preparing again rebuilds what changed.",
                                     theme::kGood, fsize::kBody - 1.0f);
      y += S(14.0f);
      ImGui::SetCursorScreenPos(ImVec2(x - S(16.0f), y));
      prepare_rows_.Begin("prepare", &prepare_focus_, ImVec2(panel_max.x - x - S(30.0f), S(72.0f)));
      if (prepare_rows_.Action("Build the game", have_build ? "Rebuild" : "Start",
                               "Runs the recompiler and the compiler. The log is written to logs/prepare_<time>.log.") &&
          blocker.empty()) {
        preparer_.Start();
      }
      prepare_rows_.End();
      DrawFooter({{"Enter", "Select"}, {"Esc", "Back"}});
      return;
    }

    const ImU32 color = job.state == InstallSnapshot::State::kFailed ? theme::kBad
                        : job.state == InstallSnapshot::State::kDone ? theme::kGood
                                                                     : theme::kText;
    const char* head = job.state == InstallSnapshot::State::kFailed ? "Preparing failed"
                       : job.state == InstallSnapshot::State::kDone ? "The game is ready"
                                                                    : job.step.c_str();
    DrawText(list, ImVec2(x, y), fsize::kBody + 2.0f, color, head);
    y += S(44.0f);
    if (busy) {
      const ImVec2 bar_min(x, y), bar_max(wrap, y + S(16.0f));
      list->AddRectFilled(bar_min, bar_max, theme::kBox, S(8.0f));
      double p = job.progress;
      if (p < 0) p = std::fmod(SDL_GetTicks() / 1500.0, 1.0);
      const float w = (bar_max.x - bar_min.x) * static_cast<float>(std::clamp(p, 0.02, 1.0));
      list->AddRectFilled(bar_min, ImVec2(bar_min.x + w, bar_max.y), theme::kAccent, S(8.0f));
      y += S(30.0f);
      char pct[64];
      std::snprintf(pct, sizeof(pct), "%d%%", static_cast<int>(std::clamp(job.progress, 0.0, 1.0) * 100.0 + 0.5));
      DrawText(list, ImVec2(x, y), fsize::kSmall, theme::kTextDim, pct);
      y += S(30.0f);
      paragraph("This takes a while; the launcher can stay open in the background. Your computer will be busy "
                "while it compiles.",
                theme::kTextDim, fsize::kSmall);
      DrawFooter({{"Esc", "Back (keeps building)"}});
      return;
    }
    paragraph(job.detail, theme::kText, fsize::kBody - 1.0f);
    if (g_ui.nav.accept) {
      preparer_.Reset();
      screen_ = job.state == InstallSnapshot::State::kDone ? Screen::kHome : Screen::kPrepare;
    }
    DrawFooter({{"Enter", job.state == InstallSnapshot::State::kDone ? "Done" : "Try again"}, {"Esc", "Back"}});
  }

  ProjectPaths paths_;
  GameConfig config_;
  InputState input_;
  std::vector<DisplayInfo> displays_;
  std::vector<std::string> gpus_;
  Screen screen_ = Screen::kHome;
  int home_focus_ = 0;
  bool home_ready_ = true;
  bool home_files_ = true;
  Preparer preparer_;
  bool files_checked_ = false;
  GameFilesCheck files_check_;
  std::filesystem::file_time_type files_stamp_{};
  uintmax_t files_bytes_ = 0;
  int tab_ = 0;
  int focus_[11] = {};
  RowList rows_[11];
  Installer installer_;
  RowList install_rows_;
  RowList prepare_rows_;
  int prepare_focus_ = 0;
  const char* capture_ = nullptr;  // setting waiting for a key
  LauncherSettings launcher_settings_;
  std::string profile_name_edit_;
  Uint64 close_deadline_ = 0;
  std::vector<AchievementInfo> achievements_;
  std::string achievements_error_;
  bool achievements_loaded_ = false;
  std::map<std::string, SDL_Texture*> icons_;
  bool capture_add_ = false;
  Uint64 ignore_accept_until_ = 0;
  int install_focus_ = 0;
  bool game_running_ = false;
  bool launching_ = false;
  Uint64 launch_time_ = 0;
  Uint64 next_poll_ = 0;
  std::string status_;
  Uint64 status_time_ = 0;
  std::string error_;
  bool quit_ = false;
};

ImFont* LoadFont() {
  ImGuiIO& io = ImGui::GetIO();
  const char* candidates[] = {
      "/usr/share/fonts/liberation/LiberationSerif-Regular.ttf",
      "/usr/share/fonts/TTF/DejaVuSerif.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
  };
  for (const char* path : candidates) {
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
      if (ImFont* font = io.Fonts->AddFontFromFileTTF(path, 20.0f)) return font;
    }
  }
  return io.Fonts->AddFontDefault();
}

}  // namespace

int main(int, char**) {
  SDL_SetHint(SDL_HINT_APP_ID, "backbreaker-launcher");
  SDL_SetHint(SDL_HINT_APP_NAME, "Backbreaker Launcher");
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }
  SDL_Window* window = SDL_CreateWindow("Backbreaker: Vengeance - Launcher", 1570, 864,
                                        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
  if (!window) {
    std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    return 1;
  }
  SDL_SetWindowMinimumSize(window, 960, 560);
  g_window = window;
  SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
  if (!renderer) {
    std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
    return 1;
  }
  SDL_SetRenderVSync(renderer, 1);
  g_renderer = renderer;
  SDL_ShowWindow(window);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.LogFilename = nullptr;
  ImGui::StyleColorsDark();
  ImGui::GetStyle().ScrollbarRounding = 4.0f;
  g_ui.font = LoadFont();
  ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
  ImGui_ImplSDLRenderer3_Init(renderer);

  Launcher launcher;
  int redraw = 3;
  // Test hooks: render off-screen (SDL_VIDEO_DRIVER=offscreen) and save frame 6 as a BMP.
  const char* screenshot = std::getenv("BB_LAUNCHER_SCREENSHOT");
  if (const char* spec = std::getenv("BB_LAUNCHER_SCREEN")) launcher.OpenForTest(spec);
  int frames = 0;
  while (!launcher.quit()) {
    NavInput nav;
    const bool held = launcher.input().Update(nav);
    const int timeout = (held || redraw > 0 || nav.Any()) ? 16 : 250;
    SDL_Event e;
    bool quit = false;
    if (SDL_WaitEventTimeout(&e, timeout)) {
      do {
        if (launcher.CaptureEvent(e)) continue;
        ImGui_ImplSDL3_ProcessEvent(&e);
        launcher.input().HandleEvent(e, nav);
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) quit = true;
        if (e.type == SDL_EVENT_DROP_FILE) launcher.Dropped(e.drop.data);
        if (e.type == SDL_EVENT_DISPLAY_ADDED || e.type == SDL_EVENT_DISPLAY_REMOVED) launcher.RefreshDisplays();
      } while (SDL_PollEvent(&e));
      redraw = 3;
    }
    if (quit) break;
    if (io.WantTextInput) nav = NavInput{};  // typing in a text field: keys are text, not navigation
    if (launcher.Poll()) redraw = std::max(redraw, 1);
    if (nav.Any()) redraw = 3;
    if (screenshot || launcher.Installing()) redraw = 3;
    if (redraw <= 0) continue;
    --redraw;

    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    g_ui.s = std::clamp(std::min(io.DisplaySize.x / 1570.0f, io.DisplaySize.y / 864.0f), 0.6f, 3.0f);
    g_ui.nav = nav;
    g_ui.mouse_moved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
    ImGui::PushFont(g_ui.font, std::round(S(fsize::kBody)));
    launcher.Draw();
    ImGui::PopFont();
    ImGui::Render();
    SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(renderer, 8, 16, 32, 255);
    SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
    if (screenshot && !launcher.Installing() && ++frames == 6) {
      if (SDL_Surface* shot = SDL_RenderReadPixels(renderer, nullptr)) {
        SDL_SaveBMP(shot, screenshot);
        SDL_DestroySurface(shot);
      }
      break;
    }
    SDL_RenderPresent(renderer);
  }

  ImGui_ImplSDLRenderer3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}
