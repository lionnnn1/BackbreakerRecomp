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

#include <rex/app/title_app.h>
#include <rex/gpu/graphics_system.h>
#include <rex/shader_warmup.h>
#include <rex/input_keys.h>
#include <rex/path_settings.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#include "backbreaker_settings.h"
#include "generated/default/backbreaker_init.h"

#ifndef _WIN32
extern char** environ;
#endif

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

// Button prompts: builds (or reuses) the patch pack for a prompt set in the data folder, in
// prompts/<set>/, with tools/make_prompts.py from the program's folder or a parent, and returns its folder.
// The keyboard set is rebuilt whenever the config file (key bindings) is newer than the pack.
std::optional<std::filesystem::path> PreparePrompts(const std::string& set) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path exe_dir = portable::ExePath().parent_path();
  if (exe_dir.empty()) return std::nullopt;
  const fs::path config = REX_PATHS().config_file.Get();
  const fs::path dir = config.parent_path() / "prompts" / set;
  const fs::path pack = dir / "PatchPackedOutputX360.pkh";
  fs::path script;
  for (fs::path p = exe_dir; !p.empty() && p != p.root_path(); p = p.parent_path()) {
    if (fs::exists(p / "tools/make_prompts.py", ec)) {
      script = p / "tools/make_prompts.py";
      break;
    }
  }
  bool stale = !fs::exists(pack, ec);
  if (!stale && !script.empty() && fs::last_write_time(script, ec) > fs::last_write_time(pack, ec)) stale = true;
  if (!stale && set == "keyboard" && fs::exists(config, ec) &&
      fs::last_write_time(config, ec) > fs::last_write_time(pack, ec)) {
    stale = true;
  }
  if (stale) {
    if (script.empty()) {
      REXLOG_WARN("backbreaker: button prompts '{}': tools/make_prompts.py not found", set);
      return fs::exists(pack, ec) ? std::optional<fs::path>(dir) : std::nullopt;
    }
    fs::path game_dir = GetSetting("title.game_root");
    if (game_dir.empty()) game_dir = script.parent_path().parent_path() / "game";
    std::vector<std::string> args = {"python3", script.string(), set, dir.string(), "--game", game_dir.string(),
                                     "--config", config.string()};
    int rc = portable::RunAndWait(args);
#ifdef _WIN32
    if (rc != 0) {  // Windows installs usually name it python (or py)
      args[0] = "python";
      rc = portable::RunAndWait(args);
    }
#endif
    if (rc != 0) {
      REXLOG_WARN("backbreaker: button prompts '{}' could not be built (python3 with Pillow and numpy needed)", set);
      return fs::exists(pack, ec) ? std::optional<fs::path>(dir) : std::nullopt;
    }
    REXLOG_INFO("backbreaker: built button prompts '{}'", set);
  }
  return dir;
}

class OptionsOverlay final : public rex::ui::DialogBase {
 public:
  explicit OptionsOverlay(rex::ui::IUISystem& ui) : ui_(ui) {}

  // The menu is for the mouse and keyboard; keep the pad input away from the game while it is open.
  bool WantsExclusiveInput() const override { return true; }

  bool Draw(ImGuiIO& io) override {
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    // Fixed width (scaled with the text), height follows the content.
    const float width = 640.0f * scale_;
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
    MenuTheme theme(scale_, DarkMenuTheme());
    if (ImGui::Begin("Backbreaker: Vengeance  -  Options (F1)##bbopts", nullptr,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
      ImGui::SetWindowFontScale(scale_);
      ImGui::TextDisabled("Window redraw: %.0f Hz   (the game's own frame rate is in the F3 overlay)", io.Framerate);
      DrawDisplay();
      DrawFrameRate();
      DrawGraphics();
      DrawAudio();
      DrawOverlaySection();
      DrawFooter();
    }
    ImGui::End();
    return true;
  }

 private:
  void DrawDisplay() {
    ImGui::SeparatorText("Display");
    const std::vector<rex::ui::Monitor> displays = ui_.GetDisplays();
    const int current = std::atoi(GetSetting("ui.monitor").c_str());
    std::string preview = "Display " + std::to_string(current);
    auto describe = [](const rex::ui::Monitor& d) {
      char text[256];
      std::snprintf(text, sizeof(text), "%d: %s   %ux%u @ %.0f Hz", d.index, d.name.c_str(), d.width,
                    d.height, static_cast<double>(d.refresh_rate));
      return std::string(text);
    };
    for (const rex::ui::Monitor& d : displays) {
      if (d.index == current) {
        preview = describe(d);
      }
    }
    if (ImGui::BeginCombo("Monitor", preview.c_str())) {
      for (const rex::ui::Monitor& d : displays) {
        const std::string label = describe(d);
        if (ImGui::Selectable(label.c_str(), d.index == current)) {
          SetSetting("ui.monitor", std::to_string(d.index), error_);
        }
      }
      ImGui::EndCombo();
    }
    bool fullscreen = GetSetting("ui.fullscreen") == "true";
    if (ImGui::Checkbox("Fullscreen", &fullscreen)) {
      SetSetting("ui.fullscreen", fullscreen ? "true" : "false", error_);
    }
    ImGui::TextDisabled("Without a saved choice the window can open on the screen your mouse is on.");
  }

  void DrawFrameRate() {
    ImGui::SeparatorText("Frame rate");
    const bool vsync = GetSetting("gpu.vsync") == "true";
    const int vblank = std::atoi(GetSetting("gpu.vblank_rate").c_str());
    // The game presents every 2 vblanks, so the frame rate is half the vblank rate.
    const int fps = vsync ? vblank / 2 : 0;
    static const int kPresets[] = {30, 60, 90, 120, 144};
    for (int preset : kPresets) {
      const std::string label = std::to_string(preset) + " fps";
      if (ImGui::RadioButton(label.c_str(), vsync && fps == preset)) {
        SetSetting("gpu.vsync", "true", error_);
        if (error_.empty()) {
          SetSetting("gpu.vblank_rate", std::to_string(preset * 2), error_);
        }
      }
      ImGui::SameLine();
    }
    if (ImGui::RadioButton("Unlimited", !vsync)) {
      SetSetting("gpu.vsync", "false", error_);
    }
    bool framegen = GetSetting("backbreaker.frame_generation") == "true";
    if (AfmfInstalled()) {
      if (ImGui::Checkbox("Frame generation (AFMF, 2x, restart)", &framegen)) {
        SetSetting("backbreaker.frame_generation", framegen ? "true" : "false", error_);
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Adds a generated frame between every two real ones (afmf-linux). Use it with 30 fps: the\n"
            "players then move smoothly at 60. At higher rates the game repeats poses, so it helps less.\n"
            "Adds a little input lag and may smear the HUD. Applied after a restart.");
      }
    } else {
      ImGui::TextDisabled("Frame generation: afmf-linux is not installed");
    }
    if (!vsync || fps > 30) {
      ImGui::TextColored(ImVec4(0.94f, 0.75f, 0.31f, 1.0f),
                         "Warning: above 30 fps the players shake / step (they animate at 30 per second).");
    }
    ImGui::TextWrapped(
        "30 fps is the default and recommended. For a smoother picture keep 30 and turn on frame "
        "generation (shown at 60). Rates that do not divide your monitor's refresh need variable "
        "refresh (VRR) to look even. Unlimited turns vsync off and can break texture streaming and "
        "intro videos.");
  }

  void DrawGraphics() {
    ImGui::SeparatorText("Image quality");

    // Anisotropic filtering: -1 game, 0 off, 1..5 = 1x..16x.
    static const char* kAfLabels[] = {"Game default", "Off", "1x", "2x", "4x", "8x", "16x"};
    int af = std::atoi(GetSetting("gpu.anisotropic_override").c_str());
    int af_index = af + 1;
    if (af_index < 0 || af_index > 6) {
      af_index = 0;
    }
    if (ImGui::Combo("Anisotropic filtering", &af_index, kAfLabels, 7)) {
      SetSetting("gpu.anisotropic_override", std::to_string(af_index - 1), error_);
    }

    // Post-process antialiasing.
    static const char* kAaValues[] = {"none", "fxaa", "fxaa_extreme"};
    static const char* kAaLabels[] = {"Off", "FXAA", "FXAA (extreme)"};
    const std::string aa = GetSetting("gpu.xenos.swap_post_effect");
    int aa_index = 0;
    for (int i = 0; i < 3; ++i) {
      if (aa == kAaValues[i]) {
        aa_index = i;
      }
    }
    if (ImGui::Combo("Antialiasing", &aa_index, kAaLabels, 3)) {
      SetSetting("gpu.xenos.swap_post_effect", kAaValues[aa_index], error_);
    }

    // Picture shape (applies at the next start) and field of view (applies at once).
    static const char* kAspectValues[] = {"16:9", "21:9", "32:9"};
    static const char* kAspectLabels[] = {"16:9 (original)", "21:9 ultrawide", "32:9 super ultrawide"};
    const std::string aspect = GetSetting("backbreaker.aspect_ratio");
    int aspect_index = -1;
    for (int i = 0; i < 3; ++i) {
      if (aspect == kAspectValues[i]) {
        aspect_index = i;
      }
    }
    const std::string aspect_preview = aspect_index >= 0 ? kAspectLabels[aspect_index] : aspect;
    if (ImGui::BeginCombo("Aspect ratio (restart)", aspect_preview.c_str())) {
      for (int i = 0; i < 3; ++i) {
        if (ImGui::Selectable(kAspectLabels[i], i == aspect_index)) {
          SetSetting("backbreaker.aspect_ratio", kAspectValues[i], error_);
        }
      }
      ImGui::EndCombo();
    }
    float fov = static_cast<float>(std::atof(GetSetting("backbreaker.fov").c_str()));
    if (fov < 0.75f || fov > 1.5f) {
      fov = 1.0f;
    }
    if (ImGui::SliderFloat("Field of view", &fov, 0.75f, 1.5f, "%.2fx")) {
      char text[16];
      std::snprintf(text, sizeof(text), "%.2f", fov);
      SetSetting("backbreaker.fov", text, error_);
    }
    bool smooth = GetSetting("backbreaker.camera_smoothing") == "true";
    if (ImGui::Checkbox("Camera smoothing (experimental)", &smooth)) {
      SetSetting("backbreaker.camera_smoothing", smooth ? "true" : "false", error_);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Smooths the 30 Hz gameplay camera above 30 fps.\nPlayers still move at 30 Hz, so they shake on screen.");
    }

    // Draw resolution scale (applies at the next start). The game renders at 1280x720; every step
    // multiplies the pixel count (and the render-to-texture memory) by the square of the scale, and
    // 4x (5120x2880) is too much for this game's texture cache: levels fail to load.
    static const char* kScaleLabels[] = {"1x  (1280x720, original)", "2x  (2560x1440)",
                                         "3x  (3840x2160, experimental)"};
    int scale = std::atoi(GetSetting("gpu.resolution_scale_x").c_str());
    int scale_index = scale - 1;
    if (scale_index < 0 || scale_index > 2) {
      scale_index = 0;
    }
    if (ImGui::Combo("Render resolution (restart)", &scale_index, kScaleLabels, 3)) {
      const std::string value = std::to_string(scale_index + 1);
      SetSetting("gpu.resolution_scale_x", value, error_);
      if (error_.empty()) {
        SetSetting("gpu.resolution_scale_y", value, error_);
      }
    }
    if (scale > 3) {
      ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                         "Current scale %dx is too high and will break level loading. Pick 1x or 2x.", scale);
    }
    for (const std::string& name : REX_SETTINGS().GetRestartPending()) {
      ImGui::TextColored(ImVec4(0.94f, 0.75f, 0.31f, 1.0f), "Restart needed to apply: %s", name.c_str());
    }
  }

  void DrawAudio() {
    ImGui::SeparatorText("Audio");
    float gain = static_cast<float>(std::atof(GetSetting("apu.gain").c_str()));
    if (ImGui::SliderFloat("Volume", &gain, 0.0f, 2.0f, "%.2f")) {
      SetSetting("apu.gain", std::to_string(gain), error_);
    }
    bool mute = GetSetting("apu.mute") == "true";
    if (ImGui::Checkbox("Mute", &mute)) {
      SetSetting("apu.mute", mute ? "true" : "false", error_);
    }
  }

  void DrawOverlaySection() {
    ImGui::SeparatorText("Button prompts");
    {
      static const char* kValues[] = {"original", "xbox", "playstation", "switch", "keyboard"};
      static const char* kLabels[] = {"Original (Xbox 360)", "Xbox (modern)", "PlayStation", "Switch",
                                      "Keyboard (your keys)"};
      const std::string current = GetSetting("backbreaker.button_prompts");
      int index = 0;
      for (int i = 0; i < 5; ++i) if (current == kValues[i]) index = i;
      if (ImGui::Combo("Prompts (restart)", &index, kLabels, 5)) {
        SetSetting("backbreaker.button_prompts", kValues[index], error_);
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "The button icons the game shows. Keyboard shows the keys you bound (launcher Keyboard page).\n"
            "Built from the game's own images at the next start.");
      }
    }
    ImGui::SeparatorText("Overlay");
    static const char* kPerfValues[] = {"off", "minimal", "detailed", "full"};
    static const char* kPerfLabels[] = {"Off", "Minimal (fps)", "Detailed (fps, frame time)", "Full (graph and settings)"};
    const std::string perf = GetSetting("backbreaker.perf_overlay");
    int perf_index = 0;
    for (int i = 0; i < 4; ++i) if (perf == kPerfValues[i]) perf_index = i;
    if (ImGui::Combo("Performance overlay", &perf_index, kPerfLabels, 4)) {
      SetSetting("backbreaker.perf_overlay", kPerfValues[perf_index], error_);
      ui_.ShowOverlay("perf", perf_index != 0);
    }
    static const char* kThemeValues[] = {"navy", "dark"};
    static const char* kThemeLabels[] = {"Navy (launcher)", "Dark (ImGui DarkStyle)"};
    int theme_index = DarkMenuTheme() ? 1 : 0;
    if (ImGui::Combo("Menu theme", &theme_index, kThemeLabels, 2)) {
      SetSetting("backbreaker.menu_theme", kThemeValues[theme_index], error_);
    }
  }

  void DrawFooter() {
    ImGui::Separator();
    const bool restart_pending = !REX_SETTINGS().GetRestartPending().empty();
    if (ImGui::Button("Save as defaults")) {
      Save();
    }
    ImGui::SameLine();
    if (restart_pending) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.30f, 0.50f, 0.85f, 1.0f));
    }
    if (ImGui::Button("Save & restart game")) {
      // A restart-required setting only lives in memory; save first or the restart would drop it.
      if (Save()) {
        RestartGame();
      }
    }
    if (restart_pending) {
      ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f * scale_);
    ImGui::SliderFloat("Menu size", &scale_, 1.0f, 2.5f, "%.1fx");
    ImGui::TextDisabled("F1 closes this menu.  F3 debug.  F4 all settings.");
    if (!status_.empty()) {
      ImGui::TextUnformatted(status_.c_str());
    }
    if (!error_.empty()) {
      ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", error_.c_str());
    }
  }

  bool Save() {
    auto saved = REX_SETTINGS().Save(REX_PATHS().config_file.Get());
    if (saved) {
      status_ = "Saved to " + REX_PATHS().config_file.Get().string();
      error_.clear();
      return true;
    }
    error_ = "Save failed: " + saved.error().GetDescription();
    status_.clear();
    return false;
  }

  float scale_ = 1.6f;
  rex::ui::IUISystem& ui_;
  std::string error_;
  std::string status_;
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

constexpr rex::ui::OverlayConfig kOverlays[] = {
    {"options", {rex::VirtualKey::kF1}, &CreateOptionsOverlay},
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
    // Button prompts: a patch pack mounted as the title update (the game reads
    // update:\\PatchPackedOutputX360.pkh/.pkd on top of its own archive).
    if (const std::string prompts = GetBackbreakerSettings().button_prompts.Get(); prompts != "original") {
      if (auto dir = PreparePrompts(prompts)) {
        (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "title.update_root", dir->string());
        REXLOG_INFO("backbreaker: button prompts '{}' from {}", prompts, dir->string());
      }
    }
    SeedShaderCache();
    auto base = TitleApp::OnInit();
    if (!base) {
      return base;
    }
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
    auto added = GetUI().AddOverlays(kOverlays);
    if (added) GetUI().ShowOverlay("shaders", true);
    if (added && GetSetting("backbreaker.perf_overlay") != "off" && !GetSetting("backbreaker.perf_overlay").empty()) {
      GetUI().ShowOverlay("perf", true);
    }
    return added;
  }
};

REX_TITLE_APP(BackbreakerApp)
