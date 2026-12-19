// backbreaker - ReXGlue Recompiled Project
//
// Backbreaker: Vengeance. Game defaults baked into the app (so no launcher flags are needed) plus an
// in-game options overlay on F1. F3 (debug) and F4 (all settings) are the SDK's own overlays.

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>
#endif

#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include "patch_pack.h"
#include "portable.h"
#include <algorithm>
#include <optional>
#include <filesystem>
#include <iterator>
#include <utility>
#include <vector>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include <imgui.h>
#include <imgui_internal.h>  // RegisterUserTexture
#include <SDL3/SDL.h>

#include <cmath>
#include <cstring>
#include <ctime>
#include <map>

#include <rex/app/title_app.h>
#include <rex/filesystem/xdbf.h>
#include <rex/kernel/title_runtime.h>
#include <rex/xam/achievement_manager.h>
#include <rex/gpu/graphics_system.h>
#include <rex/shader_warmup.h>
#include <rex/input_keys.h>
#include <rex/path_settings.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#include "backbreaker_settings.h"
#include "game_config.h"
#include "platform.h"
#include "settings_pages.h"
#include "generated/default/backbreaker_init.h"

#ifndef _WIN32
extern char** environ;
#endif

void StartTestDriver();  // test_driver.cpp (BB_PADSCRIPT)

// Shared by the F1 menu and the in-game PC Settings pages (pc_settings.cpp): applies settings that
// changed in backbreaker.toml to the running game where they allow it. Returns false and sets `error`
// when a value was refused. Settings that only take effect at the next start mark a restart.
bool ApplyChangedSettings(GameConfig& config, const std::vector<std::string>& changed, std::string& error);
bool RestartPendingAfterChanges();

namespace {

std::string GetSetting(const char* name) {
  auto found = REX_SETTINGS().Find(name);
  if (!found) {
    return {};
  }
  return (*found)->GetText();
}

// Writes a setting at the runtime layer. On failure the reason is left in `error`.
bool SetSetting(const char* name, const std::string& text, std::string& error) {
  auto result = REX_SETTINGS().SetText(name, text);
  if (!result) {
    error = std::string(name) + ": " + result.error().GetDescription();
    return false;
  }
  error.clear();
  return true;
}

// Single-quotes a string for /bin/sh.
std::string ShQuote(const std::string& text) {
  std::string out = "'";
  for (char c : text) {
    if (c == '\'') {
      out += "'\\''";
    } else {
      out += c;
    }
  }
  return out + "'";
}

// Restarts the game: starts a detached helper that waits until this process is gone (however it ends,
// even if the graphics driver aborts during teardown) and then runs the same program with the same
// arguments, then asks this process to shut down normally.
void RestartGame() {
  // Started by a program that waits for the game (the launcher's --play): that one starts it again.
  if (const char* flag = std::getenv("BB_RESTART_FILE"); flag && *flag) {
    if (std::ofstream(flag) << "restart\n") {
      rex::app::RequestShutdown(0);
      return;
    }
  }
#ifdef _WIN32
  rex::app::RequestRestart();  // the SDK's own restart
}
#else
  char exe[4096] = {};
  const ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (len <= 0) {
    rex::app::RequestRestart();  // fall back to the SDK's own restart
    return;
  }
  std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
  const std::string raw((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
  std::vector<std::string> args;
  size_t start = 0;
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '\0') {
      args.push_back(raw.substr(start, i - start));
      start = i + 1;
    }
  }
  std::string command = "while kill -0 " + std::to_string(getpid()) +
                        " 2>/dev/null; do sleep 0.2; done; exec " + ShQuote(std::string(exe, len));
  for (size_t i = 1; i < args.size(); ++i) {
    command += " " + ShQuote(args[i]);
  }
  // The helper must not inherit the game's open files (GPU and audio devices, memory backing, ...).
  // Close everything except stdout/stderr (the launcher's log) and give it an empty stdin.
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  if (DIR* fd_dir = opendir("/proc/self/fd")) {
    const int dir_fd = dirfd(fd_dir);
    while (const dirent* entry = readdir(fd_dir)) {
      const int fd = std::atoi(entry->d_name);
      if (fd > 2 && fd != dir_fd) {
        posix_spawn_file_actions_addclose(&actions, fd);
      }
    }
    closedir(fd_dir);
  }
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);  // survive this process, own session
  char sh[] = "sh";
  char dash_c[] = "-c";
  std::string command_copy = command;
  char* argv[] = {sh, dash_c, command_copy.data(), nullptr};
  pid_t child = 0;
  if (posix_spawn(&child, "/bin/sh", &actions, &attr, argv, environ) == 0) {
    rex::app::RequestShutdown(0);
  } else {
    rex::app::RequestRestart();
  }
  posix_spawnattr_destroy(&attr);
  posix_spawn_file_actions_destroy(&actions);
}
#endif

// The F1 menu's own look, pushed around our windows only (the SDK's F3/F4 overlays keep their theme).
// Sizing, borders and rounding follow "DarkStyle" by the commenter in Dear ImGui's style thread:
//   https://github.com/ocornut/imgui/issues/707#issuecomment-4107169777
// (scaled with the menu size). Colours: "navy" = the launcher's palette, "dark" = that DarkStyle's
// colours (ImGui::StyleColorsDark).
class MenuTheme {
 public:
  MenuTheme(float scale, bool dark) {
    ImGuiStyle colors_source;
    if (dark) {
      ImGui::StyleColorsDark(&colors_source);
      for (int i = 0; i < ImGuiCol_COUNT; ++i) ImGui::PushStyleColor(i, colors_source.Colors[i]);
      color_count_ = ImGuiCol_COUNT;
    } else {
      auto rgb = [](int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); };
      const ImVec4 text = rgb(226, 233, 245), dim = rgb(128, 142, 166), accent = rgb(110, 168, 255);
      const ImVec4 panel = rgb(13, 27, 54, 0.97f), box = rgb(20, 38, 74), box_hover = rgb(30, 56, 104),
                   box_active = rgb(40, 72, 132), line = rgb(46, 66, 102);
      const std::pair<ImGuiCol, ImVec4> colors[] = {
          {ImGuiCol_Text, text},
          {ImGuiCol_TextDisabled, dim},
          {ImGuiCol_WindowBg, panel},
          {ImGuiCol_ChildBg, rgb(0, 0, 0, 0)},
          {ImGuiCol_PopupBg, rgb(16, 32, 62, 0.98f)},
          {ImGuiCol_Border, line},
          {ImGuiCol_FrameBg, box},
          {ImGuiCol_FrameBgHovered, box_hover},
          {ImGuiCol_FrameBgActive, box_active},
          {ImGuiCol_TitleBg, rgb(10, 21, 44)},
          {ImGuiCol_TitleBgActive, rgb(16, 32, 64)},
          {ImGuiCol_TitleBgCollapsed, rgb(10, 21, 44)},
          {ImGuiCol_ScrollbarBg, rgb(10, 21, 44)},
          {ImGuiCol_ScrollbarGrab, box_hover},
          {ImGuiCol_ScrollbarGrabHovered, box_active},
          {ImGuiCol_ScrollbarGrabActive, accent},
          {ImGuiCol_CheckMark, accent},
          {ImGuiCol_SliderGrab, accent},
          {ImGuiCol_SliderGrabActive, rgb(150, 192, 255)},
          {ImGuiCol_Button, box},
          {ImGuiCol_ButtonHovered, box_hover},
          {ImGuiCol_ButtonActive, box_active},
          {ImGuiCol_Header, box},
          {ImGuiCol_HeaderHovered, box_hover},
          {ImGuiCol_HeaderActive, box_active},
          {ImGuiCol_Separator, line},
          {ImGuiCol_SeparatorHovered, line},
          {ImGuiCol_SeparatorActive, accent},
          {ImGuiCol_ResizeGrip, rgb(0, 0, 0, 0)},
          {ImGuiCol_ResizeGripHovered, box_hover},
          {ImGuiCol_ResizeGripActive, accent},
          {ImGuiCol_PlotLines, accent},
          {ImGuiCol_PlotLinesHovered, rgb(150, 192, 255)},
          {ImGuiCol_NavCursor, accent},
      };
      for (const auto& [index, color] : colors) ImGui::PushStyleColor(index, color);
      color_count_ = static_cast<int>(std::size(colors));
    }
    const float k = scale;
    const std::pair<ImGuiStyleVar, ImVec2> vec_vars[] = {
        {ImGuiStyleVar_WindowPadding, ImVec2(8.0f * k, 8.0f * k)},
        {ImGuiStyleVar_FramePadding, ImVec2(5.0f * k, 3.0f * k)},
        {ImGuiStyleVar_CellPadding, ImVec2(6.0f * k, 4.0f * k)},
        {ImGuiStyleVar_ItemSpacing, ImVec2(6.0f * k, 4.0f * k)},
        {ImGuiStyleVar_ItemInnerSpacing, ImVec2(6.0f * k, 4.0f * k)},
    };
    const std::pair<ImGuiStyleVar, float> float_vars[] = {
        {ImGuiStyleVar_ScrollbarSize, 13.0f * k},  {ImGuiStyleVar_GrabMinSize, 10.0f * k},
        {ImGuiStyleVar_WindowBorderSize, 1.0f},    {ImGuiStyleVar_ChildBorderSize, 1.0f},
        {ImGuiStyleVar_PopupBorderSize, 1.0f},     {ImGuiStyleVar_FrameBorderSize, 1.0f},
        {ImGuiStyleVar_WindowRounding, 4.0f * k},  {ImGuiStyleVar_ChildRounding, 3.0f * k},
        {ImGuiStyleVar_FrameRounding, 3.0f * k},   {ImGuiStyleVar_PopupRounding, 3.0f * k},
        {ImGuiStyleVar_ScrollbarRounding, 9.0f * k}, {ImGuiStyleVar_GrabRounding, 3.0f * k},
        {ImGuiStyleVar_TabRounding, 3.0f * k},
    };
    for (const auto& [var, value] : vec_vars) ImGui::PushStyleVar(var, value);
    for (const auto& [var, value] : float_vars) ImGui::PushStyleVar(var, value);
    var_count_ = static_cast<int>(std::size(vec_vars) + std::size(float_vars));
  }
  ~MenuTheme() {
    ImGui::PopStyleVar(var_count_);
    ImGui::PopStyleColor(color_count_);
  }

 private:
  int color_count_ = 0;
  int var_count_ = 0;
};

bool DarkMenuTheme() { return GetSetting("backbreaker.menu_theme") == "dark"; }

// The game's own frame counters (title frames, not window redraws). Set in OnInit.
rex::gpu::IGraphicsSystem* g_graphics = nullptr;

// Performance overlay (backbreaker.perf_overlay = minimal | detailed | full), drawn in the top-left
// corner while the game runs. Hidden when off.
class PerfOverlay final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO& io) override {
    const std::string mode = GetSetting("backbreaker.perf_overlay");
    if (mode != "minimal" && mode != "detailed" && mode != "full") return true;
    const rex::gpu::FrameStats stats = g_graphics ? g_graphics->GetFrameStats() : rex::gpu::FrameStats{};
    // Frame-time history from frame-count changes (one sample per redraw that saw new frames).
    const auto now = std::chrono::steady_clock::now();
    if (stats.frame_count != last_count_) {
      if (last_count_ != 0) {
        const double ms = std::chrono::duration<double, std::milli>(now - last_time_).count() /
                          static_cast<double>(stats.frame_count - last_count_);
        history_[next_] = static_cast<float>(ms);
        next_ = (next_ + 1) % kHistory;
      }
      last_count_ = stats.frame_count;
      last_time_ = now;
    }
    const float k = std::max(1.0f, io.DisplaySize.y / 1080.0f);
    MenuTheme theme(k, DarkMenuTheme());
    ImGui::SetNextWindowPos(ImVec2(12.0f * k, 12.0f * k), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(mode == "minimal" ? 0.55f : 0.80f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##bbperf", nullptr, flags)) {
      ImGui::SetWindowFontScale(k * (mode == "minimal" ? 1.1f : 1.0f));
      if (mode == "minimal") {
        ImGui::Text("%.0f fps", stats.fps);
      } else {
        ImGui::Text("%.0f fps   %.2f ms", stats.fps, stats.frame_time_ms);
        float worst = 0.0f;
        for (float v : history_) worst = std::max(worst, v);
        ImGui::TextDisabled("worst frame %.1f ms (last %d)", worst, kHistory);
        const int scale = std::atoi(GetSetting("gpu.resolution_scale_x").c_str());
        ImGui::TextDisabled("render %dx  %s", scale < 1 ? 1 : scale,
                            GetSetting("backbreaker.aspect_ratio").c_str());
        if (mode == "full") {
          ImGui::PlotLines("##ft", history_, kHistory, next_, nullptr, 0.0f, 50.0f, ImVec2(220.0f * k, 48.0f * k));
          const bool vsync = GetSetting("gpu.vsync") == "true";
          const double rate = std::atof(GetSetting("gpu.vblank_rate").c_str()) / 2.0;
          if (vsync) ImGui::TextDisabled("limit %.0f fps (vsync)", rate);
          else ImGui::TextDisabled("limit: none (vsync off)");
          ImGui::TextDisabled("window redraw %.0f Hz", io.Framerate);
          ImGui::TextDisabled("FOV %sx   camera smoothing %s", GetSetting("backbreaker.fov").c_str(),
                              GetSetting("backbreaker.camera_smoothing") == "true" ? "on" : "off");
          ImGui::TextDisabled("frames %llu", static_cast<unsigned long long>(stats.frame_count));
        }
      }
    }
    ImGui::End();
    return true;
  }

 private:
  static constexpr int kHistory = 120;
  float history_[kHistory] = {};
  int next_ = 0;
  unsigned long long last_count_ = 0;
  std::chrono::steady_clock::time_point last_time_;
};

// afmf-linux's Vulkan layer manifest, user or system install.
bool AfmfInstalled() {
  std::error_code ec;
  const char* home = std::getenv("HOME");
  const std::filesystem::path candidates[] = {
      std::filesystem::path(home ? home : "") / ".local/share/vulkan/implicit_layer.d/afmf-linux.json",
      "/usr/share/vulkan/implicit_layer.d/afmf-linux.json",
      "/etc/vulkan/implicit_layer.d/afmf-linux.json",
  };
  for (const auto& path : candidates)
    if (std::filesystem::exists(path, ec)) return true;
  return false;
}

// The folder this install keeps its settings, saves and logs in: --app.root when given (the AppImage
// passes a folder in the user's home, its own files being read-only), else the program's folder.
// Usable before the settings are loaded.
std::filesystem::path DataRoot() {
  const std::vector<std::string> args = portable::CommandLine();
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i].rfind("--app.root=", 0) == 0) return args[i].substr(11);
    if (args[i] == "--app.root" && i + 1 < args.size()) return args[i + 1];
  }
  return portable::ExePath().parent_path();
}

// backbreaker.frame_generation before the settings are loaded: the command line wins, then the
// config file in the data folder ([backbreaker] frame_generation = true).
bool FrameGenerationRequested() {
  std::optional<bool> value;
  {
    for (const std::string& arg : portable::CommandLine()) {
      const std::string key = "--backbreaker.frame_generation";
      if (arg == key) value = true;
      else if (arg.rfind(key + "=", 0) == 0) value = arg.substr(key.size() + 1) == "true";
    }
  }
  if (value) return *value;
  const auto root = DataRoot();
  if (root.empty()) return false;
  std::ifstream config(root / "backbreaker.toml");
  std::string line, section;
  while (std::getline(config, line)) {
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos) continue;
    line = line.substr(first);
    if (line[0] == '[') {
      section = line.substr(1, line.find(']') - 1);
      continue;
    }
    if (section == "backbreaker" && line.rfind("frame_generation", 0) == 0) {
      return line.find("true") != std::string::npos;
    }
  }
  return false;
}

// The patch pack for a button prompt set (patch_pack.h), in prompts/<set>/ next to the config file. Built
// when it is missing or out of date; returns its folder.
std::optional<std::filesystem::path> PreparePrompts(const std::string& set) {
  const std::filesystem::path config = REX_PATHS().config_file.Get();
  const std::filesystem::path dir = config.parent_path() / "prompts" / set;
  const auto start = std::chrono::steady_clock::now();
  bool built = false;
  std::string error;
  const int sharpness = std::clamp(std::max(std::atoi(GetSetting("gpu.resolution_scale_x").c_str()),
                                            std::atoi(GetSetting("gpu.resolution_scale_y").c_str())), 1, 4);
  if (!BuildPatchPack(set, dir, GetSetting("title.game_root"), config, sharpness, built, error)) {
    REXLOG_WARN("backbreaker: PC Settings and button prompts '{}' could not be built: {}", set, error);
    std::error_code ec;
    return std::filesystem::exists(dir / "PatchPackedOutputX360.pkh", ec) ? std::optional(dir) : std::nullopt;
  }
  if (built) {
    REXLOG_INFO("backbreaker: built PC Settings and button prompts '{}' in {} ms", set,
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
  }
  SetSharpImages(PackImages(dir), sharpness);
  return dir;
}

// F1: the port menu. The same settings pages as the launcher (launcher/src/settings_pages.cpp), drawn
// over the game. Changes are written to backbreaker.toml at once (the file the launcher edits too) and
// applied to the running game where the setting allows it; the rest apply after a restart.
std::string ImGuiKeyGameName(ImGuiKey key) {
  if (key >= ImGuiKey_A && key <= ImGuiKey_Z) return std::string(1, static_cast<char>('A' + (key - ImGuiKey_A)));
  if (key >= ImGuiKey_0 && key <= ImGuiKey_9) return std::string(1, static_cast<char>('0' + (key - ImGuiKey_0)));
  if (key >= ImGuiKey_F2 && key <= ImGuiKey_F12) return "F" + std::to_string(2 + (key - ImGuiKey_F2));
  if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) return "Numpad" + std::to_string(key - ImGuiKey_Keypad0);
  switch (key) {
    case ImGuiKey_GraveAccent: return "Backtick";
    case ImGuiKey_Minus: return "Minus";
    case ImGuiKey_Equal: return "Plus";
    case ImGuiKey_Comma: return "Comma";
    case ImGuiKey_Period: return "Period";
    case ImGuiKey_Semicolon: return "Semicolon";
    case ImGuiKey_Slash: return "Slash";
    case ImGuiKey_Backslash: return "Backslash";
    case ImGuiKey_LeftBracket: return "LBracket";
    case ImGuiKey_RightBracket: return "RBracket";
    case ImGuiKey_Apostrophe: return "Quote";
    case ImGuiKey_Enter: return "Return";
    case ImGuiKey_KeypadEnter: return "NumpadEnter";
    case ImGuiKey_Space: return "Space";
    case ImGuiKey_Tab: return "Tab";
    case ImGuiKey_Backspace: return "Backspace";
    case ImGuiKey_Delete: return "Delete";
    case ImGuiKey_Insert: return "Insert";
    case ImGuiKey_Home: return "Home";
    case ImGuiKey_End: return "End";
    case ImGuiKey_PageUp: return "PageUp";
    case ImGuiKey_PageDown: return "PageDown";
    case ImGuiKey_LeftArrow: return "Left";
    case ImGuiKey_RightArrow: return "Right";
    case ImGuiKey_UpArrow: return "Up";
    case ImGuiKey_DownArrow: return "Down";
    case ImGuiKey_LeftShift: case ImGuiKey_RightShift: return "Shift";
    case ImGuiKey_LeftCtrl: case ImGuiKey_RightCtrl: return "Control";
    case ImGuiKey_LeftAlt: case ImGuiKey_RightAlt: return "Alt";
    case ImGuiKey_KeypadAdd: return "NumpadPlus";
    case ImGuiKey_KeypadSubtract: return "NumpadMinus";
    case ImGuiKey_KeypadMultiply: return "NumpadStar";
    case ImGuiKey_KeypadDivide: return "NumpadSlash";
    case ImGuiKey_CapsLock: return "CapsLock";
    default: return {};
  }
}

std::string FormatFiletime(uint64_t filetime) {
  if (!filetime) return {};
  const time_t t = static_cast<time_t>(filetime / 10000000ULL - 11644473600ULL);
  char buf[32] = {};
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
  return buf;
}

ImFont* PortMenuFont() {
  static ImFont* font = nullptr;
  static bool tried = false;
  if (tried) return font ? font : ImGui::GetFont();
  tried = true;
  const char* candidates[] = {
      "/usr/share/fonts/liberation/LiberationSerif-Regular.ttf",
      "/usr/share/fonts/liberation-serif/LiberationSerif-Regular.ttf",
      "/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf",
      "/usr/share/fonts/TTF/DejaVuSerif.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "C:\\Windows\\Fonts\\georgia.ttf",
      "C:\\Windows\\Fonts\\segoeui.ttf",
  };
  for (const char* path : candidates) {
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
      if ((font = ImGui::GetIO().Fonts->AddFontFromFileTTF(path, 20.0f))) break;
    }
  }
  return font ? font : ImGui::GetFont();
}

class OptionsOverlay : public rex::ui::DialogBase, public SettingsHost {
 public:
  explicit OptionsOverlay(rex::ui::IUISystem& ui)
      : ui_(ui), paths_(FindProjectPaths()), config_(REX_PATHS().config_file.Get()), pages_(*this) {
    std::string err;
    config_.Load(err);
    if (!err.empty()) pages_.SetError(err);
    if (const char* spec = std::getenv("BB_F1_TAB")) {  // test hook: BB_F1_TAB=<tab>[:<row>]
      int t = 0, r = 0;
      std::sscanf(spec, "%d:%d", &t, &r);
      pages_.OpenTab(t, r);
    }
  }
  ~OptionsOverlay() override {
    if (ImGui::GetCurrentContext())
      for (auto& [id, tex] : icons_)
        if (tex) ImGui::UnregisterUserTexture(tex.get());
  }

  void OnShow() override {
    pads_ready_ = false;
    pages_.ReloadAchievements();  // the game may have unlocked some
  }

  // The menu takes the keyboard, mouse and pads while it is open.
  bool WantsExclusiveInput() const override { return true; }

  bool Draw(ImGuiIO& io) override {
    std::string err;
    if (config_.ReloadIfChanged(err) && !err.empty()) pages_.SetError(err);  // the launcher changed it
    g_ui.font = PortMenuFont();
    g_ui.s = std::clamp(std::min(io.DisplaySize.x / 1570.0f, io.DisplaySize.y / 864.0f), 0.6f, 3.0f);
    g_ui.mouse_moved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
    g_ui.nav = NavInput{};
    if (pages_.Capturing()) {
      Capture(io);
    } else if (!io.WantTextInput) {
      ReadKeys();
      ReadPads();
    }
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, theme::kText);
    ImGui::PushFont(g_ui.font, std::round(g_ui.s * fsize::kBody));
    bool close = false;
    if (ImGui::Begin("##bbportmenu", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus)) {
      ImGui::GetWindowDrawList()->AddRectFilledMultiColor(
          ImVec2(0, 0), io.DisplaySize, IM_COL32(16, 30, 58, 238), IM_COL32(10, 20, 40, 238),
          IM_COL32(5, 10, 22, 238), IM_COL32(8, 16, 32, 238));
      close = DrawPage();
    }
    ImGui::End();
    ImGui::PopFont();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    if (close) ui_.ShowOverlay(Name(), false);
    return true;
  }

  // ---- SettingsHost ----
  bool InGame() const override { return true; }
  GameConfig& Config() override { return config_; }
  uint64_t Ticks() const override { return SDL_GetTicks(); }

  void OnSaved(const std::vector<std::string>& changed) override {
    std::string error;
    if (!ApplyChangedSettings(config_, changed, error)) pages_.SetError(error);
  }
  bool RestartPending() override { return RestartPendingAfterChanges(); }

  std::vector<Option> Monitors() override {
    std::vector<Option> out;
    for (const rex::ui::Monitor& d : ui_.GetDisplays()) {
      char label[128];
      std::snprintf(label, sizeof(label), "%d: %ux%u @ %.0f Hz", d.index, d.width, d.height,
                    static_cast<double>(d.refresh_rate));
      out.push_back({std::to_string(d.index), label});
    }
    return out;
  }
  std::vector<std::string> VideoDevices() override { return ListVulkanDevices(); }
  bool AfmfInstalled() override { return ::AfmfInstalled(); }
  bool GameRunning() override { return true; }
  void CloseGame() override { rex::app::RequestShutdown(0); }
  void RestartGame() override { ::RestartGame(); }
  void OpenFolder(const std::filesystem::path& folder) override { ::OpenFolder(folder); }
  std::filesystem::path UserDir() override { return REX_PATHS().user_root.Get(); }
  std::filesystem::path LogsDir() override {
    std::error_code ec;
    return std::filesystem::exists(paths_.logs_dir, ec) ? paths_.logs_dir : DataRoot() / "logs";
  }
  std::filesystem::path GameDir() override { return GetSetting("title.game_root"); }
  std::filesystem::path LauncherSettingsFile() override { return paths_.launcher_settings; }

  bool LoadAchievements(std::vector<AchievementInfo>& out, std::string& error) override {
    rex::kernel::TitleRuntime* runtime = REX_RUNTIME();
    if (!runtime) {
      error = "The achievement list is not available yet.";
      return false;
    }
    rex::xam::IAchievementManager& manager = runtime->GetAchievementManager();
    for (const rex::Achievement& a : manager.ListAchievements()) {
      AchievementInfo info;
      info.id = a.id;
      info.label = a.label;
      info.description = a.description;
      info.unachieved = a.unachieved_description;
      info.gamerscore = static_cast<int>(a.gamerscore);
      info.image_id = a.image_id;
      info.unlocked = manager.IsUnlocked(a.id);
      if (info.unlocked) info.unlocked_when = FormatFiletime(manager.GetUnlockTime(a.id).value_or(0));
      out.push_back(std::move(info));
    }
    if (out.empty()) error = "This game reports no achievements.";
    return !out.empty();
  }

  ImTextureRef Icon(const AchievementInfo& a) override {
    auto it = icons_.find(a.image_id);
    if (it == icons_.end()) it = icons_.emplace(a.image_id, LoadIcon(a.image_id)).first;
    return it->second ? it->second->GetTexRef() : ImTextureRef();
  }

  bool HasController() override { return SDL_HasGamepad(); }

 protected:
  virtual const char* Name() const { return "options"; }
  virtual bool DrawPage() { return pages_.Draw("Backbreaker: Vengeance  -  Settings (F1)"); }  // true = close
  SettingsPages& Pages() { return pages_; }

 private:
  std::unique_ptr<ImTextureData> LoadIcon(uint32_t image_id) {
    rex::kernel::TitleRuntime* runtime = REX_RUNTIME();
    if (!runtime || !image_id) return nullptr;
    if (!xdbf_) xdbf_ = runtime->GetTitleXDBF();
    if (!xdbf_) return nullptr;
    const rex::filesystem::XDBFBlock block = xdbf_->GetEntry(rex::filesystem::XDBFSection::kImage, image_id);
    if (!block) return nullptr;
    SDL_Surface* png = SDL_LoadPNG_IO(SDL_IOFromConstMem(block.buffer, block.size), true);
    if (!png) return nullptr;
    SDL_Surface* rgba = SDL_ConvertSurface(png, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(png);
    if (!rgba) return nullptr;
    auto texture = std::make_unique<ImTextureData>();
    texture->Create(ImTextureFormat_RGBA32, rgba->w, rgba->h);
    for (int y = 0; y < rgba->h; ++y)
      std::memcpy(texture->GetPixelsAt(0, y), static_cast<const uint8_t*>(rgba->pixels) + y * rgba->pitch,
                  static_cast<size_t>(rgba->w) * 4);
    texture->UseColors = true;
    SDL_DestroySurface(rgba);
    ImGui::RegisterUserTexture(texture.get());
    return texture;
  }

  // Keyboard navigation (the same keys as the launcher).
  void ReadKeys() {
    NavInput& nav = g_ui.nav;
    nav.up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
    nav.down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
    nav.left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
    nav.right = ImGui::IsKeyPressed(ImGuiKey_RightArrow);
    nav.accept = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_Space, false);
    nav.back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false);
    nav.tab_prev = ImGui::IsKeyPressed(ImGuiKey_Q, false);
    nav.tab_next = ImGui::IsKeyPressed(ImGuiKey_E, false);
  }

  // Controller navigation: d-pad or left stick move (held directions repeat), A select, B back,
  // LB/RB tabs. Read from SDL directly; the game does not see the pads while the menu is open.
  void ReadPads() {
    bool buttons[6] = {};  // a, b, lb, rb
    int dir = 0;           // 1 up, 2 down, 3 left, 4 right
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for (int i = 0; i < count; ++i) {
      SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
      if (!pad) continue;
      buttons[0] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH);
      buttons[1] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST);
      buttons[2] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
      buttons[3] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
      const float x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
      const float y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
      if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP)) dir = 1;
      else if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) dir = 2;
      else if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) dir = 3;
      else if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) dir = 4;
      else if (std::fabs(x) >= 0.6f || std::fabs(y) >= 0.6f)
        dir = std::fabs(y) >= std::fabs(x) ? (y < 0 ? 1 : 2) : (x < 0 ? 3 : 4);
    }
    SDL_free(ids);
    NavInput& nav = g_ui.nav;
    bool* targets[4] = {&nav.accept, &nav.back, &nav.tab_prev, &nav.tab_next};
    for (int i = 0; i < 4; ++i) {
      if (buttons[i] && !pad_buttons_[i] && pads_ready_) *targets[i] = true;
      pad_buttons_[i] = buttons[i];
    }
    const uint64_t now = SDL_GetTicks();
    bool emit = false;
    if (dir != pad_dir_) {
      pad_dir_ = dir;
      emit = dir != 0 && pads_ready_;
      pad_repeat_at_ = now + 380;
    } else if (dir != 0 && now >= pad_repeat_at_) {
      emit = true;
      pad_repeat_at_ = now + 85;
    }
    if (emit) {
      nav.up |= dir == 1;
      nav.down |= dir == 2;
      nav.left |= dir == 3;
      nav.right |= dir == 4;
    }
    pads_ready_ = true;  // a button already held when the menu opened does not count
  }

  // A key binding waits for a key, mouse button or wheel.
  void Capture(ImGuiIO& io) {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      pages_.CancelCapture();
      return;
    }
    std::string name;
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END && name.empty(); ++k) {
      const ImGuiKey key = static_cast<ImGuiKey>(k);
      if (key == ImGuiKey_F1 || !ImGui::IsKeyPressed(key, false)) continue;
      name = ImGuiKeyGameName(key);
      if (name.empty()) {
        if (key < ImGuiKey_ReservedForModCtrl) pages_.SetError("That key cannot be used by the game. Press another key, or Esc to cancel.");
        continue;
      }
      if (name != "Shift" && name != "Control" && name != "Alt") {
        if (io.KeyAlt) name = "Alt+" + name;
        if (io.KeyCtrl) name = "Ctrl+" + name;
        if (io.KeyShift) name = "Shift+" + name;
      }
    }
    static const char* kMouse[] = {"LMB", "RMB", "MMB", "Mouse4", "Mouse5"};
    for (int b = 0; b < 5 && name.empty(); ++b)
      if (ImGui::IsMouseClicked(b)) name = kMouse[b];
    if (name.empty() && io.MouseWheel != 0.0f) name = io.MouseWheel > 0 ? "WheelUp" : "WheelDown";
    if (!name.empty()) pages_.FinishCapture(name);
  }

  rex::ui::IUISystem& ui_;
  ProjectPaths paths_;
  GameConfig config_;
  SettingsPages pages_;
  std::unique_ptr<rex::filesystem::IXDBFTitleData> xdbf_;
  std::map<uint32_t, std::unique_ptr<ImTextureData>> icons_;
  bool pad_buttons_[4] = {};
  bool pads_ready_ = false;
  int pad_dir_ = 0;
  uint64_t pad_repeat_at_ = 0;
};

// The main menu's ACHIEVEMENTS entry. The game asks the console for its achievements screen
// (XamShowAchievementsUI, which the SDK does not have): show the port's own list.
class AchievementsOverlay final : public OptionsOverlay {
 public:
  using OptionsOverlay::OptionsOverlay;

 protected:
  const char* Name() const override { return "game_achievements"; }
  bool DrawPage() override { return Pages().DrawAchievementsPage() || ImGui::IsMouseClicked(ImGuiMouseButton_Right); }
};

// First-start shader screen. While the SDK builds the graphics pipelines from the shader cache
// before the game runs (rex::GetShaderWarmup, local SDK patch), shows a centred "Preparing shaders"
// panel with a progress bar. On a start with no shader cache at all, shows a short note instead
// that shaders are compiled the first time they are needed.
bool g_no_shader_cache = false;  // set in OnInit: the cache folder was empty and there was no seed

class ShaderOverlay final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO& io) override {
    rex::ShaderWarmup& warmup = rex::GetShaderWarmup();
    const auto now = std::chrono::steady_clock::now();
    if (start_ == std::chrono::steady_clock::time_point{}) start_ = now;
    const double since = std::chrono::duration<double>(now - start_).count();
    const bool building = warmup.active.load() && warmup.total.load() > 0;
    const bool note = g_no_shader_cache && since < 12.0;
    if (!building && !note) return true;
    const float k = std::max(1.0f, io.DisplaySize.y / 1080.0f);
    MenuTheme theme(k, DarkMenuTheme());
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (building) {
      ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                              ImVec2(0.5f, 0.5f));
      ImGui::SetNextWindowBgAlpha(0.92f);
      if (ImGui::Begin("##bbshaders", nullptr, flags)) {
        ImGui::SetWindowFontScale(k * 1.4f);
        ImGui::TextUnformatted("Preparing shaders");
        ImGui::SetWindowFontScale(k);
        ImGui::TextDisabled("Building the game's graphics for this device. Later starts are quicker.");
        const float total = static_cast<float>(warmup.total.load());
        const float done = static_cast<float>(warmup.done.load());
        char label[64];
        std::snprintf(label, sizeof(label), "%u / %u", warmup.done.load(), warmup.total.load());
        ImGui::ProgressBar(total > 0 ? done / total : 0.0f, ImVec2(460.0f * k, 0.0f), label);
      }
      ImGui::End();
    } else {
      ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 24.0f * k), ImGuiCond_Always,
                              ImVec2(0.5f, 1.0f));
      ImGui::SetNextWindowBgAlpha(0.80f);
      if (ImGui::Begin("##bbshadernote", nullptr, flags)) {
        ImGui::SetWindowFontScale(k);
        ImGui::TextUnformatted("First start: shaders are compiled the first time they are needed.");
        ImGui::TextDisabled("Expect short pauses in the first menus and levels; later starts are smooth.");
      }
      ImGui::End();
    }
    return true;
  }

 private:
  std::chrono::steady_clock::time_point start_{};
};

std::unique_ptr<rex::ui::IDialog> CreateShaderOverlay(rex::ui::IUISystem&) {
  return std::make_unique<ShaderOverlay>();
}

std::unique_ptr<rex::ui::IDialog> CreatePerfOverlay(rex::ui::IUISystem&) {
  return std::make_unique<PerfOverlay>();
}

std::unique_ptr<rex::ui::IDialog> CreateOptionsOverlay(rex::ui::IUISystem& ui) {
  return std::make_unique<OptionsOverlay>(ui);
}

std::unique_ptr<rex::ui::IDialog> CreateAchievementsOverlay(rex::ui::IUISystem& ui) {
  return std::make_unique<AchievementsOverlay>(ui);
}

constexpr rex::ui::OverlayConfig kOverlays[] = {
    {"options", {rex::VirtualKey::kF1}, &CreateOptionsOverlay},
    {"game_achievements", {}, &CreateAchievementsOverlay},
    {"perf", {}, &CreatePerfOverlay},
    {"shaders", {}, &CreateShaderOverlay},
};

}  // namespace

// First start: if this install's shader cache is empty and a shader_seed/ folder (from a package
// made on another machine) sits next to the program, copy it in, so the SDK builds every known
// pipeline at start-up (with the "Preparing shaders" screen) instead of compiling during play.
void SeedShaderCache() {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path cache = REX_PATHS().cache_root.Get() / "shaders" / "shareable";
  bool have_cache = false;
  for (const auto& entry : fs::directory_iterator(cache, ec)) {
    if (entry.path().filename().string().rfind("58410B39", 0) == 0) have_cache = true;
  }
  if (have_cache) return;
  const fs::path seed = portable::ExePath().parent_path() / "shader_seed";
  bool copied = false;
  for (const auto& entry : fs::directory_iterator(seed, ec)) {
    fs::create_directories(cache, ec);
    if (fs::copy_file(entry.path(), cache / entry.path().filename(), fs::copy_options::overwrite_existing, ec)) {
      copied = true;
    }
  }
  if (copied) {
    REXLOG_INFO("backbreaker: shader cache seeded from {}", seed.string());
  } else {
    g_no_shader_cache = true;
    REXLOG_INFO("backbreaker: no shader cache yet; shaders are compiled when first needed");
  }
}

namespace {
std::atomic<bool> g_restart_needed{false};
std::vector<std::string> g_pending_at_start;
rex::ui::IUISystem* g_ui_system = nullptr;  // set in OnInit
}  // namespace

bool ApplyChangedSettings(GameConfig& config, const std::vector<std::string>& changed, std::string& error) {
  bool ok = true;
  for (const std::string& name : changed) {
    auto found = REX_SETTINGS().Find(name);
    if (!found) continue;
    rex::SettingBase& setting = **found;
    const std::string value = config.Get(name);
    if (setting.IsFrozen()) {  // init-only: read once at start
      g_restart_needed = true;
      continue;
    }
    std::string one_error;
    if (!SetSetting(name.c_str(), value, one_error)) {
      error = one_error;
      ok = false;
    }
    if (setting.GetConstraints().mode == rex::SettingMode::kRequiresRestart) g_restart_needed = true;
    if (name == "backbreaker.perf_overlay" && g_ui_system) g_ui_system->ShowOverlay("perf", value != "off");
    // The button prompt pack (keyboard set) is built from the key bindings when the game starts.
    if (name.rfind("hid.keybind_", 0) == 0 && GetSetting("backbreaker.button_prompts") == "keyboard")
      g_restart_needed = true;
  }
  return ok;
}

// In-game PC SETTINGS (pc_settings.cpp): action rows and rows that need something installed.
void PcSettingsAction(const std::string& action) {
  if (action == "restart") RestartGame();
  if (action == "quit") rex::app::RequestShutdown(0);
}
bool PcSettingsAvailable(const std::string& feature) {
  if (feature == "afmf") {
#ifdef _WIN32
    return false;
#else
    return AfmfInstalled();
#endif
  }
  return true;
}

// menu_mouse.cpp: the F1 menu or a prompt has the input.
// The game asked for the console's achievements screen (backbreaker_hooks.cpp).
void ShowAchievements() {
  if (rex::ui::IUISystem* ui = g_ui_system) ui->PostTask([ui] { ui->ShowOverlay("game_achievements", true); });
}

bool MenuMouseBlocked() { return g_ui_system && g_ui_system->IsExclusiveInputActive(); }

bool RestartPendingAfterChanges() {
  if (g_restart_needed) return true;
  for (const std::string& name : REX_SETTINGS().GetRestartPending()) {
    if (std::find(g_pending_at_start.begin(), g_pending_at_start.end(), name) == g_pending_at_start.end()) return true;
  }
  return false;
}

class BackbreakerApp : public rex::app::TitleApp {
 public:
  BackbreakerApp() : TitleApp("backbreaker", kPPCImageConfig) {
    // One console audio frame (256 samples) per host audio callback. With the PipeWire default
    // (~1024) the game's mixer runs in bursts and its XMA music streams starve, which sounds like
    // harsh digital noise. Does not override a value the user already set.
    portable::SetEnv("SDL_AUDIO_DEVICE_SAMPLE_FRAMES", "256", false);
    // Frame generation: afmf-linux is an implicit Vulkan layer that loads when AFMF_ENABLE=1 is set
    // before the Vulkan instance is created, which happens before the settings are available, so
    // backbreaker.frame_generation is read here from the command line and the config file.
    if (FrameGenerationRequested() && AfmfInstalled()) {
      portable::SetEnv("AFMF_ENABLE", "1", true);
    }
  }

  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    // Defaults for this game. The config file, environment and command line all rank above these.
    auto title = [&settings](const char* name, const char* value) {
      (void)settings.SetText(rex::SettingLayer::kTitle, name, value);
    };
    // Keyboard keys: the same defaults the launcher and PC SETTINGS use (game_config.cpp). A saved key wins.
    {
      const GameConfig defaults{std::filesystem::path()};
      for (const std::string& name : GameConfig::KnownNames()) {
        if (name.rfind("hid.keybind_", 0) == 0) title(name.c_str(), defaults.Get(name).c_str());
      }
    }
    // Render-to-texture results are read back by the game; without this many textures are missing.
    title("gpu.xenos.readback_resolve", "fast");
    // The retail XBLA package is the full game; without a license mask it behaves like a trial.
    title("kernel.license_mask", "4294967295");
    // Game files: when no title.game_root is given (double-clicking the exe, or an Android front end
    // like GameNative that starts the exe without arguments), use a "game" folder next to the
    // program or one level up (the package layout: bin/ and game/ side by side).
    {
      std::error_code ec;
      const auto exe_dir = portable::ExePath().parent_path();
      for (const auto& candidate : {DataRoot() / "game", exe_dir / "game", exe_dir.parent_path() / "game"}) {
        if (std::filesystem::exists(candidate / "default.xex", ec)) {
          title("title.game_root", candidate.string().c_str());
          break;
        }
      }
    }
    // Compile each shader before its first draw instead of drawing a placeholder meanwhile. The game
    // draws the football field's texture once when a level loads; with background compilation that
    // draw was skipped on a fresh install (no shader cache yet) and the field stayed black for the
    // whole level (2026-12-13, reproduced with an empty app.user_root, fixed by this). Costs a short
    // hitch the first time a shader is seen; later starts load the compiled shaders from the cache.
    title("gpu.xenos.async_shader_compilation", "false");
    // Native Xbox 360 look by default (user decision 2026-12-13): no forced anisotropic filtering
    // (the SDK default forces 4x); render scale 1x, no FXAA, 16:9 and FOV 1 are already the defaults.
    title("gpu.anisotropic_override", "-1");
    // The game presents every 2 vblanks: vblank_rate 60 -> 30 fps. 30 is the default because the game
    // animates players at a fixed 30 Hz: above it the camera moves between player updates and the
    // players appear to shake (user decision 2026-12-13; frame generation gives a smooth 60 on top).
    title("gpu.vblank_rate", "60");
    // backbreaker.aspect_ratio and backbreaker.fov (ultrawide / field of view, see backbreaker_hooks.cpp).
    return settings.Register(GetBackbreakerSettings());
  }

  rex::Result<void> OnInit() override {
    if (std::getenv("AFMF_ENABLE")) {
      REXLOG_INFO("backbreaker: frame generation (afmf-linux) on");
    }
    // Ultrawide: the video mode the game sees and the shape the presenter shows follow the back
    // buffer the hook gives the game. Title layer: not saved, and the config file still wins.
    const double aspect = ParseAspectRatio(GetBackbreakerSettings().aspect_ratio.Get());
    if (aspect > 16.0 / 9.0 + 0.01 || aspect < 16.0 / 9.0 - 0.01) {
      unsigned width = 0, height = 0;
      BackBufferSize(aspect, width, height);
      auto& registry = REX_SETTINGS();
      (void)registry.SetText(rex::SettingLayer::kTitle, "ui.video_mode_width", std::to_string(width));
      (void)registry.SetText(rex::SettingLayer::kTitle, "ui.video_mode_height", std::to_string(height));
      (void)registry.SetText(rex::SettingLayer::kTitle, "gpu.xenos.present_aspect",
                             std::to_string(width) + ":" + std::to_string(height));
    }
    // Patch pack mounted as the title update (the game reads update:\\PatchPackedOutputX360.pkh/.pkd
    // on top of its own archive): the button prompt set plus the in-game PC Settings pages.
    {
      std::string prompts = GetBackbreakerSettings().button_prompts.Get();
      if (prompts.empty()) prompts = "original";
      if (auto dir = PreparePrompts(prompts)) {
        (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "title.update_root", dir->string());
        REXLOG_INFO("backbreaker: button prompts '{}' from {}", prompts, dir->string());
      }
    }
    SeedShaderCache();
    StartTestDriver();
    auto base = TitleApp::OnInit();
    if (!base) {
      return base;
    }
    g_pending_at_start = REX_SETTINGS().GetRestartPending();  // our own start-up values, not the player's
#ifdef BACKBREAKER_TEST_HOOKS
    // Test hook: BB_TEST_ACTION=shutdown|restart BB_TEST_DELAY=<seconds> triggers it without the UI.
    if (const char* action = std::getenv("BB_TEST_ACTION")) {
      const bool restart = std::string(action) == "restart";
      const int delay = std::getenv("BB_TEST_DELAY") ? std::atoi(std::getenv("BB_TEST_DELAY")) : 10;
      portable::UnsetEnv("BB_TEST_ACTION");  // so a restarted process does not repeat the test
      const char* test_scale = std::getenv("BB_TEST_SETSCALE");
      const std::string scale_text = test_scale ? test_scale : "";
      portable::UnsetEnv("BB_TEST_SETSCALE");
      const bool show_overlay = std::getenv("BB_TEST_OVERLAY") != nullptr;
      portable::UnsetEnv("BB_TEST_OVERLAY");
      rex::ui::IUISystem* ui = &GetUI();
      std::thread([restart, delay, scale_text, show_overlay, ui] {
        if (show_overlay) {
          std::this_thread::sleep_for(std::chrono::seconds(delay / 2));
          ui->PostTask([ui] { ui->ShowOverlay("options", true); });
          std::this_thread::sleep_for(std::chrono::seconds(delay - delay / 2));
        } else {
          std::this_thread::sleep_for(std::chrono::seconds(delay));
        }
        if (!scale_text.empty()) {
          std::string err;
          SetSetting("gpu.resolution_scale_x", scale_text, err);
          SetSetting("gpu.resolution_scale_y", scale_text, err);
          std::this_thread::sleep_for(std::chrono::seconds(1));
          (void)REX_SETTINGS().Save(REX_PATHS().config_file.Get());
        }
        if (restart) {
          RestartGame();
        } else {
          rex::app::RequestShutdown(0);
        }
      }).detach();
    }
#endif  // BACKBREAKER_TEST_HOOKS
    g_graphics = &GetGraphics();
    g_ui_system = &GetUI();
    auto added = GetUI().AddOverlays(kOverlays);
    if (added) GetUI().ShowOverlay("shaders", true);
    // Test hook: BB_F1_TAB=<tab>[:<row>] opens the F1 menu on that tab at start.
    if (added && std::getenv("BB_F1_TAB")) GetUI().ShowOverlay("options", true);
    if (added && GetSetting("backbreaker.perf_overlay") != "off" && !GetSetting("backbreaker.perf_overlay").empty()) {
      GetUI().ShowOverlay("perf", true);
    }
    return added;
  }
};

REX_TITLE_APP(BackbreakerApp)
