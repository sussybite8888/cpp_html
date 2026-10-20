#include "gfx/color.h"

#include <cmath>
#include <cstdio>
#include <string_view>
#include <unordered_map>

#include "base/string_utils.h"

namespace web::gfx {

Color Color::blendedOnto(const Color& below) const {
  float oa = a + below.a * (1 - a);
  if (oa <= 0) return transparent();
  auto ch = [&](float s, float d) { return (s * a + d * below.a * (1 - a)) / oa; };
  return Color(ch(r, below.r), ch(g, below.g), ch(b, below.b), oa);
}

std::string Color::serialize() const {
  char buf[64];
  if (a >= 1.0f) {
    std::snprintf(buf, sizeof buf, "rgb(%d, %d, %d)", r8(), g8(), b8());
    return buf;
  }
  // CSSOM: alpha serialized with up to two decimals, as Chrome does
  // (e.g. 0.5, 0.25, 0.502 for 128/255 becomes "0.5" in Chrome because it
  // round-trips from 8-bit; replicate Chrome by rounding alpha to the
  // shortest string that maps back to the same 8-bit value).
  int a8v = a8();
  std::string alpha = ecmaScriptNumberToString(std::round(a8v / 255.0 * 100) / 100);
  if (static_cast<int>(std::lround(std::stod(alpha) * 255)) != a8v)
    alpha = ecmaScriptNumberToString(std::round(a8v / 255.0 * 1000) / 1000);
  std::snprintf(buf, sizeof buf, "rgba(%d, %d, %d, %s)", r8(), g8(), b8(), alpha.c_str());
  return buf;
}

float Color::srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float Color::linearToSrgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f; }

namespace {
struct Named {
  const char* name;
  uint32_t rgb;
};
// CSS Color 4 §6.1 named colors.
const Named kNamed[] = {
    {"aliceblue", 0xF0F8FF}, {"antiquewhite", 0xFAEBD7}, {"aqua", 0x00FFFF}, {"aquamarine", 0x7FFFD4},
    {"azure", 0xF0FFFF}, {"beige", 0xF5F5DC}, {"bisque", 0xFFE4C4}, {"black", 0x000000},
    {"blanchedalmond", 0xFFEBCD}, {"blue", 0x0000FF}, {"blueviolet", 0x8A2BE2}, {"brown", 0xA52A2A},
    {"burlywood", 0xDEB887}, {"cadetblue", 0x5F9EA0}, {"chartreuse", 0x7FFF00}, {"chocolate", 0xD2691E},
    {"coral", 0xFF7F50}, {"cornflowerblue", 0x6495ED}, {"cornsilk", 0xFFF8DC}, {"crimson", 0xDC143C},
    {"cyan", 0x00FFFF}, {"darkblue", 0x00008B}, {"darkcyan", 0x008B8B}, {"darkgoldenrod", 0xB8860B},
    {"darkgray", 0xA9A9A9}, {"darkgreen", 0x006400}, {"darkgrey", 0xA9A9A9}, {"darkkhaki", 0xBDB76B},
    {"darkmagenta", 0x8B008B}, {"darkolivegreen", 0x556B2F}, {"darkorange", 0xFF8C00}, {"darkorchid", 0x9932CC},
    {"darkred", 0x8B0000}, {"darksalmon", 0xE9967A}, {"darkseagreen", 0x8FBC8F}, {"darkslateblue", 0x483D8B},
    {"darkslategray", 0x2F4F4F}, {"darkslategrey", 0x2F4F4F}, {"darkturquoise", 0x00CED1}, {"darkviolet", 0x9400D3},
    {"deeppink", 0xFF1493}, {"deepskyblue", 0x00BFFF}, {"dimgray", 0x696969}, {"dimgrey", 0x696969},
    {"dodgerblue", 0x1E90FF}, {"firebrick", 0xB22222}, {"floralwhite", 0xFFFAF0}, {"forestgreen", 0x228B22},
    {"fuchsia", 0xFF00FF}, {"gainsboro", 0xDCDCDC}, {"ghostwhite", 0xF8F8FF}, {"gold", 0xFFD700},
    {"goldenrod", 0xDAA520}, {"gray", 0x808080}, {"green", 0x008000}, {"greenyellow", 0xADFF2F},
    {"grey", 0x808080}, {"honeydew", 0xF0FFF0}, {"hotpink", 0xFF69B4}, {"indianred", 0xCD5C5C},
    {"indigo", 0x4B0082}, {"ivory", 0xFFFFF0}, {"khaki", 0xF0E68C}, {"lavender", 0xE6E6FA},
    {"lavenderblush", 0xFFF0F5}, {"lawngreen", 0x7CFC00}, {"lemonchiffon", 0xFFFACD}, {"lightblue", 0xADD8E6},
    {"lightcoral", 0xF08080}, {"lightcyan", 0xE0FFFF}, {"lightgoldenrodyellow", 0xFAFAD2}, {"lightgray", 0xD3D3D3},
    {"lightgreen", 0x90EE90}, {"lightgrey", 0xD3D3D3}, {"lightpink", 0xFFB6C1}, {"lightsalmon", 0xFFA07A},
    {"lightseagreen", 0x20B2AA}, {"lightskyblue", 0x87CEFA}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xB0C4DE}, {"lightyellow", 0xFFFFE0}, {"lime", 0x00FF00}, {"limegreen", 0x32CD32},
    {"linen", 0xFAF0E6}, {"magenta", 0xFF00FF}, {"maroon", 0x800000}, {"mediumaquamarine", 0x66CDAA},
    {"mediumblue", 0x0000CD}, {"mediumorchid", 0xBA55D3}, {"mediumpurple", 0x9370DB}, {"mediumseagreen", 0x3CB371},
    {"mediumslateblue", 0x7B68EE}, {"mediumspringgreen", 0x00FA9A}, {"mediumturquoise", 0x48D1CC},
    {"mediumvioletred", 0xC71585}, {"midnightblue", 0x191970}, {"mintcream", 0xF5FFFA}, {"mistyrose", 0xFFE4E1},
    {"moccasin", 0xFFE4B5}, {"navajowhite", 0xFFDEAD}, {"navy", 0x000080}, {"oldlace", 0xFDF5E6},
    {"olive", 0x808000}, {"olivedrab", 0x6B8E23}, {"orange", 0xFFA500}, {"orangered", 0xFF4500},
    {"orchid", 0xDA70D6}, {"palegoldenrod", 0xEEE8AA}, {"palegreen", 0x98FB98}, {"paleturquoise", 0xAFEEEE},
    {"palevioletred", 0xDB7093}, {"papayawhip", 0xFFEFD5}, {"peachpuff", 0xFFDAB9}, {"peru", 0xCD853F},
    {"pink", 0xFFC0CB}, {"plum", 0xDDA0DD}, {"powderblue", 0xB0E0E6}, {"purple", 0x800080},
    {"rebeccapurple", 0x663399}, {"red", 0xFF0000}, {"rosybrown", 0xBC8F8F}, {"royalblue", 0x4169E1},
    {"saddlebrown", 0x8B4513}, {"salmon", 0xFA8072}, {"sandybrown", 0xF4A460}, {"seagreen", 0x2E8B57},
    {"seashell", 0xFFF5EE}, {"sienna", 0xA0522D}, {"silver", 0xC0C0C0}, {"skyblue", 0x87CEEB},
    {"slateblue", 0x6A5ACD}, {"slategray", 0x708090}, {"slategrey", 0x708090}, {"snow", 0xFFFAFA},
    {"springgreen", 0x00FF7F}, {"steelblue", 0x4682B4}, {"tan", 0xD2B48C}, {"teal", 0x008080},
    {"thistle", 0xD8BFD8}, {"tomato", 0xFF6347}, {"turquoise", 0x40E0D0}, {"violet", 0xEE82EE},
    {"wheat", 0xF5DEB3}, {"white", 0xFFFFFF}, {"whitesmoke", 0xF5F5F5}, {"yellow", 0xFFFF00},
    {"yellowgreen", 0x9ACD32},
};
// System colors (CSS Color 4 §6.2 and the deprecated names of §6.3) as Chrome 155 computes them, captured with
// tests/probes/css-color/system.js (getComputedStyle(el).color under color-scheme light and dark). RRGGBBAA.
struct SystemColor {
  const char* name;
  uint32_t light, dark;
};
const SystemColor kSystem[] = {
    {"accentcolor", 0x0075FFFF, 0x0075FFFF},         {"accentcolortext", 0xFFFFFFFF, 0xFFFFFFFF},
    {"activeborder", 0x000000FF, 0xFFFFFFFF},        {"activecaption", 0xFFFFFFFF, 0x121212FF},
    {"activetext", 0xFF0000FF, 0xFF0000FF},          {"appworkspace", 0xFFFFFFFF, 0x121212FF},
    {"background", 0xFFFFFFFF, 0x121212FF},          {"buttonborder", 0x000000FF, 0xFFFFFFFF},
    {"buttonface", 0xEFEFEFFF, 0x6B6B6BFF},          {"buttonhighlight", 0xEFEFEFFF, 0x6B6B6BFF},
    {"buttonshadow", 0xEFEFEFFF, 0x6B6B6BFF},        {"buttontext", 0x000000FF, 0xFFFFFFFF},
    {"canvas", 0xFFFFFFFF, 0x121212FF},              {"canvastext", 0x000000FF, 0xFFFFFFFF},
    {"captiontext", 0x000000FF, 0xFFFFFFFF},         {"field", 0xFFFFFFFF, 0x3B3B3BFF},
    {"fieldtext", 0x000000FF, 0xFFFFFFFF},           {"graytext", 0x808080FF, 0x808080FF},
    {"highlight", 0x80BCFE99, 0xB3D7FFCC},           {"highlighttext", 0x000000FF, 0x000000FF},
    {"inactiveborder", 0x000000FF, 0xFFFFFFFF},      {"inactivecaption", 0xFFFFFFFF, 0x121212FF},
    {"inactivecaptiontext", 0x808080FF, 0x808080FF}, {"infobackground", 0xFFFFFFFF, 0x121212FF},
    {"infotext", 0x000000FF, 0xFFFFFFFF},            {"linktext", 0x0000EEFF, 0x9E9EFFFF},
    {"mark", 0xFFFF00FF, 0xFFFF00FF},                {"marktext", 0x000000FF, 0x000000FF},
    {"menu", 0xFFFFFFFF, 0x121212FF},                {"menutext", 0x000000FF, 0xFFFFFFFF},
    {"scrollbar", 0xFFFFFFFF, 0x121212FF},           {"selecteditem", 0xB3D7FFFF, 0x99C8FFFF},
    {"selecteditemtext", 0x000000FF, 0x3B3B3BFF},    {"threeddarkshadow", 0x000000FF, 0xFFFFFFFF},
    {"threedface", 0xEFEFEFFF, 0x6B6B6BFF},          {"threedhighlight", 0x000000FF, 0xFFFFFFFF},
    {"threedlightshadow", 0x000000FF, 0xFFFFFFFF},   {"threedshadow", 0x000000FF, 0xFFFFFFFF},
    {"visitedtext", 0x551A8BFF, 0xD0ADF0FF},         {"window", 0xFFFFFFFF, 0x121212FF},
    {"windowframe", 0x000000FF, 0xFFFFFFFF},         {"windowtext", 0x000000FF, 0xFFFFFFFF},
    // Blink's legacy aliases.
    {"-webkit-link", 0x0000EEFF, 0x9E9EFFFF},        {"-webkit-activelink", 0xFF0000FF, 0xFF9E9EFF},
    {"-webkit-focus-ring-color", 0x005FCCFF, 0x99C8FFFF},
};

const std::unordered_map<std::string_view, size_t>& namedIndex() {
  static const auto* map = [] {
    auto* m = new std::unordered_map<std::string_view, size_t>;
    for (size_t i = 0; i < sizeof(kNamed) / sizeof(kNamed[0]); ++i) m->emplace(kNamed[i].name, i);
    return m;
  }();
  return *map;
}

const SystemColor* findSystem(std::string_view name) {
  std::string lower = toASCIILowerString(name);
  for (const SystemColor& s : kSystem)
    if (lower == s.name) return &s;
  return nullptr;
}
}  // namespace

std::optional<size_t> namedColorIndex(std::string_view name) {
  if (name.size() > 24) return std::nullopt;  // longest keyword is "lightgoldenrodyellow" (20)
  std::string lower = toASCIILowerString(name);
  auto it = namedIndex().find(lower);
  if (it == namedIndex().end()) return std::nullopt;
  return it->second;
}

const char* namedColorName(size_t index) { return index < sizeof(kNamed) / sizeof(kNamed[0]) ? kNamed[index].name : ""; }

std::optional<Color> namedColor(std::string_view name) {
  if (auto i = namedColorIndex(name)) return Color::fromRGBA32((kNamed[*i].rgb << 8) | 0xFF);
  return std::nullopt;
}

std::optional<Color> systemColor(std::string_view name, bool dark) {
  const SystemColor* s = findSystem(name);
  if (!s) return std::nullopt;
  return Color::fromRGBA32(dark ? s->dark : s->light);
}

std::optional<Color> systemColor(std::string_view name) { return systemColor(name, false); }

}  // namespace web::gfx
