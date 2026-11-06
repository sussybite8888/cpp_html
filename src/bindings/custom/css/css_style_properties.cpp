// CSSStyleProperties (CSSOM section 6.6.2) and the CSS*Descriptors interfaces, written by hand because every CSS
// property is an IDL attribute of CSSStyleProperties ("CSS properties" attributes, CSSOM section 6.6.2):
//   - a camel-cased attribute (`backgroundColor`), the dashed attribute (`background-color`), and for `-webkit-foo`
//     the `webkitFoo` and `WebkitFoo` attributes, for every property Chrome ships (css::isEnabled) and every legacy
//     alias of one (word-wrap, -webkit-transform, grid-gap, ...), plus `cssFloat`;
//   - getting one is getPropertyValue(dashed name); setting one is setProperty(dashed name, value, "") with
//     [LegacyNullToEmptyString] and [CEReactions].
// The attributes are installed on CSSStyleProperties.prototype from one static table (lazily materialised by
// QuickJS: JS_SetPropertyFunctionList), so a realm pays for the property entries and nothing else.
//
// Wrapper type: every declaration block the engine has is a css::CSSStyleDeclaration whose class key is
// DEFINE_WRAPPERTYPEINFO_AS(CSSStyleDeclaration), so its wrapper takes the type registered for that key last. This
// interface registers itself there, which makes `el.style`, rule `.style` and getComputedStyle() instances of
// CSSStyleProperties. The CSS*Descriptors interfaces (page, font-face, position-try, function) are declared
// types only: Chrome 156 has no separate objects for them either, and their instances are CSSStyleProperties.
#include <deque>
#include <set>
#include <string>

#include "bindings/custom/css/css_glue.h"
#include "css/properties/property_registry.h"
#include "generated/bindings/wrapper_types.h"
#include "js/exceptions.h"
#include "style/computed/computed_style_declaration.h"

namespace web::bindings {

void installDocumentStyleSheets(js::Realm& realm);   // css_document.cpp
void installStyleAccessors(js::Realm& realm);        // css_custom.cpp
JSValue windowGetComputedStyle(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv);   // css_custom.cpp

namespace {

// Legacy aliases of enabled properties that Chrome 156 exposes as style attributes (chrome_properties.json,
// `supported`); propertyIdFromName resolves each to its property. Properties that merely have a -webkit- spelling of
// their own (e.g. -webkit-text-fill-color) are in the property registry and need no entry.
const char kAliases[] =
    "-webkit-align-content -webkit-align-items -webkit-align-self -webkit-animation -webkit-animation-delay "
    "-webkit-animation-direction -webkit-animation-duration -webkit-animation-fill-mode "
    "-webkit-animation-iteration-count -webkit-animation-name -webkit-animation-play-state "
    "-webkit-animation-timing-function -webkit-appearance -webkit-backface-visibility -webkit-background-clip "
    "-webkit-background-origin -webkit-background-size -webkit-border-bottom-left-radius "
    "-webkit-border-bottom-right-radius -webkit-border-image -webkit-border-radius -webkit-border-top-left-radius "
    "-webkit-border-top-right-radius -webkit-box-shadow -webkit-box-sizing -webkit-filter -webkit-flex "
    "-webkit-flex-basis -webkit-flex-direction -webkit-flex-flow -webkit-flex-grow -webkit-flex-shrink "
    "-webkit-flex-wrap -webkit-justify-content -webkit-line-break -webkit-mask -webkit-mask-clip "
    "-webkit-mask-composite -webkit-mask-image -webkit-mask-origin -webkit-mask-position -webkit-mask-repeat "
    "-webkit-mask-size -webkit-order -webkit-perspective -webkit-perspective-origin -webkit-text-orientation "
    "-webkit-text-size-adjust -webkit-transform -webkit-transform-origin -webkit-transform-style "
    "-webkit-transition -webkit-transition-delay -webkit-transition-duration -webkit-transition-property "
    "-webkit-transition-timing-function -webkit-user-select -webkit-writing-mode font-stretch grid-column-gap "
    "grid-gap grid-row-gap word-wrap";

// "background-color" -> "backgroundColor"; "-webkit-box-shadow" -> "webkitBoxShadow" (capital = "WebkitBoxShadow").
std::string camelCase(const std::string& dashed, bool capitalFirst) {
  std::string out;
  bool up = capitalFirst;
  size_t i = dashed.size() > 1 && dashed[0] == '-' ? 1 : 0;
  for (; i < dashed.size(); ++i) {
    if (dashed[i] == '-' && i + 1 < dashed.size()) {
      up = true;
    } else {
      out.push_back(up && dashed[i] >= 'a' && dashed[i] <= 'z' ? static_cast<char>(dashed[i] - 32) : dashed[i]);
      up = false;
    }
  }
  return out;
}

String propertyNameOf(int magic) { return String::fromLatin1(css::propertyName(static_cast<css::PropertyId>(magic))); }

// ---- attribute accessors; `magic` is the css::PropertyId -------------------------------------------------------

JSValue getProperty(JSContext* ctx, JSValueConst thisVal, int magic) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<css::CSSStyleDeclaration>(ctx, thisVal, &kCSSStylePropertiesWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  return js::newString(ctx, self->getPropertyValue(propertyNameOf(magic)));
}

JSValue setProperty(JSContext* ctx, JSValueConst thisVal, JSValueConst value, int magic) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<css::CSSStyleDeclaration>(ctx, thisVal, &kCSSStylePropertiesWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  String v = js::toDOMString(ctx, value, es, js::NullHandling::LegacyNullToEmptyString);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    self->setProperty(propertyNameOf(magic), v, String::emptyString(), es);
  }
  if (es.hadException()) {
    support::prefixException(es, "Failed to set the 'CSS property' property on 'CSSStyleDeclaration': ");
    return js::throwException(ctx, es);
  }
  return JS_UNDEFINED;
}

struct AttributeTable {
  std::deque<std::string> names;                // stable storage for the entries' names
  std::vector<JSCFunctionListEntry> entries;

  void add(const std::string& name, css::PropertyId id) {
    if (name.empty() || !seen_.insert(name).second) return;
    names.push_back(name);
    entries.push_back(JSCFunctionListEntry JS_CGETSET_MAGIC_DEF2(names.back().c_str(), &getProperty, &setProperty,
                                                                  static_cast<int16_t>(id),
                                                                  JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE));
  }
  void addAll(const std::string& dashed, css::PropertyId id) {
    add(dashed, id);
    add(camelCase(dashed, false), id);
    if (dashed.rfind("-webkit-", 0) == 0) add(camelCase(dashed, true), id);
  }

 private:
  std::set<std::string> seen_;
};

const AttributeTable& attributeTable() {
  static const AttributeTable table = [] {
    AttributeTable t;
    for (size_t i = 2; i < css::kPropertyCount; ++i) {
      auto id = static_cast<css::PropertyId>(i);
      if (css::isInternal(id) || !css::isEnabled(id)) continue;
      t.addAll(std::string(css::propertyName(id)), id);
    }
    std::string list(kAliases);
    for (size_t pos = 0; pos < list.size();) {
      size_t end = list.find(' ', pos);
      if (end == std::string::npos) end = list.size();
      std::string alias = list.substr(pos, end - pos);
      pos = end + 1;
      css::PropertyId id = css::propertyIdFromName(alias);
      if (id != css::PropertyId::Invalid && id != css::PropertyId::Variable && css::isEnabled(id)) t.addAll(alias, id);
    }
    t.add("cssFloat", css::propertyIdFromName("float"));   // IDL: the one hand-named attribute
    return t;
  }();
  return table;
}

// ---- legacy platform object: the indexed getter of CSSStyleDeclaration (WebIDL section 3.9) ------------------------

int indexedGet(JSContext* ctx, ScriptWrappable& o, uint32_t index, JSValue* out) {
  auto& self = static_cast<css::CSSStyleDeclaration&>(o);
  if (index >= self.length()) return 0;
  *out = js::newString(ctx, self.item(index));
  return JS_IsException(*out) ? -1 : 1;
}
uint32_t indexedLength(ScriptWrappable& o) { return static_cast<css::CSSStyleDeclaration&>(o).length(); }
const js::LegacyPlatformObjectOps kLegacyOps{&indexedGet, &indexedLength, nullptr, nullptr, nullptr, nullptr, nullptr,
                                              false, false};

JSValue illegalConstructor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "CSSStyleProperties");
  return support::throwIllegalConstructor(ctx);
}

ScriptWrappable* toNative(void* opaque) { return static_cast<ScriptWrappable*>(opaque); }

void installPrototype(js::Realm& realm, JSValue proto) {
  const AttributeTable& t = attributeTable();
  JS_SetPropertyFunctionList(js::context(realm), proto, t.entries.data(), static_cast<int>(t.entries.size()));
}

void installInterface(js::Realm& realm, JSValue global) {
  JSContext* ctx = js::context(realm);
  JSValue object = support::createInterfaceObject(realm, kCSSStylePropertiesWrapperTypeInfo, "CSSStyleProperties", 0,
                                                  &illegalConstructor);
  support::defineHidden(ctx, global, "CSSStyleProperties", JS_DupValue(ctx, object));
  JS_FreeValue(ctx, object);
}

}  // namespace

extern const js::WrapperTypeInfo kCSSStylePropertiesWrapperTypeInfo = {
    .interfaceName = "CSSStyleProperties",
    .parent = &kCSSStyleDeclarationWrapperTypeInfo,
    .installPrototype = &installPrototype,
    .installInterface = &installInterface,
    .installUnforgeable = nullptr,
    .toNative = &toNative,
    .exotic = &js::LegacyPlatformExotic<kLegacyOps>::methods,
    .call = nullptr,
    .exposureMask = 1,
    .sameObjectSlotCount = 0,
    .serializable = nullptr,
    .isNode = false,
    .isGlobal = false,
    .isLegacyPlatformObject = true,
    .isActive = false,
};

// Runs after registerCSSStyleDeclaration (ancestors first): the key's final info is CSSStyleProperties'.
void registerCSSStyleProperties() {
  css::CSSStyleDeclaration::kWrapperTypeKey.info = &kCSSStylePropertiesWrapperTypeInfo;
  js::registerWrapperTypeInfo(kCSSStylePropertiesWrapperTypeInfo);
  // getComputedStyle()'s declaration has a key of its own (it is not DEFINE_WRAPPERTYPEINFO_AS(CSSStyleDeclaration)).
  style::ComputedStyleDeclaration::kWrapperTypeKey.info = &kCSSStylePropertiesWrapperTypeInfo;
  // CSSKeyframesRule is claimed with csscustom::KeyframesRuleBase (css_glue.h); the real class's key gets the info.
  css::CSSKeyframesRule::kWrapperTypeKey.info = &kCSSKeyframesRuleWrapperTypeInfo;
}

void installCSSStyleProperties(js::Realm& realm) {
  if (!support::exposedIn(realm, 1, false)) return;
  kCSSStylePropertiesWrapperTypeInfo.installInterface(realm, js::global(realm));
  installDocumentStyleSheets(realm);
  installStyleAccessors(realm);
  JSContext* ctx = js::context(realm);
  JSValueConst global = js::global(realm);
  JSAtom name = JS_NewAtom(ctx, "getComputedStyle");
  if (!JS_HasProperty(ctx, global, name)) {
    support::defineHidden(ctx, global, "getComputedStyle",
                          JS_NewCFunction2(ctx, &windowGetComputedStyle, "getComputedStyle", 1, JS_CFUNC_generic, 0));
  }
  JS_FreeAtom(ctx, name);
}

// ---- CSS*Descriptors: interface objects whose instances are CSSStyleProperties ------------------------------------

#define CSS_DESCRIPTORS_INTERFACE(Name)                                                                          \
  namespace {                                                                                                    \
  JSValue Name##Ctor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {                               \
    if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, #Name);                         \
    return support::throwIllegalConstructor(ctx);                                                                \
  }                                                                                                              \
  void Name##InstallInterface(js::Realm& realm, JSValue global) {                                                \
    JSContext* ctx = js::context(realm);                                                                         \
    JSValue object = support::createInterfaceObject(realm, k##Name##WrapperTypeInfo, #Name, 0, &Name##Ctor);     \
    support::defineHidden(ctx, global, #Name, JS_DupValue(ctx, object));                                         \
    JS_FreeValue(ctx, object);                                                                                   \
  }                                                                                                              \
  }                                                                                                              \
  extern const js::WrapperTypeInfo k##Name##WrapperTypeInfo = {                                                  \
      .interfaceName = #Name, .parent = &kCSSStyleDeclarationWrapperTypeInfo, .installPrototype = nullptr,       \
      .installInterface = &Name##InstallInterface, .installUnforgeable = nullptr, .toNative = &toNative,         \
      .exotic = nullptr, .call = nullptr, .exposureMask = 1, .sameObjectSlotCount = 0, .serializable = nullptr,  \
      .isNode = false, .isGlobal = false, .isLegacyPlatformObject = false, .isActive = false};                   \
  void register##Name() { js::registerWrapperTypeInfo(k##Name##WrapperTypeInfo); }                               \
  void install##Name(js::Realm& realm) {                                                                         \
    if (support::exposedIn(realm, 1, false)) k##Name##WrapperTypeInfo.installInterface(realm, js::global(realm)); \
  }

CSS_DESCRIPTORS_INTERFACE(CSSFontFaceDescriptors)
CSS_DESCRIPTORS_INTERFACE(CSSPageDescriptors)
CSS_DESCRIPTORS_INTERFACE(CSSPositionTryDescriptors)
CSS_DESCRIPTORS_INTERFACE(CSSFunctionDescriptors)

}  // namespace web::bindings
