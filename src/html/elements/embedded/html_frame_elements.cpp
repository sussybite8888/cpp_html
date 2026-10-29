#include "html/elements/embedded/html_frame_elements.h"

#include "dom/collections.h"
#include "dom/document.h"
#include "html/elements/embedded/embedded_support.h"

namespace web::html {

using namespace embedded;
using dom::QualifiedName;

namespace {
QualifiedName attrName(const char* name) { return QualifiedName::attribute(AtomicString(name)); }

bool supportedSandboxToken(const String& token) {
  static const char* kTokens[] = {"allow-downloads", "allow-forms", "allow-modals", "allow-orientation-lock", "allow-pointer-lock",
                                  "allow-popups", "allow-popups-to-escape-sandbox", "allow-presentation", "allow-same-origin",
                                  "allow-scripts", "allow-top-navigation", "allow-top-navigation-by-user-activation",
                                  "allow-top-navigation-to-custom-protocols"};
  String lower = token.toLowerASCII();
  for (const char* t : kTokens)
    if (lower == t) return true;
  return false;
}
}  // namespace

// --- iframe ----------------------------------------------------------------------------------------------------------

HTMLIFrameElement::HTMLIFrameElement(dom::Document& document, const QualifiedName& name) : HTMLFrameOwnerElement(document, name) {}
HTMLIFrameElement::~HTMLIFrameElement() = default;

String HTMLIFrameElement::src() const { return reflectedURL(*this, srcAttr()); }
void HTMLIFrameElement::setSrc(const String& value) { setAttribute(srcAttr(), AtomicString(value)); }
String HTMLIFrameElement::srcdoc() const {
  const AtomicString& v = getAttribute(srcdocAttr());
  return v.isNull() ? String::emptyString() : v.string();
}
void HTMLIFrameElement::setSrcdoc(const String& value) { setAttribute(srcdocAttr(), AtomicString(value)); }
String HTMLIFrameElement::longDesc() const { return reflectedURL(*this, attrName("longdesc")); }
void HTMLIFrameElement::setLongDesc(const String& value) { setAttribute(attrName("longdesc"), AtomicString(value)); }

dom::DOMTokenList* HTMLIFrameElement::sandbox() {
  if (!sandbox_) sandbox_ = makeRef<dom::DOMTokenList>(*this, sandboxAttr(), supportedSandboxToken);
  return sandbox_.get();
}

String HTMLIFrameElement::referrerPolicy() const {
  return enumeratedValue(getAttribute(referrerpolicyAttr()),
                         {"no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin", "origin-when-cross-origin",
                          "strict-origin-when-cross-origin", "unsafe-url"},
                         "", "");
}
void HTMLIFrameElement::setReferrerPolicy(const String& value) { setAttribute(referrerpolicyAttr(), AtomicString(value)); }
String HTMLIFrameElement::loading() const { return enumeratedValue(getAttribute(loadingAttr()), {"eager", "lazy", "auto"}, "auto", "auto"); }
void HTMLIFrameElement::setLoading(const String& value) { setAttribute(loadingAttr(), AtomicString(value)); }

// HTML §4.8.5 getSVGDocument(): the content document when it is an SVG document, else null.
dom::Document* HTMLIFrameElement::getSVGDocument() const {
  dom::Document* doc = contentDocument();
  return doc && doc->isSVGDocument() ? doc : nullptr;
}

uint32_t HTMLIFrameElement::sandboxingFlags() const {
  const AtomicString& v = getAttribute(sandboxAttr());
  return v.isNull() ? 0 : parseSandboxingDirective(v.string());
}

bool HTMLIFrameElement::isPresentationAttribute(const QualifiedName& name) const {
  const AtomicString& n = name.localName();
  return n == "width" || n == "height" || n == "frameborder" || n == "align";
}

// HTML §15.4.? "Frames and framesets": width/height are dimension hints; frameborder=0 removes the border.
void HTMLIFrameElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLFrameOwnerElement::collectPresentationalHints(out);
  const AtomicString& width = getAttribute(widthAttr());
  const AtomicString& height = getAttribute(heightAttr());
  if (!width.isNull()) out.addDimension("width", width);
  if (!height.isNull()) out.addDimension("height", height);
  const AtomicString& frameborder = getAttribute(attrName("frameborder"));
  if (!frameborder.isNull() && (frameborder == "0" || frameborder.equalsIgnoringASCIICase(u"no"))) {
    out.add("border-width", "0");
  }
  const AtomicString& align = getAttribute(attrName("align"));
  if (!align.isNull()) {
    if (align.equalsIgnoringASCIICase(u"left")) out.add("float", "left");
    else if (align.equalsIgnoringASCIICase(u"right")) out.add("float", "right");
    else if (align.equalsIgnoringASCIICase(u"top")) out.add("vertical-align", "top");
    else if (align.equalsIgnoringASCIICase(u"middle") || align.equalsIgnoringASCIICase(u"absmiddle")) out.add("vertical-align", "middle");
    else if (align.equalsIgnoringASCIICase(u"bottom") || align.equalsIgnoringASCIICase(u"absbottom")) out.add("vertical-align", "bottom");
  }
}

void HTMLIFrameElement::didFinishInsertingIntoDocument() {
  HTMLFrameOwnerElement::didFinishInsertingIntoDocument();
  const AtomicString& srcdocAttrValue = getAttribute(srcdocAttr());
  const String srcdocValue = srcdocAttrValue.isNull() ? String() : srcdocAttrValue.string();
  processFrameAttributes(true, srcdocAttrValue.isNull() ? nullptr : &srcdocValue, getAttribute(srcAttr()),
                         getAttribute(loadingAttr()).equalsIgnoringASCIICase(u"lazy") && document().scriptingEnabled());
}

// HTML §4.8.5: "Whenever an iframe element with a non-null content navigable has its srcdoc attribute set, changed,
// or removed, or has its src attribute set, changed, or removed" (with srcdoc present, src is ignored).
void HTMLIFrameElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFrameOwnerElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull() || !hasContentNavigable() || !isConnected()) return;
  if (mod.reason == dom::AttributeModification::Reason::ByParser) return;
  const AtomicString& n = mod.name.localName();
  const bool hasSrcdoc = hasAttribute(srcdocAttr());
  if (n == "srcdoc" || (n == "src" && !hasSrcdoc)) {
    const String srcdocValue = hasSrcdoc ? getAttribute(srcdocAttr()).string() : String();
    processFrameAttributes(false, hasSrcdoc ? &srcdocValue : nullptr, getAttribute(srcAttr()),
                           getAttribute(loadingAttr()).equalsIgnoringASCIICase(u"lazy") && document().scriptingEnabled());
  }
}

// HTML §4.8.5 "iframe load event steps".
void HTMLIFrameElement::contentFrameLoaded() { fireSimpleEvent(*this, "load"); }

// --- frame -------------------------------------------------------------------------------------------------------------

String HTMLFrameElement::src() const { return reflectedURL(*this, srcAttr()); }
void HTMLFrameElement::setSrc(const String& value) { setAttribute(srcAttr(), AtomicString(value)); }
String HTMLFrameElement::longDesc() const { return reflectedURL(*this, attrName("longdesc")); }
void HTMLFrameElement::setLongDesc(const String& value) { setAttribute(attrName("longdesc"), AtomicString(value)); }

void HTMLFrameElement::didFinishInsertingIntoDocument() {
  HTMLFrameOwnerElement::didFinishInsertingIntoDocument();
  processFrameAttributes(true, nullptr, getAttribute(srcAttr()), false);
}

void HTMLFrameElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFrameOwnerElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull() || !hasContentNavigable() || !isConnected()) return;
  if (mod.reason == dom::AttributeModification::Reason::ByParser) return;
  if (mod.name.localName() == "src") processFrameAttributes(false, nullptr, getAttribute(srcAttr()), false);
}

void HTMLFrameElement::contentFrameLoaded() { fireSimpleEvent(*this, "load"); }

}  // namespace web::html
