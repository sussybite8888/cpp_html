// Basic shapes and the values built on them (CSS Shapes 1/2, CSS Masking 1, Motion Path 1): BasicShape with its
// geometry, ShapeSource (clip-path, shape-outside, offset-path), the legacy `clip` rectangle and mask layers.
// Owned by props-effects-animation.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "gfx/path.h"
#include "style/style_types.h"

namespace web::style {

class ComputedStyle;
struct ComputedValueContext;

// <coord-box> / <shape-box> (Masking 1 §7.1, Shapes 1 §3.3).
enum class GeometryBox : uint8_t { BorderBox, PaddingBox, ContentBox, MarginBox, FillBox, StrokeBox, ViewBox };

struct ShapeRadius {   // <shape-radius>
  enum class Kind : uint8_t { ClosestSide, FarthestSide, Length } kind = Kind::ClosestSide;
  Length length;
  bool operator==(const ShapeRadius&) const = default;
};

// One shape() command (Shapes 2 §3.2 "shape()").
struct ShapeCommand {
  enum class Kind : uint8_t { Move, Line, HLine, VLine, Curve, Smooth, Arc, Close };
  Kind kind = Kind::Close;
  bool relative = false;                 // `by` instead of `to`
  Length x, y;                           // the end point (hline: x only, vline: y only)
  Length c1x, c1y, c2x, c2y;             // control points: Curve (c1, optional c2) and Smooth (optional c1 as c2)
  bool hasControl1 = false, hasControl2 = false;
  Length rx, ry;                         // Arc radii
  bool clockwise = false, large = false; // Arc flags (cw / large; defaults ccw / small)
  double rotation = 0;                   // Arc `rotate <angle>` (degrees)
  bool operator==(const ShapeCommand&) const = default;
};

struct BasicShape {
  enum class Type : uint8_t { Inset, Circle, Ellipse, Polygon, Path, Shape, Ray };   // rect() / xywh() compute to inset()
  enum class RaySize : uint8_t { ClosestSide, ClosestCorner, FarthestSide, FarthestCorner, Sides };
  Type type = Type::Inset;
  Length edges[4];             // Inset: top right bottom left (rect() and xywh() become insets at computed-value time)
  LengthSize radii[4] = {{Length::fixed(0), Length::fixed(0)}, {Length::fixed(0), Length::fixed(0)},
                         {Length::fixed(0), Length::fixed(0)}, {Length::fixed(0), Length::fixed(0)}};   // Inset `round`: tl tr br bl
  LengthPoint center{Length::percent(50), Length::percent(50)};   // Circle/Ellipse/Ray `at <position>`
  ShapeRadius radius[2];       // Circle: [0]; Ellipse: [0] rx, [1] ry
  bool evenOdd = false;        // Polygon / Path / Shape fill rule
  std::vector<LengthPoint> points;     // Polygon vertices; Shape: points[0] is `from`
  String pathData;             // Path: normalized SVG path data
  std::vector<ShapeCommand> commands;  // Shape
  double angle = 0;            // Ray angle (degrees)
  RaySize raySize = RaySize::ClosestSide;
  bool rayContain = false;
  bool hasCenter = false;      // `at <position>` was written
  bool operator==(const BasicShape&) const = default;

  // The shape's outline in the coordinates of a reference box (CSS Shapes 1 §3.1): percentages resolve against the
  // box, circle/ellipse radii keywords against the distance to the sides from the center. Ray() has no outline (it is a motion path, Motion Path 1 §3) and yields an empty path.
  gfx::Path toPath(const gfx::Rect& reference) const;
  // Chrome's computed-value serialization (lengths absolute, positions as percentages / calc).
  RefPtr<const css::CSSValue> toCSSValue(const ComputedValueContext&) const;
};

// clip-path / shape-outside / offset-path (Masking 1 §5.1, Shapes 1 §2.1, Motion Path 1 §3).
struct ShapeSource {
  enum class Kind : uint8_t { None, Shape, Box, Reference, Image };
  Kind kind = Kind::None;
  std::shared_ptr<const BasicShape> shape;   // Shape (optionally with `box`)
  std::optional<GeometryBox> box;            // Box, or the reference box of a Shape
  String url;                                // Reference (url(#id)): as specified
  AtomicString fragment;                     // Reference: the target id
  RefPtr<StyleImage> image;                  // Image (shape-outside)
  RefPtr<const css::CSSValue> imageValue;    // Image: the computed <image> value
  bool operator==(const ShapeSource&) const;
  RefPtr<const css::CSSValue> toCSSValue(const ComputedValueContext&) const;
};

// The `clip` property's rect(): each edge is auto or a length (CSS Masking 1 §6).
using ClipRect = std::optional<LengthBox>;

// CSS Masking 1 §6.3: the longhands of `mask`, stored per layer (the lists repeat to the image list's length).
enum class MaskMode : uint8_t { MatchSource, Alpha, Luminance };
enum class MaskComposite : uint8_t { Add, Subtract, Intersect, Exclude };
enum class MaskRepeat : uint8_t { Repeat, NoRepeat, Space, Round };
enum class MaskClip : uint8_t { BorderBox, PaddingBox, ContentBox, FillBox, StrokeBox, ViewBox, NoClip };
enum class MaskOrigin : uint8_t { BorderBox, PaddingBox, ContentBox, FillBox, StrokeBox, ViewBox };
struct MaskSize {
  enum class Kind : uint8_t { Auto, Cover, Contain, Lengths } kind = Kind::Auto;
  Length width, height;   // Lengths: auto, length or percentage each
  bool operator==(const MaskSize&) const = default;
};
struct MaskRepeatPair {
  MaskRepeat x = MaskRepeat::Repeat, y = MaskRepeat::Repeat;
  bool operator==(const MaskRepeatPair&) const = default;
};
// The `mask-*` longhands assembled per layer (each longhand is a list of its own; the layer count is the image list's
// and shorter lists repeat, Backgrounds 3 §2.9). Built by maskLayersOf(style).
struct MaskLayer {
  RefPtr<StyleImage> image;                 // null = none; url(#mask) references are Fetched images
  MaskMode mode = MaskMode::MatchSource;
  MaskRepeatPair repeat;
  Length positionX = Length::percent(0), positionY = Length::percent(0);   // edge offsets as percentages / calc
  MaskSize size;
  MaskClip clip = MaskClip::BorderBox;
  MaskOrigin origin = MaskOrigin::BorderBox;
  MaskComposite composite = MaskComposite::Add;
};
std::vector<MaskLayer> maskLayersOf(const ComputedStyle&);

// A list of computed images compared by StyleImage::equals (mask-image).
struct MaskImageList {
  struct Item {
    RefPtr<StyleImage> image;               // null without an image factory, or for none
    RefPtr<const css::CSSValue> value;      // the computed <image> | none (absolute URLs, computed colors)
  };
  std::vector<Item> images;
  bool operator==(const MaskImageList&) const;
};

// offset-position: normal | auto | <position> (Motion Path 1 §3.2).
struct OffsetPosition {
  enum class Kind : uint8_t { Normal, Auto, Position } kind = Kind::Normal;
  LengthPoint position;
  bool operator==(const OffsetPosition&) const = default;
};

// Motion Path 1 §4: offset-rotate.
struct OffsetRotate {
  bool autoRotate = true, reverse = false;
  double angle = 0;   // degrees
  bool operator==(const OffsetRotate&) const = default;
};

}  // namespace web::style
