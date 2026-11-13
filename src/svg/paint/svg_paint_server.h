// SVG paint servers (SVG 2 §14): linear and radial gradients and patterns, with gradientUnits/patternUnits,
// gradientTransform/patternTransform, spreadMethod, href inheritance of attributes and stops/children (§14.2.x
// "href"), patternContentUnits, viewBox and preserveAspectRatio.
//
// A display list records in CSS px under transforms only the raster resolves, while gfx paints are device-space
// (gfx/gradient.h). A server therefore travels as a gfx::Image: SVGPaintServerImage keeps the shape (path plus fill
// rule or stroke) and the server in user space, and at raster time builds the device paint from the canvas transform.
// Pattern tiles are rendered then too, at the device resolution, from a display list recorded in tile space.
#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <variant>

#include "gfx/canvas_ext.h"
#include "gfx/gradient.h"
#include "gfx/image.h"
#include "gfx/path.h"
#include "paint/display_list.h"

namespace web::svg {

class SVGElement;

struct SVGGradientServer {
  gfx::Gradient gradient;               // geometry in gradient space (the units' coordinates); transform unset
  gfx::AffineTransform gradientToUser;  // units transform * gradientTransform
};
// The device-resolution bitmap of one recorded pattern tile, shared by every shape painted with that record, so a
// pattern used by many shapes (or nested in another pattern's tile) is rendered once per device size. Process-wide at
// most kMaxCachedPixels are kept; a tile beyond that is rendered for each draw.
struct SVGServerTileCache {
  static constexpr int64_t kMaxCachedPixels = 8 * 1024 * 1024;
  ~SVGServerTileCache();
  RefPtr<gfx::Bitmap> lookup(int width, int height);
  void store(int width, int height, RefPtr<gfx::Bitmap>);
  static int64_t cachedPixels();

 private:
  std::mutex mutex_;
  int width_ = 0, height_ = 0;
  RefPtr<gfx::Bitmap> bitmap_;
};

struct SVGPatternServer {
  RefPtr<const paint::DisplayList> tile;   // content in tile space, origin at the tile's top left
  gfx::Rect tileRect;                      // in pattern space (x, y, width, height)
  gfx::AffineTransform patternToUser;      // patternTransform
  std::shared_ptr<SVGServerTileCache> cache;   // optional
};
// Device pixels the tiles rendered while one top-level pattern tile renders may use together (nested patterns render
// their tiles inside it); a nested tile beyond the budget paints nothing.
inline constexpr double kMaxNestedTilePixels = 16.0 * 1024 * 1024;
using SVGServer = std::variant<SVGGradientServer, SVGPatternServer>;

// The paint of a shape by a server. The path is in the current (recording) space; `serverToCurrent` maps the
// server's user space into it (identity except under a non-scaling stroke, whose path is pre-transformed).
class SVGPaintServerImage final : public gfx::Image {
 public:
  static RefPtr<SVGPaintServerImage> create(SVGServer server, gfx::Path path, gfx::FillRule rule,
                                            std::optional<gfx::StrokeStyle> stroke, gfx::AffineTransform serverToCurrent);
  gfx::IntrinsicSize intrinsicSize() const override { return {}; }
  void draw(gfx::ExtCanvas& canvas, const gfx::Rect& dest, const gfx::Rect& src, bool smooth, double time) const override;
  // The area it can paint in the current space (the culling and layer bounds of its display item).
  gfx::Rect bounds() const;
  // The device-space paint for a canvas whose current transform is `currentToDevice` (exposed for tests).
  std::optional<gfx::Paint> devicePaint(const gfx::AffineTransform& currentToDevice) const;

 private:
  SVGPaintServerImage(SVGServer s, gfx::Path p, gfx::FillRule r, std::optional<gfx::StrokeStyle> st, gfx::AffineTransform m)
      : server_(std::move(s)), path_(std::move(p)), rule_(r), stroke_(std::move(st)), serverToCurrent_(m) {}
  SVGServer server_;
  gfx::Path path_;
  gfx::FillRule rule_;
  std::optional<gfx::StrokeStyle> stroke_;
  gfx::AffineTransform serverToCurrent_;
};

// The color a single-stop or degenerate gradient paints with (§14.2.2 / §14.2.3: "the color and opacity of the last
// gradient stop"), or what a usable gradient paints.
struct SVGGradientResult {
  std::optional<SVGGradientServer> server;
  std::optional<gfx::Color> solid;
};
// Builds the gradient `element` (linearGradient / radialGradient, followed through href) for a shape whose object
// bounding box is `bbox` and whose percentages refer to `viewport`. Nothing when it cannot paint (no stops,
// objectBoundingBox units with an empty box): the caller falls back as SVG 2 §13.2 says.
SVGGradientResult buildGradient(const SVGElement& element, const gfx::DoubleRect& bbox, const gfx::DoubleSize& viewport);

// The resolved attributes of a <pattern> (§14.3.x, followed through href): the tile in pattern space, the content
// transform (viewBox or patternContentUnits) and the element whose children are the content; nullopt when the
// pattern does not render (zero size, objectBoundingBox units with an empty box, no content element).
struct SVGPatternGeometry {
  gfx::Rect tileRect;
  gfx::AffineTransform contentTransform;   // content user space -> tile space
  gfx::AffineTransform patternToUser;
  const SVGElement* contentElement = nullptr;
};
std::optional<SVGPatternGeometry> resolvePattern(const SVGElement& pattern, const gfx::DoubleRect& bbox, const gfx::DoubleSize& viewport);

}  // namespace web::svg
