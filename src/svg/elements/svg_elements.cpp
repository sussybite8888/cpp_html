// Members of the concrete SVG elements that are more than attribute accessors: <a>, <switch>, <marker> orient,
// CORS settings attributes, the text content queries, SMIL element queries (SVG 2 §5, §11, §11.8; SVG Animations).
#include "svg/elements/svg_elements.h"

#include <algorithm>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/text/html_text_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

dom::QualifiedName attr(const char* name) { return dom::QualifiedName::attribute(AtomicString(name)); }

// HTML §2.6.1 "CORS settings attribute": absent is null, "use-credentials" itself, anything else "anonymous".
String corsSetting(const dom::Element& e, const char* name) {
  const AtomicString& v = e.getAttribute(attr(name));
  if (v.isNull()) return String();
  return v.string().equalsIgnoringASCIICase(u"use-credentials") ? String("use-credentials") : String("anonymous");
}

void setNullableAttribute(dom::Element& e, const char* name, const String& value) {
  if (value.isNull()) e.removeAttribute(attr(name));
  else e.setAttribute(attr(name), AtomicString(value));
}

// SVG 2 §5.8: the renderable children <switch> chooses among.
bool isSwitchCandidate(const dom::Element& e) {
  static const char* const kNames[] = {"a", "foreignObject", "g", "image", "svg", "switch", "text", "use", "circle", "ellipse",
                                       "line", "path", "polygon", "polyline", "rect", "video", "audio", "iframe", "animation"};
  if (!e.isSVGElement()) return false;
  for (const char* n : kNames)
    if (e.hasLocalName(AtomicString(n))) return true;
  return false;
}

}  // namespace

// --- <switch> ----------------------------------------------------------------------------------------------------

SVGElement* SVGSwitchElement::selectedChild() const {
  for (dom::Element* c = firstElementChild(); c; c = c->nextElementSibling())
    if (isSwitchCandidate(*c) && static_cast<SVGElement*>(c)->passesConditionalProcessing()) return static_cast<SVGElement*>(c);
  return nullptr;
}

// --- <a> ---------------------------------------------------------------------------------------------------------

bool SVGAElement::hasHref() const {
  return hasAttribute(attr("href")) || hasAttribute(dom::QualifiedName(AtomicString("xlink"), AtomicString("href"), ns_names::kXLink));
}

dom::DOMTokenList* SVGAElement::relList() {
  if (!relList_)
    relList_ = makeRef<dom::DOMTokenList>(*this, attr("rel"), [](const String& t) {
      for (const char* k : {"noreferrer", "noopener", "opener"})
        if (t.equalsIgnoringASCIICase(String(k).view())) return true;
      return false;
    });
  return relList_.get();
}

// HTML §4.6 referrerPolicy: an enumerated attribute limited to the policy tokens, "" otherwise.
String SVGAElement::referrerPolicy() const {
  const AtomicString& v = getAttribute(attr("referrerpolicy"));
  for (const char* k : {"no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin", "origin-when-cross-origin",
                        "strict-origin-when-cross-origin", "unsafe-url"})
    if (!v.isNull() && v.string().equalsIgnoringASCIICase(String(k).view())) return k;
  return String::emptyString();
}

url::URL SVGAElement::parsedHref() const {
  String text = hrefProperty()->baseVal();
  if (text.isEmpty() && !hasHref()) return url::URL();
  return html::embedded::parseAttributeURL(document(), text);
}

// HTML "follow the hyperlink" for an SVG <a>: navigates the browsing context named by `target`.
void SVGAElement::activationBehavior(dom::Event&) {
  url::URL u = parsedHref();
  if (!u.isValid() || !document().host() || hasAttribute(attr("download"))) return;
  document().host()->navigate(u, html::hyperlinkTarget(*this), false);
}

void SVGAElement::svgAttributeChanged(const dom::QualifiedName& name) {
  if (name.localName() == "href" && document().renderingHost()) document().renderingHost()->pseudoStateChanged(*this, dom::PseudoState::Link);
}

// --- CORS settings attributes ----------------------------------------------------------------------------------------

String SVGImageElement::crossOrigin() const { return corsSetting(*this, "crossorigin"); }
void SVGImageElement::setCrossOrigin(const String& v) { setNullableAttribute(*this, "crossorigin", v); }
String SVGScriptElement::crossOrigin() const { return corsSetting(*this, "crossorigin"); }
void SVGScriptElement::setCrossOrigin(const String& v) { setNullableAttribute(*this, "crossorigin", v); }

// --- <marker> orient -------------------------------------------------------------------------------------------------

namespace {
const char* const kOrientNames[] = {"auto", "angle", "auto-start-reverse"};
unsigned parseOrientType(const String& a) {
  if (a == "auto") return 1;
  if (a == "auto-start-reverse") return 3;
  return 2;  // an angle (absent: 0)
}
String serializeOrientType(unsigned value, const String& current) {
  if (value == 1) return "auto";
  if (value == 3) return "auto-start-reverse";
  double n;
  SVGAngleType u;
  return !current.isNull() && parseAngle(current.view(), n, u) ? current : String("0");  // angle: keep the angle
}
}  // namespace
const SVGEnumSpec kMarkerOrientType{kOrientNames, 3, 2, &parseOrientType, &serializeOrientType};

String SVGMarkerElement::orient() const {
  const AtomicString& v = getAttribute(attr("orient"));
  return v.isNull() ? String::emptyString() : v.string();
}
void SVGMarkerElement::setOrient(const String& v) { setAttribute(attr("orient"), AtomicString(v)); }
void SVGMarkerElement::setOrientToAuto() { setAttribute(attr("orient"), AtomicString("auto")); }
void SVGMarkerElement::setOrientToAngle(const SVGAngle& angle) { setAttribute(attr("orient"), AtomicString(angle.valueAsString())); }

// --- SVGTextContentElement -------------------------------------------------------------------------------------------

namespace {

// The addressable characters of the text content with whitespace collapsed (xml:space default, SVG 2 §11.7.2) --
// the count Chrome reports when no text layout is available.
std::u16string collapsedText(const dom::Element& e) {
  std::u16string out;
  bool pendingSpace = false;
  for (const dom::Node* n = e.firstChild(); n; n = dom::NodeTraversal::next(*n, &e)) {
    if (!n->isTextNode()) continue;
    for (char16_t c : static_cast<const dom::CharacterData*>(n)->data().view()) {
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        pendingSpace = !out.empty();
        continue;
      }
      if (pendingSpace) out.push_back(u' ');
      pendingSpace = false;
      out.push_back(c);
    }
  }
  return out;
}

bool charIndexError(const SVGTextContentElement& e, unsigned charnum, ExceptionState& es, bool allowEnd = false) {
  int n = const_cast<SVGTextContentElement&>(e).getNumberOfChars();
  if (charnum < static_cast<unsigned>(n) || (allowEnd && charnum == static_cast<unsigned>(n))) return false;
  es.throwDOMException(DOMExceptionCode::IndexSizeError, "The character index provided (" + String::number(charnum) + ") is greater than or equal to the number of characters in the element (" + String::number(n) + ").");
  return true;
}

}  // namespace

int SVGTextContentElement::getNumberOfChars() {
  if (SVGTextBridge* b = svgTextBridge())
    if (auto n = b->numberOfChars(*this)) return *n;
  return static_cast<int>(collapsedText(*this).size());
}

double SVGTextContentElement::getComputedTextLength() {
  if (SVGTextBridge* b = svgTextBridge())
    if (auto v = b->computedTextLength(*this)) return *v;
  return 0;
}

double SVGTextContentElement::getSubStringLength(unsigned charnum, unsigned nchars, ExceptionState& es) {
  if (charIndexError(*this, charnum, es)) return 0;
  if (SVGTextBridge* b = svgTextBridge())
    if (auto v = b->subStringLength(*this, charnum, nchars)) return *v;
  return 0;
}

RefPtr<SVGPoint> SVGTextContentElement::getStartPositionOfChar(unsigned charnum, ExceptionState& es) {
  if (charIndexError(*this, charnum, es)) return nullptr;
  if (SVGTextBridge* b = svgTextBridge())
    if (auto v = b->startPositionOfChar(*this, charnum)) return SVGPoint::create(v->x, v->y);
  return SVGPoint::create();
}

RefPtr<SVGPoint> SVGTextContentElement::getEndPositionOfChar(unsigned charnum, ExceptionState& es) {
  if (charIndexError(*this, charnum, es)) return nullptr;
  if (SVGTextBridge* b = svgTextBridge())
    if (auto v = b->endPositionOfChar(*this, charnum)) return SVGPoint::create(v->x, v->y);
  return SVGPoint::create();
}

RefPtr<SVGRect> SVGTextContentElement::getExtentOfChar(unsigned charnum, ExceptionState& es) {
  if (charIndexError(*this, charnum, es)) return nullptr;
  if (SVGTextBridge* b = svgTextBridge())
    if (auto v = b->extentOfChar(*this, charnum)) return SVGRect::create(v->x, v->y, v->width, v->height);
  return SVGRect::create();
}

double SVGTextContentElement::getRotationOfChar(unsigned charnum, ExceptionState& es) {
  if (charIndexError(*this, charnum, es)) return 0;
  if (SVGTextBridge* b = svgTextBridge())
    if (auto v = b->rotationOfChar(*this, charnum)) return *v;
  return 0;
}

int SVGTextContentElement::getCharNumAtPosition(const dom::DOMPointInit& point) {
  if (SVGTextBridge* b = svgTextBridge())
    if (auto v = b->charNumAtPosition(*this, gfx::DoublePoint(point.x, point.y))) return *v;
  return -1;
}

void SVGTextContentElement::selectSubString(unsigned charnum, unsigned, ExceptionState& es) { charIndexError(*this, charnum, es); }

// --- SVGAnimationElement -----------------------------------------------------------------------------------------

SVGElement* SVGAnimationElement::targetElement() const {
  String href = const_cast<SVGAnimationElement*>(this)->hrefProperty()->baseVal();
  if (!href.isEmpty() && href.view()[0] == u'#') {
    dom::Element* e = treeScope().getElementById(AtomicString(href.substring(1)));
    return e && e->isSVGElement() ? static_cast<SVGElement*>(e) : nullptr;
  }
  dom::Element* parent = parentElement();
  return parent && parent->isSVGElement() ? static_cast<SVGElement*>(parent) : nullptr;
}

double SVGAnimationElement::getStartTime(ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::InvalidStateError, "No current interval.");
  return 0;
}

double SVGAnimationElement::getCurrentTime() {
  SVGSVGElement* svg = ownerSVGElement();
  return svg ? svg->getCurrentTime() : 0;
}

// SMIL Animation §4.6.1 "simple duration": a clock value in `dur`; indefinite or unresolved durations are not
// supported by getSimpleDuration (NotSupportedError, as Blink).
double SVGAnimationElement::getSimpleDuration(ExceptionState& es) {
  const AtomicString& dur = getAttribute(attr("dur"));
  double value = 0, scale = 1;
  if (!dur.isNull()) {
    String t = dur.string().stripWhitespace();
    std::u16string s(t.view());
    for (const auto& [suffix, mul] : {std::pair<const char16_t*, double>{u"ms", 0.001}, {u"min", 60}, {u"h", 3600}, {u"s", 1}}) {
      size_t n = std::char_traits<char16_t>::length(suffix);
      if (s.size() > n && s.compare(s.size() - n, n, suffix) == 0) {
        s.resize(s.size() - n);
        scale = mul;
        break;
      }
    }
    if (parseNumber(StringView(s.data(), s.size()), value) && value >= 0) return value * scale;
  }
  es.throwDOMException(DOMExceptionCode::NotSupportedError, "The simple duration is not determined on the given element.");
  return 0;
}

}  // namespace web::svg
