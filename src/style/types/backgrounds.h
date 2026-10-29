// Value types of the backgrounds property group: background layers (CSS Backgrounds 3 §2), border images (§6), box shadows (§7),
// corner shapes (CSS Borders 4 §5) and the helpers paint-box-decorations reads them through. Created by w0-style; owned by
// props-backgrounds-borders.
#pragma once

#include <cstdint>
#include <vector>

#include "gfx/canvas_ext.h"
#include "style/style_types.h"

namespace web::style {

class StyleResolverState;

namespace builder {
// A <position> component as a Length (Backgrounds 3 §3.6, Blink ConvertPositionComponent): keywords become percentages, an edge
// offset from `right` / `bottom` becomes `calc(100% - offset)`. Also used for object-position and gradient centers.
Length convertPositionComponent(StyleResolverState&, const css::CSSValue&);
}  // namespace builder

// --- background layers (Backgrounds 3 §2.1-§2.10, Compositing 1 §3.1) -----------------------------------------------------
// Every background longhand is a list; layer i of a property takes item (i % size) (Backgrounds 3 §2: "repeated as necessary"),
// an empty list is the initial value, and the number of layers is the number of background-image items (at least one).
enum class FillRepeat : uint8_t { Repeat, NoRepeat, Space, Round };
struct FillRepeatXY {
  FillRepeat x = FillRepeat::Repeat, y = FillRepeat::Repeat;
  bool operator==(const FillRepeatXY&) const = default;
};
enum class FillBox : uint8_t { Border, Padding, Content, Text, BorderArea };  // origin: first three; clip: all
enum class FillAttachment : uint8_t { Scroll, Fixed, Local };

// background-size (Backgrounds 3 §2.9): `auto` is Length::autoLength().
struct FillSize {
  enum class Type : uint8_t { Size, Contain, Cover };
  Type type = Type::Size;
  Length width, height;
  bool operator==(const FillSize&) const = default;
};

// background-image: null entries are `none`; equality compares the images (StyleImage::equals).
struct ImageList {
  std::vector<RefPtr<StyleImage>> items;
  bool operator==(const ImageList& other) const;
};

// One resolved layer (what paint draws, bottom layer last as in the property values).
struct FillLayer {
  RefPtr<StyleImage> image;
  Length positionX = Length::percent(0), positionY = Length::percent(0);
  FillSize size;
  FillRepeatXY repeat;
  FillAttachment attachment = FillAttachment::Scroll;
  FillBox origin = FillBox::Padding, clip = FillBox::Border;
  gfx::BlendMode blend = gfx::BlendMode::Normal;
};

// --- border-image / -webkit-mask-box-image (Backgrounds 3 §6) -----------------------------------------------------------
// border-image-slice: four <number> | <percentage> (percentages as Length::percent) plus `fill`.
struct ImageSlice {
  Length top = Length::percent(100), right = Length::percent(100), bottom = Length::percent(100), left = Length::percent(100);
  bool fill = false;
  static ImageSlice zeroFill() { return {Length::fixed(0), Length::fixed(0), Length::fixed(0), Length::fixed(0), true}; }  // -webkit-mask-box-image
  bool operator==(const ImageSlice&) const = default;
};
// One side of border-image-width / -outset: a multiple of the border width (number), a length-percentage, or auto (width only).
struct ImageEdge {
  enum class Type : uint8_t { Number, Length, Auto };
  Type type = Type::Number;
  float number = 1;
  Length length;
  bool operator==(const ImageEdge&) const = default;
};
struct ImageEdges {
  ImageEdge top, right, bottom, left;
  static ImageEdges autos() {  // -webkit-mask-box-image-width
    ImageEdge e;
    e.type = ImageEdge::Type::Auto;
    return {e, e, e, e};
  }
  static ImageEdges numbers(float n) {  // four multiples of the border width
    ImageEdge e;
    e.number = n;
    return {e, e, e, e};
  }
  bool operator==(const ImageEdges&) const = default;
};
enum class ImageRepeat : uint8_t { Stretch, Repeat, Round, Space };
struct ImageRepeatXY {
  ImageRepeat x = ImageRepeat::Stretch, y = ImageRepeat::Stretch;
  bool operator==(const ImageRepeatXY&) const = default;
};

// --- box-shadow (Backgrounds 3 §7.1) --------------------------------------------------------------------------------------
struct ShadowData {
  float x = 0, y = 0, blur = 0, spread = 0;  // px (zoom applied)
  StyleColor color;                          // currentcolor by default
  bool inset = false;
  bool operator==(const ShadowData&) const = default;
};
using ShadowList = std::vector<ShadowData>;

// corner-*-shape (CSS Borders 4 §5.2): the exponent k of superellipse(k); round = 1, bevel = 0, scoop = -1, notch = -infinity,
// square = infinity, squircle = 2.
constexpr float kCornerRound = 1, kCornerBevel = 0, kCornerScoop = -1, kCornerSquircle = 2;

// The layers of a style, bottom layer last: layer i of every property per the cycling rule above.
std::vector<FillLayer> backgroundLayers(const ComputedStyle&);
size_t backgroundLayerCount(const ComputedStyle&);

// image-rendering and image-orientation (inherited) are stored generically; paint reads them through these.
enum class ImageRenderingMode : uint8_t { Auto, CrispEdges, Pixelated, OptimizeContrast };
ImageRenderingMode imageRenderingMode(const ComputedStyle&);
bool imageOrientationFromImage(const ComputedStyle&);  // from-image (the initial value) vs none

// The StyleImageFactory (style/types/image.cpp) is installed by the first call of this; backgrounds_builder.cpp calls it
// before creating images, so no static initializer is needed in a static library.
void ensureStyleImageFactory();

}  // namespace web::style
