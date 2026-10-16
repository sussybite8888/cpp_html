// Foreign-namespace layout objects (SVG, MathML): factories, their layout algorithm interface and the geometry
// provider CSSOM View and the layout JSON use for objects without CSS fragments (docs/design/layout.md §2, §7, §13).
// Created by w0-layout; owned afterwards by layout-tree (svg-layout-paint and svg-text implement the provider).
#pragma once

#include <memory>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "gfx/geometry.h"
#include "layout/geometry/logical.h"

namespace web::dom {
class Element;
class Text;
}  // namespace web::dom
namespace web::style {
class ComputedStyle;
}

namespace web::layout {

class BlockNode;
class ConstraintSpace;
class LayoutObject;
class LayoutResult;

// The tree builder calls the factory for elements of the namespace, then sets the element's shared computed style
// on the returned object with LayoutObject::setStyle.
using ForeignLayoutFactory = std::unique_ptr<LayoutObject> (*)(dom::Element&, const style::ComputedStyle&);
void registerLayoutObjectFactory(const AtomicString& namespaceURI, ForeignLayoutFactory);
ForeignLayoutFactory layoutObjectFactoryFor(const AtomicString& namespaceURI);

// Layout of a foreign root box (LayoutBox::foreignLayoutAlgorithm()), reached through layoutForeign().
class ForeignLayoutAlgorithm {
 public:
  virtual ~ForeignLayoutAlgorithm() = default;
  virtual RefPtr<const LayoutResult> layout(const BlockNode&, const ConstraintSpace&) = 0;
  virtual MinMaxSizesResult computeMinMaxSizes(const BlockNode&, const ConstraintSpace&, MinMaxSizesType) = 0;
};

class ForeignGeometryProvider {
 public:
  virtual ~ForeignGeometryProvider() = default;
  // Quads in the foreign root's local space (the caller maps them through the geometry mapper). SVG uses the
  // stroke-free object bounding box mapped through the CTM, as Chrome does for getBoundingClientRect.
  virtual std::vector<gfx::DoubleQuad> absoluteQuads(const LayoutObject&) const = 0;
  virtual std::vector<gfx::DoubleQuad> textQuads(const LayoutObject&, const dom::Text&, uint32_t start,
                                                 uint32_t end) const = 0;
};
void registerForeignGeometryProvider(const AtomicString& namespaceURI, ForeignGeometryProvider*);
// The provider for the namespace of the object's element (null when none is registered or the object is anonymous).
ForeignGeometryProvider* foreignGeometryProviderFor(const LayoutObject&);

}  // namespace web::layout
