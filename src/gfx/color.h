// Colors.
//
// gfx::Color is the paint-time color: four floats, sRGB (gamma-encoded)
// components in 0..1 plus straight (non-premultiplied) alpha. CSS Color 4/5
// values in other spaces (lab, oklch, display-p3, ...) are parsed and
// interpolated by css/values/color.h and converted to this type at computed
// value time or paint time; cpp_canvas is 8-bit sRGB so Display P3 and HDR
// are gamut-mapped (clipped) here.
//
// Interpolation helpers used by transitions/animations and gradients follow
// CSS Color 4 §12 (premultiplied interpolation, hue arcs) and are in
// color_space.h.
#pragma once

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace web::gfx {

struct Color {
  float r = 0, g = 0, b = 0, a = 1;  // sRGB components 0..1 (may exceed for wide gamut before clipping)

  constexpr Color() = default;
  constexpr Color(float r_, float g_, float b_, float a_ = 1) : r(r_), g(g_), b(b_), a(a_) {}
  static constexpr Color fromRGBA8(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return Color(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
  }
  static constexpr Color fromRGBA32(uint32_t rgba) {
    return fromRGBA8(static_cast<uint8_t>(rgba >> 24), static_cast<uint8_t>(rgba >> 16), static_cast<uint8_t>(rgba >> 8),
                     static_cast<uint8_t>(rgba));
  }
  static constexpr Color transparent() { return Color(0, 0, 0, 0); }
  static constexpr Color black() { return Color(0, 0, 0, 1); }
  static constexpr Color white() { return Color(1, 1, 1, 1); }

  constexpr bool isOpaque() const { return a >= 1.0f; }
  constexpr bool isTransparent() const { return a <= 0.0f; }
  constexpr bool operator==(const Color&) const = default;

  // 8-bit conversions clamp to 0..255 with rounding.
  uint8_t r8() const { return to8(r); }
  uint8_t g8() const { return to8(g); }
  uint8_t b8() const { return to8(b); }
  uint8_t a8() const { return to8(a); }
  uint32_t toRGBA32() const { return (uint32_t(r8()) << 24) | (uint32_t(g8()) << 16) | (uint32_t(b8()) << 8) | a8(); }
  Color withAlpha(float alpha) const { return Color(r, g, b, alpha); }
  Color multipliedAlpha(float factor) const { return Color(r, g, b, a * factor); }
  // Source-over of this color onto `below` (both straight alpha).
  Color blendedOnto(const Color& below) const;
  // CSS serialization: "rgb(r, g, b)" or "rgba(r, g, b, a)" per CSSOM.
  std::string serialize() const;
  // Linear-light sRGB conversions (for gradients/filters in linear space).
  static float srgbToLinear(float c);
  static float linearToSrgb(float c);

 private:
  static constexpr uint8_t to8(float v) {
    float s = v * 255.0f + 0.5f;
    return s <= 0 ? 0 : (s >= 255 ? 255 : static_cast<uint8_t>(s));
  }
};

// Named colors (CSS Color 4 §6.1) and system colors as Chrome renders them in
// the light color scheme. Lookup is ASCII case-insensitive. Returns nullopt
// for unknown names; "transparent" and "currentcolor" are not handled here.
std::optional<Color> namedColor(std::string_view lowercaseName);
// Index of a named color in the CSS Color 4 §6.1 table (alphabetical), for parsers that keep the keyword so the
// specified value can serialize as written (Chrome serializes `red` as "red"). namedColorName(i) is its lowercase name.
std::optional<size_t> namedColorIndex(std::string_view name);
const char* namedColorName(size_t index);
// Chrome's system colors (Canvas, CanvasText, LinkText, Field, ButtonFace, Highlight, ... and the deprecated names)
// in the light scheme, or with `dark` the dark scheme (color-scheme: dark), as captured from Chrome 155. Case
// insensitive; nullopt for names that are not system colors.
std::optional<Color> systemColor(std::string_view name);
std::optional<Color> systemColor(std::string_view name, bool dark);

}  // namespace web::gfx
