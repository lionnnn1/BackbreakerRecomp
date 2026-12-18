// The settings pages (Graphics, Audio, Gameplay, Controls, Keyboard, Gamepad, Split-screen, Network,
// Advanced, Profiles, Achievements), shared by the launcher and the game's in-game F1 menu, so both
// show the same tabs, rows and help. Everything a program does differently (applying a change at
// once, listing monitors, opening folders, the achievement icons) goes through SettingsHost.
#pragma once

#include <array>
#include <cstdint>
#include <initializer_list>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "achievements.h"
#include "game_config.h"
#include "widgets.h"

struct Option {
  std::string value;
  std::string label;
};

// Numbers compare as numbers ("1" == "1.0"), everything else as text.
bool SameText(const std::string& a, const std::string& b);

// The keys of the keyboard-and-mouse pad by move, in the order shown. A binding is a setting
// (hid.keybind_*), "a|b" = either of two settings do the same, or "a&b" = the key is on both at once
// (super showboat; jukes and spins are right stick diagonals, "hid.keybind_rstick_up&left").
struct KeyBind {
  const char* setting;
  const char* label;
};
extern const KeyBind kKeyBinds[17];
// Inputs the game does not use in play (stick presses, d-pad, guide): no rows, but reset with the others.
const std::vector<std::string>& UnlistedKeySettings();
// The setting(s) that hold a binding.
std::vector<std::string> BindingSettings(const std::string& binding);
// The keys of a binding. "a|b" leaves out the keys on both.
std::string KeysOf(const GameConfig& config, const std::string& binding);
// The settings to write so that `binding` has exactly these keys. A key does one thing within a pair or
// on the right stick: it is taken off the others there.
std::vector<std::pair<std::string, std::string>> KeyChanges(const GameConfig& config, const std::string& binding,
                                                            const std::string& keys);
// The keyboard layout designed for Backbreaker (launcher Keyboard page, in-game PC SETTINGS).
const std::vector<std::pair<const char*, const char*>>& SimpleKeyboardLayout();

// The launcher's own settings (launcher.toml): not read by the game.
struct LauncherSettings {
  bool close_on_launch = false;
  std::string extra_args;
  void Load(const std::filesystem::path& file);
  bool Save(const std::filesystem::path& file) const;
};

class SettingsHost {
 public:
  virtual ~SettingsHost() = default;

  // True inside the running game (F1), false in the launcher.
  virtual bool InGame() const = 0;
  virtual GameConfig& Config() = 0;
  // Called after the settings file was written. `changed` lists the settings whose value changed;
  // the game applies them at once where it can.
  virtual void OnSaved(const std::vector<std::string>& changed) { (void)changed; }
  // Milliseconds since start (status messages fade).
  virtual uint64_t Ticks() const = 0;

  // Monitors as "N: WxH @ R Hz", numbered like ui.monitor (1-based).
  virtual std::vector<Option> Monitors() = 0;
  // Vulkan devices in gpu.vulkan.device order.
  virtual std::vector<std::string> VideoDevices() = 0;
  virtual bool AfmfInstalled() = 0;

  virtual bool GameRunning() = 0;
  // Launcher: asks the running game to quit. Game: quits.
  virtual void CloseGame() = 0;
  // Only in the game: restarts it (settings that need a restart then apply).
  virtual void RestartGame() {}
  // Only in the game: a changed setting applies after a restart.
  virtual bool RestartPending() { return false; }
  // True while closing (launcher: waiting for the game to quit).
  virtual bool Closing() const { return false; }

  virtual void OpenFolder(const std::filesystem::path& folder) = 0;
  virtual std::filesystem::path UserDir() = 0;     // saves, achievements
  virtual std::filesystem::path LogsDir() = 0;
  virtual std::filesystem::path GameDir() = 0;
  virtual std::filesystem::path LauncherSettingsFile() = 0;

  virtual bool LoadAchievements(std::vector<AchievementInfo>& out, std::string& error) = 0;
  // The icon of an achievement, or a null texture.
  virtual ImTextureRef Icon(const AchievementInfo& achievement) = 0;

  // Controller shown in the footer.
  virtual bool HasController() = 0;
};

class SettingsPages {
 public:
  static const std::vector<std::string>& Tabs();

  explicit SettingsPages(SettingsHost& host);

  // Draws the whole settings screen (header, tabs, the tab's rows, help, footer) into the current
  // full-screen window. Returns true when Back was chosen.
  bool Draw(const char* title);

  // Only the achievement list, full screen (the game's own ACHIEVEMENTS menu entry). Same result.
  bool DrawAchievementsPage();

  // The footer with key hints, the status/error message and the controller state.
  void DrawFooter(const std::vector<std::pair<const char*, const char*>>& hints);

  void OpenTab(int tab, int row);
  void SetStatus(const std::string& text);
  void SetError(const std::string& text) { error_ = text; }
  void ClearError() { error_.clear(); }
  const std::string& Error() const { return error_; }
  // Reload the achievement list next time it is shown (the game may have unlocked some).
  void ReloadAchievements() { achievements_loaded_ = false; }

  // Key binding capture. While Capturing(), the program sends the next key, mouse button or wheel
  // as a ReXGlue key name ("A", "Shift+Up", "LMB", "WheelUp"), or cancels.
  bool Capturing() const { return capture_ != nullptr; }
  void FinishCapture(const std::string& key_name);
  void CancelCapture();

  // Writes the settings file and tells the host what changed.
  void Save();

 private:
  bool SettingChoice(RowList& rows, const char* label, const char* name, std::vector<Option> options,
                     const char* help, bool enabled = true);
  bool SettingToggle(RowList& rows, const char* label, const char* name, const char* help);
  std::string DefaultOf(const char* name);
  void ResetSettings(std::initializer_list<const char*> names, const char* message);

  void DrawGraphicsRows(RowList& rows);
  void DrawAudioRows(RowList& rows);
  void DrawGameplayRows(RowList& rows);
  void DrawControlsRows(RowList& rows);
  void SetKeys(const char* binding, const std::string& keys);
  void ApplySimpleKeyboardLayout();
  void DrawKeyboardRows(RowList& rows);
  void DrawGamepadRows(RowList& rows);
  void DrawSplitScreenRows(RowList& rows);
  void DrawNetworkRows(RowList& rows);
  void DrawAdvancedRows(RowList& rows);
  void DrawProfileRows(RowList& rows);
  bool DrawHeader(const char* title);
  void DrawAchievementRows(RowList& rows);
  void EnsureAchievements();

  struct PadEntry {
    std::string id;    // "vvvv:pppp" or "vvvv:pppp:serial"
    std::string name;  // shortened for display
  };
  void SetPlayer(int player, int chosen, const std::vector<PadEntry>& pads, std::array<int, 4> slot);
  static std::vector<PadEntry> ConnectedPads();
  static std::array<int, 4> AssignPads(const std::vector<PadEntry>& pads, const std::vector<std::string>& order,
                                       int mnk_player);
  static std::vector<std::string> SplitList(const std::string& text);

  SettingsHost& host_;
  GameConfig& config_;
  int tab_ = 0;
  int focus_[11] = {};
  RowList rows_[11];
  std::vector<Option> monitors_;
  std::vector<std::string> gpus_;
  bool lists_loaded_ = false;
  const char* capture_ = nullptr;  // setting waiting for a key
  bool capture_add_ = false;
  uint64_t ignore_accept_until_ = 0;
  LauncherSettings launcher_settings_;
  bool launcher_settings_loaded_ = false;
  std::string profile_name_edit_;
  std::vector<AchievementInfo> achievements_;
  std::string achievements_error_;
  bool achievements_loaded_ = false;
  std::string status_;
  uint64_t status_time_ = 0;
  std::string error_;
};
