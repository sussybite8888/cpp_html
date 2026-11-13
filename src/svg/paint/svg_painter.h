// SVGPainter: records the SVG rendering model (SVG 2 §5-§15, CSS Masking 1, Compositing 1) as display items
// (docs/design/svg.md §4). The walk goes over the flat tree from an outermost svg (use instances included), carrying
// the transform from user space to the target builder's space and the active clips (viewport overflow clips and
// clip-path regions) in target space. DisplayListBuilder::beginLayer unwinds painter-local saves, so every draw
// re-establishes its clips and transform inside its own Save/Restore, which keeps effect groups (opacity, masks,
// blending) correct at any nesting.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "gfx/path.h"
#include "paint/display_list.h"
#include "style/computed_style.h"

namespace web::paint {
class PaintContext;
class PropertyTrees;
}

namespace web::svg {

class SVGElement;

struct SVGClip {
  gfx::Path path;                 // target space
  gfx::FillRule rule = gfx::FillRule::NonZero;
  std::optional<gfx::Rect> rect;  // an axis-aligned rectangle (cheaper clip)
};

struct SVGPaintState {
  gfx::AffineTransform ctm;        // current user space -> target space
  std::vector<SVGClip> clips;
  // SVG 2 §13.3 context-fill / context-stroke: the element whose fill and stroke a marker's content (or a use
  // instance) refers to, with its bounding box.
  const SVGElement* context = nullptr;
  int depth = 0;
};

struct SVGPaintTarget {
  paint::DisplayListBuilder* builder = nullptr;
  // How masks record their content lists (paint-core's convention: in the masked layer's transform node).
  const paint::PropertyTrees* trees = nullptr;
  uint32_t plane = 0;
  uint32_t transformNode = 0;
  double animationTime = 0;
  // The CSS paint context of the main walk, for foreignObject content (CSS boxes); null in resource recordings.
  paint::PaintContext* context = nullptr;
};

struct SVGServerTileCache;

// What one paint of an outermost svg shares with every mask, pattern and marker recording nested in it: the work
// budget, which counts painted elements and the expansion of every reused record, the resource instances recorded,
// and the records of pattern tiles and marker contents for reuse (Blink caches a resource's content record the same
// way, which keeps nested references linear instead of exponential).
struct SVGPaintShared {
  struct Record {
    RefPtr<const paint::DisplayList> list;
    std::shared_ptr<SVGServerTileCache> tiles;   // patterns: the rasterized tile, shared by every use of the record
    size_t weight = 1;                           // the work the record expands to when it is drawn
  };
  // (resource element, context element, the geometry the content was recorded for)
  using Key = std::tuple<const void*, const void*, std::array<double, 10>>;
  size_t work = 0;
  size_t instances = 0;
  double maskArea = 0;   // CSS px² of the mask layers recorded (each is rasterized as its own layer)
  std::map<Key, Record> records;
};

class SVGPainter {
 public:
  explicit SVGPainter(SVGPaintTarget target);
  // A painter recording resource content for `parent`, sharing its budget, its records and its cycle guard.
  SVGPainter(SVGPaintTarget target, const SVGPainter& parent);
  // Paints the children of an outermost svg (or of any container) under `state`.
  void paintChildren(const dom::Element& container, const SVGPaintState& state);
  void paintElement(const SVGElement& element, const SVGPaintState& state);
  // Paints `outline` with SVG fill/stroke semantics for `style` (used for shapes and by svg-text).
  void paintOutline(const SVGElement& element, const style::ComputedStyle& style, const gfx::Path& outline,
                    const gfx::DoubleRect& bbox, const SVGPaintState& state, bool markers);
  // Runs `fn` with `state`'s clips applied and `transform` as the builder's current transform. With `localBounds` (what
  // fn draws, in the space of `transform`), rectangle clips that contain it are left out, and with nothing left to
  // apply no save is recorded: each clip and save costs the raster a coverage mask copy of the canvas.
  void withState(const SVGPaintState& state, const gfx::AffineTransform& transform, const std::function<void()>& fn,
                 const std::optional<gfx::Rect>& localBounds = std::nullopt);
  // Records the content of a <mask> for an element with bounding box `bbox` into `builder` under `ctm`; false when
  // `mask` cannot be used (not a mask, a reference cycle).
  bool recordMask(const SVGElement& mask, const gfx::DoubleRect& bbox, const gfx::AffineTransform& ctm, paint::DisplayListBuilder& builder);

  // Rendered elements of the main walk (not resource content) painted without a layout object: an element inserted
  // where the tree builder cannot reach (straight into the outermost svg). The caller asks for a layout, which
  // reconciles the objects (LayoutSVGRoot's algorithm), so CSSOM View finds them from the next frame on.
  bool missingLayoutObjects() const { return missingObjects_ > 0; }

  static constexpr int kMaxDepth = 256;
  // Per outermost svg, nested resource recordings included: painted elements plus the expansion of reused records;
  // beyond it the rest is not painted.
  static constexpr size_t kMaxElements = 1000000;
  // Mask, pattern-tile and marker-content recordings per outermost svg (hostile nesting multiplies them).
  static constexpr size_t kMaxResourceInstances = 10000;
  // The area of the mask layers recorded inside other resources' content, per outermost svg (CSS px², each region
  // clamped to the svg's size): the raster cost of a mask is its layer's area, so hostile fan-outs of large nested masks
  // stop here (about 20 window-sized layers). Masks in the main walk are not charged: they do not fan out.
  static constexpr double kMaxMaskArea = 2.5e7;
  size_t work() const { return shared_->work; }
  size_t resourceInstances() const { return shared_->instances; }

 private:
  struct Resolved {
    enum class Kind : uint8_t { None, Color, Server } kind = Kind::None;
    gfx::Color color;
    const SVGElement* server = nullptr;
    const SVGElement* paintSource = nullptr;   // the element whose style named the server (context paints: the context)
  };
  Resolved resolvePaint(const style::SVGPaint& paint, const style::ComputedStyle& style, const SVGElement& element,
                        const SVGPaintState& state, bool fill, int contextDepth = 0);
  void paintShapeLayer(const SVGElement& element, const style::ComputedStyle& style, const gfx::Path& path,
                       const gfx::DoubleRect& bbox, const SVGPaintState& state, bool fill);
  void drawWithServer(const SVGElement& referencing, const SVGElement& server, const gfx::DoubleRect& bbox, const gfx::Path& path, gfx::FillRule rule,
                      const std::optional<gfx::StrokeStyle>& stroke, float opacity, const SVGPaintState& state,
                      const gfx::AffineTransform& serverToCurrent, const gfx::AffineTransform& drawTransform);
  void paintMarkers(const SVGElement& element, const style::ComputedStyle& style, const gfx::Path& path,
                    const gfx::DoubleRect& bbox, const SVGPaintState& state);
  void paintImage(const SVGElement& element, const style::ComputedStyle& style, const SVGPaintState& state);
  void paintText(const SVGElement& element, const style::ComputedStyle& style, const SVGPaintState& state);
  std::optional<paint::LayerParams> effectLayer(const SVGElement& element, const style::ComputedStyle& style,
                                                const SVGPaintState& state, const std::function<gfx::DoubleRect()>& bbox);
  void paintForeignObject(const SVGElement& element, const style::ComputedStyle& style, const SVGPaintState& state);
  bool enterResource(const dom::Element& resource);
  void leaveResource(const dom::Element& resource);
  // Room for one more resource recording (counted); false once the paint has used up its instances or work.
  bool takeInstance();

  SVGPaintTarget target_;
  std::vector<const dom::Element*> resources_;   // patterns, masks and markers being recorded (cycle guard)
  std::shared_ptr<SVGPaintShared> shared_;
  size_t missingObjects_ = 0;
};

// Composes the clips of `outlines` (user space of `ctm`) onto a state.
void addClipOutline(SVGPaintState& state, const gfx::Path& userPath, gfx::FillRule rule, const gfx::AffineTransform& ctm);
void addClipRect(SVGPaintState& state, const gfx::Rect& userRect, const gfx::AffineTransform& ctm);

}  // namespace web::svg
