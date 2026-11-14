// Hand-written Web Animations bindings (Web Animations 1 §6, Web Animations 2 §6, Scroll-driven Animations 1 §2-§3):
// the members whose arguments or results are dictionaries and `object` keyframes ("process a keyframes argument",
// getKeyframes(), the timing dictionaries), the constructors with optional-but-not-defaulted arguments, and the
// DocumentTimeline interface (custom so that its installer can also define DocumentOrShadowRoot.getAnimations():
// claiming that mixin from a manifest would take dom.idl's members away from Document's own claim).
#include <algorithm>
#include <cmath>
#include <limits>

#include "bindings/support/support.h"
#include "css/om/property_value_set.h"
#include "css/parser/parser_context.h"
#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "dom/shadow_root.h"
#include "generated/bindings/wrapper_types.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#include "style/animation/animation_bindings.h"
#include "style/animation/interpolation.h"
#include "style/style_engine.h"

namespace web::bindings {

using style::Animation;
using style::AnimationEffect;
using style::AnimationEngine;
using style::AnimationTimeline;
using style::CompositeOperation;
using style::EffectTiming;
using style::FillMode;
using style::Keyframe;
using style::KeyframeEffect;
using style::PlaybackDirection;

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

JSValue fail(JSContext* ctx, ExceptionState& es, const char* prefix) {
  support::prefixException(es, prefix);
  return js::throwException(ctx, es);
}

// One property read of a dictionary or keyframe object (undefined when absent; JS exceptions captured).
JSValue getProp(JSContext* ctx, JSValueConst object, const char* name, ExceptionState& es) {
  if (es.hadException() || !JS_IsObject(object)) return JS_UNDEFINED;
  JSValue v = JS_GetPropertyStr(ctx, object, name);
  if (JS_IsException(v)) {
    js::capturePendingException(ctx, es);
    return JS_UNDEFINED;
  }
  return v;
}

// --- enums -----------------------------------------------------------------------------------------------------------

template <class E>
std::optional<E> enumFrom(const String& s, std::initializer_list<std::pair<const char*, E>> table) {
  std::string u = s.toUtf8();
  for (const auto& [name, value] : table)
    if (u == name) return value;
  return std::nullopt;
}

std::optional<FillMode> fillFrom(const String& s) {
  return enumFrom<FillMode>(s, {{"none", FillMode::None}, {"forwards", FillMode::Forwards}, {"backwards", FillMode::Backwards},
                                {"both", FillMode::Both}, {"auto", FillMode::Auto}});
}
const char* fillName(FillMode f) {
  switch (f) {
    case FillMode::None: return "none";
    case FillMode::Forwards: return "forwards";
    case FillMode::Backwards: return "backwards";
    case FillMode::Both: return "both";
    case FillMode::Auto: return "auto";
  }
  return "auto";
}
std::optional<PlaybackDirection> directionFrom(const String& s) {
  return enumFrom<PlaybackDirection>(s, {{"normal", PlaybackDirection::Normal}, {"reverse", PlaybackDirection::Reverse},
                                         {"alternate", PlaybackDirection::Alternate},
                                         {"alternate-reverse", PlaybackDirection::AlternateReverse}});
}
const char* directionName(PlaybackDirection d) {
  switch (d) {
    case PlaybackDirection::Normal: return "normal";
    case PlaybackDirection::Reverse: return "reverse";
    case PlaybackDirection::Alternate: return "alternate";
    case PlaybackDirection::AlternateReverse: return "alternate-reverse";
  }
  return "normal";
}
std::optional<CompositeOperation> compositeFrom(const String& s, bool allowAuto) {
  auto r = enumFrom<CompositeOperation>(s, {{"replace", CompositeOperation::Replace}, {"add", CompositeOperation::Add},
                                            {"accumulate", CompositeOperation::Accumulate}, {"auto", CompositeOperation::Auto}});
  if (r == CompositeOperation::Auto && !allowAuto) return std::nullopt;
  return r;
}
const char* compositeName(CompositeOperation c) {
  switch (c) {
    case CompositeOperation::Replace: return "replace";
    case CompositeOperation::Add: return "add";
    case CompositeOperation::Accumulate: return "accumulate";
    case CompositeOperation::Auto: return "auto";
  }
  return "auto";
}

void invalidEnum(ExceptionState& es, const String& value, const char* type) {
  es.throwTypeError(String("The provided value '") + value + String("' is not a valid enum value of type ") + String(type) +
                    String("."));
}

// --- property names (CSSOM §6.7.1 IDL attribute names; Web Animations 1 §6.? "animation property name") -------------

std::string camelCase(std::string_view dashed) {
  std::string out;
  bool up = false;
  for (size_t i = 0; i < dashed.size(); ++i) {
    char c = dashed[i];
    if (c == '-') {
      up = !out.empty() || i > 0;
      if (i == 0) up = false;
      continue;
    }
    out += up ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
    up = false;
  }
  return out;
}

// "property name to IDL attribute name": float -> cssFloat, offset -> cssOffset, custom properties as they are.
String attributeNameOf(const style::PropertyKey& p) {
  if (p.id == css::PropertyId::Variable) return p.custom.string();
  std::string name(css::cssomPropertyName(p.id));
  if (name == "float") return String("cssFloat");
  if (name == "offset") return String("cssOffset");
  return String::fromUtf8(camelCase(name));
}

// "IDL attribute name to animation property name": the property for a keyframe member name (null: not one).
std::optional<style::PropertyKey> propertyOfAttribute(const std::string& name) {
  if (name.size() > 2 && name[0] == '-' && name[1] == '-') return style::PropertyKey{css::PropertyId::Variable, AtomicString(String::fromUtf8(name))};
  if (name == "cssFloat") return style::PropertyKey{css::propertyIdFromName(std::string_view("float")), AtomicString()};
  if (name == "cssOffset") return style::PropertyKey{css::propertyIdFromName(std::string_view("offset")), AtomicString()};
  if (name == "float" || name == "offset") return std::nullopt;
  std::string dashed;
  for (char c : name) {
    if (c == '-') return std::nullopt;   // attribute names are camel-case
    if (std::isupper(static_cast<unsigned char>(c))) {
      dashed += '-';
      dashed += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else {
      dashed += c;
    }
  }
  if (dashed.rfind("webkit-", 0) == 0) dashed = "-" + dashed;
  css::PropertyId id = css::propertyIdFromName(std::string_view(dashed));
  if (id == css::PropertyId::Invalid || id == css::PropertyId::Variable || !css::isEnabled(id) || css::isInternal(id))
    return std::nullopt;
  // Shorthands count when a longhand is animatable.
  if (css::isShorthand(id)) {
    for (css::PropertyId l : css::longhandsOf(id))
      if (style::animation::isAnimatable({l, AtomicString()})) return style::PropertyKey{id, AtomicString()};
    return std::nullopt;
  }
  if (!style::animation::isAnimatable({id, AtomicString()})) return std::nullopt;
  return style::PropertyKey{id, AtomicString()};
}

// Parses `text` for a keyframe property: the longhands, or nothing when the value is invalid (ignored, §6.? step 4).
std::vector<css::CSSPropertyValue> parseKeyframeValue(const style::PropertyKey& p, const String& text) {
  css::ParserContext ctx;
  RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
  if (!set->setFromString(p.id, p.custom, text.view(), false, ctx)) return {};
  std::vector<css::CSSPropertyValue> out;
  for (size_t i = 0; i < set->size(); ++i) {
    const css::CSSPropertyValue& v = set->at(i);
    if (style::animation::isAnimatable({v.id, v.customName})) out.push_back(v);
  }
  return out;
}

// --- process a keyframes argument (Web Animations 1 §6.? "processing a keyframes argument") -------------------------

struct KeyframeInput {
  std::vector<std::optional<double>> offsets;   // one value, or a list in the property-indexed form
  bool offsetsIsList = false;
  std::vector<String> easings;
  std::vector<String> composites;
  struct Property {
    std::string attribute;
    style::PropertyKey key;
    std::vector<String> values;
  };
  std::vector<Property> properties;
};

bool isIterable(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  if (!JS_IsObject(v)) return false;
  return support::hasIteratorMethod(ctx, v, es) > 0;
}

std::vector<String> stringOrList(JSContext* ctx, JSValueConst v, bool allowLists, bool& isList, ExceptionState& es) {
  isList = false;
  if (allowLists && isIterable(ctx, v, es)) {
    isList = true;
    return js::toSequence<String>(ctx, v, [](JSContext* c, JSValueConst e, ExceptionState& s) { return js::toDOMString(c, e, s); }, es);
  }
  if (es.hadException()) return {};
  return {js::toDOMString(ctx, v, es)};
}

std::optional<double> nullableDouble(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  if (JS_IsNull(v) || JS_IsUndefined(v)) return std::nullopt;
  return js::toDouble(ctx, v, true, es);
}

// "process a keyframe-like object" with the allow-lists flag.
KeyframeInput processKeyframeLike(JSContext* ctx, JSValueConst object, bool allowLists, ExceptionState& es) {
  KeyframeInput in;
  if (JS_IsNull(object) || JS_IsUndefined(object)) return in;
  // The BaseKeyframe / BasePropertyIndexedKeyframe members in lexicographic order: composite, easing, offset.
  {
    JSValue v = getProp(ctx, object, "composite", es);
    if (!JS_IsUndefined(v) && !es.hadException()) {
      bool list;
      in.composites = stringOrList(ctx, v, allowLists, list, es);
    } else if (!allowLists) {
      in.composites = {String("auto")};
    }
    JS_FreeValue(ctx, v);
  }
  {
    JSValue v = getProp(ctx, object, "easing", es);
    if (!JS_IsUndefined(v) && !es.hadException()) {
      bool list;
      in.easings = stringOrList(ctx, v, allowLists, list, es);
    } else if (!allowLists) {
      in.easings = {String("linear")};
    }
    JS_FreeValue(ctx, v);
  }
  {
    JSValue v = getProp(ctx, object, "offset", es);
    if (!JS_IsUndefined(v) && !es.hadException()) {
      if (allowLists && isIterable(ctx, v, es)) {
        in.offsetsIsList = true;
        in.offsets = js::toSequence<std::optional<double>>(ctx, v, &nullableDouble, es);
      } else if (!es.hadException()) {
        in.offsets = {nullableDouble(ctx, v, es)};
      }
    } else if (!allowLists) {
      in.offsets = {std::nullopt};
    }
    JS_FreeValue(ctx, v);
  }
  if (es.hadException()) return in;
  // The animatable properties among the object's own enumerable string keys, in code point order.
  JSPropertyEnum* tab = nullptr;
  uint32_t len = 0;
  if (JS_GetOwnPropertyNames(ctx, &tab, &len, object, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
    js::capturePendingException(ctx, es);
    return in;
  }
  std::vector<std::pair<std::string, style::PropertyKey>> names;
  for (uint32_t i = 0; i < len; ++i) {
    const char* s = JS_AtomToCString(ctx, tab[i].atom);
    if (s) {
      std::string n(s);
      JS_FreeCString(ctx, s);
      if (n == "offset" || n == "easing" || n == "composite") continue;
      if (std::optional<style::PropertyKey> k = propertyOfAttribute(n)) names.push_back({n, *k});
    }
  }
  for (uint32_t i = 0; i < len; ++i) JS_FreeAtom(ctx, tab[i].atom);
  js_free(ctx, tab);
  std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (const auto& [name, key] : names) {
    JSValue v = getProp(ctx, object, name.c_str(), es);
    if (es.hadException()) {
      JS_FreeValue(ctx, v);
      break;
    }
    bool list;
    std::vector<String> values = stringOrList(ctx, v, allowLists, list, es);
    JS_FreeValue(ctx, v);
    if (es.hadException()) break;
    in.properties.push_back({name, key, std::move(values)});
  }
  return in;
}

void addProperty(Keyframe& k, const KeyframeInput::Property& p, const String& value) {
  k.specified.push_back({String::fromUtf8(p.attribute), value});
  for (css::CSSPropertyValue& v : parseKeyframeValue(p.key, value)) {
    auto it = std::find_if(k.properties.begin(), k.properties.end(),
                           [&](const css::CSSPropertyValue& x) { return x.id == v.id && x.customName == v.customName; });
    // A longhand given directly wins over the same longhand from a shorthand (Web Animations 1 §5.3.? "expand").
    if (it == k.properties.end()) k.properties.push_back(v);
    else if (!css::isShorthand(p.key.id)) *it = v;
  }
}

bool applyEasingAndComposite(Keyframe& k, const String& easing, const String& composite, ExceptionState& es) {
  k.easing = style::parseEasing(easing);
  if (!k.easing) {
    es.throwTypeError(String("'") + easing + String("' is not a valid value for easing"));
    return false;
  }
  std::optional<CompositeOperation> c = compositeFrom(composite, true);
  if (!c) {
    invalidEnum(es, composite, "CompositeOperationOrAuto");
    return false;
  }
  k.composite = *c;
  return true;
}

// §5.3.3 "compute missing keyframe offsets".
void computeMissingOffsets(std::vector<Keyframe>& frames) {
  if (frames.empty()) return;
  for (Keyframe& k : frames) k.computedOffset = k.offset.value_or(-1);
  if (frames.size() > 1 && !frames.front().offset) frames.front().computedOffset = 0;
  if (!frames.back().offset) frames.back().computedOffset = 1;
  size_t prev = 0;
  for (size_t i = 1; i < frames.size(); ++i) {
    if (frames[i].computedOffset < 0) continue;
    const double a = frames[prev].computedOffset, b = frames[i].computedOffset;
    for (size_t j = prev + 1; j < i; ++j) frames[j].computedOffset = a + (b - a) * double(j - prev) / double(i - prev);
    prev = i;
  }
}

std::vector<Keyframe> processKeyframes(JSContext* ctx, JSValueConst object, ExceptionState& es) {
  std::vector<Keyframe> out;
  if (JS_IsNull(object) || JS_IsUndefined(object)) return out;
  if (!JS_IsObject(object)) {
    es.throwTypeError(String("parameter 2 is not of type 'object'."));
    return out;
  }
  const int iterable = support::hasIteratorMethod(ctx, object, es);
  if (es.hadException()) return out;
  if (iterable > 0) {
    // Array form: one keyframe per element.
    struct Data {
      std::vector<Keyframe>* out;
      ExceptionState* es;
    } data{&out, &es};
    js::iterate(
        ctx, object,
        [](JSContext* c, JSValueConst element, void* p) {
          auto* d = static_cast<Data*>(p);
          if (!JS_IsObject(element) && !JS_IsNull(element) && !JS_IsUndefined(element)) {
            d->es->throwTypeError(String("Keyframes must be objects, or null or undefined."));
            return false;
          }
          KeyframeInput in = processKeyframeLike(c, element, false, *d->es);
          if (d->es->hadException()) return false;
          Keyframe k;
          k.offset = in.offsets.empty() ? std::nullopt : in.offsets[0];
          if (k.offset && (*k.offset < 0 || *k.offset > 1)) {
            d->es->throwTypeError(String("Offsets must be null or in the range [0,1]."));
            return false;
          }
          if (!applyEasingAndComposite(k, in.easings.empty() ? String("linear") : in.easings[0],
                                       in.composites.empty() ? String("auto") : in.composites[0], *d->es))
            return false;
          for (const auto& prop : in.properties) addProperty(k, prop, prop.values.empty() ? String::emptyString() : prop.values[0]);
          d->out->push_back(std::move(k));
          return true;
        },
        &data, es);
    if (es.hadException()) return {};
    // Offsets must be loosely sorted.
    double last = -kInf;
    for (const Keyframe& k : out) {
      if (!k.offset) continue;
      if (*k.offset < last) {
        es.throwTypeError(String("Offsets must be monotonically non-decreasing."));
        return {};
      }
      last = *k.offset;
    }
  } else {
    // Property-indexed form.
    KeyframeInput in = processKeyframeLike(ctx, object, true, es);
    if (es.hadException()) return out;
    struct PK {
      double computed;
      const KeyframeInput::Property* prop;
      String value;
    };
    std::vector<PK> per;
    for (const auto& prop : in.properties) {
      const size_t n = prop.values.size();
      for (size_t i = 0; i < n; ++i) per.push_back({n == 1 ? 1.0 : double(i) / double(n - 1), &prop, prop.values[i]});
    }
    std::stable_sort(per.begin(), per.end(), [](const PK& a, const PK& b) { return a.computed < b.computed; });
    for (const PK& p : per) {
      if (out.empty() || out.back().computedOffset != p.computed) {
        Keyframe k;
        k.computedOffset = p.computed;
        out.push_back(std::move(k));
      }
      addProperty(out.back(), *p.prop, p.value);
    }
    for (size_t i = 0; i < in.offsets.size() && i < out.size(); ++i) {
      out[i].offset = in.offsets[i];
      if (out[i].offset && (*out[i].offset < 0 || *out[i].offset > 1)) {
        es.throwTypeError(String("Offsets must be null or in the range [0,1]."));
        return {};
      }
    }
    std::vector<String> easings = in.easings.empty() ? std::vector<String>{String("linear")} : in.easings;
    for (const String& e : easings) {
      if (!style::parseEasing(e)) {
        es.throwTypeError(String("'") + e + String("' is not a valid value for easing"));
        return {};
      }
    }
    for (size_t i = 0; i < out.size(); ++i) {
      const String composite = in.composites.empty() ? String("auto") : in.composites[i % in.composites.size()];
      if (!applyEasingAndComposite(out[i], easings[i % easings.size()], composite, es)) return {};
    }
    double last = -kInf;
    for (const Keyframe& k : out) {
      if (!k.offset) continue;
      if (*k.offset < last) {
        es.throwTypeError(String("Offsets must be monotonically non-decreasing."));
        return {};
      }
      last = *k.offset;
    }
  }
  computeMissingOffsets(out);
  return out;
}

// --- timing dictionaries (Web Animations 1 §6.5.? "update the timing properties of an animation effect") -----------

struct TimingInput {
  std::optional<double> delay, endDelay, iterationStart, iterations;
  bool durationGiven = false;
  std::optional<double> duration;   // nullopt with durationGiven: auto
  std::optional<FillMode> fill;
  std::optional<PlaybackDirection> direction;
  std::optional<String> easing;
  RefPtr<const style::TimingFunction> parsedEasing;
};

// Reads the EffectTiming / OptionalEffectTiming members (lexicographic order) and validates them.
void readTiming(JSContext* ctx, JSValueConst dict, TimingInput& t, ExceptionState& es) {
  JSValue v = getProp(ctx, dict, "delay", es);
  if (!JS_IsUndefined(v)) t.delay = js::toDouble(ctx, v, true, es);
  JS_FreeValue(ctx, v);
  v = getProp(ctx, dict, "direction", es);
  if (!JS_IsUndefined(v) && !es.hadException()) {
    String s = js::toDOMString(ctx, v, es);
    if (!es.hadException() && !(t.direction = directionFrom(s))) invalidEnum(es, s, "PlaybackDirection");
  }
  JS_FreeValue(ctx, v);
  v = getProp(ctx, dict, "duration", es);
  if (!JS_IsUndefined(v) && !es.hadException()) {
    t.durationGiven = true;
    if (JS_IsNumber(v)) {
      double d = js::toDouble(ctx, v, false, es);
      if (std::isnan(d) || d < 0) es.throwTypeError(String("duration must be non-negative or auto"));
      else t.duration = d;
    } else {
      String s = js::toDOMString(ctx, v, es);
      if (!es.hadException() && s.toUtf8() != "auto") es.throwTypeError(String("duration must be non-negative or auto"));
    }
  }
  JS_FreeValue(ctx, v);
  v = getProp(ctx, dict, "easing", es);
  if (!JS_IsUndefined(v) && !es.hadException()) t.easing = js::toDOMString(ctx, v, es);
  JS_FreeValue(ctx, v);
  v = getProp(ctx, dict, "endDelay", es);
  if (!JS_IsUndefined(v) && !es.hadException()) t.endDelay = js::toDouble(ctx, v, true, es);
  JS_FreeValue(ctx, v);
  v = getProp(ctx, dict, "fill", es);
  if (!JS_IsUndefined(v) && !es.hadException()) {
    String s = js::toDOMString(ctx, v, es);
    if (!es.hadException() && !(t.fill = fillFrom(s))) invalidEnum(es, s, "FillMode");
  }
  JS_FreeValue(ctx, v);
  v = getProp(ctx, dict, "iterationStart", es);
  if (!JS_IsUndefined(v) && !es.hadException()) t.iterationStart = js::toDouble(ctx, v, true, es);
  JS_FreeValue(ctx, v);
  v = getProp(ctx, dict, "iterations", es);
  if (!JS_IsUndefined(v) && !es.hadException()) t.iterations = js::toDouble(ctx, v, false, es);
  JS_FreeValue(ctx, v);
  if (es.hadException()) return;
  if (t.iterationStart && *t.iterationStart < 0) return es.throwTypeError(String("iterationStart must be non-negative"));
  if (t.iterations && (std::isnan(*t.iterations) || *t.iterations < 0))
    return es.throwTypeError(String("iterationCount must be non-negative"));
  if (t.easing) {
    t.parsedEasing = style::parseEasing(*t.easing);
    if (!t.parsedEasing) es.throwTypeError(String("'") + *t.easing + String("' is not a valid value for easing"));
  }
}

void applyTiming(const TimingInput& in, EffectTiming& t) {
  if (in.delay) t.delay = *in.delay;
  if (in.endDelay) t.endDelay = *in.endDelay;
  if (in.iterationStart) t.iterationStart = *in.iterationStart;
  if (in.iterations) t.iterations = *in.iterations;
  if (in.durationGiven) t.duration = in.duration;
  if (in.fill) t.fill = *in.fill;
  if (in.direction) t.direction = *in.direction;
  if (in.parsedEasing) t.easing = in.parsedEasing;
}

struct EffectOptions {
  EffectTiming timing;
  CompositeOperation composite = CompositeOperation::Replace;
  std::optional<String> pseudoElement;
  String id = String::emptyString();
  bool timelineGiven = false;
  AnimationTimeline* timeline = nullptr;
};

// (unrestricted double or KeyframeEffectOptions / KeyframeAnimationOptions).
EffectOptions readEffectOptions(JSContext* ctx, JSValueConst v, bool animationOptions, ExceptionState& es) {
  EffectOptions o;
  o.timing.easing = style::linearEasing();
  if (JS_IsUndefined(v) || JS_IsNull(v)) return o;
  if (!JS_IsObject(v)) {
    double d = js::toDouble(ctx, v, false, es);
    if (es.hadException()) return o;
    if (std::isnan(d) || d < 0) {
      es.throwTypeError(String("duration must be non-negative or auto"));
      return o;
    }
    o.timing.duration = d;
    return o;
  }
  TimingInput t;
  readTiming(ctx, v, t, es);
  if (es.hadException()) return o;
  applyTiming(t, o.timing);
  JSValue x = getProp(ctx, v, "composite", es);
  if (!JS_IsUndefined(x) && !es.hadException()) {
    String s = js::toDOMString(ctx, x, es);
    std::optional<CompositeOperation> c = compositeFrom(s, false);
    if (!es.hadException() && !c) invalidEnum(es, s, "CompositeOperation");
    else if (c) o.composite = *c;
  }
  JS_FreeValue(ctx, x);
  x = getProp(ctx, v, "pseudoElement", es);
  if (!JS_IsUndefined(x) && !JS_IsNull(x) && !es.hadException()) o.pseudoElement = js::toDOMString(ctx, x, es);
  JS_FreeValue(ctx, x);
  if (animationOptions) {
    x = getProp(ctx, v, "id", es);
    if (!JS_IsUndefined(x) && !es.hadException()) o.id = js::toDOMString(ctx, x, es);
    JS_FreeValue(ctx, x);
    x = getProp(ctx, v, "timeline", es);
    if (!JS_IsUndefined(x) && !es.hadException()) {
      o.timelineGiven = true;
      if (!JS_IsNull(x)) {
        o.timeline = static_cast<AnimationTimeline*>(support::unwrapInterface(ctx, x, &kAnimationTimelineWrapperTypeInfo));
        if (!o.timeline) es.throwTypeError(String("Failed to read the 'timeline' property: The provided value is not of type 'AnimationTimeline'."));
      }
    }
    JS_FreeValue(ctx, x);
  }
  return o;
}

RefPtr<KeyframeEffect> makeEffect(dom::Element* target, std::vector<Keyframe> frames, const EffectOptions& o, ExceptionState& es) {
  auto effect = makeRef<KeyframeEffect>(target, dom::PseudoId::None, std::move(frames), o.timing);
  effect->setComposite(o.composite);
  if (o.pseudoElement) effect->setPseudoElement(o.pseudoElement, es);
  return effect;
}

void setNumber(JSContext* ctx, JSValue obj, const char* name, double v) { JS_SetPropertyStr(ctx, obj, name, JS_NewFloat64(ctx, v)); }
void setString(JSContext* ctx, JSValue obj, const char* name, const String& v) { JS_SetPropertyStr(ctx, obj, name, js::newString(ctx, v)); }
void setNullable(JSContext* ctx, JSValue obj, const char* name, std::optional<double> v) {
  JS_SetPropertyStr(ctx, obj, name, v ? JS_NewFloat64(ctx, *v) : JS_NULL);
}

// The EffectTiming members of getTiming() / getComputedTiming() in Chrome's order.
void timingMembers(JSContext* ctx, JSValue obj, const EffectTiming& t, bool computed, double computedDuration, FillMode fill) {
  setNumber(ctx, obj, "delay", t.delay);
  setString(ctx, obj, "direction", String(directionName(t.direction)));
  if (computed || t.duration) setNumber(ctx, obj, "duration", computed ? computedDuration : *t.duration);
  else setString(ctx, obj, "duration", String("auto"));
  setString(ctx, obj, "easing", style::serializeEasing(t.easing.get()));
  setNumber(ctx, obj, "endDelay", t.endDelay);
  setString(ctx, obj, "fill", String(fillName(fill)));
  setNumber(ctx, obj, "iterationStart", t.iterationStart);
  setNumber(ctx, obj, "iterations", t.iterations);
}

dom::Document* documentOf(JSContext* ctx) { return support::executionContext(ctx).responsibleDocument(); }

JSValue animationsToJS(JSContext* ctx, JSValueConst thisVal, const std::vector<RefPtr<Animation>>& list) {
  js::Realm& realm = support::relevantRealm(ctx, thisVal);
  JSValue array = JS_NewArray(ctx);
  uint32_t i = 0;
  for (const auto& a : list) JS_SetPropertyUint32(ctx, array, i++, js::toJS(realm, a.get()));
  return array;
}

// --- DocumentTimeline (custom interface) and DocumentOrShadowRoot.getAnimations ------------------------------------

JSValue documentTimelineCtor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "DocumentTimeline");
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to construct 'DocumentTimeline': ";
  double origin = 0;
  JSValueConst options = support::arg(argc, argv, 0);
  if (!JS_IsUndefined(options) && !JS_IsNull(options) && !JS_IsObject(options)) {
    es.throwTypeError(String("The provided value is not of type 'DocumentTimelineOptions'."));
    return fail(ctx, es, prefix);
  }
  JSValue v = getProp(ctx, options, "originTime", es);
  if (!JS_IsUndefined(v) && !es.hadException()) origin = js::toDouble(ctx, v, true, es);
  JS_FreeValue(ctx, v);
  if (es.hadException()) return fail(ctx, es, prefix);
  dom::Document* document = documentOf(ctx);
  if (!document) return support::throwIllegalConstructor(ctx);
  AnimationEngine* engine = AnimationEngine::from(*document);
  RefPtr<style::DocumentTimeline> t =
      makeRef<style::DocumentTimeline>(engine, origin, engine ? &engine->documentTimeline() : &AnimationEngine::timelineFor(*document));
  return support::constructed(ctx, newTarget, kDocumentTimelineWrapperTypeInfo, t);
}

JSValue documentOrShadowRootGetAnimations(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  dom::Document* document = nullptr;
  dom::ShadowRoot* shadow = nullptr;
  if (auto* d = support::unwrapInterface(ctx, thisVal, &kDocumentWrapperTypeInfo)) document = static_cast<dom::Document*>(d);
  else if (auto* s = support::unwrapInterface(ctx, thisVal, &kShadowRootWrapperTypeInfo)) shadow = static_cast<dom::ShadowRoot*>(s);
  if (!document && !shadow) return js::throwIllegalInvocation(ctx);
  dom::Document& doc = document ? *document : shadow->document();
  AnimationEngine* engine = AnimationEngine::from(doc);   // created first: its creation restyles every element
  doc.updateStyleAndLayoutIfNeeded();   // pending style changes create, update or cancel CSS animations first
  std::vector<RefPtr<Animation>> list;
  if (engine) {
    list = engine->getAnimations(doc);
    if (shadow) {
      // Animations whose target is in this shadow tree (Web Animations 1 §6.? DocumentOrShadowRoot.getAnimations).
      list.erase(std::remove_if(list.begin(), list.end(),
                                [&](const RefPtr<Animation>& a) {
                                  dom::Element* t = a->effectTarget();
                                  return !t || &t->treeScope() != static_cast<dom::TreeScope*>(shadow);
                                }),
                 list.end());
    } else {
      list.erase(std::remove_if(list.begin(), list.end(),
                                [&](const RefPtr<Animation>& a) {
                                  dom::Element* t = a->effectTarget();
                                  return !t || &t->treeScope() != static_cast<dom::TreeScope*>(&doc);
                                }),
                 list.end());
    }
  }
  return animationsToJS(ctx, thisVal, list);
}

void dtInstallPrototype(js::Realm&, JSValue) {}

void dtInstallInterface(js::Realm& realm, JSValue global) {
  JSContext* ctx = js::context(realm);
  JSValue object = support::createInterfaceObject(realm, kDocumentTimelineWrapperTypeInfo, "DocumentTimeline", 0, &documentTimelineCtor);
  support::defineHidden(ctx, global, "DocumentTimeline", JS_DupValue(ctx, object));
  JS_FreeValue(ctx, object);
  static const JSCFunctionListEntry kGetAnimations = JS_CFUNC_DEF2("getAnimations", 0, documentOrShadowRootGetAnimations, JS_PROP_C_W_E);
  for (const js::WrapperTypeInfo* info : {&kDocumentWrapperTypeInfo, &kShadowRootWrapperTypeInfo}) {
    JSValue proto = js::prototypeFor(realm, *info);
    JS_SetPropertyFunctionList(ctx, proto, &kGetAnimations, 1);
    JS_FreeValue(ctx, proto);
  }
}

ScriptWrappable* dtToNative(void* opaque) { return static_cast<ScriptWrappable*>(opaque); }

}  // namespace

extern const js::WrapperTypeInfo kDocumentTimelineWrapperTypeInfo = {
    .interfaceName = "DocumentTimeline",
    .parent = &kAnimationTimelineWrapperTypeInfo,
    .installPrototype = &dtInstallPrototype,
    .installInterface = &dtInstallInterface,
    .installUnforgeable = nullptr,
    .toNative = &dtToNative,
    .exotic = nullptr,
    .call = nullptr,
    .exposureMask = 1,
    .sameObjectSlotCount = 0,
    .serializable = nullptr,
    .isNode = false,
    .isGlobal = false,
    .isLegacyPlatformObject = false,
    .isActive = false,
};

void registerDocumentTimeline() {
  style::DocumentTimeline::kWrapperTypeKey.info = &kDocumentTimelineWrapperTypeInfo;
  js::registerWrapperTypeInfo(kDocumentTimelineWrapperTypeInfo);
}

void installDocumentTimeline(js::Realm& realm) {
  if (!support::exposedIn(realm, 1, false)) return;
  kDocumentTimelineWrapperTypeInfo.installInterface(realm, js::global(realm));
}

namespace custom {

// new Animation(effect, timeline): an absent timeline is the document's; null is no timeline.
JSValue Animation_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "Animation");
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to construct 'Animation': ";
  AnimationEffect* effect = nullptr;
  JSValueConst e = support::arg(argc, argv, 0);
  if (!JS_IsUndefined(e) && !JS_IsNull(e)) {
    effect = static_cast<AnimationEffect*>(support::unwrapInterface(ctx, e, &kAnimationEffectWrapperTypeInfo));
    if (!effect) {
      es.throwTypeError(String("parameter 1 is not of type 'AnimationEffect'."));
      return fail(ctx, es, prefix);
    }
  }
  dom::Document* document = documentOf(ctx);
  if (!document) return support::throwIllegalConstructor(ctx);
  AnimationTimeline* timeline = nullptr;
  JSValueConst t = support::arg(argc, argv, 1);
  if (argc < 2 || JS_IsUndefined(t)) {
    timeline = &AnimationEngine::timelineFor(*document);
  } else if (!JS_IsNull(t)) {
    timeline = static_cast<AnimationTimeline*>(support::unwrapInterface(ctx, t, &kAnimationTimelineWrapperTypeInfo));
    if (!timeline) {
      es.throwTypeError(String("parameter 2 is not of type 'AnimationTimeline'."));
      return fail(ctx, es, prefix);
    }
  }
  RefPtr<Animation> a = Animation::create(*document, effect, timeline);
  return support::constructed(ctx, newTarget, kAnimationWrapperTypeInfo, a);
}

// new ScrollTimeline({source, axis}): an absent source is the document's scrolling element.
JSValue ScrollTimeline_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "ScrollTimeline");
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to construct 'ScrollTimeline': ";
  JSValueConst options = support::arg(argc, argv, 0);
  dom::Document* document = documentOf(ctx);
  if (!document) return support::throwIllegalConstructor(ctx);
  // Members in lexicographic order: axis, source.
  style::Axis axis = style::Axis::Block;
  JSValue v = getProp(ctx, options, "axis", es);
  if (!JS_IsUndefined(v) && !es.hadException()) {
    String s = js::toDOMString(ctx, v, es);
    auto a = enumFrom<style::Axis>(s, {{"block", style::Axis::Block}, {"inline", style::Axis::Inline}, {"x", style::Axis::X}, {"y", style::Axis::Y}});
    if (!es.hadException() && !a) invalidEnum(es, s, "ScrollAxis");
    else if (a) axis = *a;
  }
  JS_FreeValue(ctx, v);
  dom::Element* source = document->scrollingElement();
  v = getProp(ctx, options, "source", es);
  if (!JS_IsUndefined(v) && !es.hadException()) {
    source = nullptr;
    if (!JS_IsNull(v)) {
      source = static_cast<dom::Element*>(support::unwrapInterface(ctx, v, &kElementWrapperTypeInfo));
      if (!source) es.throwTypeError(String("Failed to read the 'source' property from 'ScrollTimelineOptions': The provided value is not of type 'Element'."));
    }
  }
  JS_FreeValue(ctx, v);
  if (es.hadException()) return fail(ctx, es, prefix);
  auto t = makeRef<style::ScrollTimeline>(source, axis);
  if (AnimationEngine* engine = AnimationEngine::from(*document)) {
    t->attach(engine);
    t->takeSnapshot(engine->engine().scrollTimelineSource());
  }
  return support::constructed(ctx, newTarget, kScrollTimelineWrapperTypeInfo, t);
}

// new ViewTimeline({subject, axis, inset}).
JSValue ViewTimeline_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "ViewTimeline");
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to construct 'ViewTimeline': ";
  JSValueConst options = support::arg(argc, argv, 0);
  dom::Document* document = documentOf(ctx);
  if (!document) return support::throwIllegalConstructor(ctx);
  if (!JS_IsObject(options)) {
    es.throwTypeError(String("parameter 1 is not of type 'ViewTimelineOptions'."));
    return fail(ctx, es, prefix);
  }
  style::Axis axis = style::Axis::Block;
  style::ViewTimeline::Inset inset;
  JSValue v = getProp(ctx, options, "axis", es);
  if (!JS_IsUndefined(v) && !es.hadException()) {
    String s = js::toDOMString(ctx, v, es);
    auto a = enumFrom<style::Axis>(s, {{"block", style::Axis::Block}, {"inline", style::Axis::Inline}, {"x", style::Axis::X}, {"y", style::Axis::Y}});
    if (!es.hadException() && !a) invalidEnum(es, s, "ScrollAxis");
    else if (a) axis = *a;
  }
  JS_FreeValue(ctx, v);
  v = getProp(ctx, options, "inset", es);
  if (!JS_IsUndefined(v) && !es.hadException() && JS_IsString(v)) {
    // "auto" or one or two <length-percentage>s (px and % here; other units need CSSNumericValue, absent).
    std::string text = js::toDOMString(ctx, v, es).toUtf8();
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < text.size()) {
      while (i < text.size() && text[i] == ' ') ++i;
      size_t j = i;
      while (j < text.size() && text[j] != ' ') ++j;
      if (j > i) parts.push_back(text.substr(i, j - i));
      i = j;
    }
    auto one = [&](const std::string& p, std::optional<double>& px, std::optional<double>& pct) {
      if (p == "auto") return true;
      char* end = nullptr;
      double d = std::strtod(p.c_str(), &end);
      std::string unit = end ? std::string(end) : "";
      if (unit == "px" || (unit.empty() && d == 0)) px = d;
      else if (unit == "%") pct = d;
      else return false;
      return true;
    };
    if (parts.empty() || parts.size() > 2 || !one(parts[0], inset.startPx, inset.startPercent) ||
        !one(parts.size() > 1 ? parts[1] : parts[0], inset.endPx, inset.endPercent)) {
      es.throwTypeError(String("Invalid inset"));
    }
  }
  JS_FreeValue(ctx, v);
  dom::Element* subject = nullptr;
  v = getProp(ctx, options, "subject", es);
  if (!es.hadException()) {
    subject = JS_IsUndefined(v) ? nullptr : static_cast<dom::Element*>(support::unwrapInterface(ctx, v, &kElementWrapperTypeInfo));
    if (!subject) es.throwTypeError(String("Failed to read the 'subject' property from 'ViewTimelineOptions': Required member is undefined."));
  }
  JS_FreeValue(ctx, v);
  if (es.hadException()) return fail(ctx, es, prefix);
  auto t = makeRef<style::ViewTimeline>(subject, axis);
  t->setInset(inset);
  if (AnimationEngine* engine = AnimationEngine::from(*document)) {
    t->attach(engine);
    t->takeSnapshot(engine->engine().scrollTimelineSource());
  }
  return support::constructed(ctx, newTarget, kViewTimelineWrapperTypeInfo, t);
}

// new KeyframeEffect(target, keyframes, options) / new KeyframeEffect(source).
JSValue KeyframeEffect_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "KeyframeEffect");
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to construct 'KeyframeEffect': ";
  JSValueConst first = support::arg(argc, argv, 0);
  if (argc == 1) {
    if (auto* source = static_cast<KeyframeEffect*>(support::unwrapInterface(ctx, first, &kKeyframeEffectWrapperTypeInfo))) {
      auto copy = makeRef<KeyframeEffect>(source->target(), source->pseudo(), source->keyframes(), source->timing());
      copy->setComposite(source->composite());
      copy->setIterationComposite(source->iterationComposite());
      return support::constructed(ctx, newTarget, kKeyframeEffectWrapperTypeInfo, copy);
    }
  }
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  dom::Element* target = nullptr;
  if (!JS_IsNull(first) && !JS_IsUndefined(first)) {
    target = static_cast<dom::Element*>(support::unwrapInterface(ctx, first, &kElementWrapperTypeInfo));
    if (!target) {
      es.throwTypeError(String("parameter 1 is not of type 'Element'."));
      return fail(ctx, es, prefix);
    }
  }
  std::vector<Keyframe> frames = processKeyframes(ctx, argv[1], es);
  if (es.hadException()) return fail(ctx, es, prefix);
  EffectOptions o = readEffectOptions(ctx, support::arg(argc, argv, 2), false, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  RefPtr<KeyframeEffect> effect = makeEffect(target, std::move(frames), o, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  return support::constructed(ctx, newTarget, kKeyframeEffectWrapperTypeInfo, effect);
}

// getKeyframes(): the computed keyframes as objects (Web Animations 1 §6.6.? "getKeyframes").
JSValue KeyframeEffect_getKeyframes(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<KeyframeEffect>(ctx, thisVal, &kKeyframeEffectWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (dom::Element* t = self->target()) {
    if (Animation* a = self->animation(); a && a->kind() == Animation::Kind::CSSAnimation) t->document().updateStyleAndLayoutIfNeeded();
  }
  JSValue array = JS_NewArray(ctx);
  uint32_t i = 0;
  for (const Keyframe& k : self->keyframeList()) {
    JSValue o = JS_NewObject(ctx);
    setNullable(ctx, o, "offset", k.offset);
    setString(ctx, o, "easing", style::serializeEasing(k.easing.get()));
    setString(ctx, o, "composite", String(compositeName(k.composite)));
    std::vector<std::pair<String, String>> props = k.specified;
    if (props.empty()) {
      for (const css::CSSPropertyValue& v : k.properties) {
        if (v.value) props.push_back({attributeNameOf({v.id, v.customName}), v.value->cssText()});
      }
    }
    std::sort(props.begin(), props.end(), [](const auto& a, const auto& b) { return a.first.toUtf8() < b.first.toUtf8(); });
    for (const auto& [name, value] : props) setString(ctx, o, name.toUtf8().c_str(), value);
    setNumber(ctx, o, "computedOffset", k.computedOffset);
    JS_SetPropertyUint32(ctx, array, i++, o);
  }
  return array;
}

JSValue KeyframeEffect_setKeyframes(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'setKeyframes' on 'KeyframeEffect': ";
  auto* self = support::thisAs<KeyframeEffect>(ctx, thisVal, &kKeyframeEffectWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  std::vector<Keyframe> frames = processKeyframes(ctx, argv[0], es);
  if (es.hadException()) return fail(ctx, es, prefix);
  self->setKeyframes(std::move(frames), es);
  if (es.hadException()) return fail(ctx, es, prefix);
  return JS_UNDEFINED;
}

JSValue AnimationEffect_getTiming(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<AnimationEffect>(ctx, thisVal, &kAnimationEffectWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  const EffectTiming t = self->timing();
  JSValue o = JS_NewObject(ctx);
  timingMembers(ctx, o, t, false, 0, t.fill);
  return o;
}

JSValue AnimationEffect_getComputedTiming(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<AnimationEffect>(ctx, thisVal, &kAnimationEffectWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  const EffectTiming n = self->normalizedTiming();
  const style::ComputedTiming c = self->computedTiming();
  JSValue o = JS_NewObject(ctx);
  timingMembers(ctx, o, self->timing(), true, c.iterationDuration, c.resolvedFill);
  setNumber(ctx, o, "delay", n.delay);
  setNumber(ctx, o, "endDelay", n.endDelay);
  setNumber(ctx, o, "activeDuration", c.activeDuration);
  setNullable(ctx, o, "currentIteration", c.currentIteration);
  setNumber(ctx, o, "endTime", c.endTime);
  setNullable(ctx, o, "localTime", c.localTime);
  setNullable(ctx, o, "progress", c.progress);
  return o;
}

JSValue AnimationEffect_updateTiming(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'updateTiming' on 'AnimationEffect': ";
  auto* self = support::thisAs<AnimationEffect>(ctx, thisVal, &kAnimationEffectWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  JSValueConst dict = support::arg(argc, argv, 0);
  if (!JS_IsUndefined(dict) && !JS_IsNull(dict) && !JS_IsObject(dict)) {
    es.throwTypeError(String("parameter 1 is not of type 'OptionalEffectTiming'."));
    return fail(ctx, es, prefix);
  }
  TimingInput in;
  readTiming(ctx, dict, in, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  EffectTiming t = self->timing();
  applyTiming(in, t);
  // CSS Animations 2 §3: timing set through the API is no longer driven by animation-* properties.
  if (Animation* a = self->animation(); a && a->kind() == Animation::Kind::CSSAnimation)
    static_cast<style::CSSAnimation*>(a)->timingOverridden = true;
  self->setTiming(std::move(t));
  return JS_UNDEFINED;
}

// KeyframeEffect.composite: an enum attribute (invalid values are ignored by the setter, WebIDL §3.2.? enumerations).
JSValue KeyframeEffect_get_composite(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<KeyframeEffect>(ctx, thisVal, &kKeyframeEffectWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  return js::newString(ctx, String(compositeName(self->composite())));
}

JSValue KeyframeEffect_set_composite(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<KeyframeEffect>(ctx, thisVal, &kKeyframeEffectWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  String s = js::toDOMString(ctx, value, es);
  if (es.hadException()) return js::throwException(ctx, es);
  if (std::optional<CompositeOperation> c = compositeFrom(s, false)) self->setComposite(*c);
  return JS_UNDEFINED;
}

// Element.animate(keyframes, options) (Web Animations 1 §6.? Animatable).
JSValue Element_animate(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'animate' on 'Element': ";
  auto* self = support::thisAs<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  std::vector<Keyframe> frames = processKeyframes(ctx, argv[0], es);
  if (es.hadException()) return fail(ctx, es, prefix);
  EffectOptions o = readEffectOptions(ctx, support::arg(argc, argv, 1), true, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  RefPtr<KeyframeEffect> effect = makeEffect(self, std::move(frames), o, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  dom::Document& document = self->document();
  AnimationTimeline* timeline = o.timelineGiven ? o.timeline : &AnimationEngine::timelineFor(document);
  RefPtr<Animation> animation = Animation::create(document, effect.get(), timeline);
  animation->setId(o.id);
  animation->play(es);
  if (es.hadException()) return fail(ctx, es, prefix);
  return js::toJS(support::relevantRealm(ctx, thisVal), animation.get());
}

// Element.getAnimations({subtree, pseudoElement}).
JSValue Element_getAnimations(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getAnimations' on 'Element': ";
  auto* self = support::thisAs<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  JSValueConst options = support::arg(argc, argv, 0);
  bool subtree = false;
  if (!JS_IsUndefined(options) && !JS_IsNull(options) && !JS_IsObject(options)) {
    es.throwTypeError(String("parameter 1 is not of type 'GetAnimationsOptions'."));
    return fail(ctx, es, prefix);
  }
  JSValue v = getProp(ctx, options, "subtree", es);
  if (!JS_IsUndefined(v) && !es.hadException()) subtree = js::toBoolean(ctx, v, es);
  JS_FreeValue(ctx, v);
  if (es.hadException()) return fail(ctx, es, prefix);
  AnimationEngine* engine = AnimationEngine::from(self->document());
  self->document().updateStyleAndLayoutIfNeeded();
  std::vector<RefPtr<Animation>> list;
  if (engine) list = engine->getAnimations(*self, subtree);
  return animationsToJS(ctx, thisVal, list);
}

}  // namespace custom

}  // namespace web::bindings
