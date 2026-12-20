// Which device the player used last (keyboard, or the kind of pad), for the automatic button prompts.
#include "prompt_devices.h"

#include <atomic>
#include <cctype>
#include <cstdlib>
#include <set>
#include <string_view>

#include <SDL3/SDL.h>

#include "patch_pack.h"

namespace {

// The picture folder of each device in the pack. Device 0 (Xbox) uses the base names, no folder.
constexpr std::string_view kFolders[] = {"", "kb\\", "ps\\", "sw\\"};
constexpr int kDeviceCount = 4;

std::set<std::string> g_names;  // lowercase, every picture name in the pack

// 0 = Xbox pictures (any pad that is not PlayStation or Switch), 1 = keyboard, 2 = PlayStation pad, 3 = Switch pad.
std::atomic<int> g_device{0};
std::atomic<bool> g_change{false};
// A pad was used: its id. The type is looked up outside the event watch (SDL calls inside it can deadlock).
std::atomic<bool> g_pad_pending{false};
std::atomic<SDL_JoystickID> g_pad_id{0};
constexpr int kStickDeadzone = 12000;  // of 32767

void Set(int device) {
  if (g_device.exchange(device) != device) g_change = true;
}

void PadUsed(SDL_JoystickID id) {
  g_pad_id = id;
  g_pad_pending = true;
}

bool SDLCALL WatchEvent(void*, SDL_Event* event) {
  switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
      if (!event->key.repeat) Set(1);
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
      Set(1);
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
      PadUsed(event->gbutton.which);
      break;
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
      PadUsed(event->jbutton.which);
      break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
      if (std::abs(static_cast<int>(event->gaxis.value)) > kStickDeadzone) PadUsed(event->gaxis.which);
      break;
    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
      if (std::abs(static_cast<int>(event->jaxis.value)) > kStickDeadzone) PadUsed(event->jaxis.which);
      break;
    default:
      break;
  }
  return true;
}

// The picture set for a pad. PS3/4/5 = PlayStation; Switch Pro and Joy-Con = Switch; everything else = Xbox.
int PadDevice(SDL_JoystickID id) {
  // Test copy only: BB_PADKIND=xbox|playstation|switch forces the set for every pad.
  static const char* forced = std::getenv("BB_PADKIND");
  if (forced) {
    const std::string_view kind = forced;
    if (kind == "playstation") return 2;
    if (kind == "switch") return 3;
    return 0;
  }
  switch (SDL_GetGamepadTypeForID(id)) {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
      return 2;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
      return 3;
    default:
      return 0;
  }
}

// The name of a picture in one folder, if the pack has it.
std::string InFolder(const std::string& lower_path, std::string_view folder) {
  const size_t slash = lower_path.rfind('\\');
  if (slash == std::string::npos) return {};
  const std::string name = lower_path.substr(0, slash + 1) + std::string(folder) + lower_path.substr(slash + 1);
  return g_names.contains(name) ? name : std::string();
}

}  // namespace

void WatchPromptDevices() {
  static const bool watching = SDL_AddEventWatch(WatchEvent, nullptr);
  (void)watching;
  // Test copy only: with BB_PADKIND the pictures start as that pad's set (headless tests send no pad events).
  if (std::getenv("BB_PADKIND")) Set(PadDevice(0));
}

bool TakePromptDeviceChange() {
  // Called on the game's menu frame, outside the event watch: resolve a pad that was used since last time.
  if (g_pad_pending.exchange(false)) Set(PadDevice(g_pad_id.load()));
  return g_change.exchange(false);
}

std::string PromptDeviceName() {
  static const char* const kNames[kDeviceCount] = {"pad (Xbox pictures)", "keyboard", "PlayStation pad", "Switch pad"};
  return kNames[g_device.load()];
}

void SetPromptPack(const std::filesystem::path& pack_dir) {
  g_names.clear();
  for (std::string name : PackImages(pack_dir)) {
    for (char& c : name) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    g_names.insert(name);
  }
}

bool PromptHasVariants(const std::string& lower_path) {
  for (std::string_view folder : kFolders) {
    if (!folder.empty() && !InFolder(lower_path, folder).empty()) return true;
  }
  return false;
}

std::string PromptVariant(const std::string& lower_path) {
  const int device = g_device.load();
  if (device == 0) return {};  // the base names are the Xbox pictures
  return InFolder(lower_path, kFolders[device]);
}
