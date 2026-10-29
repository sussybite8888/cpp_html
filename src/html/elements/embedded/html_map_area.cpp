#include "html/elements/embedded/html_map_area.h"

#include <algorithm>
#include <cmath>

#include "base/string_utils.h"
#include "dom/document.h"
#include "html/elements/embedded/embedded_support.h"

namespace web::html {

using namespace embedded;
using dom::QualifiedName;

namespace {
bool isSeparator(char16_t c) { return isASCIIWhitespace(c) || c == u',' || c == u';'; }
bool isTag(const dom::Node* n, const char* local) {
  return n && n->isElementNode() && static_cast<const dom::Element*>(n)->isHTMLElement() &&
         static_cast<const dom::Element*>(n)->localName() == AtomicString(local);
}
}  // namespace

// HTML §2.3.4.? "rules for parsing a list of floating-point numbers" (separators: whitespace, comma, semicolon),
// plus the percentage suffix Blink accepts for area coordinates.
std::vector<AreaCoordinate> parseAreaCoordinates(StringView text) {
  std::vector<AreaCoordinate> out;
  size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && isSeparator(text[pos])) ++pos;
    if (pos >= text.size()) break;
    // Characters that cannot start a number are skipped (a parse error in the spec).
    while (pos < text.size() && !isSeparator(text[pos]) && !isASCIIDigit(text[pos]) && text[pos] != u'-' && text[pos] != u'.' && text[pos] != u'+')
      ++pos;
    size_t start = pos;
    while (pos < text.size() && !isSeparator(text[pos])) ++pos;
    if (start == pos) continue;
    StringView token = text.substr(start, pos - start);
    AreaCoordinate c;
    if (!token.empty() && token.back() == u'%') {
      c.isPercent = true;
      token.remove_suffix(1);
    }
    c.value = parseHTMLFloatingPointNumber(token).value_or(0);
    out.push_back(c);
    if (out.size() > 4096) break;  // untrusted input: a polygon this large is useless
  }
  return out;
}

// --- map ---------------------------------------------------------------------------------------------------------------

HTMLMapElement::~HTMLMapElement() = default;

dom::HTMLCollection* HTMLMapElement::areas() {
  if (!areas_) {
    areas_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::Custom, [](const dom::Element& e) { return isTag(&e, "area"); });
    areas_->releaseRootKeepAlive();
  }
  return areas_.get();
}

// HTML §4.8.14.? "find a map": usemap is a hash-name reference; the map is the first map element in the tree whose
// name matches (case-sensitively; ASCII case-insensitively in quirks mode, as Blink).
HTMLMapElement* HTMLMapElement::findByUseMap(dom::Document& document, const String& useMap) {
  String value = useMap.stripWhitespace();
  if (value.length() < 2 || value[0] != u'#') return nullptr;
  String name = value.substring(1);
  const bool caseless = document.inQuirksMode();
  for (dom::Node* n = document.firstChild(); n;) {
    if (isTag(n, "map")) {
      const AtomicString& mapName = static_cast<dom::Element*>(n)->getAttribute(nameAttr());
      if (!mapName.isNull() && (caseless ? mapName.string().equalsIgnoringASCIICase(name.view()) : mapName.string() == name))
        return static_cast<HTMLMapElement*>(n);
    }
    // Pre-order traversal without recursion.
    if (n->firstChild()) {
      n = n->firstChild();
    } else {
      while (n && !n->nextSibling()) n = n->parentNode();
      if (n) n = n->nextSibling();
    }
  }
  return nullptr;
}

HTMLAreaElement* HTMLMapElement::areaAtPoint(double x, double y, double width, double height) const {
  HTMLAreaElement* match = nullptr;
  for (const dom::Node* n = firstChild(); n;) {
    if (isTag(n, "area")) {
      auto* area = static_cast<HTMLAreaElement*>(const_cast<dom::Node*>(n));
      if (area->containsPoint(x, y, width, height)) {
        match = area;
        break;
      }
    }
    if (n->firstChild()) {
      n = n->firstChild();
    } else {
      while (n && n != this && !n->nextSibling()) n = n->parentNode();
      if (!n || n == this) break;
      n = n->nextSibling();
    }
  }
  return match;
}

HTMLMapElement* imageMapFor(const dom::Element& element) {
  const AtomicString& useMap = element.getAttribute(usemapAttr());
  if (useMap.isNull()) return nullptr;
  return HTMLMapElement::findByUseMap(element.document(), useMap.string());
}

// --- area ----------------------------------------------------------------------------------------------------------------

HTMLAreaElement::~HTMLAreaElement() = default;

HTMLAreaElement::Shape HTMLAreaElement::shape() const {
  const AtomicString& v = getAttribute(shapeAttr());
  if (v.equalsIgnoringASCIICase(u"circle") || v.equalsIgnoringASCIICase(u"circ")) return Shape::Circle;
  if (v.equalsIgnoringASCIICase(u"poly") || v.equalsIgnoringASCIICase(u"polygon")) return Shape::Poly;
  if (v.equalsIgnoringASCIICase(u"default")) return Shape::Default;
  return Shape::Rect;
}

HTMLMapElement* HTMLAreaElement::map() const {
  for (dom::Element* e = parentElement(); e; e = e->parentElement())
    if (isTag(e, "map")) return static_cast<HTMLMapElement*>(e);
  return nullptr;
}

// HTML §4.8.14.? "image map processing model" with Blink's validity rules for each shape.
bool HTMLAreaElement::containsPoint(double x, double y, double width, double height) const {
  if (!std::isfinite(x) || !std::isfinite(y)) return false;
  std::vector<AreaCoordinate> coords = parseAreaCoordinates(getAttribute(coordsAttr()).view());
  auto resolve = [&](const AreaCoordinate& c, bool horizontal) { return c.isPercent ? c.value * (horizontal ? width : height) / 100.0 : c.value; };
  switch (shape()) {
    case Shape::Default:
      return true;
    case Shape::Rect: {
      if (coords.size() < 4) return false;
      double x0 = resolve(coords[0], true), y0 = resolve(coords[1], false), x1 = resolve(coords[2], true), y1 = resolve(coords[3], false);
      if (x0 > x1) std::swap(x0, x1);
      if (y0 > y1) std::swap(y0, y1);
      return x >= x0 && x < x1 && y >= y0 && y < y1;
    }
    case Shape::Circle: {
      if (coords.size() < 3) return false;
      double cx = resolve(coords[0], true), cy = resolve(coords[1], false);
      double r = coords[2].isPercent ? coords[2].value * std::min(width, height) / 100.0 : coords[2].value;
      if (!(r > 0)) return false;
      double dx = x - cx, dy = y - cy;
      return dx * dx + dy * dy <= r * r;
    }
    case Shape::Poly: {
      size_t n = coords.size() / 2;  // an odd trailing number is dropped
      if (n < 3) return false;
      // Non-zero winding number of the closed polygon around (x, y) (HTML "point inside a polygon").
      int winding = 0;
      for (size_t i = 0; i < n; ++i) {
        size_t j = (i + 1) % n;
        double ax = resolve(coords[2 * i], true), ay = resolve(coords[2 * i + 1], false);
        double bx = resolve(coords[2 * j], true), by = resolve(coords[2 * j + 1], false);
        // A point on an edge counts as inside.
        double cross = (bx - ax) * (y - ay) - (by - ay) * (x - ax);
        if (cross == 0 && x >= std::min(ax, bx) && x <= std::max(ax, bx) && y >= std::min(ay, by) && y <= std::max(ay, by)) return true;
        if (ay <= y) {
          if (by > y && cross > 0) ++winding;
        } else if (by <= y && cross < 0) {
          --winding;
        }
      }
      return winding != 0;
    }
  }
  return false;
}

dom::DOMTokenList* HTMLAreaElement::relList() {
  if (!relList_) relList_ = makeRef<dom::DOMTokenList>(*this, relAttr());
  return relList_.get();
}

String HTMLAreaElement::referrerPolicy() const {
  return enumeratedValue(getAttribute(referrerpolicyAttr()),
                         {"no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin", "origin-when-cross-origin",
                          "strict-origin-when-cross-origin", "unsafe-url"},
                         "", "");
}
void HTMLAreaElement::setReferrerPolicy(const String& value) { setAttribute(referrerpolicyAttr(), AtomicString(value)); }

// --- hyperlink URL decomposition (HTML §4.6.5 "Hyperlink URL decomposition IDL attributes") ----------------------------------

url::URL HTMLAreaElement::parsedHref() const {
  const AtomicString& v = getAttribute(hrefAttr());
  if (v.isNull()) return url::URL();
  return parseAttributeURL(document(), v.string());
}

void HTMLAreaElement::setURLComponent(void (url::URL::*setter)(StringView), const String& value) {
  url::URL u = parsedHref();
  if (!u.isValid()) return;
  (u.*setter)(value.view());
  setAttribute(hrefAttr(), AtomicString(u.toString()));
}

String HTMLAreaElement::href() const {
  const AtomicString& v = getAttribute(hrefAttr());
  if (v.isNull()) return String::emptyString();
  url::URL u = parsedHref();
  return u.isValid() ? u.toString() : v.string();
}
void HTMLAreaElement::setHref(const String& value) { setAttribute(hrefAttr(), AtomicString(value)); }

String HTMLAreaElement::origin() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.origin()) : String::emptyString();
}
String HTMLAreaElement::protocol() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.protocol()) : String(":");
}
void HTMLAreaElement::setProtocol(const String& value) { setURLComponent(&url::URL::setProtocol, value); }
String HTMLAreaElement::username() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.username()) : String::emptyString();
}
void HTMLAreaElement::setUsername(const String& value) {
  url::URL u = parsedHref();
  if (!u.isValid() || u.cannotHaveUsernamePasswordPort()) return;
  setURLComponent(&url::URL::setUsername, value);
}
String HTMLAreaElement::password() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.password()) : String::emptyString();
}
void HTMLAreaElement::setPassword(const String& value) {
  url::URL u = parsedHref();
  if (!u.isValid() || u.cannotHaveUsernamePasswordPort()) return;
  setURLComponent(&url::URL::setPassword, value);
}
String HTMLAreaElement::host() const {
  url::URL u = parsedHref();
  return u.isValid() && u.host() ? String::fromUtf8(u.serializeHost()) : String::emptyString();
}
void HTMLAreaElement::setHost(const String& value) { setURLComponent(&url::URL::setHost, value); }
String HTMLAreaElement::hostname() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.hostname()) : String::emptyString();
}
void HTMLAreaElement::setHostname(const String& value) { setURLComponent(&url::URL::setHostname, value); }
String HTMLAreaElement::port() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.portString()) : String::emptyString();
}
void HTMLAreaElement::setPort(const String& value) {
  url::URL u = parsedHref();
  if (!u.isValid() || u.cannotHaveUsernamePasswordPort()) return;
  setURLComponent(&url::URL::setPort, value);
}
String HTMLAreaElement::pathname() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.pathname()) : String::emptyString();
}
void HTMLAreaElement::setPathname(const String& value) { setURLComponent(&url::URL::setPathname, value); }
String HTMLAreaElement::search() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.search()) : String::emptyString();
}
void HTMLAreaElement::setSearch(const String& value) { setURLComponent(&url::URL::setSearch, value); }
String HTMLAreaElement::hash() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.hash()) : String::emptyString();
}
void HTMLAreaElement::setHash(const String& value) { setURLComponent(&url::URL::setHash, value); }

// HTML §4.6.? "follow the hyperlink": the activation behaviour of an area with an href.
void HTMLAreaElement::activationBehavior(dom::Event&) {
  url::URL u = parsedHref();
  if (!u.isValid() || !document().host()) return;
  const AtomicString& target = getAttribute(QualifiedName::attribute(AtomicString("target")));
  document().host()->navigate(u, target.isNull() ? String() : target.string(), false);
}

}  // namespace web::html
