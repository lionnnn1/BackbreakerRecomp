// Drawing helpers for the launcher's look (dark navy, `<` value `>` rows, tab list, key hints) and a
// simple focus model that works the same with keyboard, gamepad and mouse.
#pragma once

#include <string>
#include <vector>

#include <imgui.h>

// One frame's navigation actions, from keyboard or gamepad.
struct NavInput {
  bool up = false, down = false, left = false, right = false;
  bool accept = false, back = false, tab_prev = false, tab_next = false;
  bool Any() const { return up || down || left || right || accept || back || tab_prev || tab_next; }
};

struct UiContext {
  float s = 1.0f;            // layout scale (1.0 at 1570x864)
  ImFont* font = nullptr;    // text font (sizes are chosen per call)
  NavInput nav;              // this frame's actions
  bool mouse_moved = false;  // mouse moved this frame (hover may take focus)
};
extern UiContext g_ui;

namespace theme {
constexpr ImU32 kText = IM_COL32(226, 233, 245, 255);
constexpr ImU32 kTextDim = IM_COL32(128, 142, 166, 255);
constexpr ImU32 kAccent = IM_COL32(110, 168, 255, 255);
constexpr ImU32 kPanel = IM_COL32(13, 27, 54, 225);
constexpr ImU32 kPanelBorder = IM_COL32(46, 66, 102, 255);
constexpr ImU32 kBox = IM_COL32(20, 38, 74, 255);
constexpr ImU32 kBoxFocused = IM_COL32(30, 56, 104, 255);
constexpr ImU32 kRowLine = IM_COL32(40, 56, 88, 255);
constexpr ImU32 kRowFocus = IM_COL32(255, 255, 255, 14);
constexpr ImU32 kTabSelected = IM_COL32(52, 66, 94, 230);
constexpr ImU32 kGood = IM_COL32(86, 196, 120, 255);
constexpr ImU32 kBad = IM_COL32(232, 96, 96, 255);
constexpr ImU32 kWarn = IM_COL32(240, 190, 80, 255);
}  // namespace theme

// Font sizes in logical units (scaled by g_ui.s when drawn).
namespace fsize {
constexpr float kBody = 19.0f;
constexpr float kSmall = 15.5f;
constexpr float kTitle = 30.0f;
constexpr float kHuge = 48.0f;
}  // namespace fsize

void DrawBackground(ImDrawList* list, ImVec2 size);
ImVec2 TextSize(float size, const char* text);
void DrawText(ImDrawList* list, ImVec2 pos, float size, ImU32 color, const char* text);
// Draws a key cap ("Q") followed by a label, advancing pos.x.
void KeyHint(ImDrawList* list, ImVec2& pos, const char* key, const char* label);

// A vertical tab list. Returns true when a tab was clicked (current is updated).
bool TabList(const char* id, const std::vector<std::string>& tabs, int* current, ImVec2 pos, float width);

// A list of focusable rows inside a scrolling child window.
class RowList {
 public:
  void Begin(const char* id, int* focus, ImVec2 size);
  // `<` value `>` selector. Left/right step, Enter cycles, mouse clicks the arrows. Returns true on change.
  bool Choice(const char* label, const std::vector<std::string>& options, int* index, const char* help,
              bool enabled = true);
  bool Toggle(const char* label, bool* value, const char* help, bool enabled = true);
  // A button-like row; returns true when activated.
  bool Action(const char* label, const char* button, const char* help);
  // A text field. Enter starts typing, Enter/Esc ends. Returns true when the text was changed and
  // editing ended.
  bool Text(const char* label, std::string* value, const char* help, float box_width = 520.0f);
  // Greyed out row that cannot take focus (like Window size while fullscreen).
  void Info(const char* label, const char* value, const char* help);
  // Like Info, in the warning colour.
  void Warning(const char* label, const char* value);
  void End();
  const std::string& FocusedHelp() const { return focused_help_; }
  // True when the row drawn last has the focus.
  bool LastRowFocused() const { return last_focused_; }

 private:
  struct Row {
    ImVec2 min, max;
    bool focused = false;
    bool pressed = false;
    ImVec2 click;
  };
  Row BeginRow(const char* label, bool focusable);
  void DrawLabel(const Row& row, const char* label, bool enabled);
  void ScrollIntoView(const Row& row);

  int* focus_ = nullptr;
  int index_ = 0;
  std::vector<bool> focusable_;
  std::string focused_help_;
  bool scroll_to_focus_ = false;
  bool last_focused_ = false;
};
