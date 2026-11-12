// The macOS Chrome form-control theme (docs/design/paint.md §4 FormControlPainter, ARCHITECTURE.md §15): the colors and
// shapes Chrome 156 draws for `appearance: auto` controls (its NativeThemeBase "2020 refresh" painting, which macOS shares),
// measured on tests/pages/forms and scratch pages rendered by tools/chrome/chrome_ref.mjs. A value that is a Chrome constant
// carries no comment; a value fitted to measurements says so. Internal to src/paint/forms.
#pragma once

#include <optional>

#include "gfx/color.h"
#include "gfx/geometry.h"
#include "layout/fragment/physical_fragment.h"
#include "paint/box/box_geometry.h"
#include "paint/paint_context.h"
#include "style/computed_style.h"

namespace web::dom {
class Element;
}

namespace web::paint::forms {

namespace theme {

inline gfx::Color rgb(int r, int g, int b, int a = 255) { return gfx::Color::fromRGBA8(r, g, b, a); }

inline const gfx::Color kBorder = rgb(118, 118, 118);            // #767676
inline const gfx::Color kHoverBorder = rgb(79, 79, 79);          // #4f4f4f
inline const gfx::Color kPressedBorder = rgb(16, 16, 16);        // #101010
inline const gfx::Color kDisabledBorder = rgb(118, 118, 118, 77);   // #7676764d
inline const gfx::Color kField = rgb(255, 255, 255);
inline const gfx::Color kDisabledCssFill = rgb(239, 239, 239, 77);  // the UA sheet's rgba(239, 239, 239, 0.3), what "styled" compares
inline const gfx::Color kDisabledFill = rgb(248, 248, 248);         // what Chrome paints under a disabled field's translucent border
inline const gfx::Color kDisabledButtonFill = rgb(238, 238, 238);
inline const gfx::Color kDisabledButtonBorder = rgb(208, 208, 208);
inline const gfx::Color kButtonFill = rgb(239, 239, 239);        // ButtonFace
inline const gfx::Color kHoverButtonFill = rgb(229, 229, 229);
inline const gfx::Color kPressedButtonFill = rgb(245, 245, 245);
inline const gfx::Color kAccent = rgb(0, 117, 255);              // #0075ff
inline const gfx::Color kHoverAccent = rgb(0, 96, 223);
inline const gfx::Color kPressedAccent = rgb(0, 80, 192);
inline const gfx::Color kDisabledAccent = rgb(118, 118, 118, 77);
inline const gfx::Color kTrack = rgb(239, 239, 239);
inline const gfx::Color kTrackBorder = rgb(118, 118, 118, 128);  // 50% of the border color over the track and its fill

}  // namespace theme

// What a painter needs of the box it draws: fragment geometry in the current transform space (pixel snapped) and the
// control's states (CSS :disabled, :hover, :active, :focus).
struct Control {
  const layout::PhysicalBoxFragment& fragment;
  layout::PhysicalOffset offset;
  PaintContext& ctx;
  const style::ComputedStyle& style;
  const dom::Element* element;      // the box's element (for a UA shadow part, the part itself)
  const dom::Element* host;         // the form control whose shadow tree holds the part (== element for a host)
  box::BoxGeometry geometry;
  gfx::Rect rect;                   // the snapped border box
  bool disabled = false, hovered = false, active = false, focused = false;
  bool cssDisabled = false;         // the element itself is disabled, so the UA sheet's :disabled colors are in `style` (a part whose host is disabled has the enabled ones)

  DisplayListBuilder& builder() const { return ctx.builder(); }
  gfx::Color currentColor() const { return style.color().resolve(gfx::Color::black()); }
};

// The accent color of the control: `accent-color` when set (CSS UI 4 §5.4), else the theme's blue; hover and pressed shades
// as the theme has them. Disabled controls use the theme's gray.
gfx::Color accentOf(const Control&);
// The color a mark on the accent color is drawn in (Chrome's ColorUtils::GetColorWithMaxContrast of the accent: white on
// all but light accents).
gfx::Color onAccentOf(gfx::Color accent);
// Border color of a bordered control in its state.
gfx::Color borderColorOf(const Control&);

// A rectangle whose four corners lose one pixel: Chrome's text fields, menulists and text areas have radius-2 borders
// that its raster draws without anti-aliasing. The fill and the 1px frame are drawn as pixel-aligned rects.
void paintCrispField(const Control&, const gfx::Rect&, gfx::Color border, gfx::Color fill);
// An anti-aliased rounded rect with a 1px border: push buttons, the color well (radius 3, fitted).
void paintRoundedBox(const Control&, const gfx::Rect&, float radius, gfx::Color border, gfx::Color fill);
// The border width the theme sees through the UA stylesheet: 2px inset|outset (buttons, text fields) in the UA's color.
// `alternative` is a second color accepted as the UA's (gfx's `ButtonBorder` system color is black where Chrome's is #767676).
bool hasUaBorder(const style::ComputedStyle&, gfx::Color expected, bool allowOutset, std::optional<gfx::Color> alternative = std::nullopt);
// An author border-radius also switches the theme off for text fields, buttons and menulists (Chrome draws their CSS box).
bool hasBorderRadius(const style::ComputedStyle&);
// background-color transparent/UA default and no background image.
bool hasUaBackground(const style::ComputedStyle&, gfx::Color expected);

// Control painters (one per file). Each returns true when it painted the box's decorations itself (the CSS ones are
// replaced); false leaves the box to BoxPainter.
bool paintPushButton(const Control&);
bool paintTextField(const Control&);
bool paintCheckbox(const Control&, bool radio);
bool paintMenuList(const Control&);
bool paintSlider(const Control&);
bool paintProgress(const Control&);
bool paintMeter(const Control&);
bool paintColorWell(const Control&);
bool paintFieldset(const Control&);
// The author's outer box-shadow, drawn under a theme-painted control (Blink's BoxPainterBase paints the outer shadow before
// the theme draws; the CSS background and border are what the theme replaces). Painters call it on their themed path only:
// the styled path goes through BoxPainter, which draws the shadow itself.
void paintOuterShadow(const Control&);
// The label of a button-like input or the selected label of a menulist, drawn from the DOM (layout builds no boxes).
void paintButtonLabel(const Control&);

}  // namespace web::paint::forms
