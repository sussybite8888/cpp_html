// SVGAnimatedX wrappers (SVG 2 §4.2): baseVal reflects the attribute, animVal the SMIL result. Wave 0 holds both
// values and keeps animVal equal to baseVal; svg-dom ties baseVal to the attribute and svg-smil drives animVal.
#pragma once

#include "svg/dom_types/svg_lists.h"

namespace web::svg {

template <typename V>
class SVGAnimatedValue {
 public:
  const V& baseVal() const { return base_; }
  void setBaseVal(V v) {
    base_ = v;
    anim_ = std::move(v);
  }
  const V& animVal() const { return anim_; }
  // Called by SMIL; clearing the animation restores the base value.
  void setAnimVal(V v) { anim_ = std::move(v); }
  void clearAnimVal() { anim_ = base_; }

 protected:
  explicit SVGAnimatedValue(V v) : base_(v), anim_(v) {}

 private:
  V base_, anim_;
};

#define SVG_DEFINE_ANIMATED(Name, Value)                                                                     \
  class Name final : public SVGAnimatedValue<Value>, public RefCounted<Name>, public ScriptWrappable {        \
    DEFINE_WRAPPERTYPEINFO();                                                                                 \
                                                                                                              \
   public:                                                                                                    \
    static RefPtr<Name> create(Value v) { return adoptRef(new Name(std::move(v))); }                          \
                                                                                                              \
   private:                                                                                                   \
    explicit Name(Value v) : SVGAnimatedValue<Value>(std::move(v)) {}                                         \
  }

SVG_DEFINE_ANIMATED(SVGAnimatedBoolean, bool);
SVG_DEFINE_ANIMATED(SVGAnimatedEnumeration, unsigned short);
SVG_DEFINE_ANIMATED(SVGAnimatedInteger, int);
SVG_DEFINE_ANIMATED(SVGAnimatedNumber, double);
SVG_DEFINE_ANIMATED(SVGAnimatedString, String);
SVG_DEFINE_ANIMATED(SVGAnimatedLength, RefPtr<SVGLength>);
SVG_DEFINE_ANIMATED(SVGAnimatedAngle, RefPtr<SVGAngle>);
SVG_DEFINE_ANIMATED(SVGAnimatedLengthList, RefPtr<SVGLengthList>);
SVG_DEFINE_ANIMATED(SVGAnimatedNumberList, RefPtr<SVGNumberList>);
SVG_DEFINE_ANIMATED(SVGAnimatedRect, RefPtr<SVGRect>);
SVG_DEFINE_ANIMATED(SVGAnimatedPreserveAspectRatio, RefPtr<SVGPreserveAspectRatio>);
SVG_DEFINE_ANIMATED(SVGAnimatedTransformList, RefPtr<SVGTransformList>);

#undef SVG_DEFINE_ANIMATED

}  // namespace web::svg
