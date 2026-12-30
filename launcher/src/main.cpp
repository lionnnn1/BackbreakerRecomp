// Backbreaker: Vengeance launcher (Linux). Home screen (Play, Settings, Install, folders), a settings
// screen modelled on the community recomp launchers, and game start-up through run_backbreaker.sh.
// Settings are written to the game's own backbreaker.toml, the same file the in-game F1 menu saves.

#include <SDL3/SDL.h>
#ifdef _WIN32
#include <SDL3/SDL_main.h>  // provides WinMain for the windowed program
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <array>
#include <map>
#include <optional>
#include <sstream>
#include <mutex>
#include <toml++/toml.hpp>
#include <string>
#include <vector>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include "headless.h"
#include "game_config.h"
#include "install.h"
#include "prepare.h"
#include "achievements.h"
#include "platform.h"
#include "key_names.h"
#include "settings_pages.h"
#include "widgets.h"
#include "friends.h"
#include "friends_store.h"
#include "leaderboard.h"

namespace {

float S(float v) { return v * g_ui.s; }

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


enum class Screen { kHome, kSettings, kInstall, kPrepare, kFriends, kLeaderboards };

SDL_Window* g_window = nullptr;
SDL_Renderer* g_renderer = nullptr;

// File/folder dialog results arrive on another thread; the launcher picks them up when it polls.
std::mutex g_picked_mutex;
std::string g_picked;
void OnPicked(void*, const char* const* files, int) {
  if (files && files[0]) {
    std::lock_guard lock(g_picked_mutex);
    g_picked = files[0];
  }
}

class Launcher final : public SettingsHost {
 public:
  Launcher()
      : paths_(FindProjectPaths()),
        config_(paths_.config_file),
        installer_(paths_.root, paths_.game_dir, paths_.logs_dir),
        preparer_(paths_),
        pages_(*this) {
    std::string err;
    config_.Load(err);
    if (!err.empty()) pages_.SetError(err);
    launcher_settings_.Load(paths_.launcher_settings);
    displays_ = ListDisplays();
    gpus_ = ListVulkanDevices();
    game_running_ = IsGameRunning();
  }

  bool quit() const { return quit_; }
  // Test hook: BB_LAUNCHER_SCREEN=home|install|friends|settings[:tab][:row]
  void OpenForTest(const std::string& spec) {
    if (spec.rfind("settings", 0) == 0) {
      screen_ = Screen::kSettings;
      int t = 0, r = 0;
      std::sscanf(spec.c_str(), "settings:%d:%d", &t, &r);
      pages_.OpenTab(t, r);
    } else if (spec == "friends") {
      screen_ = Screen::kFriends;
    } else if (spec == "leaderboards") {
      screen_ = Screen::kLeaderboards;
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
    if (!pages_.Capturing()) return false;
    std::string name;
    switch (e.type) {
      case SDL_EVENT_KEY_DOWN:
        if (e.key.repeat) return true;
        if (e.key.scancode == SDL_SCANCODE_ESCAPE) {
          pages_.CancelCapture();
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
      pages_.SetError("That key cannot be used by the game. Press another key, or Esc to cancel.");
      return true;
    }
    pages_.FinishCapture(name);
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
        launcher_settings_.Load(paths_.launcher_settings);  // the settings page or F1 may have changed it
        if (launching_ && launcher_settings_.close_on_launch) quit_ = true;
        launching_ = false;
      } else {
        close_deadline_ = 0;
        pages_.ReloadAchievements();  // the game may have unlocked some
      }
    }
    if (close_deadline_ && now > close_deadline_ && game_running_) {
      const int killed = ::CloseGame(true);
      close_deadline_ = 0;
      if (killed) pages_.SetStatus("The game did not quit; it was killed.");
      changed = true;
    }
    if (launching_ && now > launch_time_ + 15000) {
      launching_ = false;
      pages_.SetError("The game did not start. See the newest file in logs/.");
      changed = true;
    }
    std::string err;
    if (config_.ReloadIfChanged(err)) {
      changed = true;
      if (!err.empty()) pages_.SetError(err);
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
      case Screen::kFriends: DrawFriends(); break;
      case Screen::kLeaderboards: DrawLeaderboards(); break;
    }
    ImGui::End();
  }

 private:
  // ---- common pieces ------------------------------------------------------------------------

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
    enum Action { kPlay, kSettings, kFriends, kInstall, kPrepare, kGameFolder, kLogsFolder, kQuit };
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
    items.push_back({"Friends", true, kFriends});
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
      pages_.ClearError();
      switch (items[activated].action) {
        case kPlay: Play(); break;
        case kSettings: screen_ = Screen::kSettings; break;
        case kFriends: screen_ = Screen::kFriends; break;
        case kInstall: screen_ = Screen::kInstall; break;
        case kPrepare: screen_ = Screen::kPrepare; break;
        case kGameFolder: ::OpenFolder(paths_.data_dir); break;
        case kLogsFolder: ::OpenFolder(paths_.logs_dir); break;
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

    pages_.DrawFooter({{"Enter", "Select"}});
  }

  void Play() {
    std::string err;
    launcher_settings_.Load(paths_.launcher_settings);
    if (LaunchGame(paths_, SplitArgs(launcher_settings_.extra_args), err) > 0) {
      launching_ = true;
      launch_time_ = SDL_GetTicks();
      pages_.SetStatus("Starting the game (log: logs/run_<time>.log)");
    } else {
      pages_.SetError(err);
    }
  }


  // ---- friends (presence over the VPN address: friends.h, friends_store.h) -------------------

  void EnsureFriendsLoaded() {
    if (friends_loaded_) return;
    friends_loaded_ = true;
    RefreshMyScores(true);
    friend_list_ = friends::LoadFriends(paths_.data_dir / "friends.toml");
    presence_.SetFriends(friend_list_);
    if (!presence_.Start(friends::kDefaultPort, presence_error_)) return;
    presence_error_.clear();
  }

  void SaveFriendList() {
    presence_.SetFriends(friend_list_);
    std::string error;
    if (!friends::SaveFriends(paths_.data_dir / "friends.toml", friend_list_, error)) friends_message_ = error;
  }

  // Our best scores, read from the game's save every 5 seconds. They go out with every heartbeat.
  void RefreshMyScores(bool force = false) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && now < next_score_refresh_) return;
    next_score_refresh_ = now + std::chrono::seconds(5);
    my_scores_ = leaderboard::ReadBestScores(leaderboard::SaveFile(paths_.user_dir));
    presence_.SetLocalPayload(leaderboard::EncodeScores(my_scores_));
  }

  void DrawFriends() {
    EnsureFriendsLoaded();
    presence_.Tick();
    RefreshMyScores();
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (HeaderBack("Friends") || g_ui.nav.back) {
      screen_ = Screen::kHome;
      return;
    }
    const float left = S(70.0f);
    const float body = fsize::kBody - 1.0f;
    float y = S(100.0f);

    // Your code: the Tailscale address (the VPN address is what a friend needs).
    DrawText(list, ImVec2(left, y), fsize::kBody + 3.0f, theme::kText, "Your friend code");
    y += S(40.0f);
    const std::optional<friends::VpnAddress> tailscale = friends::FindTailscale();
    if (tailscale) {
      const std::string code = tailscale->address + ":" + std::to_string(friends::kDefaultPort);
      DrawText(list, ImVec2(left, y), fsize::kTitle - 6.0f, theme::kText, code.c_str());
      y += S(44.0f);
      DrawText(list, ImVec2(left, y), body, theme::kTextDim,
               "Give this to your friend. Both of you need Tailscale running and this launcher open.");
    } else {
      DrawText(list, ImVec2(left, y), body, theme::kBad,
               "Tailscale is not running on this PC. Install it, sign in, then reopen this page.");
    }
    y += S(40.0f);
    if (!presence_error_.empty()) {
      DrawText(list, ImVec2(left, y), body, theme::kBad, presence_error_.c_str());
      y += S(30.0f);
    }

    // Friends list.
    y += S(20.0f);
    DrawText(list, ImVec2(left, y), fsize::kBody + 3.0f, theme::kText, "Friends");
    ImGui::SetCursorScreenPos(ImVec2(left + S(760.0f), y - S(6.0f)));
    if (ImGui::Button("Leaderboards")) screen_ = Screen::kLeaderboards;
    y += S(40.0f);
    int remove_index = -1;
    for (size_t i = 0; i < friend_list_.size(); ++i) {
      const friends::Friend& f = friend_list_[i];
      const bool online = presence_.Online(f.address);
      list->AddCircleFilled(ImVec2(left + S(8.0f), y + S(14.0f)), S(6.0f), online ? theme::kGood : theme::kTextDim);
      DrawText(list, ImVec2(left + S(26.0f), y + S(4.0f)), body + 1.0f, theme::kText, f.name.c_str());
      DrawText(list, ImVec2(left + S(300.0f), y + S(4.0f)), body, theme::kTextDim, f.address.c_str());
      DrawText(list, ImVec2(left + S(520.0f), y + S(4.0f)), body, online ? theme::kGood : theme::kTextDim,
               online ? "Online" : "Offline");
      ImGui::SetCursorScreenPos(ImVec2(left + S(680.0f), y));
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Button("Remove")) remove_index = static_cast<int>(i);
      ImGui::PopID();
      y += S(44.0f);
    }
    if (friend_list_.empty()) {
      DrawText(list, ImVec2(left, y), body, theme::kTextDim, "No friends yet. Add one below.");
      y += S(40.0f);
    }
    if (remove_index >= 0) {
      friend_list_.erase(friend_list_.begin() + remove_index);
      SaveFriendList();
    }

    // Add a friend.
    y += S(24.0f);
    DrawText(list, ImVec2(left, y), fsize::kBody + 3.0f, theme::kText, "Add a friend");
    y += S(40.0f);
    DrawText(list, ImVec2(left, y + S(6.0f)), body, theme::kTextDim, "Name");
    ImGui::SetCursorScreenPos(ImVec2(left + S(120.0f), y));
    ImGui::SetNextItemWidth(S(260.0f));
    ImGui::InputText("##friend_name", friend_name_.data(), friend_name_.size());
    DrawText(list, ImVec2(left + S(400.0f), y + S(6.0f)), body, theme::kTextDim, "Tailscale address");
    ImGui::SetCursorScreenPos(ImVec2(left + S(610.0f), y));
    ImGui::SetNextItemWidth(S(220.0f));
    ImGui::InputText("##friend_addr", friend_addr_.data(), friend_addr_.size());
    ImGui::SetCursorScreenPos(ImVec2(left + S(850.0f), y));
    if (ImGui::Button("Add")) {
      const std::string address = friend_addr_.data();
      std::string name = friend_name_.data();
      if (!friends::IsIPv4(address)) {
        friends_message_ = "Enter the friend's address, e.g. 100.64.1.2";
      } else {
        if (name.empty()) name = address;
        friend_list_.push_back({name, address, friends::kDefaultPort});
        friend_name_[0] = '\0';
        friend_addr_[0] = '\0';
        friends_message_.clear();
        SaveFriendList();
      }
    }
    y += S(40.0f);
    if (!friends_message_.empty()) DrawText(list, ImVec2(left, y), body, theme::kBad, friends_message_.c_str());
  }

  // ---- leaderboards: best score per level, you and your friends ------------------------------

  void DrawLeaderboards() {
    EnsureFriendsLoaded();
    presence_.Tick();
    RefreshMyScores();
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (HeaderBack("Leaderboards") || g_ui.nav.back) {
      screen_ = Screen::kFriends;
      return;
    }
    const auto& levels = leaderboard::Levels();
    if (board_level_ < 0 || board_level_ >= static_cast<int>(levels.size())) board_level_ = 0;
    const int count = static_cast<int>(levels.size());
    if (g_ui.nav.left) board_level_ = (board_level_ + count - 1) % count;
    if (g_ui.nav.right) board_level_ = (board_level_ + 1) % count;
    const leaderboard::Level& level = levels[board_level_];

    const float left = S(70.0f);
    const float body = fsize::kBody - 1.0f;
    float y = S(100.0f);

    // Level picker: < name >
    ImGui::SetCursorScreenPos(ImVec2(left, y));
    if (ImGui::Button("<##prev_level")) board_level_ = (board_level_ + count - 1) % count;
    DrawText(list, ImVec2(left + S(60.0f), y + S(4.0f)), fsize::kBody + 3.0f, theme::kText, level.name);
    ImGui::SetCursorScreenPos(ImVec2(left + S(420.0f), y));
    if (ImGui::Button(">##next_level")) board_level_ = (board_level_ + 1) % count;
    y += S(50.0f);

    // Rows: you first (your best from your save), then each friend's best sent over the heartbeat.
    struct Row {
      std::string name;
      std::optional<std::uint32_t> score;
      bool you;
      bool online;
    };
    std::vector<Row> rows;
    const std::string profile = config_.Get("kernel.user_name");
    std::optional<std::uint32_t> mine;
    if (const auto it = my_scores_.find(level.index); it != my_scores_.end() && it->second > 0) mine = it->second;
    rows.push_back({profile.empty() ? std::string("You") : profile + " (you)", mine, true, true});
    for (const friends::Friend& f : friend_list_) {
      const auto remote = leaderboard::DecodeScores(presence_.RemotePayload(f.address));
      std::optional<std::uint32_t> score;
      if (const auto it = remote.find(level.index); it != remote.end() && it->second > 0) score = it->second;
      rows.push_back({f.name, score, false, presence_.Online(f.address)});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
      if (a.score.has_value() != b.score.has_value()) return a.score.has_value();
      return a.score.value_or(0) > b.score.value_or(0);
    });

    DrawText(list, ImVec2(left, y), body, theme::kTextDim, "Rank");
    DrawText(list, ImVec2(left + S(90.0f), y), body, theme::kTextDim, "Player");
    DrawText(list, ImVec2(left + S(480.0f), y), body, theme::kTextDim, "Best score");
    DrawText(list, ImVec2(left + S(640.0f), y), body, theme::kTextDim, "Status");
    y += S(34.0f);
    int rank = 0;
    for (const Row& row : rows) {
      const ImU32 color = row.you ? theme::kText : IM_COL32(200, 210, 228, 255);
      if (row.score) {
        ++rank;
        DrawText(list, ImVec2(left, y + S(4.0f)), body + 1.0f, theme::kText, std::to_string(rank).c_str());
        DrawText(list, ImVec2(left + S(480.0f), y + S(4.0f)), body + 1.0f, theme::kText,
                 std::to_string(*row.score).c_str());
      } else {
        DrawText(list, ImVec2(left + S(480.0f), y + S(4.0f)), body, theme::kTextDim, "no score yet");
      }
      DrawText(list, ImVec2(left + S(90.0f), y + S(4.0f)), body + 1.0f, color, row.name.c_str());
      if (!row.you) {
        DrawText(list, ImVec2(left + S(640.0f), y + S(4.0f)), body, row.online ? theme::kGood : theme::kTextDim,
                 row.online ? "Online" : "Offline");
      }
      y += S(40.0f);
    }
    if (rows.size() == 1) {
      y += S(10.0f);
      DrawText(list, ImVec2(left, y), body, theme::kTextDim,
               "Add friends on the Friends page. Each friend's best score comes over the heartbeat while both launchers are open.");
    }
    y += S(30.0f);
    DrawText(list, ImVec2(left, y), body, theme::kTextDim,
             "Scores are the best from your save. A friend's score is the last one they sent (kept when they go offline).");
  }

  // ---- settings (shared with the game's F1 menu: settings_pages.cpp) ------------------------

  void DrawSettings() {
    if (pages_.Draw("Settings")) screen_ = Screen::kHome;
  }

  bool InGame() const override { return false; }
  GameConfig& Config() override { return config_; }
  uint64_t Ticks() const override { return SDL_GetTicks(); }
  std::vector<Option> Monitors() override {
    std::vector<Option> out;
    for (const DisplayInfo& d : displays_) out.push_back({std::to_string(d.index), d.label});
    return out;
  }
  std::vector<std::string> VideoDevices() override { return gpus_; }
  bool AfmfInstalled() override {
#ifdef _WIN32
    return false;
#else
    std::error_code ec;
    const char* home = std::getenv("HOME");
    return std::filesystem::exists(std::filesystem::path(home ? home : "") /
                                       ".local/share/vulkan/implicit_layer.d/afmf-linux.json", ec) ||
           std::filesystem::exists("/usr/share/vulkan/implicit_layer.d/afmf-linux.json", ec) ||
           std::filesystem::exists("/etc/vulkan/implicit_layer.d/afmf-linux.json", ec);
#endif
  }
  bool GameRunning() override { return game_running_; }
  bool Closing() const override { return close_deadline_ != 0; }
  void CloseGame() override {
    const int n = ::CloseGame(false);
    close_deadline_ = SDL_GetTicks() + 3000;
    pages_.SetStatus(n ? "Asking the game to quit..." : "No game process found");
  }
  void OpenFolder(const std::filesystem::path& folder) override { ::OpenFolder(folder); }
  std::filesystem::path UserDir() override { return paths_.user_dir; }
  std::filesystem::path LogsDir() override { return paths_.logs_dir; }
  std::filesystem::path GameDir() override { return paths_.game_dir; }
  std::filesystem::path LauncherSettingsFile() override { return paths_.launcher_settings; }
  bool LoadAchievements(std::vector<AchievementInfo>& out, std::string& error) override {
    return ::LoadAchievements(paths_.cache_dir, paths_.rexglue_tool, paths_.game_dir, paths_.user_dir, out, error);
  }
  ImTextureRef Icon(const AchievementInfo& a) override {
    auto it = icons_.find(a.icon.string());
    SDL_Texture* texture = nullptr;
    if (it != icons_.end()) {
      texture = it->second;
    } else {
      if (SDL_Surface* surface = SDL_LoadPNG(a.icon.string().c_str())) {
        texture = SDL_CreateTextureFromSurface(g_renderer, surface);
        SDL_DestroySurface(surface);
      }
      icons_[a.icon.string()] = texture;
    }
    return texture ? ImTextureRef(reinterpret_cast<ImTextureID>(texture)) : ImTextureRef();
  }
  bool HasController() override { return input_.HasController(); }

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
      pages_.DrawFooter({{"Enter", "Select"}, {"Esc", "Back"}});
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
      pages_.DrawFooter({});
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
    pages_.DrawFooter({{"Enter", job.state == InstallSnapshot::State::kDone ? "Done" : "Try again"}, {"Esc", "Back"}});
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
      pages_.DrawFooter({{"Enter", "Select"}, {"Esc", "Back"}});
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
      pages_.DrawFooter({{"Esc", "Back (keeps building)"}});
      return;
    }
    paragraph(job.detail, theme::kText, fsize::kBody - 1.0f);
    if (g_ui.nav.accept) {
      preparer_.Reset();
      screen_ = job.state == InstallSnapshot::State::kDone ? Screen::kHome : Screen::kPrepare;
    }
    pages_.DrawFooter({{"Enter", job.state == InstallSnapshot::State::kDone ? "Done" : "Try again"}, {"Esc", "Back"}});
  }

  ProjectPaths paths_;
  GameConfig config_;
  InputState input_;
  std::vector<DisplayInfo> displays_;
  std::vector<std::string> gpus_;
  Screen screen_ = Screen::kHome;
  friends::Presence presence_;
  std::vector<friends::Friend> friend_list_;
  bool friends_loaded_ = false;
  int board_level_ = 0;                           // index into leaderboard::Levels()
  std::map<int, std::uint32_t> my_scores_;        // our best per level index
  std::chrono::steady_clock::time_point next_score_refresh_{};
  std::string presence_error_;
  std::string friends_message_;
  std::array<char, 64> friend_name_{};
  std::array<char, 64> friend_addr_{};
  int home_focus_ = 0;
  bool home_ready_ = true;
  bool home_files_ = true;
  Preparer preparer_;
  bool files_checked_ = false;
  GameFilesCheck files_check_;
  std::filesystem::file_time_type files_stamp_{};
  uintmax_t files_bytes_ = 0;
  Installer installer_;
  RowList install_rows_;
  RowList prepare_rows_;
  int prepare_focus_ = 0;
  LauncherSettings launcher_settings_;
  Uint64 close_deadline_ = 0;
  std::map<std::string, SDL_Texture*> icons_;
  int install_focus_ = 0;
  bool game_running_ = false;
  bool launching_ = false;
  Uint64 launch_time_ = 0;
  Uint64 next_poll_ = 0;
  bool quit_ = false;
  SettingsPages pages_;  // last: it uses config_ and the other members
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

int main(int argc, char** argv) {
  // With a data folder of its own, nothing is written next to the programs: the extractor's log goes there too.
  if (const ProjectPaths paths = FindProjectPaths(); paths.data_dir != paths.root)
    SDL_setenv_unsafe("REX_APP_LOG_ROOT", paths.logs_dir.string().c_str(), 0);
  if (const std::optional<int> code = RunHeadless(argc, argv)) return *code;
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
