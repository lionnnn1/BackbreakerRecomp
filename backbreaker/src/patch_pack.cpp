// Builds the patch pack (see patch_pack.h). No game data is stored here: the scenes, texts and images it
// starts from are read from the player's own copy, which is never changed.
#include "patch_pack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <imstb_truetype.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace {

namespace fs = std::filesystem;
using Bytes = std::string;
using Files = std::map<std::string, Bytes>;  // archive name -> contents

// Raise when the output of this file changes, so that packs already on disk are rebuilt.
constexpr int kBuilderVersion = 7;

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

// ---------------------------------------------------------------------------------------------
// Little-endian data and archives. Index: [u32 entries][u32 name bytes] then per entry
// [u32 name length with NUL][name][u32 offset][u32 size]; the data file is aligned to 0x800.

uint32_t U32(std::string_view d, size_t at) {
  if (at > d.size() || d.size() - at < 4) Fail("unexpected end of data");
  const auto* p = reinterpret_cast<const unsigned char*>(d.data() + at);
  return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24;
}
uint32_t BE16(std::string_view d, size_t at) {
  if (at > d.size() || d.size() - at < 2) Fail("unexpected end of data");
  return static_cast<unsigned char>(d[at]) << 8 | static_cast<unsigned char>(d[at + 1]);
}
std::string_view Sub(std::string_view d, size_t at, size_t size) {
  if (at > d.size() || d.size() - at < size) Fail("unexpected end of data");
  return d.substr(at, size);
}
void Put32(Bytes& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
}

class Archive {
 public:
  explicit Archive(const fs::path& game_dir) {
    const fs::path dir = game_dir / "packedfilesx360";
    std::ifstream index(dir / "PackedOutputX360.pkh", std::ios::binary);
    const Bytes d((std::istreambuf_iterator<char>(index)), {});
    if (d.empty()) Fail("cannot read " + (dir / "PackedOutputX360.pkh").string());
    const uint32_t count = U32(d, 0);
    size_t at = 8;
    for (uint32_t i = 0; i < count && at + 4 <= d.size(); ++i) {
      const uint32_t length = U32(d, at);
      std::string name(Sub(d, at + 4, length));
      while (!name.empty() && name.back() == 0) name.pop_back();
      at += 4 + length;
      entries_[name] = {U32(d, at), U32(d, at + 4)};
      at += 8;
    }
    data_.open(dir / "PackedOutputX360.pkd", std::ios::binary);
    if (!data_) Fail("cannot read " + (dir / "PackedOutputX360.pkd").string());
  }
  bool Has(const std::string& name) const { return entries_.contains(name); }
  Bytes Read(const std::string& name) {
    const auto it = entries_.find(name);
    if (it == entries_.end()) Fail("not in the game's archive: " + name);
    Bytes out(it->second.second, '\0');
    data_.clear();
    data_.seekg(it->second.first);
    data_.read(out.data(), static_cast<std::streamsize>(out.size()));
    if (data_.gcount() != static_cast<std::streamsize>(out.size())) Fail("cannot read " + name);
    return out;
  }

 private:
  std::map<std::string, std::pair<uint32_t, uint32_t>> entries_;
  std::ifstream data_;
};

void WriteFile(const fs::path& path, const Bytes& data) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  f.write(data.data(), static_cast<std::streamsize>(data.size()));
  f.close();
  if (!f) Fail("cannot write " + path.string());
}

void WritePack(const fs::path& dir, const Files& files) {
  Bytes index, data;
  size_t name_bytes = 0;
  for (const auto& [name, contents] : files) name_bytes += name.size() + 1;
  Put32(index, static_cast<uint32_t>(files.size()));
  Put32(index, static_cast<uint32_t>(name_bytes));
  for (const auto& [name, contents] : files) {
    Put32(index, static_cast<uint32_t>(name.size() + 1));
    index += name;
    index.push_back('\0');
    Put32(index, static_cast<uint32_t>(data.size()));
    Put32(index, static_cast<uint32_t>(contents.size()));
    data += contents;
    data.resize((data.size() + 0x7FF) & ~size_t{0x7FF});
  }
  WriteFile(dir / "PatchPackedOutputX360.pkd.tmp", data);
  WriteFile(dir / "PatchPackedOutputX360.pkh.tmp", index);
  for (const char* name : {"PatchPackedOutputX360.pkd", "PatchPackedOutputX360.pkh"})
    fs::rename(dir / (std::string(name) + ".tmp"), dir / name);
}

// ---------------------------------------------------------------------------------------------
// Images: RGBA, not premultiplied, top row first.

struct Color {
  uint8_t r = 0, g = 0, b = 0, a = 255;
};

struct Image {
  int w = 0, h = 0;
  std::vector<uint8_t> px;
  Image() = default;
  Image(int width, int height) : w(width), h(height), px(static_cast<size_t>(width) * height * 4) {}
  uint8_t* At(int x, int y) { return &px[(static_cast<size_t>(y) * w + x) * 4]; }
  const uint8_t* At(int x, int y) const { return &px[(static_cast<size_t>(y) * w + x) * 4]; }
};

// The game's images are 32-bit TGA, plain or RLE, with the bottom row first.
Image ReadTga(const Bytes& d) {
  if (d.size() < 18) Fail("not a TGA image");
  const auto u8 = [&](size_t i) { return static_cast<uint8_t>(d[i]); };
  const int type = u8(2), bits = u8(16);
  if ((type != 2 && type != 10) || bits != 32 || u8(1) != 0) Fail("unexpected TGA format");
  Image img(u8(12) | u8(13) << 8, u8(14) | u8(15) << 8);
  const bool top_first = (u8(17) & 0x20) != 0;
  const size_t total = static_cast<size_t>(img.w) * img.h;
  size_t at = 18 + u8(0), n = 0;
  const auto pixel = [&](size_t from) {
    if (from + 4 > d.size()) Fail("short TGA image");
    const int y = static_cast<int>(n / img.w);
    uint8_t* p = img.At(static_cast<int>(n % img.w), top_first ? y : img.h - 1 - y);
    p[0] = u8(from + 2), p[1] = u8(from + 1), p[2] = u8(from), p[3] = u8(from + 3);
    ++n;
  };
  while (n < total) {
    if (type == 2) {
      pixel(at);
      at += 4;
      continue;
    }
    if (at >= d.size()) Fail("short TGA image");
    const int head = u8(at++);
    for (int i = 0; i <= (head & 0x7F) && n < total; ++i) {
      pixel(at);
      if (!(head & 0x80)) at += 4;
    }
    if (head & 0x80) at += 4;
  }
  return img;
}

// 32-bit RLE, bottom row first: the variant the game's own images use. Runs stay within a row.
Bytes WriteTga(const Image& img) {
  Bytes out(18, '\0');
  out[2] = 10;
  out[12] = static_cast<char>(img.w), out[13] = static_cast<char>(img.w >> 8);
  out[14] = static_cast<char>(img.h), out[15] = static_cast<char>(img.h >> 8);
  out[16] = 32, out[17] = 8;
  const auto put = [&](const uint8_t* p) {
    for (int i : {2, 1, 0, 3}) out.push_back(static_cast<char>(p[i]));
  };
  for (int y = img.h - 1; y >= 0; --y) {
    const auto same = [&](int a, int b) { return std::memcmp(img.At(a, y), img.At(b, y), 4) == 0; };
    for (int x = 0; x < img.w;) {
      int n = 1;
      if (x + 1 < img.w && same(x, x + 1)) {
        while (n < 128 && x + n < img.w && same(x, x + n)) ++n;
        out.push_back(static_cast<char>(0x80 | (n - 1)));
        put(img.At(x, y));
      } else {
        while (n < 128 && x + n < img.w && !(x + n + 1 < img.w && same(x + n, x + n + 1))) ++n;
        out.push_back(static_cast<char>(n - 1));
        for (int i = 0; i < n; ++i) put(img.At(x + i, y));
      }
      x += n;
    }
  }
  out.append(8, '\0');
  out += "TRUEVISION-XFILE.";
  out.push_back('\0');
  return out;
}

// ---------------------------------------------------------------------------------------------
// Drawing. Sizes are in the pixels of the game's own images; the finished image has g_sharp times as many,
// shown by the game in the same place. Everything is drawn kSS times larger with hard edges and scaled down.

int g_sharp = 1;  // set by BuildPatchPack
constexpr int kSS = 16;
constexpr double kPi = std::numbers::pi;

struct Box {
  double x0, y0, x1, y1;
  Box Inset(double by) const { return {x0 + by, y0 + by, x1 - by, y1 - by}; }
};

// Scales with a Lanczos filter on premultiplied colours.
Image Resize(const Image& in, int w, int h) {
  const auto weights = [](int in_size, int out_size) {
    std::vector<std::pair<int, std::vector<float>>> out;
    const double step = static_cast<double>(in_size) / out_size;
    const double scale = std::max(step, 1.0), support = 3.0 * scale;
    const auto sinc = [](double x) { return x == 0.0 ? 1.0 : std::sin(x * kPi) / (x * kPi); };
    for (int i = 0; i < out_size; ++i) {
      const double center = (i + 0.5) * step;
      const int lo = std::max(0, static_cast<int>(center - support + 0.5));
      const int hi = std::min(in_size, static_cast<int>(center + support + 0.5));
      std::vector<float> k;
      double sum = 0;
      for (int x = lo; x < hi; ++x) {
        const double t = (x - center + 0.5) / scale;
        const double v = std::fabs(t) < 3.0 ? sinc(t) * sinc(t / 3.0) : 0.0;
        k.push_back(static_cast<float>(v));
        sum += v;
      }
      for (float& v : k) v = static_cast<float>(v / sum);
      out.emplace_back(lo, std::move(k));
    }
    return out;
  };
  const auto kx = weights(in.w, w), ky = weights(in.h, h);
  std::vector<float> mid(static_cast<size_t>(w) * in.h * 4);
  for (int y = 0; y < in.h; ++y)
    for (int x = 0; x < w; ++x) {
      float* o = &mid[(static_cast<size_t>(y) * w + x) * 4];
      for (size_t i = 0; i < kx[x].second.size(); ++i) {
        const uint8_t* p = in.At(kx[x].first + static_cast<int>(i), y);
        const float k = kx[x].second[i], a = k * p[3] / 255.0f;
        o[0] += p[0] * a, o[1] += p[1] * a, o[2] += p[2] * a, o[3] += p[3] * k;
      }
    }
  Image out(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float o[4] = {};
      for (size_t i = 0; i < ky[y].second.size(); ++i) {
        const float* p = &mid[(static_cast<size_t>(ky[y].first + i) * w + x) * 4];
        for (int c = 0; c < 4; ++c) o[c] += p[c] * ky[y].second[i];
      }
      uint8_t* d = out.At(x, y);
      const float a = std::clamp(o[3], 0.0f, 255.0f);
      d[3] = static_cast<uint8_t>(a + 0.5f);
      if (!d[3]) continue;
      for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>(std::clamp(o[c] * 255.0f / a, 0.0f, 255.0f) + 0.5f);
    }
  return out;
}

std::vector<int> Codepoints(std::string_view s) {
  std::vector<int> out;
  for (size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    int cp = n == 1 ? c : c & (0xFF >> (n + 1));
    for (int k = 1; k < n && i + k < s.size(); ++k) cp = cp << 6 | (s[i + k] & 0x3F);
    out.push_back(cp);
    i += n;
  }
  return out;
}

class Canvas {
 public:
  Canvas(int w, int h) : W(w * kSS), H(h * kSS), img_(w * kSS, h * kSS), w_(w), h_(h) {}
  const int W, H;

  // Draws only inside a part of the canvas.
  template <typename F>
  void Clip(const Box& part, F&& draw) {
    const Box before = clip_;
    clip_ = part;
    draw();
    clip_ = before;
  }

  Image Finish() const { return Resize(img_, w_ * g_sharp, h_ * g_sharp); }

  // The area a box covers, from its left / top pixel to its right / bottom one.
  static Box Pixels(Box b) {
    return {std::trunc(b.x0), std::trunc(b.y0), std::trunc(b.x1) + 1, std::trunc(b.y1) + 1};
  }
  static bool InEllipse(const Box& b, double x, double y) {
    const double rx = (b.x1 - b.x0) / 2, ry = (b.y1 - b.y0) / 2;
    if (rx <= 0 || ry <= 0) return false;
    const double dx = (x - b.x0 - rx) / rx, dy = (y - b.y0 - ry) / ry;
    return dx * dx + dy * dy <= 1.0;
  }
  static bool InBox(const Box& b, double x, double y) { return x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1; }
  static bool InRounded(const Box& b, double r, double x, double y) {
    if (!InBox(b, x, y)) return false;
    r = std::clamp(r, 0.0, std::min(b.x1 - b.x0, b.y1 - b.y0) / 2);
    const double dx = std::max({b.x0 + r - x, x - (b.x1 - r), 0.0}), dy = std::max({b.y0 + r - y, y - (b.y1 - r), 0.0});
    return dx * dx + dy * dy <= r * r;
  }

  void Ellipse(const Box& box, Color c, double outline = 0) {
    const Box b = Pixels(box), in = b.Inset(outline);
    Fill(b, c, [&](double x, double y) { return InEllipse(b, x, y) && !(outline > 0 && InEllipse(in, x, y)); });
  }
  // The top part of an ellipse, cut off by a level line from angle 200 to 340 degrees.
  void TopChord(const Box& box, Color c) {
    const Box b = Pixels(box);
    const double ry = (b.y1 - b.y0) / 2, level = b.y0 + ry - ry * std::sin(20.0 * kPi / 180.0);
    Fill(b, c, [&](double x, double y) { return y <= level && InEllipse(b, x, y); });
  }
  void Rect(const Box& box, Color c, double outline = 0) {
    const Box b = Pixels(box), in = b.Inset(outline);
    Fill(b, c, [&](double x, double y) { return !(outline > 0 && InBox(in, x, y)); });
  }
  void Rounded(const Box& box, double radius, Color c, double outline = 0) {
    const Box b = Pixels(box), in = b.Inset(outline);
    Fill(b, c, [&](double x, double y) {
      return InRounded(b, radius, x, y) && !(outline > 0 && InRounded(in, radius - outline, x, y));
    });
  }
  void Line(double x0, double y0, double x1, double y1, Color c, double width) {
    const double dx = x1 - x0, dy = y1 - y0, length = std::hypot(dx, dy), r = width / 2;
    Fill({std::min(x0, x1) - r, std::min(y0, y1) - r, std::max(x0, x1) + r, std::max(y0, y1) + r}, c,
         [&](double x, double y) {
           const double along = ((x - x0) * dx + (y - y0) * dy) / length;
           return along >= 0 && along <= length && std::fabs((x - x0) * dy - (y - y0) * dx) / length <= r;
         });
  }
  // The outline of a triangle (clockwise on screen), drawn inside its edges.
  void Triangle(const std::array<std::pair<double, double>, 3>& p, Color c, double width) {
    Fill({0, 0, double(W), double(H)}, c, [&](double x, double y) {
      double nearest = 1e9;
      for (int i = 0; i < 3; ++i) {
        const auto [ax, ay] = p[i];
        const auto [bx, by] = p[(i + 1) % 3];
        nearest = std::min(nearest, ((bx - ax) * (y - ay) - (by - ay) * (x - ax)) / std::hypot(bx - ax, by - ay));
      }
      return nearest >= 0 && nearest <= width;
    });
  }

  // Text whose visible part is centred in the box; made smaller until it fits.
  void TextCentered(const Box& box, std::string_view text, Color c, double px, double min_px = 6) {
    double size = px;
    while (TextBox(text, size).x1 - TextBox(text, size).x0 > (box.x1 - box.x0) * 0.86 && size > min_px * kSS)
      size -= kSS / 4.0;
    TextAt((box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2, text, c, size);
  }
  void TextAt(double cx, double cy, std::string_view text, Color c, double size) {
    const Box b = TextBox(text, size);
    const double ox = cx - (b.x0 + b.x1) / 2, oy = cy - (b.y0 + b.y1) / 2;
    Walk(text, size, [&](int glyph, double x, float scale) {
      const double gx = ox + x, fx = std::floor(gx), fy = std::floor(oy);
      int w = 0, h = 0, left = 0, top = 0;
      unsigned char* mask =
          stbtt_GetGlyphBitmapSubpixel(&Font(), scale, scale, static_cast<float>(gx - fx),
                                       static_cast<float>(oy - fy), glyph, &w, &h, &left, &top);
      for (int y = 0; y < h; ++y)
        for (int i = 0; i < w; ++i) Blend(static_cast<int>(fx) + left + i, static_cast<int>(fy) + top + y, c, mask[y * w + i]);
      if (mask) stbtt_FreeBitmap(mask, nullptr);
    });
  }

 private:
  static const stbtt_fontinfo& Font() {
    static const stbtt_fontinfo font = [] {
      stbtt_fontinfo f;
      const auto* data = reinterpret_cast<const unsigned char*>(EmbeddedPromptFont().data());
      if (!stbtt_InitFont(&f, data, stbtt_GetFontOffsetForIndex(data, 0))) Fail("the built-in font is broken");
      return f;
    }();
    return font;
  }
  template <typename F>
  static void Walk(std::string_view text, double size, F&& glyph_at) {
    const float scale = stbtt_ScaleForMappingEmToPixels(&Font(), static_cast<float>(std::max(4, static_cast<int>(size))));
    double x = 0;
    int last = 0;
    for (int cp : Codepoints(text)) {
      const int glyph = stbtt_FindGlyphIndex(&Font(), cp);
      if (last) x += scale * stbtt_GetGlyphKernAdvance(&Font(), last, glyph);
      glyph_at(glyph, x, scale);
      int advance = 0, bearing = 0;
      stbtt_GetGlyphHMetrics(&Font(), glyph, &advance, &bearing);
      x += scale * advance;
      last = glyph;
    }
  }
  static Box TextBox(std::string_view text, double size) {
    Box b{1e9, 1e9, -1e9, -1e9};
    Walk(text, size, [&](int glyph, double x, float scale) {
      int x0, y0, x1, y1;
      if (!stbtt_GetGlyphBox(&Font(), glyph, &x0, &y0, &x1, &y1)) return;
      b = {std::min(b.x0, x + x0 * scale), std::min<double>(b.y0, -y1 * scale), std::max(b.x1, x + x1 * scale),
           std::max<double>(b.y1, -y0 * scale)};
    });
    return b.x0 > b.x1 ? Box{0, 0, 0, 0} : b;
  }
  template <typename F>
  void Fill(const Box& area, Color c, F&& inside) {
    const int x0 = static_cast<int>(std::floor(std::max(clip_.x0, area.x0))), x1 = static_cast<int>(std::ceil(std::min(clip_.x1, area.x1)));
    const int y0 = static_cast<int>(std::floor(std::max(clip_.y0, area.y0))), y1 = static_cast<int>(std::ceil(std::min(clip_.y1, area.y1)));
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x)
        if (inside(x + 0.5, y + 0.5)) {
          uint8_t* p = img_.At(x, y);
          p[0] = c.r, p[1] = c.g, p[2] = c.b, p[3] = c.a;
        }
  }
  void Blend(int x, int y, Color c, int mask) {
    if (!mask || x < 0 || y < 0 || x >= W || y >= H) return;
    uint8_t* p = img_.At(x, y);
    const float s = mask / 255.0f, d = p[3] / 255.0f * (1 - s), a = s + d;
    const uint8_t from[3] = {c.r, c.g, c.b};
    for (int i = 0; i < 3; ++i) p[i] = static_cast<uint8_t>((from[i] * s + p[i] * d) / a + 0.5f);
    p[3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
  }

  Image img_;
  int w_, h_;
  Box clip_{0, 0, double(W), double(H)};
};

// ---------------------------------------------------------------------------------------------
// Button prompt styles

constexpr Color kDark{38, 41, 48}, kRim{14, 16, 20}, kLightText{236, 238, 242}, kKeyFace{226, 229, 235}, kKeyEdge{18, 20, 24};

// Keyboard: the hid.keybind_* setting of each pad input, and what it is when the config has none.
struct PadKey {
  const char* input;
  const char* setting;
  const char* fallback;
};
constexpr PadKey kPadKeys[] = {
    {"A", "a", "Semicolon,Space"}, {"B", "b", "Quote,Backspace"}, {"X", "x", "L"}, {"Y", "y", "P"},
    {"LB", "left_shoulder", "1"}, {"RB", "right_shoulder", "3"}, {"LT", "left_trigger", "Q,I"},
    {"RT", "right_trigger", "E,O"}, {"START", "start", "X,Return"}, {"BACK", "back", "Z,Tab"},
    {"LS_PRESS", "lstick_press", "F"}, {"RS_PRESS", "rstick_press", "K"}, {"LS:Up", "lstick_up", "W"},
    {"LS:Down", "lstick_down", "S"}, {"LS:Left", "lstick_left", "A"}, {"LS:Right", "lstick_right", "D"},
    {"RS:Up", "rstick_up", "Up"}, {"RS:Down", "rstick_down", "Down"}, {"RS:Left", "rstick_left", "Left"},
    {"RS:Right", "rstick_right", "Right"}};

const std::map<std::string, std::string> kKeyShort = {
    {"Semicolon", ";"}, {"Quote", "'"}, {"Comma", ","}, {"Period", "."}, {"Slash", "/"}, {"Backslash", "\\"},
    {"Minus", "-"}, {"Plus", "="}, {"Backtick", "`"}, {"LBracket", "["}, {"RBracket", "]"}, {"Space", "SPACE"},
    {"Return", "ENTER"}, {"NumpadEnter", "ENTER"}, {"Backspace", "BKSP"}, {"Escape", "ESC"}, {"Delete", "DEL"},
    {"Insert", "INS"}, {"PageUp", "PGUP"}, {"PageDown", "PGDN"}, {"Up", "↑"}, {"Down", "↓"}, {"Left", "←"},
    {"Right", "→"}, {"Control", "CTRL"}, {"CapsLock", "CAPS"}, {"Mouse4", "M4"}, {"Mouse5", "M5"},
    {"WheelUp", "WHL↑"}, {"WheelDown", "WHL↓"}};

// The first key of a binding ("Shift+Q,I"), short enough for a keycap.
std::string KeyLabel(const std::string& binding) {
  std::string first = binding.substr(0, binding.find(','));
  const auto from = first.find_first_not_of(" \t");
  if (from == std::string::npos) return "?";
  first = first.substr(from, first.find_last_not_of(" \t") - from + 1);
  std::string label;
  for (size_t plus; (plus = first.find('+')) != std::string::npos; first = first.substr(plus + 1)) {
    const std::string mod = first.substr(0, plus);
    if (mod == "Shift") label += "⇧";
    else if (mod == "Ctrl" || mod == "Control") label += "^";
    else if (mod == "Alt") label += "⌥";
  }
  if (first.rfind("Numpad", 0) == 0 && first.size() == 7) first = "NUM" + first.substr(6);
  if (const auto it = kKeyShort.find(first); it != kKeyShort.end()) return label + it->second;
  for (char& c : first)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return label + first;
}

class Style {
 public:
  Style(std::string name, std::map<std::string, std::string> binds, bool mouse_right_stick)
      : name_(std::move(name)), binds_(std::move(binds)), mouse_right_stick_(mouse_right_stick) {}

  bool Keyboard() const { return name_ == "keyboard"; }
  std::string Binding(const std::string& input) const {
    for (const PadKey& k : kPadKeys) {
      if (input != k.input) continue;
      const auto it = binds_.find(k.setting);
      return it != binds_.end() ? it->second : k.fallback;
    }
    return {};
  }
  static std::vector<std::string> Keys(const std::string& binding) {
    std::vector<std::string> out;
    for (size_t start = 0; start <= binding.size();) {
      const size_t end = std::min(binding.find(',', start), binding.size());
      if (end > start) out.push_back(binding.substr(start, end - start));
      start = end + 1;
    }
    return out;
  }
  // The key for a bumper or trigger. The left and right one do the same, so one can stand for the other;
  // a key on both bumpers is the super showboat's, not this one's.
  std::string PairKey(const std::string& which) const {
    const std::string other = (which[0] == 'L' ? "R" : "L") + which.substr(1);
    const auto mine = Keys(Binding(which)), theirs = Keys(Binding(other));
    const auto in = [](const std::vector<std::string>& keys, const std::string& key) {
      return std::find(keys.begin(), keys.end(), key) != keys.end();
    };
    for (const std::string& key : mine)
      if (!in(theirs, key)) return key;
    for (const std::string& key : theirs)
      if (!in(mine, key)) return key;
    return Binding(which);
  }

  // The key that stands for a stick direction. Right stick keys can tilt it in two directions (jukes and
  // spins): up / down show a key of their own if there is one, left / right the juke's.
  // "SpinLeft" / "SpinRight" = the key on down and that side, "" when there is none.
  std::string StickKey(const std::string& stick, const std::string& dir) const {
    const auto list = [&](const std::string& d) { return Keys(Binding(stick + ":" + d)); };
    const auto on = [&](const std::string& key, const char* d) {
      const auto keys = list(d);
      return std::find(keys.begin(), keys.end(), key) != keys.end();
    };
    if (dir.starts_with("Spin")) {
      for (const std::string& key : list(dir.substr(4)))
        if (on(key, "Down")) return key;
      return {};
    }
    if (stick == "RS") {
      const bool vertical = dir == "Up" || dir == "Down";
      for (const std::string& key : list(dir))
        if (vertical ? !on(key, "Left") && !on(key, "Right") : on(key, "Up")) return key;
    }
    return Binding(stick + ":" + dir);
  }

  // A face button (A/B/X/Y = the Xbox positions).
  Image Face(char button, int w, int h) const {
    if (Keyboard()) return KeyCap(KeyLabel(Binding(std::string(1, button))), w, h);
    Canvas c(w, h);
    const double s = std::min(w, h) * kSS;
    const Box box{(c.W - s) / 2, (c.H - s) / 2, (c.W + s) / 2, (c.H + s) / 2};
    Disc(c, box);
    if (name_ == "xbox") {
      const Color color = button == 'A'   ? Color{108, 196, 52}
                          : button == 'B' ? Color{232, 64, 64}
                          : button == 'X' ? Color{64, 132, 232}
                                          : Color{246, 196, 40};
      c.TextCentered(box, std::string(1, button), color, s * 0.6);
    } else if (name_ == "switch") {  // the same position, Nintendo's letters
      const char* label = button == 'A' ? "B" : button == 'B' ? "A" : button == 'X' ? "Y" : "X";
      c.TextCentered(box, label, kLightText, s * 0.58);
    } else {
      const double cx = c.W / 2.0, cy = c.H / 2.0, r = s * 0.24;
      const int line = std::max(kSS, static_cast<int>(s * 0.085));
      if (button == 'A') {
        c.Line(cx - r, cy - r, cx + r, cy + r, {126, 170, 232}, line);
        c.Line(cx - r, cy + r, cx + r, cy - r, {126, 170, 232}, line);
      } else if (button == 'B') {
        c.Ellipse({cx - r, cy - r, cx + r, cy + r}, {255, 102, 110}, line);
      } else if (button == 'X') {
        c.Rect({cx - r * 0.9, cy - r * 0.9, cx + r * 0.9, cy + r * 0.9}, {232, 142, 204}, line);
      } else {
        c.Triangle({{{cx, cy - r * 1.05}, {cx + r * 1.05, cy + r * 0.75}, {cx - r * 1.05, cy + r * 0.75}}},
                   {64, 200, 168}, line);
      }
    }
    return c.Finish();
  }

  // Shoulder (LB/RB) or trigger (LT/RT).
  Image Shoulder(const std::string& which, int w, int h) const {
    if (Keyboard()) return KeyCap(KeyLabel(PairKey(which)), w, h);
    std::string label = which;
    if (name_ == "playstation") label = std::string(1, which[0]) + (which[1] == 'B' ? "1" : "2");
    if (name_ == "switch") label = (which[1] == 'T' ? "Z" : "") + std::string(1, which[0]);
    Canvas c(w, h);
    if (which[1] == 'B') {
      const Box box{kSS, c.H * 0.12, double(c.W - kSS), c.H * 0.88};
      Pill(c, box);
      c.TextCentered(box, label, kLightText, (box.y1 - box.y0) * 0.62);
    } else {
      const double bw = c.W * 0.62, x0 = (c.W - bw) / 2;
      const Box box{x0, c.H * 0.06, x0 + bw, c.H * 0.94};
      c.Rounded(box, bw * 0.38, kRim);
      c.Rounded(box.Inset(kSS * 1.5), bw * 0.34, kDark);
      c.TextCentered(box, label, kLightText, bw * 0.42);
    }
    return c.Finish();
  }

  // Start / Back.
  Image Menu(bool start, int w, int h) const {
    if (Keyboard()) return KeyCap(KeyLabel(Binding(start ? "START" : "BACK")), w, h);
    Canvas c(w, h);
    if (name_ == "switch") {
      const double s = std::min(c.W, c.H) * 0.9;
      const Box box{(c.W - s) / 2, (c.H - s) / 2, (c.W + s) / 2, (c.H + s) / 2};
      Disc(c, box);
      c.TextCentered(box, start ? "+" : "−", kLightText, s * 0.75);
      return c.Finish();
    }
    const Box box{kSS, c.H * 0.16, double(c.W - kSS), c.H * 0.84};
    Pill(c, box);
    const double cx = c.W / 2.0, cy = c.H / 2.0;
    const int line = std::max(kSS, static_cast<int>(c.H * 0.07));
    if (name_ == "playstation") {
      c.TextCentered(box, start ? "OPTIONS" : "CREATE", kLightText, c.H * 0.3, 5);
    } else if (start) {  // three lines
      for (int k = -1; k <= 1; ++k)
        c.Line(cx - c.W * 0.16, cy + k * c.H * 0.13, cx + c.W * 0.16, cy + k * c.H * 0.13, kLightText, line);
    } else {  // two overlapping windows
      const double r = c.H * 0.17;
      const Box front{cx - r * 0.5, cy - r * 0.5, cx + r * 1.3, cy + r * 0.9};
      c.Rect({cx - r * 1.3, cy - r * 0.9, cx + r * 0.5, cy + r * 0.5}, kLightText, line);
      c.Rect(front, kDark);
      c.Rect(front, kLightText, line);
    }
    return c.Finish();
  }

  Image KeyCap(const std::string& name, int w, int h) const {
    if (name == "LMB" || name == "RMB" || name == "MMB") return MouseButton(name[0], w, h);
    // Long names do not fit a small square key: their symbol instead.
    static const std::map<std::string, std::string> kSymbols = {
        {"SPACE", "␣"}, {"SHIFT", "⇧"}, {"ENTER", "↵"}, {"BKSP", "⌫"}, {"TAB", "⇥"}};
    const auto symbol = kSymbols.find(name);
    const std::string label = w < 40 && symbol != kSymbols.end() ? symbol->second : name;
    Canvas c(w, h);
    const Box box{kSS, kSS, double(c.W - kSS), double(c.H - kSS)};
    const double radius = std::min(c.W, c.H) * 0.18;
    c.Rounded(box, radius, kKeyEdge);
    c.Rounded({box.x0 + kSS, box.y0 + kSS, box.x1 - kSS, box.y1 - kSS * 2.5}, radius * 0.85, kKeyFace);
    if (label == "␣") {  // the font's one is small
      const double x0 = c.W * 0.24, x1 = c.W * 0.76, y0 = c.H * 0.42, y1 = c.H * 0.6, line = c.H * 0.1, half = line / 2;
      c.Line(x0 - half, y1, x1 + half, y1, {24, 26, 32}, line);
      c.Line(x0, y0, x0, y1, {24, 26, 32}, line);
      c.Line(x1, y0, x1, y1, {24, 26, 32}, line);
      return c.Finish();
    }
    c.TextCentered({box.x0, box.y0, box.x1, box.y1 - kSS * 1.5}, label, {24, 26, 32}, std::min(c.H * 0.55, c.W * 0.6));
    return c.Finish();
  }

  // Keyboard: the keys (or the mouse) for a stick and its directions, e.g. "LS:LeftRightDown".
  Image StickKeys(const std::string& token, int w, int h) const {
    const std::string stick = token.substr(0, 2), dirs = token.substr(3);
    const auto has = [&](const char* d) { return dirs.find(d) != std::string::npos; };
    const bool spin = dirs == "Spin";
    if (stick == "RS" && mouse_right_stick_ && !spin) return Mouse(dirs, w, h);
    struct Cell {
      double col;
      int row;
      std::string dir;
    };
    std::vector<Cell> cells;
    int cols = 1, rows = 1;
    if (spin) {
      cells = {{0, 0, "SpinLeft"}, {1, 0, "SpinRight"}};
      cols = 2;
    } else if (has("Left") || has("Right")) {
      rows = has("Up") ? 2 : 1;
      for (const char* d : {"Left", "Down", "Right"})
        if (has(d)) cells.push_back({double(cells.size()), rows - 1, d});
      cols = static_cast<int>(cells.size());
      if (has("Up")) cells.push_back({(cols - 1) / 2.0, 0, "Up"});
    } else if (has("Up") && has("Down")) {
      cells = {{0, 0, "Up"}, {0, 1, "Down"}};
      rows = 2;
    } else {
      cells = {{0, 0, has("Up") ? "Up" : "Down"}};
    }
    Image img(w * g_sharp, h * g_sharp);
    const double cell = std::min(double(w) / cols, double(h) / rows) * 0.98;
    const double ox = (w - cell * cols) / 2, oy = (h - cell * rows) / 2;
    const int size = std::max(6, static_cast<int>(cell));
    for (const Cell& at : cells) {
      const Image cap = KeyCap(KeyLabel(StickKey(stick, at.dir)), size, size);
      const int px = static_cast<int>((ox + at.col * cell) * g_sharp), py = static_cast<int>((oy + at.row * cell) * g_sharp);
      for (int y = 0; y < cap.h; ++y)
        for (int x = 0; x < cap.w; ++x)
          if (px + x >= 0 && px + x < img.w && py + y >= 0 && py + y < img.h && cap.At(x, y)[3])
            std::memcpy(img.At(px + x, py + y), cap.At(x, y), 4);
    }
    return img;
  }

 private:
  static void Disc(Canvas& c, const Box& box) {
    const double inset = std::max(kSS, static_cast<int>((box.x1 - box.x0) * 0.06));
    c.Ellipse(box, {10, 12, 16});
    c.Ellipse(box.Inset(inset), kDark);
    c.TopChord(box.Inset(inset), {uint8_t(kDark.r + 28), uint8_t(kDark.g + 28), uint8_t(kDark.b + 28)});  // soft highlight
    c.Ellipse({box.x0 + inset * 2, box.y0 + inset * 2, box.x1 - inset * 2, box.y1 - inset}, kDark);
  }
  static void Pill(Canvas& c, const Box& box) {
    const double radius = (box.y1 - box.y0) / 2;
    c.Rounded(box, radius, kRim);
    c.Rounded(box.Inset(kSS * 1.5), radius - kSS, kDark);
  }
  // A mouse with its left / right button or wheel marked.
  static Image MouseButton(char button, int w, int h) {
    Canvas c(w, h);
    const double mh = c.H * 0.96, mw = std::min(mh * 0.74, c.W * 0.96), line = std::max<double>(kSS, mh * 0.05);
    const Box box{(c.W - mw) / 2, (c.H - mh) / 2, (c.W + mw) / 2, (c.H + mh) / 2};
    const double r = mw * 0.46, split = box.y0 + mh * 0.44, mid = c.W / 2.0;
    constexpr Color kMark{232, 72, 56};
    c.Rounded(box, r, kKeyEdge);
    c.Rounded(box.Inset(line), r - line, kKeyFace);
    if (button != 'M') {
      const Box half = button == 'L' ? Box{box.x0, box.y0, mid, split} : Box{mid, box.y0, box.x1, split};
      c.Clip(half, [&] { c.Rounded(box.Inset(line), r - line, kMark); });
    }
    c.Line(mid, box.y0, mid, split, kKeyEdge, static_cast<int>(line));
    c.Line(box.x0, split, box.x1, split, kKeyEdge, static_cast<int>(line));
    const double ww = mw * 0.11, top = box.y0 + mh * 0.13, bottom = box.y0 + mh * 0.33;
    c.Rounded({mid - ww - line * 0.7, top - line * 0.7, mid + ww + line * 0.7, bottom + line * 0.7}, ww + line, kKeyEdge);
    c.Rounded({mid - ww, top, mid + ww, bottom}, ww, button == 'M' ? kMark : kKeyFace);
    return c.Finish();
  }
  static Image Mouse(const std::string& dirs, int w, int h) {
    Canvas c(w, h);
    const double mw = c.W * 0.42, mh = c.H * 0.7, line = kSS * 2;
    const Box box{(c.W - mw) / 2, (c.H - mh) / 2, (c.W + mw) / 2, (c.H + mh) / 2};
    c.Rounded(box, mw * 0.48, kKeyFace);
    c.Rounded(box, mw * 0.48, kKeyEdge, line);
    c.Line(c.W / 2.0, box.y0, c.W / 2.0, box.y0 + mh * 0.38, kKeyEdge, line);
    c.Line(box.x0, box.y0 + mh * 0.38, box.x1, box.y0 + mh * 0.38, kKeyEdge, line);
    const double size = c.H * 0.2;
    if (dirs.find("Up") != std::string::npos) c.TextAt(c.W / 2.0, c.H * 0.08, "↑", kLightText, size);
    if (dirs.find("Down") != std::string::npos) c.TextAt(c.W / 2.0, c.H * 0.92, "↓", kLightText, size);
    if (dirs.find("Left") != std::string::npos) c.TextAt(c.W * 0.1, c.H / 2.0, "←", kLightText, size);
    if (dirs.find("Right") != std::string::npos) c.TextAt(c.W * 0.9, c.H / 2.0, "→", kLightText, size);
    return c.Finish();
  }

  std::string name_;
  std::map<std::string, std::string> binds_;
  bool mouse_right_stick_;
};

// ---------------------------------------------------------------------------------------------
// The prompt images of a set

const std::string kButtons = "media\\ui\\skins\\BBSkin\\Buttons\\";
const std::string kControls = "media\\ui\\Final_XUI\\Images\\GameControls\\";

// Images made of several parts: cut at see-through columns, then the numbered parts (-1 = the last one)
// are replaced.
const std::vector<std::pair<std::string, std::vector<std::pair<int, std::string>>>> kComposites = {
    {"A_LongTackle.tga", {{0, "A"}}},
    {"A_ShortTackle.tga", {{0, "A"}}},
    {"RTplusA_xbox.tga", {{0, "RT"}, {-1, "A"}}},
    {"RTplusY_xbox.tga", {{0, "RT"}, {-1, "Y"}}},
    {"ThumbstickLS_LeftRightDown_or_A.tga", {{0, "LS:LeftRightDown"}, {-1, "A"}}},
    {"ThumbstickRS_LeftRight_or_XB.tga", {{0, "RS:LeftRight"}, {-2, "X"}, {-1, "B"}}},
    {"Thumbstick_Up_or_X.tga", {{0, "RS:Up"}, {-1, "X"}}},
    {"Thumbstick_Up_LongTackle.tga", {{0, "RS:Up"}}},
    {"Thumbstick_Up_ShortTackle.tga", {{0, "RS:Up"}}},
};

// Stick images the keyboard set replaces with keys.
const std::vector<std::pair<std::string, std::string>> kStickImages = {
    {"Thumbstick_LS_Up.tga", "LS:Up"}, {"ThumbstickLS_LeftRight.tga", "LS:LeftRight"},
    {"ThumbstickLS_LeftRightUpDown.tga", "LS:LeftRightUpDown"}, {"ThumbstickLS_UpDown.tga", "LS:UpDown"},
    {"ThumbstickLS_LeftRightDown.tga", "LS:LeftRightDown"}, {"ThumbstickRS_LeftRight.tga", "RS:LeftRight"},
    {"ThumbstickRS_LeftRightUpDown.tga", "RS:LeftRightUpDown"}, {"ThumbstickRS_UpDown.tga", "RS:UpDown"},
    {"ThumbstickRS_Down.tga", "RS:Down"}, {"Thumbstick_RS_down.tga", "RS:Down"}, {"Thumbstick_Up.tga", "RS:Up"}};

Image RebuildComposite(const Style& style, Image img, const std::vector<std::pair<int, std::string>>& parts) {
  const auto visible = [&](int x, int y) { return img.At(x, y)[3] > 20; };
  std::vector<std::pair<int, int>> segments;  // [first, last) columns
  bool open = false;
  for (int x = 0; x < img.w; ++x) {
    bool any = false;
    for (int y = 0; y < img.h && !any; ++y) any = visible(x, y);
    if (any && !open) segments.emplace_back(x, x);
    if (any) segments.back().second = x + 1;
    open = any;
  }
  struct Part {
    int x, y;
    Image image;
  };
  std::vector<Part> made;
  for (const auto& [index, token] : parts) {
    const int at = index < 0 ? static_cast<int>(segments.size()) + index : index;
    if (at < 0 || at >= static_cast<int>(segments.size())) continue;
    if (token.size() > 2 && !style.Keyboard()) continue;  // a stick: only the keyboard set changes it
    const auto [x0, x1] = segments[at];
    int y0 = img.h, y1 = 0;
    for (int y = 0; y < img.h; ++y)
      for (int x = x0; x < x1; ++x)
        if (visible(x, y)) y0 = std::min(y0, y), y1 = y + 1;
    const int w = x1 - x0, h = y1 - y0;
    made.push_back({x0, y0, token.size() == 1   ? style.Face(token[0], w, h)
                            : token.size() == 2 ? style.Shoulder(token, w, h)
                                                : style.StickKeys(token, w, h)});
  }
  img = Resize(img, img.w * g_sharp, img.h * g_sharp);
  for (const Part& p : made)
    for (int y = 0; y < p.image.h; ++y)
      std::memcpy(img.At(p.x * g_sharp, p.y * g_sharp + y), p.image.At(0, y), static_cast<size_t>(p.image.w) * 4);
  return img;
}

void BuildPrompts(const std::string& set, const Style& style, Archive& archive, Files& files) {
  // Replaces an image with a sharper one of the same shape, when the game has it.
  const auto replace = [&](const std::string& name, const std::function<Image(int, int)>& draw) {
    if (!archive.Has(name)) return;
    const Image old = ReadTga(archive.Read(name));
    files[name] = WriteTga(draw(old.w, old.h));
  };
  for (char b : {'A', 'B', 'X', 'Y'}) {
    const auto face = [&](int w, int h) { return style.Face(b, w, h); };
    replace(kButtons + "Button_" + b + ".tga", face);
    replace(kControls + "Button_" + b + "_Special.tga", face);
  }
  for (const char* which : {"LB", "RB", "LT", "RT"})
    replace(kButtons + which + "_xbox.tga", [&](int w, int h) { return style.Shoulder(which, w, h); });
  replace(kButtons + "Start.tga", [&](int w, int h) { return style.Menu(true, w, h); });
  replace(kButtons + "Back.tga", [&](int w, int h) { return style.Menu(false, w, h); });
  for (const char* side : {"L", "R"}) {  // stick presses
    const std::string name = kButtons + side + "S_press_Xbox.tga", ps3 = kButtons + "Thumbstick_" + side + "3.tga";
    const std::string binding = style.Binding(std::string(side) + "S_PRESS");
    if (set == "playstation" && archive.Has(name) && archive.Has(ps3)) {
      const Image old = ReadTga(archive.Read(ps3));
      files[name] = WriteTga(Resize(old, old.w * g_sharp, old.h * g_sharp));
    } else if (set == "keyboard" && binding.find_first_not_of(" \t") != std::string::npos) {
      replace(name, [&](int w, int h) { return style.KeyCap(KeyLabel(binding), w, h); });
    }
  }
  if (set == "keyboard") {
    if (!style.StickKey("RS", "SpinLeft").empty() && !style.StickKey("RS", "SpinRight").empty())
      replace(kButtons + "Thumbstick_RS_Spin.tga", [&](int w, int h) { return style.StickKeys("RS:Spin", w, h); });
    for (const auto& [file, token] : kStickImages)
      replace(kButtons + file, [&](int w, int h) { return style.StickKeys(token, w, h); });
  }
  for (const auto& [file, parts] : kComposites)
    for (const std::string& folder : {kControls, kButtons})
      if (archive.Has(folder + file))
        files[folder + file] = WriteTga(RebuildComposite(style, ReadTga(archive.Read(folder + file)), parts));
  // PlayStation: the game still has the PS3 controls picture, in the same size and format.
  if (set == "playstation") {
    const std::string xbox = kControls + "BBV_Controls_Xbox_default.dds", ps3 = kControls + "BBV_Controls_PS3_default.dds";
    if (archive.Has(xbox) && archive.Has(ps3)) files[xbox] = archive.Read(ps3);
  }
}

// The device version of an image name: the same folder with the device folder ("kb\\", "ps\\", "sw\\")
// before the file name.
std::string VariantName(const std::string& name, const std::string& folder) {
  const size_t slash = name.rfind('\\');
  return name.substr(0, slash + 1) + folder + name.substr(slash + 1);
}

// ---------------------------------------------------------------------------------------------
// XML (the game's XUI scenes: elements, attributes, text; no comments, CDATA or namespaces)

struct Node {
  std::string tag, text, tail;  // text = up to the first child, tail = after the closing tag
  std::vector<std::pair<std::string, std::string>> attributes;
  std::vector<std::unique_ptr<Node>> children;

  std::unique_ptr<Node> Clone() const {
    auto out = std::make_unique<Node>();
    out->tag = tag, out->text = text, out->tail = tail, out->attributes = attributes;
    for (const auto& c : children) out->children.push_back(c->Clone());
    return out;
  }
  Node* Find(std::string_view name) const {
    for (const auto& c : children)
      if (c->tag == name) return c.get();
    return nullptr;
  }
  std::string FindText(std::string_view name) const {
    const Node* n = Find(name);
    return n ? n->text : std::string();
  }
  size_t IndexOf(const Node* child) const {
    for (size_t i = 0; i < children.size(); ++i)
      if (children[i].get() == child) return i;
    Fail("unexpected scene layout: " + child->tag);
  }
  void Remove(const Node* child) { children.erase(children.begin() + static_cast<std::ptrdiff_t>(IndexOf(child))); }
  void Insert(size_t at, std::unique_ptr<Node> child) {
    children.insert(children.begin() + static_cast<std::ptrdiff_t>(at), std::move(child));
  }
};

class XmlReader {
 public:
  explicit XmlReader(const Bytes& data) {
    for (char c : data)
      if (c != '\r') s_.push_back(c);
  }
  std::unique_ptr<Node> Read() {
    at_ = s_.find('<');
    while (at_ != std::string::npos && s_.compare(at_, 2, "<?") == 0) at_ = s_.find('<', at_ + 1);
    if (at_ == std::string::npos) Fail("not an XML scene");
    return Element();
  }

 private:
  std::unique_ptr<Node> Element() {
    auto node = std::make_unique<Node>();
    ++at_;  // <
    node->tag = Until(" \n\t/>");
    while (true) {
      at_ = s_.find_first_not_of(" \n\t", at_);
      if (at_ == std::string::npos) Fail("broken XML scene");
      if (s_[at_] == '/') {
        at_ += 2;
        return node;
      }
      if (s_[at_] == '>') break;
      const std::string name = Until("=");
      const char quote = s_.at(at_ + 1);
      at_ += 2;
      node->attributes.emplace_back(name, Decode(Until(std::string_view(&quote, 1))));
      ++at_;
    }
    ++at_;  // >
    std::string* text = &node->text;
    while (true) {
      *text += Decode(Until("<"));
      if (s_.compare(at_, 2, "<!") == 0) Fail("unexpected markup in an XML scene");
      if (s_.compare(at_, 2, "</") == 0) {
        at_ = s_.find('>', at_);
        if (at_ == std::string::npos) Fail("broken XML scene");
        ++at_;
        return node;
      }
      node->children.push_back(Element());
      text = &node->children.back()->tail;
    }
  }
  std::string Until(std::string_view stop) {
    const size_t end = s_.find_first_of(stop, at_);
    if (end == std::string::npos) Fail("broken XML scene");
    std::string out = s_.substr(at_, end - at_);
    at_ = end;
    return out;
  }
  static std::string Decode(const std::string& in) {
    static constexpr std::pair<const char*, char> kNames[] = {{"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}, {"&quot;", '"'}, {"&apos;", '\''}};
    std::string out;
    for (size_t i = 0; i < in.size();) {
      bool done = false;
      if (in[i] == '&') {
        for (const auto& [name, c] : kNames) {
          if (in.compare(i, std::strlen(name), name) != 0) continue;
          out.push_back(c);
          i += std::strlen(name);
          done = true;
          break;
        }
        if (!done) Fail("unexpected character code in an XML scene");
      }
      if (!done) out.push_back(in[i++]);
    }
    return out;
  }

  std::string s_;
  size_t at_ = 0;
};

void WriteXml(const Node& n, std::string& out) {
  const auto escape = [&](const std::string& s, bool attribute) {
    for (char c : s) {
      if (c == '&') out += "&amp;";
      else if (c == '<') out += "&lt;";
      else if (c == '>') out += "&gt;";
      else if (c == '"' && attribute) out += "&quot;";
      else if (c == '\n') out += "\r\n";
      else out.push_back(c);
    }
  };
  out += "<" + n.tag;
  for (const auto& [name, value] : n.attributes) {
    out += " " + name + "=\"";
    escape(value, true);
    out += "\"";
  }
  if (n.text.empty() && n.children.empty()) {
    out += " />";
  } else {
    out += ">";
    escape(n.text, false);
    for (const auto& c : n.children) WriteXml(*c, out);
    out += "</" + n.tag + ">";
  }
  escape(n.tail, false);
}

// ---------------------------------------------------------------------------------------------
// PC Settings: scenes and texts (pc_settings.cpp runs them)

const std::string kTranslations = "media\\Translations\\translations.dat";
const std::string kLocker = "media\\ui\\Final_XUI\\LockerRoom\\";
// The title screen's HELP & OPTIONS list; PC SETTINGS becomes entry 2. (The pause menu's list is built in
// code: pc_settings.cpp.)
const std::string kHelpOptions = kLocker + "LockerRoomOptions.xui";
constexpr size_t kPcSettingsIndex = 2;
const std::string kAudioPage = kLocker + "Options\\Audio.xui";
const std::string kMenuFont = "media\\fonts\\MyriadProBlack_26.abc";

// Page layout in the game's 1280x720 units. Rows below kWindowBottom scroll (pc_settings.cpp).
constexpr int kRowX = 220, kRowW = 840, kRowH = 42, kListX = 760, kListW = 290;
constexpr int kTop = 188, kRowStep = 46, kHeaderStep = 36, kWindowBottom = 548, kTitleY = 136;
// The category list is longer than HELP & OPTIONS: it starts higher to fit above the footer.
constexpr int kCategoryListLift = 112;

struct Row {
  std::string id, kind, text_id;
  std::vector<std::string> items;  // the chooser's entries: text ids or plain text
};
struct Page {
  std::string id;
  std::vector<Row> rows;
};
struct Spec {
  std::vector<Page> pages;
  std::vector<std::pair<std::string, std::vector<std::string>>> strings;  // text id -> one text per language
};

std::string TextId(std::initializer_list<std::string> parts) {
  std::string out = "TXT_PC";
  for (const std::string& p : parts) out += "_" + p;
  for (char& c : out)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return out;
}

std::string TrimNumber(double v, int decimals) {
  char text[64];
  std::snprintf(text, sizeof(text), "%.*f", decimals, v);
  std::string out = text;
  while (out.back() == '0') out.pop_back();
  if (out.back() == '.') out.pop_back();
  return out;
}

Spec LoadSpec() {
  const toml::table doc = toml::parse(EmbeddedPcSettingsSpec());
  Spec spec;
  const auto add = [&](const std::string& id, const toml::array* texts) {
    std::vector<std::string> list;
    if (texts)
      for (const auto& t : *texts) list.push_back(t.value_or(std::string()));
    for (auto& [known, old] : spec.strings)
      if (known == id) {
        old = list;
        return;
      }
    spec.strings.emplace_back(id, list);
  };
  const auto* strings = doc["strings"].as_table();
  if (!strings) Fail("pc_settings.toml has no [strings]");
  add("TXT_PC_SETTINGS", (*strings)["title"].as_array());
  std::vector<std::pair<uint32_t, std::string>> order;  // as written in the file
  for (const auto& [key, node] : *strings) order.emplace_back(key.source().begin.line, std::string(key.str()));
  std::sort(order.begin(), order.end());
  for (const auto& [line, key] : order) add(TextId({key}), (*strings)[key].as_array());

  // A text in the file is a list (one per language), "@key" (one of [strings]) or plain text.
  const auto text = [&](const toml::node* node, const std::string& own_id) -> std::string {
    if (const toml::array* list = node ? node->as_array() : nullptr) {
      add(own_id, list);
      return own_id;
    }
    const std::string s = node ? node->value_or(std::string()) : std::string();
    return s.rfind('@', 0) == 0 ? TextId({s.substr(1)}) : s;
  };
  const auto* pages = doc["page"].as_array();
  if (!pages) Fail("pc_settings.toml has no pages");
  for (const auto& page_node : *pages) {
    const toml::table& table = *page_node.as_table();
    Page page;
    page.id = table["id"].value_or(std::string());
    add(TextId({page.id}), table["text"].as_array());
    if (const auto* rows = table["row"].as_array()) {
      for (const auto& row_node : *rows) {
        const toml::table& r = *row_node.as_table();
        Row row;
        row.id = r["id"].value_or(std::string());
        row.kind = r["kind"].value_or(std::string());
        row.text_id = text(r.get("text"), TextId({page.id, row.id}));
        std::vector<std::string> options;
        if (const auto* list = r["options"].as_array())
          for (const auto& o : *list)
            options.push_back(text(o.as_table()->get("text"), TextId({page.id, row.id, std::to_string(options.size())})));
        if (row.kind == "toggle") {
          row.items = {"TXT_PC_OFF", "TXT_PC_ON"};
        } else if (row.kind == "reset") {
          row.items = {"TXT_PC_RESET"};
        } else if (row.kind == "action") {
          row.items = {TextId({r["button"].value_or(std::string())})};
        } else if (row.kind == "key") {
          // pc_settings.cpp keeps the middle one shown and writes the keys into them; the other two mean
          // "add a key" and "clear". A text id, not a space: the game drops entries of white space.
          row.items.assign(3, TextId({"blank"}));
        } else if (row.kind == "slider") {  // the same steps as pc_settings.cpp Pages()
          const double lo = r["min"].value_or(0.0), hi = r["max"].value_or(1.0), step = r["step"].value_or(0.1);
          const std::string show = r["show"].value_or(std::string("number"));
          const int count = static_cast<int>(std::nearbyint((hi - lo) / step)) + 1;
          for (int i = 0; i < count; ++i) {
            const double v = std::round((lo + i * step) * 10000.0) / 10000.0;
            row.items.push_back(show == "percent" ? std::to_string(static_cast<int>(std::nearbyint(v * 100))) + "%"
                                : show == "times" ? TrimNumber(v, 2) + "X"
                                                  : TrimNumber(v, 4));
          }
        } else {
          row.items = options;
        }
        page.rows.push_back(std::move(row));
      }
    }
    // The last row of every page (pc_settings.cpp adds it too): hidden until a change needs a restart.
    page.rows.push_back({"restart_apply", "action", TextId({"restart"}), {TextId({"restart_now"})}});
    spec.pages.push_back(std::move(page));
  }
  return spec;
}

// translations.dat: [u32 languages][per language: u32 length, name, NUL][u32 entries]
// [per entry: u32 length, id, NUL, then per language: u32 characters, UTF-16LE, NUL16]
Bytes AddTranslations(const Bytes& data, const Spec& spec) {
  size_t at = 4;
  const uint32_t languages = U32(data, 0);
  for (uint32_t i = 0; i < languages; ++i) at += 4 + U32(data, at) + 1;
  const size_t count_at = at;
  const uint32_t count = U32(data, at);
  at += 4;
  std::vector<std::pair<std::string, Bytes>> entries;  // id -> the texts as stored
  std::map<std::string, size_t> known;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t length = U32(data, at);
    std::string id(Sub(data, at + 4, length));
    at += 4 + length + 1;
    const size_t from = at;
    for (uint32_t k = 0; k < languages; ++k) at += 4 + size_t{2} * U32(data, at) + 2;
    known.emplace(id, entries.size());
    entries.emplace_back(std::move(id), Bytes(Sub(data, from, at - from)));
  }
  for (const auto& [id, texts] : spec.strings) {
    if (texts.size() < languages) Fail("pc_settings.toml: a language is missing for " + id);
    Bytes raw;
    for (uint32_t k = 0; k < languages; ++k) {
      const std::vector<int> chars = Codepoints(texts[k]);
      Put32(raw, static_cast<uint32_t>(chars.size()));
      for (int c : chars) raw.push_back(static_cast<char>(c)), raw.push_back(static_cast<char>(c >> 8));
      raw.append(2, '\0');
    }
    if (const auto it = known.find(id); it != known.end()) {
      entries[it->second].second = std::move(raw);
    } else {
      known.emplace(id, entries.size());
      entries.emplace_back(id, std::move(raw));
    }
  }
  Bytes out = data.substr(0, count_at);
  Put32(out, static_cast<uint32_t>(entries.size()));
  for (const auto& [id, texts] : entries) {
    Put32(out, static_cast<uint32_t>(id.size()));
    out += id;
    out.push_back('\0');
    out += texts;
  }
  return out;
}

// The menu font must have every character. XDK font metrics (.abc): [u32 version][4 floats][u16 highest
// character][u16 glyph per character, 0 = none].
void CheckFont(const Bytes& abc, const Spec& spec) {
  const int highest = static_cast<int>(BE16(abc, 20));
  for (const auto& [id, texts] : spec.strings)
    for (const std::string& t : texts)
      for (int c : Codepoints(t))
        if (c != ' ' && (c > highest || BE16(abc, 22 + size_t{2} * c) == 0))
          Fail("the game's font has no character " + std::to_string(c) + " (" + id + ")");
}

// Adds a line to the <ItemsText> of a list, leaving the rest of the file as it is.
Bytes AddListItem(const Bytes& xui, const std::string& list_id, const std::string& item, size_t index) {
  const auto find = [&](std::string_view what, size_t from) {
    const size_t at = xui.find(what, from);
    if (at == std::string::npos) Fail("unexpected scene layout: " + std::string(what));
    return at;
  };
  const size_t start = find("<ItemsText>", find("<Id>" + list_id + "</Id>", 0)) + 11, end = find("</ItemsText>", start);
  std::vector<std::string> items;
  std::string line;
  for (size_t i = start; i <= end; ++i) {
    if (i == end || xui[i] == '\n') {
      if (!line.empty()) items.push_back(line);
      line.clear();
    } else if (xui[i] != '\r') {
      line.push_back(xui[i]);
    }
  }
  if (std::find(items.begin(), items.end(), item) == items.end())
    items.insert(items.begin() + static_cast<std::ptrdiff_t>(std::min(index, items.size())), item);
  Bytes out = xui.substr(0, start);
  for (const std::string& i : items) out += i + "\r\n";
  return out + xui.substr(end);
}

Node* FindById(Node& root, const std::string& id) {
  if (const Node* props = root.Find("Properties"); props && props->FindText("Id") == id) return &root;
  for (const auto& c : root.children)
    if (Node* found = FindById(*c, id)) return found;
  return nullptr;
}
Node& ById(Node& root, const std::string& id) {
  Node* n = FindById(root, id);
  if (!n) Fail("unexpected scene layout: no " + id);
  return *n;
}

// The game's loader drops a property that is written out of this order.
constexpr const char* kPropOrder[] = {
    "Id", "Width", "Height", "Position", "DesignTime", "Scale", "Rotation", "Opacity", "Anchor", "Pivot", "Show",
    "DisableTimelineRecursion", "EnableEffects", "SizeMode", "ClassOverride", "Visual", "Enabled", "UnfocusedInput",
    "DefaultFocus", "NavLeft", "NavRight", "NavUp", "NavDown", "Wrap", "ItemsText", "Text", "TextColor",
    "DropShadowColor", "PointSize", "TextStyle", "PressKey", "ImagePath", "Layout", "InterItemSpacing"};
int PropRank(const std::string& name) {
  for (int i = 0; i < static_cast<int>(std::size(kPropOrder)); ++i)
    if (name == kPropOrder[i]) return i;
  return -1;
}

void SetProp(Node& el, const std::string& name, const std::string& value) {
  Node* props = el.Find("Properties");
  if (!props) Fail("unexpected scene layout: no properties");
  Node* node = props->Find(name);
  if (!node) {
    size_t at = 0;
    while (at < props->children.size() && PropRank(props->children[at]->tag) <= PropRank(name)) ++at;
    auto made = std::make_unique<Node>();
    made->tag = name;
    node = made.get();
    props->Insert(at, std::move(made));
  }
  node->text = value;
}
void DropProp(Node& el, const std::string& name) {
  Node* props = el.Find("Properties");
  if (const Node* node = props ? props->Find(name) : nullptr) props->Remove(node);
}
std::string Num(double v) {
  char text[64];
  std::snprintf(text, sizeof(text), "%f", v);
  return text;
}
std::string Pos(double x, double y, double z = 0) { return Num(x) + "," + Num(y) + "," + Num(z); }

// Pause menu copies: without the menu background, logo and shutter strips the paused match shows through.
void DropBackground(Node& scene) {
  Node* timelines = scene.Find("Timelines");
  for (const char* id : {"C_Background", "I_BBLogo", "C_Shutter"}) {
    if (const Node* el = FindById(scene, id)) scene.Remove(el);
    if (!timelines) continue;
    std::erase_if(timelines->children, [&](const auto& t) { return t->tag == "Timeline" && t->FindText("Id") == id; });
  }
}

std::string SceneId(bool pause) { return pause ? "S_PCSettingsPause" : "S_PCSettings"; }

// The category list: a copy of HELP & OPTIONS (it keeps that screen's class).
Bytes CategoryScene(const Bytes& source, const Spec& spec, bool pause) {
  const auto root = XmlReader(source).Read();
  Node* scene = root->Find("XuiScene");
  if (!scene) Fail("unexpected scene layout: no XuiScene");
  SetProp(*scene, "Id", SceneId(pause));
  if (pause) DropBackground(*scene);
  Node& menu = ById(*scene, "L_Menu");
  double x = 0, y = 0, z = 0;
  if (std::sscanf(menu.Find("Properties")->FindText("Position").c_str(), "%lf,%lf,%lf", &x, &y, &z) != 3)
    Fail("unexpected scene layout: list position");
  SetProp(menu, "Position", Pos(x, y - kCategoryListLift, z));
  // The list's class lays its rows out itself, 70 units apart.
  SetProp(menu, "Height", Num(70.0 * static_cast<double>(spec.pages.size())));
  std::string items;
  for (const Page& p : spec.pages) items += TextId({p.id}) + "\n";
  SetProp(menu, "ItemsText", items);
  Bytes out;
  WriteXml(*root, out);
  return out;
}

// A page: a copy of the game's audio page with our rows instead of its three. It keeps that page's class;
// pc_settings.cpp takes over its methods for scenes with our names.
Bytes PageScene(const Bytes& source, const Page& page, bool pause) {
  const auto root = XmlReader(source).Read();
  Node* scene = root->Find("XuiScene");
  if (!scene) Fail("unexpected scene layout: no XuiScene");
  SetProp(*scene, "Id", SceneId(pause) + "_" + page.id);
  if (pause) DropBackground(*scene);
  DropProp(*scene, "Enabled");  // the audio page's class enables it; ours starts enabled
  const auto bar_template = ById(*scene, "C_OutputMode").Clone();
  const auto list_template = ById(*scene, "L_OutputMode").Clone();
  std::unique_ptr<Node> fade;  // the lists' fade-in, copied for every new one
  Node* timelines = scene->Find("Timelines");
  for (const char* id : {"C_SFXVolume", "C_MusicVolume", "C_OutputMode", "L_SFXVolume", "L_MusicVolume", "L_OutputMode"}) {
    scene->Remove(&ById(*scene, id));
    if (!timelines || id[0] != 'L') continue;
    std::erase_if(timelines->children, [&](const auto& t) {
      if (t->tag != "Timeline" || t->FindText("Id") != id) return false;
      if (!fade && std::string_view(id) == "L_OutputMode") fade = t->Clone();
      return true;
    });
  }
  std::vector<std::string> focusable;
  for (size_t i = 0; i < page.rows.size(); ++i)
    if (page.rows[i].kind != "header") focusable.push_back("L_R" + std::to_string(i));
  const auto bar = [&](const std::string& id, int y, const std::string& text) {
    auto el = bar_template->Clone();
    SetProp(*el, "Id", id);
    SetProp(*el, "Width", Num(kRowW));
    SetProp(*el, "Height", Num(kRowH));
    SetProp(*el, "Position", Pos(kRowX, y));
    SetProp(*el, "Text", text);
    return el;
  };
  std::vector<std::unique_ptr<Node>> made;
  made.push_back(bar("C_Title", kTitleY, TextId({page.id})));  // the page title has the look of a label
  int y = kTop;
  size_t n = 0;  // focusable rows so far
  for (size_t i = 0; i < page.rows.size(); ++i) {
    const Row& row = page.rows[i];
    const bool header = row.kind == "header", restart = row.id == "restart_apply";
    if (restart) y = std::min(y, kWindowBottom);  // stays at the bottom of a scrolling page
    auto label = bar("C_R" + std::to_string(i), y, row.text_id);
    if (header) SetProp(*label, "Opacity", "0.550000");
    if (restart) SetProp(*label, "Opacity", "0.000000");
    made.push_back(std::move(label));
    if (!header) {
      auto list = list_template->Clone();
      std::string items;
      for (const std::string& item : row.items) items += item + "\n";
      SetProp(*list, "Id", focusable[n]);
      SetProp(*list, "Width", Num(kListW));
      SetProp(*list, "Position", Pos(kListX, y + 2));
      SetProp(*list, "ItemsText", items);
      DropProp(*list, "NavUp");
      DropProp(*list, "NavDown");
      SetProp(*list, "NavUp", focusable[(n + focusable.size() - 1) % focusable.size()]);
      SetProp(*list, "NavDown", focusable[(n + 1) % focusable.size()]);
      if (restart) {
        SetProp(*list, "Opacity", "0.000000");
      } else if (fade) {
        auto timeline = fade->Clone();
        timeline->Find("Id")->text = focusable[n];
        timelines->children.push_back(std::move(timeline));
      }
      made.push_back(std::move(list));
      ++n;
    }
    y += header ? kHeaderStep : kRowStep;
  }
  Node& box = ById(*scene, "C_BlackBoxBG");
  size_t at = scene->IndexOf(&box) + 1;
  for (auto& el : made) scene->Insert(at++, std::move(el));
  SetProp(box, "Position", Pos(kRowX, kTitleY));
  SetProp(box, "Width", Num(kRowW));
  SetProp(box, "Height", Num(y - kTitleY));
  SetProp(*scene, "DefaultFocus", focusable.front());
  Bytes out;
  WriteXml(*root, out);
  return out;
}

void BuildPcSettings(Archive& archive, Files& files) {
  const Spec spec = LoadSpec();
  CheckFont(archive.Read(kMenuFont), spec);
  const Bytes help = archive.Read(kHelpOptions), audio = archive.Read(kAudioPage);
  files[kTranslations] = AddTranslations(archive.Read(kTranslations), spec);
  files[kHelpOptions] = AddListItem(help, "L_Menu", "TXT_PC_SETTINGS", kPcSettingsIndex);
  for (const bool pause : {false, true}) {
    const std::string name = pause ? "PCSettingsPause" : "PCSettings";
    files[kLocker + name + ".xui"] = CategoryScene(help, spec, pause);
    for (const Page& page : spec.pages) files[kLocker + "Options\\" + name + "_" + page.id + ".xui"] = PageScene(audio, page, pause);
  }
}

// ---------------------------------------------------------------------------------------------

// The key bindings and "mouse moves the right stick" from backbreaker.toml.
void ReadBindings(const fs::path& config, std::map<std::string, std::string>& binds, bool& mouse) {
  std::ifstream in(config);
  if (!in) return;
  try {
    const toml::table doc = toml::parse(in);
    if (const auto* hid = doc["hid"].as_table()) {
      for (const auto& [key, node] : *hid)
        if (key.str().starts_with("keybind_")) binds[std::string(key.str().substr(8))] = node.value_or(std::string());
      mouse = (*hid)["mnk_mouse"].value_or(false);
    }
  } catch (const toml::parse_error&) {  // a broken config file must not stop the game
  }
}

// What the pack depends on. Kept next to it, so that it is rebuilt when one of these changes.
std::string Fingerprint(const std::string& set, const fs::path& game_dir, const std::map<std::string, std::string>& binds, bool mouse, int sharpness) {
  uint64_t hash = 1469598103934665603ULL;
  const auto mix = [&](std::string_view s) {
    for (char c : s) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    hash = (hash ^ 0x100) * 1099511628211ULL;
  };
  std::error_code ec;
  mix(std::to_string(kBuilderVersion));
  mix(std::to_string(sharpness));
  mix(EmbeddedPcSettingsSpec());
  mix(std::to_string(fs::file_size(game_dir / "packedfilesx360" / "PackedOutputX360.pkd", ec)));
  if (set == "keyboard" || set == "auto") {
    for (const auto& [setting, keys] : binds) mix(setting), mix(keys);
    mix(mouse ? "mouse" : "");
  }
  char text[32];
  std::snprintf(text, sizeof(text), "%016llx\n", static_cast<unsigned long long>(hash));
  return text;
}

}  // namespace

bool BuildPatchPack(const std::string& set, const fs::path& out_dir, const fs::path& game_dir, const fs::path& config,
                    int sharpness, bool& built, std::string& error) {
  built = false;
  g_sharp = std::clamp(sharpness, 1, 4);
  try {
    static const std::set<std::string> kSets = {"original", "xbox", "playstation", "switch", "keyboard", "auto"};
    if (!kSets.contains(set)) Fail("unknown button prompt set");
    std::map<std::string, std::string> binds;
    bool mouse = false;
    ReadBindings(config, binds, mouse);
    const std::string fingerprint = Fingerprint(set, game_dir, binds, mouse, g_sharp);
    const fs::path stamp = out_dir / "made_from.txt";
    std::error_code ec;
    if (fs::exists(out_dir / "PatchPackedOutputX360.pkh", ec) && fs::exists(out_dir / "PatchPackedOutputX360.pkd", ec)) {
      std::ifstream in(stamp, std::ios::binary);
      if (std::string((std::istreambuf_iterator<char>(in)), {}) == fingerprint) return true;
    }
    Archive archive(game_dir);
    Files files;
    BuildPcSettings(archive, files);
    if (set == "auto") {
      // Automatic: the Xbox pictures under the game's own names, and the keyboard, PlayStation and Switch
      // pictures under the same names in the folders kb\, ps\ and sw\ (the game shows the one for the device
      // used last, see prompt_devices.cpp).
      BuildPrompts("xbox", Style("xbox", binds, mouse), archive, files);
      const std::pair<const char*, const char*> variants[] = {
          {"keyboard", "kb\\"}, {"playstation", "ps\\"}, {"switch", "sw\\"}};
      for (const auto& [set_name, folder] : variants) {
        Files pictures;
        BuildPrompts(set_name, Style(set_name, binds, mouse), archive, pictures);
        for (const auto& [name, data] : pictures) files[VariantName(name, folder)] = data;
      }
    } else if (set != "original") {
      BuildPrompts(set, Style(set, binds, mouse), archive, files);
    }
    fs::create_directories(out_dir);
    fs::remove(stamp, ec);
    WritePack(out_dir, files);
    WriteFile(stamp, fingerprint);
    built = true;
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

std::vector<std::string> PackImages(const fs::path& pack_dir) {
  std::ifstream in(pack_dir / "PatchPackedOutputX360.pkh", std::ios::binary);
  const Bytes index((std::istreambuf_iterator<char>(in)), {});
  std::vector<std::string> out;
  if (index.size() < 8) return out;
  size_t at = 8;
  for (uint32_t n = U32(index, 0); n > 0 && at + 4 <= index.size(); --n) {
    const uint32_t length = U32(index, at);
    if (length == 0 || length > 1024 || at + 12 + length > index.size()) break;
    std::string name = index.substr(at + 4, length - 1);
    if (name.ends_with(".tga")) out.push_back(std::move(name));
    at += 12 + length;
  }
  return out;
}
