// HTMLMapElement and HTMLAreaElement (HTML §4.8.13 "Image maps", §4.8.14 area): hit regions for the images that
// reference a map with usemap, and the area's hyperlink behaviour.
#pragma once

#include <optional>
#include <vector>

#include "dom/collections.h"
#include "url/url.h"
#include "html/elements/html_element.h"

namespace web::html {

class HTMLAreaElement;

// A parsed `coords` list: each number may carry a percentage sign (resolved against the image box, as Blink does).
struct AreaCoordinate {
  double value = 0;
  bool isPercent = false;
};
// HTML §4.8.14.? "rules for parsing a list of floating-point numbers", extended with percentages (Blink).
std::vector<AreaCoordinate> parseAreaCoordinates(StringView text);

class HTMLMapElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLMapElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLMapElement() override;
  dom::HTMLCollection* areas();  // [SameObject] live collection of the area descendants
  // HTML "find a map": the map named by a usemap value ("#name"), or null.
  static HTMLMapElement* findByUseMap(dom::Document& document, const String& useMap);
  // The first area (tree order) whose region contains (x, y) in the image's coordinate space; `width`/`height` is
  // the image box used to resolve percentage coordinates. A `default` area matches everywhere.
  HTMLAreaElement* areaAtPoint(double x, double y, double width, double height) const;

 private:
  RefPtr<dom::HTMLCollection> areas_;
};

class HTMLAreaElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Shape : uint8_t { Rect, Circle, Poly, Default };
  HTMLAreaElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLAreaElement() override;

  // --- HTMLAreaElement IDL -------------------------------------------------------------------------------------------
  dom::DOMTokenList* relList();
  String referrerPolicy() const;
  void setReferrerPolicy(const String& value);
  // HTMLHyperlinkElementUtils / HyperlinkElementUtils (HTML §4.6.? "Hyperlink URL decomposition attributes").
  String href() const;
  void setHref(const String& value);
  String origin() const;
  String protocol() const;
  void setProtocol(const String& value);
  String username() const;
  void setUsername(const String& value);
  String password() const;
  void setPassword(const String& value);
  String host() const;
  void setHost(const String& value);
  String hostname() const;
  void setHostname(const String& value);
  String port() const;
  void setPort(const String& value);
  String pathname() const;
  void setPathname(const String& value);
  String search() const;
  void setSearch(const String& value);
  String hash() const;
  void setHash(const String& value);
  String toString() const { return href(); }

  // --- image map --------------------------------------------------------------------------------------------------------
  Shape shape() const;
  // Whether (x, y) lies in the area's region (HTML §4.8.14.? "processing model"); the circle and polygon tests are
  // inclusive of the boundary, rectangles are half-open at the far edges.
  bool containsPoint(double x, double y, double width, double height) const;
  // The enclosing map, if any.
  HTMLMapElement* map() const;

  // --- element plumbing ----------------------------------------------------------------------------------------------------
  bool isLink() const override { return hasAttribute(dom::QualifiedName::attribute(AtomicString("href"))); }
  bool isInteractiveContent() const override { return isLink(); }
  bool supportsFocus() const override { return isLink() || HTMLElement::supportsFocus(); }
  bool hasActivationBehavior() const override { return isLink(); }
  void activationBehavior(dom::Event& event) override;

 private:
  url::URL parsedHref() const;
  void setURLComponent(void (url::URL::*setter)(StringView), const String& value);
  RefPtr<dom::DOMTokenList> relList_;
};

// The map an img or object element's usemap attribute refers to (HTML §4.8.14.? "image map"), or null.
HTMLMapElement* imageMapFor(const dom::Element& imageOrObject);

}  // namespace web::html
