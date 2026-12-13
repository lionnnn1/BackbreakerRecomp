#include "widgets.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

UiContext g_ui;

namespace {

float S(float v) { return v * g_ui.s; }

constexpr float kRowHeight = 52.0f;
constexpr float kBoxWidth = 290.0f;
constexpr float kBoxHeight = 40.0f;

}  // namespace

void DrawBackground(ImDrawList* list, ImVec2 size) {
  list->AddRectFilledMultiColor(ImVec2(0, 0), size, IM_COL32(16, 30, 58, 255), IM_COL32(10, 20, 40, 255),
                                IM_COL32(5, 10, 22, 255), IM_COL32(8, 16, 32, 255));
}

ImVec2 TextSize(float size, const char* text) {
  return g_ui.font->CalcTextSizeA(S(size), FLT_MAX, 0.0f, text);
}

void DrawText(ImDrawList* list, ImVec2 pos, float size, ImU32 color, const char* text) {
  list->AddText(g_ui.font, S(size), pos, color, text);
}

void KeyHint(ImDrawList* list, ImVec2& pos, const char* key, const char* label) {
  const ImVec2 key_size = TextSize(fsize::kSmall - 1.0f, key);
  const float pad = S(8.0f);
  const float h = S(26.0f);
  const ImVec2 box_min(pos.x, pos.y);
  const ImVec2 box_max(pos.x + std::max(key_size.x + pad * 2, h), pos.y + h);
  list->AddRect(box_min, box_max, IM_COL32(150, 165, 190, 200), S(5.0f), 0, std::max(1.0f, S(1.2f)));
  DrawText(list, ImVec2((box_min.x + box_max.x - key_size.x) * 0.5f, pos.y + (h - key_size.y) * 0.5f),
           fsize::kSmall - 1.0f, theme::kText, key);
  pos.x = box_max.x + S(8.0f);
  if (label && *label) {
    const ImVec2 label_size = TextSize(fsize::kSmall, label);
    DrawText(list, ImVec2(pos.x, pos.y + (h - label_size.y) * 0.5f), fsize::kSmall, theme::kTextDim, label);
    pos.x += label_size.x + S(30.0f);
  }
}

bool TabList(const char* id, const std::vector<std::string>& tabs, int* current, ImVec2 pos, float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  bool clicked = false;
  const float h = S(58.0f);
  for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
    const ImVec2 min(pos.x, pos.y + h * i);
    const ImVec2 max(pos.x + width, min.y + S(52.0f));
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(id);
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("tab", ImVec2(max.x - min.x, max.y - min.y))) {
      *current = i;
      clicked = true;
    }
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    ImGui::PopID();
    const bool selected = (*current == i);
    if (selected) {
      list->AddRectFilled(min, max, theme::kTabSelected, S(10.0f));
      list->AddRectFilled(ImVec2(min.x + S(9.0f), min.y + S(15.0f)), ImVec2(min.x + S(12.0f), max.y - S(15.0f)),
                          theme::kAccent, S(1.5f));
    } else if (hovered) {
      list->AddRectFilled(min, max, IM_COL32(255, 255, 255, 10), S(10.0f));
    }
    const ImVec2 ts = TextSize(fsize::kBody - 1.0f, tabs[i].c_str());
    DrawText(list, ImVec2(min.x + S(26.0f), (min.y + max.y - ts.y) * 0.5f), fsize::kBody - 1.0f,
             selected ? theme::kText : IM_COL32(190, 200, 218, 255), tabs[i].c_str());
  }
  return clicked;
}

void RowList::Begin(const char* id, int* focus, ImVec2 size) {
  focus_ = focus;
  index_ = 0;
  focusable_.clear();
  focused_help_.clear();
  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(70, 92, 130, 200));
  ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, S(6.0f));
  ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
}

RowList::Row RowList::BeginRow(const char* label, bool focusable) {
  Row row;
  const float width = ImGui::GetContentRegionAvail().x - S(14.0f);  // room for the scroll bar
  row.min = ImGui::GetCursorScreenPos();
  row.max = ImVec2(row.min.x + width, row.min.y + S(kRowHeight));
  ImGui::PushID(label);
  ImGui::PushID(index_);
  ImGui::SetNextItemAllowOverlap();  // widgets drawn on top of the row (text fields) get their own clicks
  row.pressed = ImGui::InvisibleButton("row", ImVec2(width, S(kRowHeight)));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::PopID();
  ImGui::PopID();
  row.click = ImGui::GetIO().MouseClickedPos[0];
  if (focusable && (row.pressed || (hovered && g_ui.mouse_moved))) {
    *focus_ = index_;
  }
  focusable_.push_back(focusable);
  row.focused = focusable && *focus_ == index_;
  last_focused_ = row.focused;
  ImDrawList* list = ImGui::GetWindowDrawList();
  if (row.focused) {
    list->AddRectFilled(row.min, ImVec2(row.max.x, row.max.y - S(1.0f)), theme::kRowFocus, S(8.0f));
    ScrollIntoView(row);
  }
  list->AddLine(ImVec2(row.min.x, row.max.y), ImVec2(row.max.x, row.max.y), theme::kRowLine, std::max(1.0f, S(1.0f)));
  ++index_;
  return row;
}

void RowList::ScrollIntoView(const Row& row) {
  if (!scroll_to_focus_) {
    return;
  }
  scroll_to_focus_ = false;
  const ImVec2 win_min = ImGui::GetWindowPos();
  const float win_h = ImGui::GetWindowHeight();
  if (row.min.y < win_min.y || row.max.y > win_min.y + win_h) {
    ImGui::SetScrollFromPosY(row.min.y - win_min.y - S(kRowHeight), 0.0f);
  }
}

void RowList::DrawLabel(const Row& row, const char* label, bool enabled) {
  const ImVec2 ts = TextSize(fsize::kBody, label);
  DrawText(ImGui::GetWindowDrawList(), ImVec2(row.min.x + S(4.0f), (row.min.y + row.max.y - ts.y) * 0.5f),
           fsize::kBody, enabled ? theme::kText : theme::kTextDim, label);
}

bool RowList::Choice(const char* label, const std::vector<std::string>& options, int* index, const char* help,
                     bool enabled) {
  const Row row = BeginRow(label, enabled);
  if (row.focused) {
    focused_help_ = help ? help : "";
  }
  DrawLabel(row, label, enabled);
  const int count = static_cast<int>(options.size());
  int value = std::clamp(*index, 0, std::max(0, count - 1));
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 box_min(row.max.x - S(kBoxWidth + 6.0f), (row.min.y + row.max.y - S(kBoxHeight)) * 0.5f);
  const ImVec2 box_max(box_min.x + S(kBoxWidth), box_min.y + S(kBoxHeight));
  const char* text = count ? options[value].c_str() : "";
  if (enabled) {
    list->AddRectFilled(box_min, box_max, row.focused ? theme::kBoxFocused : theme::kBox, S(7.0f));
    const ImU32 left_col = value > 0 ? theme::kText : IM_COL32(90, 104, 128, 255);
    const ImU32 right_col = value < count - 1 ? theme::kText : IM_COL32(90, 104, 128, 255);
    const ImVec2 arrow = TextSize(fsize::kBody, "<");
    DrawText(list, ImVec2(box_min.x + S(16.0f), (box_min.y + box_max.y - arrow.y) * 0.5f), fsize::kBody, left_col, "<");
    DrawText(list, ImVec2(box_max.x - S(16.0f) - arrow.x, (box_min.y + box_max.y - arrow.y) * 0.5f), fsize::kBody,
             right_col, ">");
  }
  const ImVec2 ts = TextSize(fsize::kBody, text);
  list->PushClipRect(ImVec2(box_min.x + S(34.0f), box_min.y), ImVec2(box_max.x - S(34.0f), box_max.y), true);
  DrawText(list, ImVec2((box_min.x + box_max.x - ts.x) * 0.5f, (box_min.y + box_max.y - ts.y) * 0.5f),
           fsize::kBody, enabled ? theme::kText : theme::kTextDim, text);
  list->PopClipRect();

  if (!enabled || count == 0) {
    return false;
  }
  if (row.pressed) {
    const float third = (box_max.x - box_min.x) / 3.0f;
    if (row.click.x >= box_min.x && row.click.x < box_min.x + third) {
      value = std::max(0, value - 1);
    } else if (row.click.x > box_max.x - third) {
      value = std::min(count - 1, value + 1);
    } else if (row.click.x >= box_min.x) {
      value = (value + 1) % count;
    }
  }
  if (row.focused) {
    if (g_ui.nav.left) value = std::max(0, value - 1);
    if (g_ui.nav.right) value = std::min(count - 1, value + 1);
    if (g_ui.nav.accept) value = (value + 1) % count;
  }
  if (value != *index) {
    *index = value;
    return true;
  }
  return false;
}

bool RowList::Toggle(const char* label, bool* value, const char* help, bool enabled) {
  const Row row = BeginRow(label, enabled);
  if (row.focused) {
    focused_help_ = help ? help : "";
  }
  DrawLabel(row, label, enabled);
  bool v = *value;
  if (enabled) {
    if (row.pressed) v = !v;
    if (row.focused && (g_ui.nav.accept || (g_ui.nav.left && v) || (g_ui.nav.right && !v))) v = !v;
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float w = S(62.0f), h = S(32.0f);
  const ImVec2 min(row.max.x - S(16.0f) - w, (row.min.y + row.max.y - h) * 0.5f);
  const ImVec2 max(min.x + w, min.y + h);
  list->AddRectFilled(min, max, v ? theme::kAccent : IM_COL32(58, 68, 88, 255), h * 0.5f);
  if (row.focused) {
    list->AddRect(min, max, IM_COL32(200, 220, 255, 160), h * 0.5f, 0, std::max(1.0f, S(1.5f)));
  }
  const float r = h * 0.5f - S(4.0f);
  const ImVec2 knob(v ? max.x - h * 0.5f : min.x + h * 0.5f, (min.y + max.y) * 0.5f);
  list->AddCircleFilled(knob, r, enabled ? IM_COL32(240, 244, 250, 255) : IM_COL32(150, 156, 168, 255));
  if (v != *value) {
    *value = v;
    return true;
  }
  return false;
}

bool RowList::Action(const char* label, const char* button, const char* help) {
  const Row row = BeginRow(label, true);
  if (row.focused) {
    focused_help_ = help ? help : "";
  }
  DrawLabel(row, label, true);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 box_min(row.max.x - S(kBoxWidth + 6.0f), (row.min.y + row.max.y - S(kBoxHeight)) * 0.5f);
  const ImVec2 box_max(box_min.x + S(kBoxWidth), box_min.y + S(kBoxHeight));
  list->AddRectFilled(box_min, box_max, row.focused ? theme::kBoxFocused : theme::kBox, S(7.0f));
  const ImVec2 ts = TextSize(fsize::kBody, button);
  DrawText(list, ImVec2((box_min.x + box_max.x - ts.x) * 0.5f, (box_min.y + box_max.y - ts.y) * 0.5f), fsize::kBody,
           theme::kText, button);
  const bool clicked_box = row.pressed && row.click.x >= box_min.x;
  return clicked_box || (row.focused && g_ui.nav.accept);
}

bool RowList::Text(const char* label, std::string* value, const char* help, float box_width) {
  const Row row = BeginRow(label, true);
  if (row.focused) {
    focused_help_ = help ? help : "";
  }
  DrawLabel(row, label, true);
  const ImVec2 box_min(row.max.x - S(box_width + 6.0f), (row.min.y + row.max.y - S(kBoxHeight)) * 0.5f);
  const ImVec2 saved = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(box_min);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, row.focused ? theme::kBoxFocused : theme::kBox);
  ImGui::PushStyleColor(ImGuiCol_Text, theme::kText);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, S(7.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                      ImVec2(S(12.0f), (S(kBoxHeight) - ImGui::GetFontSize()) * 0.5f));
  ImGui::SetNextItemWidth(S(box_width));
  if (row.focused && g_ui.nav.accept && !ImGui::IsAnyItemActive()) ImGui::SetKeyboardFocusHere();
  char buffer[512];
  std::snprintf(buffer, sizeof(buffer), "%s", value->c_str());
  ImGui::PushID(label);
  ImGui::InputText("##text", buffer, sizeof(buffer));
  if (ImGui::IsItemActivated()) *focus_ = index_ - 1;  // clicking the field also focuses its row
  const bool done = ImGui::IsItemDeactivatedAfterEdit();
  if (ImGui::IsItemActive() || done) *value = buffer;
  ImGui::PopID();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);
  ImGui::SetCursorScreenPos(saved);
  return done;
}

void RowList::Info(const char* label, const char* value, const char* help) {
  (void)help;
  const Row row = BeginRow(label, false);
  DrawLabel(row, label, false);
  const ImVec2 ts = TextSize(fsize::kBody, value);
  const float center = row.max.x - S(6.0f + kBoxWidth * 0.5f);
  DrawText(ImGui::GetWindowDrawList(), ImVec2(center - ts.x * 0.5f, (row.min.y + row.max.y - ts.y) * 0.5f),
           fsize::kBody, theme::kTextDim, value);
}

void RowList::Warning(const char* label, const char* value) {
  const Row row = BeginRow(label, false);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 ls = TextSize(fsize::kBody, label);
  DrawText(list, ImVec2(row.min.x + S(4.0f), (row.min.y + row.max.y - ls.y) * 0.5f), fsize::kBody, theme::kWarn, label);
  const ImVec2 ts = TextSize(fsize::kBody, value);
  DrawText(list, ImVec2(row.max.x - S(6.0f) - ts.x, (row.min.y + row.max.y - ts.y) * 0.5f), fsize::kBody, theme::kWarn,
           value);
}

void RowList::End() {
  ImGui::Dummy(ImVec2(1.0f, S(10.0f)));
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(3);

  // Move focus with up/down, skipping rows that cannot take focus. Takes effect next frame.
  const int count = static_cast<int>(focusable_.size());
  if (count == 0) {
    return;
  }
  auto next = [&](int from, int step) {
    for (int i = from + step; i >= 0 && i < count; i += step) {
      if (focusable_[i]) return i;
    }
    return from;
  };
  int f = std::clamp(*focus_, 0, count - 1);
  if (!focusable_[f]) {
    const int down = next(f, 1);
    f = down != f ? down : next(f, -1);
  }
  if (g_ui.nav.up) f = next(f, -1);
  if (g_ui.nav.down) f = next(f, 1);
  if (f != *focus_) {
    scroll_to_focus_ = true;
  }
  *focus_ = f;
}
