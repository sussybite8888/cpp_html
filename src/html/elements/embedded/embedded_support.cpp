#include "html/elements/embedded/embedded_support.h"

#include "base/string_utils.h"

namespace web::html::embedded {

String enumeratedValue(const AtomicString& value, std::initializer_list<const char*> keywords, const char* missingDefault,
                       const char* invalidDefault) {
  if (value.isNull()) return missingDefault ? String(missingDefault) : String();
  for (const char* k : keywords)
    if (value.equalsIgnoringASCIICase(String(k).view())) return k;
  // The empty string is a keyword of some attributes (crossorigin=""); callers list it explicitly.
  return invalidDefault ? String(invalidDefault) : String();
}

url::URL parseAttributeURL(const dom::Document& document, const String& value) {
  String stripped = value.stripWhitespace();
  const url::URL& base = document.baseURL();
  return url::URL::parse(stripped.view(), base.isValid() ? &base : nullptr);
}

String reflectedURL(const dom::Element& element, const dom::QualifiedName& name) {
  const AtomicString& v = element.getAttribute(name);
  if (v.isNull()) return String::emptyString();
  url::URL resolved = parseAttributeURL(element.document(), v.string());
  return resolved.isValid() ? resolved.toString() : v.string();
}

namespace {
class DeferredLoads final : public RefCounted<DeferredLoads> {
 public:
  std::vector<std::pair<RefPtr<dom::Element>, std::function<void()>>> items;
  bool listening = false;
};
const void* deferredLoadsKey() {
  static const char key = 0;
  return &key;
}
}  // namespace

void deferUntilWindowLoadFinished(dom::Element& element, std::function<void()> resume) {
  dom::Document& document = element.document();
  dom::EventTarget* window = document.windowEventTarget();
  if (document.loadEventFinished() || !window) {
    queueElementTask(element, std::move(resume));
    return;
  }
  RefPtr<DeferredLoads> deferred;
  if (auto* existing = static_cast<DeferredLoads*>(document.supplement(deferredLoadsKey()))) deferred = existing;
  else {
    deferred = makeRef<DeferredLoads>();
    document.setSupplement(deferredLoadsKey(), deferred);
  }
  deferred->items.emplace_back(RefPtr<dom::Element>(&element), std::move(resume));
  if (deferred->listening) return;
  deferred->listening = true;
  // The window's `load` listener lives as long as the window; it keeps the list alive, not the other way around.
  window->addEventListener(AtomicString("load"), makeRef<dom::NativeEventListener>([deferred](dom::Event&) {
    auto items = std::move(deferred->items);
    deferred->items.clear();
    for (auto& [element, resume] : items) queueElementTask(*element, std::move(resume));
  }));
}

void queueElementTask(dom::Element& element, std::function<void()> task) {
  dom::Document& document = element.document();
  RefPtr<dom::Element> keepAlive(&element);
  document.eventLoop().postTask(
      TaskSource::DOMManipulation, [keepAlive, task = std::move(task)]() { task(); }, &document.taskGroup());
}

void fireSimpleEvent(dom::EventTarget& target, const char* type) {
  RefPtr<dom::Event> event = dom::Event::create(AtomicString(type), false, false);
  target.dispatchEvent(*event);
}

CORSMode corsModeOf(const AtomicString& attribute) {
  // HTML §2.6.5 "CORS settings attributes": absent -> No CORS; "use-credentials" -> use credentials; any other value
  // (including the empty string and invalid values) -> anonymous.
  if (attribute.isNull()) return CORSMode::None;
  if (attribute.equalsIgnoringASCIICase(u"use-credentials")) return CORSMode::UseCredentials;
  return CORSMode::Anonymous;
}

loader::ReferrerPolicy referrerPolicyOf(const AtomicString& attribute) {
  using P = loader::ReferrerPolicy;
  static const std::pair<const char16_t*, P> table[] = {
      {u"no-referrer", P::NoReferrer},
      {u"no-referrer-when-downgrade", P::NoReferrerWhenDowngrade},
      {u"origin", P::Origin},
      {u"origin-when-cross-origin", P::OriginWhenCrossOrigin},
      {u"same-origin", P::SameOrigin},
      {u"strict-origin", P::StrictOrigin},
      {u"strict-origin-when-cross-origin", P::StrictOriginWhenCrossOrigin},
      {u"unsafe-url", P::UnsafeUrl},
  };
  if (attribute.isNull()) return P::Default;
  for (const auto& [name, policy] : table)
    if (attribute.equalsIgnoringASCIICase(name)) return policy;
  return P::Default;
}

}  // namespace web::html::embedded
