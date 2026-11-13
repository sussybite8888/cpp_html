// The attribute bindings behind SVGAnimated* (SVG 2 §4.2): parsing the attribute into baseVal, serialising baseVal
// back, and the scalar and object flavours of each IDL type.
#include "svg/dom_types/svg_animated.h"

#include <cmath>

#include "svg/elements/svg_element.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

std::vector<double> numbersOf(const String& text) {
  std::vector<double> n;
  if (text.isNull() || !parseNumberList(text.view(), n)) n.clear();
  return n;
}

}  // namespace

// --- SVGAnimatedBase ---------------------------------------------------------------------------------------------

bool SVGAnimatedBase::observes(const dom::QualifiedName& name) const {
  if (name.localName() != attr_) return false;
  return name.namespaceURI().isNull() || (href_ && name.namespaceURI() == ns_names::kXLink);
}

String SVGAnimatedBase::attributeText() const {
  if (!element_) return String();
  const AtomicString* v = &element_->getAttribute(dom::QualifiedName::attribute(attr_));
  if (href_ && v->isNull()) v = &element_->getAttribute(dom::QualifiedName(AtomicString("xlink"), attr_, ns_names::kXLink));
  return v->isNull() ? String() : v->string();
}

void SVGAnimatedBase::writeAttribute(const String& value) {
  if (!element_) return;
  dom::QualifiedName name = dom::QualifiedName::attribute(attr_);
  if (href_ && !element_->hasAttribute(name) && element_->hasAttribute(dom::QualifiedName(AtomicString("xlink"), attr_, ns_names::kXLink)))
    name = dom::QualifiedName(AtomicString("xlink"), attr_, ns_names::kXLink);
  writing_ = true;
  element_->setAttribute(name, AtomicString(value));
  writing_ = false;
}

// --- object bindings ---------------------------------------------------------------------------------------------

SVGAnimatedLength::SVGAnimatedLength(SVGElement* e, AtomicString attr, SVGLengthMode mode, SVGLengthValue dflt)
    : SVGAnimatedObject(e, std::move(attr), -1, SVGLength::create(dflt, mode), SVGLength::create(dflt, mode)), default_(dflt) {}
RefPtr<SVGAnimatedLength> SVGAnimatedLength::create(SVGElement* e, AtomicString attr, SVGLengthMode mode, SVGLengthValue dflt) {
  RefPtr<SVGAnimatedLength> p = adoptRef(new SVGAnimatedLength(e, std::move(attr), mode, dflt));
  p->resync();
  return p;
}
void SVGAnimatedLength::resync() {
  String text = attributeText();
  SVGLengthValue v;
  base_->assign(!text.isNull() && parseLength(text.view(), v) ? v : default_);
  resyncAnim();
}
void SVGAnimatedLength::resyncAnim() { anim_->assign(base_->specified()); }
void SVGAnimatedLength::setAnimVal(const SVGLength& v) { anim_->assign(v.specified()); }
String SVGAnimatedLength::serialize(const SVGLength& v) const { return serializeLength(v.specified()); }

SVGAnimatedAngle::SVGAnimatedAngle(SVGElement* e, AtomicString attr)
    : SVGAnimatedObject(e, std::move(attr), -1, SVGAngle::create(), SVGAngle::create()) {}
RefPtr<SVGAnimatedAngle> SVGAnimatedAngle::create(SVGElement* e, AtomicString attr) {
  RefPtr<SVGAnimatedAngle> p = adoptRef(new SVGAnimatedAngle(e, std::move(attr)));
  p->resync();
  return p;
}
void SVGAnimatedAngle::resync() {
  String text = attributeText();
  double n = 0;
  SVGAngleType u = SVGAngleType::Unspecified;
  if (text.isNull() || !parseAngle(text.view(), n, u)) n = 0, u = SVGAngleType::Unspecified;  // orient="auto" has no angle
  base_->assign(n, u);
  resyncAnim();
}
void SVGAnimatedAngle::resyncAnim() { anim_->assign(base_->valueInSpecifiedUnits(), base_->unit()); }
void SVGAnimatedAngle::setAnimVal(const SVGAngle& v) { anim_->assign(v.valueInSpecifiedUnits(), v.unit()); }
String SVGAnimatedAngle::serialize(const SVGAngle& v) const { return v.valueAsString(); }

SVGAnimatedRect::SVGAnimatedRect(SVGElement* e, AtomicString attr)
    : SVGAnimatedObject(e, std::move(attr), -1, SVGRect::create(), SVGRect::create()) {}
RefPtr<SVGAnimatedRect> SVGAnimatedRect::create(SVGElement* e, AtomicString attr) {
  RefPtr<SVGAnimatedRect> p = adoptRef(new SVGAnimatedRect(e, std::move(attr)));
  p->resync();
  return p;
}
void SVGAnimatedRect::resync() {
  String text = attributeText();
  gfx::DoubleRect box;
  if (text.isNull() || !parseViewBox(text.view(), box)) box = {};  // an absent or invalid viewBox reads as 0 0 0 0
  base_->setX(box.x);
  base_->setY(box.y);
  base_->setWidth(box.width);
  base_->setHeight(box.height);
  resyncAnim();
}
void SVGAnimatedRect::resyncAnim() {
  anim_->setX(base_->x());
  anim_->setY(base_->y());
  anim_->setWidth(base_->width());
  anim_->setHeight(base_->height());
}
void SVGAnimatedRect::setAnimVal(const SVGRect& v) {
  anim_->setX(v.x());
  anim_->setY(v.y());
  anim_->setWidth(v.width());
  anim_->setHeight(v.height());
}
String SVGAnimatedRect::serialize(const SVGRect& r) const { return serializeViewBox(gfx::DoubleRect(r.x(), r.y(), r.width(), r.height())); }

SVGAnimatedPreserveAspectRatio::SVGAnimatedPreserveAspectRatio(SVGElement* e, AtomicString attr)
    : SVGAnimatedObject(e, std::move(attr), -1, SVGPreserveAspectRatio::create(), SVGPreserveAspectRatio::create()) {}
RefPtr<SVGAnimatedPreserveAspectRatio> SVGAnimatedPreserveAspectRatio::create(SVGElement* e, AtomicString attr) {
  RefPtr<SVGAnimatedPreserveAspectRatio> p = adoptRef(new SVGAnimatedPreserveAspectRatio(e, std::move(attr)));
  p->resync();
  return p;
}
void SVGAnimatedPreserveAspectRatio::resync() {
  String text = attributeText();
  SVGPreserveAspectRatioValue v;
  if (text.isNull() || !parsePreserveAspectRatio(text.view(), v)) v = {};
  base_->assign(v);
  resyncAnim();
}
void SVGAnimatedPreserveAspectRatio::resyncAnim() { anim_->assign(base_->value()); }
void SVGAnimatedPreserveAspectRatio::setAnimVal(const SVGPreserveAspectRatio& v) { anim_->assign(v.value()); }
String SVGAnimatedPreserveAspectRatio::serialize(const SVGPreserveAspectRatio& v) const { return serializePreserveAspectRatio(v.value()); }

SVGAnimatedLengthList::SVGAnimatedLengthList(SVGElement* e, AtomicString attr, SVGLengthMode mode)
    : SVGAnimatedObject(e, std::move(attr), -1, SVGLengthList::create(mode), SVGLengthList::create(mode)) {}
RefPtr<SVGAnimatedLengthList> SVGAnimatedLengthList::create(SVGElement* e, AtomicString attr, SVGLengthMode mode) {
  RefPtr<SVGAnimatedLengthList> p = adoptRef(new SVGAnimatedLengthList(e, std::move(attr), mode));
  p->resync();
  return p;
}
void SVGAnimatedLengthList::resync() {
  base_->setFromString(attributeText());
  resyncAnim();
}
void SVGAnimatedLengthList::resyncAnim() { anim_->setFromString(base_->toString()); }
void SVGAnimatedLengthList::setAnimVal(const SVGLengthList& v) { anim_->setFromString(v.toString()); }
String SVGAnimatedLengthList::serialize(const SVGLengthList& v) const { return v.toString(); }

SVGAnimatedNumberList::SVGAnimatedNumberList(SVGElement* e, AtomicString attr)
    : SVGAnimatedObject(e, std::move(attr), -1, SVGNumberList::create(), SVGNumberList::create()) {}
RefPtr<SVGAnimatedNumberList> SVGAnimatedNumberList::create(SVGElement* e, AtomicString attr) {
  RefPtr<SVGAnimatedNumberList> p = adoptRef(new SVGAnimatedNumberList(e, std::move(attr)));
  p->resync();
  return p;
}
void SVGAnimatedNumberList::resync() {
  base_->setFromString(attributeText());
  resyncAnim();
}
void SVGAnimatedNumberList::resyncAnim() { anim_->setFromString(base_->toString()); }
void SVGAnimatedNumberList::setAnimVal(const SVGNumberList& v) { anim_->setFromString(v.toString()); }
String SVGAnimatedNumberList::serialize(const SVGNumberList& v) const { return v.toString(); }

SVGAnimatedTransformList::SVGAnimatedTransformList(SVGElement* e, AtomicString attr)
    : SVGAnimatedObject(e, std::move(attr), -1, SVGTransformList::create(), SVGTransformList::create()) {}
RefPtr<SVGAnimatedTransformList> SVGAnimatedTransformList::create(SVGElement* e, AtomicString attr) {
  RefPtr<SVGAnimatedTransformList> p = adoptRef(new SVGAnimatedTransformList(e, std::move(attr)));
  p->resync();
  return p;
}
void SVGAnimatedTransformList::resync() {
  base_->setFromString(attributeText());
  resyncAnim();
}
void SVGAnimatedTransformList::resyncAnim() { anim_->setFromString(base_->toString()); }
void SVGAnimatedTransformList::setAnimVal(const SVGTransformList& v) { anim_->setFromString(v.toString()); }
String SVGAnimatedTransformList::serialize(const SVGTransformList& v) const { return v.toString(); }

// --- scalar bindings -----------------------------------------------------------------------------------------------

RefPtr<SVGAnimatedBoolean> SVGAnimatedBoolean::create(SVGElement* e, AtomicString attr, bool dflt) {
  RefPtr<SVGAnimatedBoolean> p = adoptRef(new SVGAnimatedBoolean(e, std::move(attr), dflt));
  p->resync();
  return p;
}
bool SVGAnimatedBoolean::parse(const String& a) const {
  if (a == "true") return true;
  if (a == "false") return false;
  return default_;
}

RefPtr<SVGAnimatedInteger> SVGAnimatedInteger::create(SVGElement* e, AtomicString attr, int slot, int dflt) {
  RefPtr<SVGAnimatedInteger> p = adoptRef(new SVGAnimatedInteger(e, std::move(attr), slot, dflt));
  p->resync();
  return p;
}
int SVGAnimatedInteger::parse(const String& a) const {
  std::vector<double> n = numbersOf(a);
  if (n.empty() || n.size() > (slot_ < 0 ? 1u : 2u)) return default_;
  double v = slot_ == 1 && n.size() == 2 ? n[1] : n[0];
  return std::isfinite(v) && std::fabs(v) < 2147483647.0 ? static_cast<int>(v) : default_;
}
String SVGAnimatedInteger::serialize(int v) const {
  if (slot_ < 0) return String::number(v);
  std::vector<double> cur = numbersOf(attributeText());
  double other = cur.empty() ? default_ : cur.size() == 2 ? cur[slot_ == 0 ? 1 : 0] : cur[0];
  return serializeNumberList(slot_ == 0 ? std::vector<double>{static_cast<double>(v), other} : std::vector<double>{other, static_cast<double>(v)});
}

RefPtr<SVGAnimatedNumber> SVGAnimatedNumber::create(SVGElement* e, AtomicString attr, int slot, double dflt, bool percent) {
  RefPtr<SVGAnimatedNumber> p = adoptRef(new SVGAnimatedNumber(e, std::move(attr), slot, dflt, percent));
  p->resync();
  return p;
}
double SVGAnimatedNumber::parse(const String& a) const {
  if (a.isNull()) return default_;
  double v;
  if (percent_) return parseNumberOrPercentage(a.view(), v) ? v : default_;
  if (slot_ < 0) return parseNumber(a.view(), v) ? v : default_;
  double x, y;
  if (!parseNumberOptionalNumber(a.view(), x, y)) return default_;  // number-optional-number (SVG 1.1 §15)
  return slot_ == 0 ? x : y;
}
String SVGAnimatedNumber::serialize(double v) const {
  if (slot_ < 0) return formatSVGNumber(v);
  double x = default_, y = default_;
  String text = attributeText();
  if (!text.isNull()) parseNumberOptionalNumber(text.view(), x, y);
  return serializeNumberList(slot_ == 0 ? std::vector<double>{v, y} : std::vector<double>{x, v});
}

RefPtr<SVGAnimatedEnumeration> SVGAnimatedEnumeration::create(SVGElement* e, AtomicString attr, const SVGEnumSpec& spec) {
  RefPtr<SVGAnimatedEnumeration> p = adoptRef(new SVGAnimatedEnumeration(e, std::move(attr), spec));
  p->resync();
  return p;
}
unsigned short SVGAnimatedEnumeration::parse(const String& a) const {
  if (spec_->parse) return static_cast<unsigned short>(spec_->parse(a));
  if (!a.isNull())
    for (unsigned i = 0; i < spec_->count; ++i)
      if (a == spec_->names[i]) return static_cast<unsigned short>(i + 1);
  return static_cast<unsigned short>(spec_->dflt);
}
String SVGAnimatedEnumeration::serialize(unsigned short v) const {
  if (spec_->serialize) return spec_->serialize(v, attributeText());
  return spec_->names[v - 1];
}
// SVG 2 §4.2 baseVal setter of SVGAnimatedEnumeration: "SVG_*_UNKNOWN or a value above the last constant: TypeError".
bool SVGAnimatedEnumeration::validate(unsigned short v, ExceptionState& es) const {
  if (v >= 1 && v <= spec_->count) return true;
  es.throwTypeError("The enumeration value provided (" + String::number(static_cast<int>(v)) + ") is out of range (1 - " + String::number(spec_->count) + ").");
  return false;
}

RefPtr<SVGAnimatedString> SVGAnimatedString::create(SVGElement* e, AtomicString attr, bool href) {
  RefPtr<SVGAnimatedString> p = adoptRef(new SVGAnimatedString(e, std::move(attr), href));
  p->resync();
  return p;
}
RefPtr<SVGAnimatedString> SVGAnimatedString::create(const String& value) {
  RefPtr<SVGAnimatedString> p = adoptRef(new SVGAnimatedString(nullptr, AtomicString(), false));
  p->base_ = p->anim_ = value;
  return p;
}

}  // namespace web::svg
