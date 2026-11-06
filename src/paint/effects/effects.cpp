// Effect nodes and their raster parameters (docs/design/paint.md §4 Effects).
#include "paint/effects/effects.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "layout/layout_object.h"
#include "paint/foreign_paint.h"
#include "style/computed_style.h"
#include "style/types/filters.h"

namespace web::paint {

namespace {

// Deviation: blur radii beyond this are capped. At this radius a blur is already uniform across any layer a page can show,
// and the surface must hold 3 sigma on every side (Skia caps its blur sigma similarly, at 532).
constexpr float kMaxFilterSigma = 256;

gfx::BlendMode blendModeFor(style::EBlendMode m) {
  using S = style::EBlendMode;
  using G = gfx::BlendMode;
  switch (m) {
    case S::Normal: return G::Normal;
    case S::Multiply: return G::Multiply;
    case S::Screen: return G::Screen;
    case S::Overlay: return G::Overlay;
    case S::Darken: return G::Darken;
    case S::Lighten: return G::Lighten;
    case S::ColorDodge: return G::ColorDodge;
    case S::ColorBurn: return G::ColorBurn;
    case S::HardLight: return G::HardLight;
    case S::SoftLight: return G::SoftLight;
    case S::Difference: return G::Difference;
    case S::Exclusion: return G::Exclusion;
    case S::Hue: return G::Hue;
    case S::Saturation: return G::Saturation;
    case S::Color: return G::Color;
    case S::Luminosity: return G::Luminosity;
    case S::PlusLighter: return G::PlusLighter;
    case S::PlusDarker: return G::Normal;   // gfx has no plus-darker (Compositing 2 only names it for -webkit- compat)
  }
  return G::Normal;
}

bool chainMovesPixels(const gfx::FilterChain& chain) {
  for (const gfx::FilterOp& op : chain)
    if (op.kind == gfx::FilterOp::Kind::Blur || op.kind == gfx::FilterOp::Kind::DropShadow || op.kind == gfx::FilterOp::Kind::Reference)
      return true;
  return false;
}

}  // namespace

bool styleHasMaskImage(const style::ComputedStyle& s) {
  for (const style::MaskImageList::Item& item : s.maskImage().images) {
    if (item.image) return true;
    if (item.value && !item.value->isKeyword(css::Keyword::None)) return true;
  }
  return false;
}

// Everything here also makes a stacking context (ARCHITECTURE.md §10): CSS Color 4 §4.2 opacity, Filter Effects 1 §5 and 2 §3,
// Compositing 1 §3.1, CSS Masking 1 §5-§7, Chrome's -webkit-box-reflect. `isolation: isolate` alone is not an effect: it only
// needs a group when something inside blends (PaintLayer::needsIsolation).
bool styleHasEffects(const style::ComputedStyle& s) {
  return s.opacity() < 1 || !s.filter().empty() || !s.backdropFilter().empty() || s.mixBlendMode() != style::EBlendMode::Normal ||
         s.clipPath().kind != style::ShapeSource::Kind::None || styleHasMaskImage(s) || s.webkitMaskBoxImageSource() || !s.boxReflect().none;
}

gfx::FilterChain filterChainFor(const style::FilterOperations& operations, const layout::LayoutObject& object) {
  gfx::FilterChain chain;
  const style::ComputedStyle& s = object.style();
  const gfx::Color current = s.visitedDependentColor(css::PropertyId::Color);
  for (const style::FilterOperation& f : operations.operations()) {
    gfx::FilterOp op;
    using T = style::FilterOperation::Type;
    using K = gfx::FilterOp::Kind;
    op.amount = static_cast<float>(f.amount);
    switch (f.type) {
      case T::Blur: op.kind = K::Blur; op.amount = std::min(op.amount, kMaxFilterSigma); break;   // sigma = the length (§6)
      case T::Brightness: op.kind = K::Brightness; break;
      case T::Contrast: op.kind = K::Contrast; break;
      case T::Grayscale: op.kind = K::Grayscale; break;
      case T::HueRotate: op.kind = K::HueRotate; op.amount = static_cast<float>(f.amount * std::numbers::pi / 180); break;
      case T::Invert: op.kind = K::Invert; break;
      case T::Opacity: op.kind = K::Opacity; break;
      case T::Saturate: op.kind = K::Saturate; break;
      case T::Sepia: op.kind = K::Sepia; break;
      case T::DropShadow:
        op.kind = K::DropShadow;
        // Filter Effects 1 §6: the third length is the standard deviation. Measured against Chrome 156: drop-shadow(... 4px)
        // has the profile of blur(4px), not the r / 2 of paint.md's table, which holds for box-shadow and text-shadow.
        op.amount = std::min(f.blur, kMaxFilterSigma);
        op.offset = gfx::Point(f.dx, f.dy);
        op.color = f.color.resolve(current);
        break;
      case T::Reference: {
        // §5 filter: url(): a reference with no resource behind it is ignored; svg answers through its ForeignPainter.
        ForeignPainter* svg = foreignPainterFor(svgNamespace());
        std::shared_ptr<const gfx::BitmapFilter> filter = svg ? svg->filterFor(object, f.fragment) : nullptr;
        if (!filter) continue;
        op.kind = K::Reference;
        op.reference = std::move(filter);
        break;
      }
    }
    chain.push_back(std::move(op));
  }
  return chain;
}

void scaleFilterChain(gfx::FilterChain& chain, float scaleX, float scaleY) {
  const float mean = (std::fabs(scaleX) + std::fabs(scaleY)) / 2;
  for (gfx::FilterOp& op : chain) {
    if (op.kind == gfx::FilterOp::Kind::Blur) {
      op.amount *= mean;
    } else if (op.kind == gfx::FilterOp::Kind::DropShadow) {
      op.amount *= mean;
      op.offset = gfx::Point(op.offset.x * scaleX, op.offset.y * scaleY);
    }
  }
}

std::optional<EffectNode> effectNodeFor(const layout::LayoutObject& object, uint32_t parent, uint32_t transform, uint32_t outputClip,
                                        bool isolate, layout::PhysicalOffset paintOffset) {
  const style::ComputedStyle& s = object.style();
  if (!styleHasEffects(s) && !isolate) return std::nullopt;
  EffectNode node;
  node.parent = parent;
  node.transform = transform;
  node.outputClip = outputClip;
  node.opacity = std::clamp(s.opacity(), 0.0f, 1.0f);
  node.blend = blendModeFor(s.mixBlendMode());
  node.isolates = isolate;
  node.filters = filterChainFor(s.filter(), object);
  node.backdropFilters = filterChainFor(s.backdropFilter(), object);
  node.movesPixels = chainMovesPixels(node.filters);
  if (std::optional<ClipPathShape> shape = clipPathFor(object, paintOffset)) {
    node.clipPath = std::move(shape->path);
    node.clipRule = shape->rule;
  }
  node.hasMask = styleHasMaskImage(s) || s.webkitMaskBoxImageSource();
  node.hasReflection = !s.boxReflect().none && object.isBox();
  return node;
}

LayerParams layerParamsFor(const EffectNode& e) {
  LayerParams p;
  p.opacity = e.opacity;
  p.blend = e.blend;
  p.isolate = e.isolates;
  p.filters = e.filters;
  p.backdropFilters = e.backdropFilters;
  p.mask = e.mask;
  p.clipRule = e.clipRule;
  for (const gfx::FilterOp& op : e.filters)
    if (op.kind == gfx::FilterOp::Kind::Reference) p.keepWhenEmpty = true;   // a filter can paint from nothing (feFlood)
  return p;
}

}  // namespace web::paint
