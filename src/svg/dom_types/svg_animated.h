// SVGAnimatedX wrappers (SVG 2 §4.2) and the attribute bindings behind them.
//
// Every SVGAnimated* object is bound to one attribute of one element (the element keeps the object, so the IDL
// attribute is [SameObject]): `baseVal` reflects the attribute live in both directions (changing the attribute
// re-reads the value in place; changing the value serialises the attribute), `animVal` is a read-only mirror of
// baseVal that SMIL (svg-smil) overrides through setAnimVal()/clearAnimVal(). The element detaches its bindings
// when it dies, so an animated object kept alive by script never touches a dead element.
#pragma once

#include <type_traits>
#include <vector>

#include "dom/qualified_name.h"
#include "svg/dom_types/svg_lists.h"

namespace web::svg {

class SVGElement;

// An enumerated attribute (SVG 2 §4.2 SVGAnimatedEnumeration): names[i] is the keyword of the IDL value i + 1; value 0
// is SVG_*_UNKNOWN. `parse`/`serialize` replace the keyword table for attributes with a richer grammar
// (marker `orient`).
struct SVGEnumSpec {
  const char* const* names;
  unsigned count;
  unsigned dflt;  // the value of an absent or invalid attribute
  unsigned (*parse)(const String& attribute) = nullptr;
  String (*serialize)(unsigned value, const String& current) = nullptr;
};

class SVGAnimatedBase : public RefCounted<SVGAnimatedBase>, public SVGValueOwner {
 public:
  ~SVGAnimatedBase() override = default;
  void detach() { element_ = nullptr; }
  SVGElement* contextElement() const override { return element_; }
  // Does this binding read the attribute `attr` (null namespace, or xlink for the href bindings) component `slot`?
  bool binds(const AtomicString& attr, int slot) const { return attr_ == attr && slot_ == slot; }
  bool observes(const dom::QualifiedName& name) const;
  // Re-reads the attribute into the base value (and the animVal while it is not animated).
  virtual void resync() = 0;
  // Called by the element while it writes `attr_` for another binding: skip the echo.
  bool isWriting() const { return writing_; }

 protected:
  SVGAnimatedBase(SVGElement* element, AtomicString attr, int slot, bool href = false)
      : element_(element), attr_(std::move(attr)), slot_(slot), href_(href) {}
  String attributeText() const;  // null String when the attribute is absent
  void writeAttribute(const String& value);
  // The read-only owner of animVal objects.
  struct ReadOnlyOwner final : SVGValueOwner {
    SVGAnimatedBase* binding = nullptr;
    void valueChanged() override {}
    bool valuesReadOnly() const override { return true; }
    SVGElement* contextElement() const override { return binding ? binding->element_ : nullptr; }
  };
  SVGElement* element_;
  AtomicString attr_;
  int slot_;
  bool href_;  // SVGURIReference: `href`, falling back to xlink:href (SVG 2 §6.7)
  bool writing_ = false;
  ReadOnlyOwner animOwner_;
};

// --- object-valued bindings: baseVal and animVal are SVGLength, SVGAngle, a list, ... -------------------------------

template <class V>
class SVGAnimatedObject : public SVGAnimatedBase {
 public:
  RefPtr<V> baseVal() const { return base_; }
  RefPtr<V> animVal() const { return anim_; }
  // SMIL: the animated value (svg-smil); clearAnimVal() returns to the base value.
  virtual void setAnimVal(const V& v) = 0;
  void clearAnimVal() { resyncAnim(); }
  void valueChanged() override {
    writeAttribute(serialize(*base_));
    resyncAnim();
  }
  ~SVGAnimatedObject() override {
    if constexpr (kOwnsValues) {
      if (base_) base_->setOwner(nullptr);
      if (anim_) anim_->setOwner(nullptr);
    }
  }

 protected:
  SVGAnimatedObject(SVGElement* e, AtomicString attr, int slot, RefPtr<V> base, RefPtr<V> anim)
      : SVGAnimatedBase(e, std::move(attr), slot), base_(std::move(base)), anim_(std::move(anim)) {
    animOwner_.binding = this;
    if constexpr (kOwnsValues) {
      base_->setOwner(this);
      anim_->setOwner(&animOwner_);
    }
  }
  // SVGRect is a DOMRect, which has no owner hook: its baseVal follows the attribute but script writes do not reach it.
  static constexpr bool kOwnsValues = std::is_base_of_v<SVGValue, V>;
  virtual String serialize(const V&) const = 0;
  virtual void resyncAnim() = 0;
  RefPtr<V> base_, anim_;
};

// The members every object-valued class implements (svg_animated.cpp): re-reading the attribute, the SMIL override
// and serialisation of the base value.
#define SVG_ANIMATED_OBJECT_MEMBERS(V)           \
 public:                                         \
  void resync() override;                        \
  void setAnimVal(const V& v) override;          \
                                                 \
 private:                                        \
  String serialize(const V&) const override;     \
  void resyncAnim() override

class SVGAnimatedLength final : public SVGAnimatedObject<SVGLength>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedLength> create(SVGElement* e, AtomicString attr, SVGLengthMode mode, SVGLengthValue dflt);
  SVG_ANIMATED_OBJECT_MEMBERS(SVGLength);
  SVGAnimatedLength(SVGElement* e, AtomicString attr, SVGLengthMode mode, SVGLengthValue dflt);

 private:
  SVGLengthValue default_;
};

class SVGAnimatedAngle final : public SVGAnimatedObject<SVGAngle>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedAngle> create(SVGElement* e, AtomicString attr);
  SVG_ANIMATED_OBJECT_MEMBERS(SVGAngle);
  SVGAnimatedAngle(SVGElement* e, AtomicString attr);
};

// viewBox. The rect is a DOMRect (SVGRect is an alias), which has no owner: script writes to baseVal do not reach
// the attribute (a recorded gap); the attribute drives the rect.
class SVGAnimatedRect final : public SVGAnimatedObject<SVGRect>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedRect> create(SVGElement* e, AtomicString attr);
  SVG_ANIMATED_OBJECT_MEMBERS(SVGRect);
  SVGAnimatedRect(SVGElement* e, AtomicString attr);
};

class SVGAnimatedPreserveAspectRatio final : public SVGAnimatedObject<SVGPreserveAspectRatio>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedPreserveAspectRatio> create(SVGElement* e, AtomicString attr);
  SVG_ANIMATED_OBJECT_MEMBERS(SVGPreserveAspectRatio);
  SVGAnimatedPreserveAspectRatio(SVGElement* e, AtomicString attr);
};

class SVGAnimatedLengthList final : public SVGAnimatedObject<SVGLengthList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedLengthList> create(SVGElement* e, AtomicString attr, SVGLengthMode mode);
  SVG_ANIMATED_OBJECT_MEMBERS(SVGLengthList);
  SVGAnimatedLengthList(SVGElement* e, AtomicString attr, SVGLengthMode mode);
};

class SVGAnimatedNumberList final : public SVGAnimatedObject<SVGNumberList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedNumberList> create(SVGElement* e, AtomicString attr);
  SVG_ANIMATED_OBJECT_MEMBERS(SVGNumberList);
  SVGAnimatedNumberList(SVGElement* e, AtomicString attr);
};

class SVGAnimatedTransformList final : public SVGAnimatedObject<SVGTransformList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedTransformList> create(SVGElement* e, AtomicString attr);
  SVG_ANIMATED_OBJECT_MEMBERS(SVGTransformList);
  SVGAnimatedTransformList(SVGElement* e, AtomicString attr);
};

#undef SVG_ANIMATED_OBJECT_MEMBERS

// A list that SVG exposes directly rather than through an SVGAnimated* wrapper (`points`, `systemLanguage`,
// `requiredExtensions`): the same live binding without a script-visible class.
template <class L>
class SVGListBinding final : public SVGAnimatedObject<L> {
 public:
  static RefPtr<SVGListBinding> create(SVGElement* e, AtomicString attr, RefPtr<L> base, RefPtr<L> anim) {
    return adoptRef(new SVGListBinding(e, std::move(attr), std::move(base), std::move(anim)));
  }
  void resync() override {
    String text = this->attributeText();
    this->base_->setFromString(text);
    resyncAnim();
  }
  void setAnimVal(const L& v) override { this->anim_->setFromString(v.toString()); }

 private:
  SVGListBinding(SVGElement* e, AtomicString attr, RefPtr<L> base, RefPtr<L> anim)
      : SVGAnimatedObject<L>(e, std::move(attr), 0, std::move(base), std::move(anim)) {}
  String serialize(const L& l) const override { return l.toString(); }
  void resyncAnim() override { this->anim_->setFromString(this->base_->toString()); }
};

// --- scalar bindings: baseVal and animVal are plain values ---------------------------------------------------------

template <class T>
class SVGAnimatedScalar : public SVGAnimatedBase {
 public:
  T baseVal() const { return base_; }
  T animVal() const { return anim_; }
  // IDL `baseVal` setter: writes the attribute (SVG 2 §4.2). Enumerations throw TypeError outside their range.
  void setBaseVal(T v, ExceptionState& es) {
    if (!validate(v, es)) return;
    base_ = anim_ = v;
    writeAttribute(serialize(v));
  }
  void setAnimVal(T v) { anim_ = std::move(v); }  // SMIL
  void clearAnimVal() { anim_ = base_; }
  void valueChanged() override {}
  void resync() override { base_ = anim_ = parse(attributeText()); }

 protected:
  SVGAnimatedScalar(SVGElement* e, AtomicString attr, int slot, bool href = false)
      : SVGAnimatedBase(e, std::move(attr), slot, href) {}
  virtual T parse(const String& attribute) const = 0;
  virtual String serialize(T) const = 0;
  virtual bool validate(T, ExceptionState&) const { return true; }
  T base_{}, anim_{};
};

class SVGAnimatedBoolean final : public SVGAnimatedScalar<bool>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedBoolean> create(SVGElement* e, AtomicString attr, bool dflt);
  SVGAnimatedBoolean(SVGElement* e, AtomicString attr, bool dflt) : SVGAnimatedScalar(e, std::move(attr), -1), default_(dflt) {}

 private:
  bool parse(const String&) const override;
  String serialize(bool v) const override { return v ? "true" : "false"; }
  bool default_ = false;
};

// `slot` -1: the whole attribute is one integer; 0 and 1: the first or second number of a number-optional-number
// attribute (feConvolveMatrix order -> orderX/orderY, SVG 1.1 §15.14).
class SVGAnimatedInteger final : public SVGAnimatedScalar<int>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedInteger> create(SVGElement* e, AtomicString attr, int slot, int dflt);
  SVGAnimatedInteger(SVGElement* e, AtomicString attr, int slot, int dflt) : SVGAnimatedScalar(e, std::move(attr), slot), default_(dflt) {}

 private:
  int parse(const String&) const override;
  String serialize(int v) const override;
  int default_ = 0;
};

// `percent`: the stop `offset` grammar (a percentage is a fraction).
class SVGAnimatedNumber final : public SVGAnimatedScalar<double>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedNumber> create(SVGElement* e, AtomicString attr, int slot, double dflt, bool percent = false);
  SVGAnimatedNumber(SVGElement* e, AtomicString attr, int slot, double dflt, bool percent)
      : SVGAnimatedScalar(e, std::move(attr), slot), default_(dflt), percent_(percent) {}

 private:
  double parse(const String&) const override;
  String serialize(double v) const override;
  double default_ = 0;
  bool percent_ = false;
};

class SVGAnimatedEnumeration final : public SVGAnimatedScalar<unsigned short>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedEnumeration> create(SVGElement* e, AtomicString attr, const SVGEnumSpec& spec);
  SVGAnimatedEnumeration(SVGElement* e, AtomicString attr, const SVGEnumSpec& spec)
      : SVGAnimatedScalar(e, std::move(attr), -1), spec_(&spec) {}

 private:
  unsigned short parse(const String&) const override;
  String serialize(unsigned short v) const override;
  bool validate(unsigned short v, ExceptionState& es) const override;
  const SVGEnumSpec* spec_ = nullptr;
};

class SVGAnimatedString final : public SVGAnimatedScalar<String>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAnimatedString> create(SVGElement* e, AtomicString attr, bool href = false);
  // A free-standing value (SVGElement.className of a detached element, tests).
  static RefPtr<SVGAnimatedString> create(const String& value);
  SVGAnimatedString(SVGElement* e, AtomicString attr, bool href) : SVGAnimatedScalar(e, std::move(attr), -1, href) {}

 private:
  String parse(const String& a) const override { return a.isNull() ? String::emptyString() : a; }
  String serialize(String v) const override { return v; }
};

}  // namespace web::svg
