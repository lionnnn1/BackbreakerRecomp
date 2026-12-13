// The game's own settings file (backbreaker.toml, next to the game binary). The launcher and the
// in-game F1 menu share it; the runtime reads it at start-up (above the game's baked-in defaults,
// below environment variables and command-line flags).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include <toml++/toml.hpp>

class GameConfig {
 public:
  explicit GameConfig(std::filesystem::path file) : file_(std::move(file)) {}

  // Reads the file. A missing file is not an error (everything is at its default).
  bool Load(std::string& error);
  // Reads the file again if something else (the game's F1 menu) changed it since the last load/save.
  bool ReloadIfChanged(std::string& error);
  // Writes the file (atomically: temp file + rename).
  bool Save(std::string& error);

  // Effective value as text: the file's value, else the game's default. Name is dotted ("gpu.vsync").
  std::string Get(const std::string& name) const;
  int GetInt(const std::string& name) const;
  double GetFloat(const std::string& name) const;
  bool GetBool(const std::string& name) const { return Get(name) == "true"; }
  // Sets a value. A value equal to the default is removed from the file instead, so the file only
  // holds real choices. Keys the launcher does not know about are kept untouched.
  void Set(const std::string& name, const std::string& text);
  void SetInt(const std::string& name, int value) { Set(name, std::to_string(value)); }
  void SetBool(const std::string& name, bool value) { Set(name, value ? "true" : "false"); }

  const std::filesystem::path& file() const { return file_; }

  // Every setting name this file knows (the ones the launcher and the F1 menu show).
  static std::vector<std::string> KnownNames();

 private:
  std::filesystem::path file_;
  toml::table root_;
  std::filesystem::file_time_type loaded_time_{};
};
