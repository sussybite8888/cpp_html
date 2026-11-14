// Collection of an SVG <text> element's characters and text content elements (SVG 2 §11.8.3 steps 1 and 2, §11.4
// white space, §11.8.1 "text layout content").
#include <algorithm>
#include <cmath>

#include "base/utf.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/character_data.h"
#include "svg/elements/svg_elements.h"
#include "svg/layout/svg_geometry.h"
#include "svg/layout/text/svg_text_internal.h"
#include "svg/layout/text/svg_text_path.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {

bool isTextContentChild(const dom::Element& e) {
  return isSVGElementNamed(e, "tspan") || isSVGElementNamed(e, "textPath") || isSVGElementNamed(e, "a");
}

double userFontSize(const style::ComputedStyle& s) {
  const double zoom = s.effectiveZoom() > 0 ? s.effectiveZoom() : 1;
  return s.computedFontSize() / zoom;
}

double resolveTextLength(const SVGElement& e, const style::ComputedStyle& style, const SVGLengthValue& v, SVGLengthMode mode) {
  switch (v.unit) {
    case SVGLengthType::Number:
    case SVGLengthType::Px: return v.number;
    case SVGLengthType::Cm: return v.number * 96 / 2.54;
    case SVGLengthType::Mm: return v.number * 96 / 25.4;
    case SVGLengthType::In: return v.number * 96;
    case SVGLengthType::Pt: return v.number * 96 / 72;
    case SVGLengthType::Pc: return v.number * 16;
    case SVGLengthType::Ems: return v.number * userFontSize(style);
    case SVGLengthType::Exs: {
      const double zoom = style.effectiveZoom() > 0 ? style.effectiveZoom() : 1;
      return v.number * style.primaryFontMetrics().xHeight / zoom;
    }
    case SVGLengthType::Percentage: {
      // SVG 2 §8.1: x-like lengths against the viewport width, y-like against its height.
      const gfx::DoubleSize vp = viewportSizeFor(e);
      const double base = mode == SVGLengthMode::Width ? vp.width : mode == SVGLengthMode::Height ? vp.height
                                                                     : std::sqrt((vp.width * vp.width + vp.height * vp.height) / 2);
      return v.number / 100 * base;
    }
    default: return 0;
  }
}

namespace {

const AtomicString& xmlNamespace() {
  static const AtomicString ns("http://www.w3.org/XML/1998/namespace");
  return ns;
}

// SVG 2 §11.4 (and Blink's UA rule `[xml|space=preserve] { white-space-collapse: preserve-spaces }`): the nearest
// xml:space attribute decides; `preserve` keeps every space and turns newlines and tabs into spaces. CSS white-space
// values that preserve spaces do the same in SVG text, which has no line breaks.
enum class Spaces : uint8_t { Collapse, Preserve, Discard };

Spaces spacesFor(const dom::Element& e, const style::ComputedStyle& s) {
  for (const dom::Element* a = &e; a; a = svgParentElement(*a)) {
    const AtomicString* v = &a->getAttributeNS(xmlNamespace(), AtomicString("space"));
    if (v->isNull()) v = &a->getAttribute(AtomicString("xml:space"));
    if (v->isNull()) continue;
    if (v->string() == "preserve") return Spaces::Preserve;
    if (v->string() == "default") break;
  }
  switch (s.whiteSpaceCollapse()) {
    case style::EWhiteSpaceCollapse::Preserve:
    case style::EWhiteSpaceCollapse::PreserveSpaces:
    case style::EWhiteSpaceCollapse::BreakSpaces: return Spaces::Preserve;
    case style::EWhiteSpaceCollapse::Discard: return Spaces::Discard;
    default: return Spaces::Collapse;
  }
}

bool isWhiteSpace(uint32_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool lengthAttribute(const SVGElement& e, const char* name, SVGLengthValue& out) {
  const AtomicString& v = e.getAttribute(AtomicString(name));
  return !v.isNull() && parseLength(v.view(), out);
}

class Collector {
 public:
  Collector(SVGTextBuilder& b) : b_(b), layout_(b.layout) {}

  void run(const SVGElement& text) {
    const style::ComputedStyle* s = renderedStyle(text);
    if (!s) return;
    element(text, *s, kNoIndex, kNoIndex, 0);
    // CSS Text 3 §4.1.2: collapsible spaces at the end of the line (the whole text is one line) are removed.
    while (!b_.charStart.empty() && collapsible_.back()) {
      layout_.chars.pop_back();
      b_.text.resize(b_.charStart.back());
      b_.charStart.pop_back();
      collapsible_.pop_back();
    }
    const uint32_t n = static_cast<uint32_t>(layout_.chars.size());
    for (SVGTextElementInfo& info : layout_.elements) {
      info.first = std::min(info.first, n);
      info.end = std::min(info.end, n);
    }
    b_.attrs.assign(n, {});
    for (uint32_t i = 0; i < layout_.elements.size(); ++i) resolveLists(i);
  }

 private:
  void element(const SVGElement& e, const style::ComputedStyle& s, uint32_t parent, uint32_t textPath, int depth) {
    const uint32_t index = static_cast<uint32_t>(layout_.elements.size());
    SVGTextElementInfo info;
    info.element = &e;
    info.style = &s;
    info.parent = parent;
    info.first = static_cast<uint32_t>(layout_.chars.size());
    if (isSVGElementNamed(e, "textPath")) {
      info.textPath = static_cast<uint32_t>(layout_.paths.size());
      layout_.paths.push_back(pathFor(e, s));
      textPath = index;
    }
    layout_.elements.push_back(info);
    const Spaces spaces = spacesFor(e, s);
    for (dom::Node* c = dom::FlatTreeTraversal::firstChild(e); c; c = dom::FlatTreeTraversal::nextSibling(*c)) {
      if (layout_.chars.size() >= kMaxSVGTextChars) break;
      if (c->isTextNode()) {
        textNode(static_cast<const dom::Text&>(*c), index, textPath, spaces);
        continue;
      }
      if (!c->isElementNode()) continue;
      const auto& child = static_cast<const dom::Element&>(*c);
      // SVG 2 §11.1.1: tspan, textPath and a render inside text; a textPath inside a textPath does not (Blink creates
      // no layout object for it), nor do other elements and their text.
      if (!child.isSVGElement() || !isTextContentChild(child) || depth > 256) continue;
      if (textPath != kNoIndex && isSVGElementNamed(child, "textPath")) continue;
      const style::ComputedStyle* cs = renderedStyle(child);
      if (!cs) continue;
      element(static_cast<const SVGElement&>(child), *cs, index, textPath, depth + 1);
    }
    layout_.elements[index].end = static_cast<uint32_t>(layout_.chars.size());
    // SVG 2 §11.8.3 step 5 resolves textLength on the deepest elements first: post-order.
    if (dynamic_cast<const SVGTextContentElement*>(&e)) {
      SVGLengthValue v;
      if (lengthAttribute(e, "textLength", v) && v.number >= 0) {
        double length = resolveTextLength(e, s, v, layout_.vertical ? SVGLengthMode::Height : SVGLengthMode::Width);
        if (std::isfinite(length) && length >= 0) {
          const String adjust = e.getAttribute(AtomicString("lengthAdjust")).string().stripWhitespace();
          b_.textLengths.push_back({index, length, adjust == "spacingAndGlyphs"});
        }
      }
    }
  }

  void emit(const dom::Text& node, uint32_t offset, uint8_t units, uint32_t code, uint32_t owner, uint32_t textPath, bool collapsibleSpace) {
    SVGTextCharacter c;
    c.node = &node;
    c.offset = offset;
    c.units = units;
    c.code = code;
    c.owner = owner;
    c.textPath = textPath;
    layout_.chars.push_back(c);
    b_.charStart.push_back(static_cast<uint32_t>(b_.text.size()));
    if (code > 0xFFFF) {
      b_.text.push_back(static_cast<char16_t>(0xD800 + ((code - 0x10000) >> 10)));
      b_.text.push_back(static_cast<char16_t>(0xDC00 + ((code - 0x10000) & 0x3FF)));
    } else {
      b_.text.push_back(static_cast<char16_t>(code));
    }
    collapsible_.push_back(collapsibleSpace);
  }

  // CSS Text 3 §4.1.1 phase I over the whole text: a collapsible white space sequence becomes one space, removed
  // at the start of the line and after another collapsible space (across element boundaries); segment breaks are
  // spaces.
  void textNode(const dom::Text& node, uint32_t owner, uint32_t textPath, Spaces spaces) {
    const String& data = node.data();
    const StringView v = data.view();
    for (size_t i = 0; i < v.size() && layout_.chars.size() < kMaxSVGTextChars;) {
      const size_t at = i;
      const uint32_t cp = decodeUtf16(v, i);
      const uint8_t units = static_cast<uint8_t>(i - at);
      if (isWhiteSpace(cp)) {
        if (spaces == Spaces::Discard) continue;
        if (spaces == Spaces::Preserve) {
          emit(node, static_cast<uint32_t>(at), units, ' ', owner, textPath, false);
          continue;
        }
        if (collapsible_.empty() || collapsible_.back()) continue;
        emit(node, static_cast<uint32_t>(at), units, ' ', owner, textPath, true);
        continue;
      }
      emit(node, static_cast<uint32_t>(at), units, transformed(cp, *layout_.elements[owner].style), owner, textPath, false);
    }
  }

  // CSS Text 3 §2.1 text-transform (Chrome applies it to SVG text): simple case mappings that keep one code point per
  // character, so DOM offsets and positioning lists still line up; capitalize upper-cases a word's first letter.
  uint32_t transformed(uint32_t cp, const style::ComputedStyle& s) const {
    const style::ETextTransform t = s.textTransform();
    if (t == style::ETextTransform::None || t == style::ETextTransform::MathAuto) return cp;
    if (t == style::ETextTransform::Capitalize && !layout_.chars.empty() && layout_.chars.back().code != ' ') return cp;
    const String one = String::fromCodePoint(cp);
    const String mapped = t == style::ETextTransform::Lowercase ? one.toLowerUnicode() : one.toUpperUnicode();
    size_t i = 0;
    const uint32_t out = mapped.isEmpty() ? cp : decodeUtf16(mapped.view(), i);
    return i == mapped.length() ? out : cp;
  }

  // SVG 2 §11.8.2: the referenced <path> (Chrome renders text on paths only), with its own transform as a
  // supplemental transform; startOffset against the path's length (scaled by its pathLength), side="right" turns the
  // path around.
  SVGTextPathInfo pathFor(const SVGElement& textPath, const style::ComputedStyle& s) {
    SVGTextPathInfo info;
    dom::Element* target = hrefTarget(textPath);
    if (!target || !isSVGElementNamed(*target, "path")) return info;
    const auto& pathElement = static_cast<const SVGElement&>(*target);
    gfx::Path path;
    gfx::AffineTransform transform = pathElement.localTransform();
    if (const style::ComputedStyle* ps = pathElement.computedStyle().get()) {
      if (std::optional<gfx::Path> p = shapePath(pathElement, *ps)) path = *p;
      transform = elementTransform(pathElement, *ps);
    } else {
      parsePathData(pathElement.getAttribute(AtomicString("d")).view(), path);
    }
    if (path.isEmpty()) return info;
    if (!transform.isIdentity()) path.transform(transform);
    if (textPath.getAttribute(AtomicString("side")).string().stripWhitespace() == "right") path = SVGPathMeasure::reversed(path);
    info.valid = true;
    info.path = std::move(path);
    SVGLengthValue offset;
    if (lengthAttribute(textPath, "startOffset", offset)) {
      const double length = SVGPathMeasure(info.path).length();
      if (offset.unit == SVGLengthType::Percentage) {
        info.startOffset = offset.number / 100 * length;
      } else {
        info.startOffset = resolveTextLength(textPath, s, offset, SVGLengthMode::Width);
        // SVG 2 §9.4.1 pathLength scales distances along the path.
        double pathLength = 0;
        if (parseNumber(pathElement.getAttribute(AtomicString("pathLength")).view(), pathLength) && pathLength > 0 && std::isfinite(pathLength))
          info.startOffset *= length / pathLength;
      }
      if (!std::isfinite(info.startOffset)) info.startOffset = 0;
    }
    return info;
  }

  // SVG 2 §11.8.3 step 2 "resolve character positioning": every text positioning element, in tree order, gives its
  // list values to its addressable characters (descendants override ancestors); a rotate list's last value repeats
  // over the rest of the element's characters.
  void resolveLists(uint32_t index) {
    const SVGTextElementInfo& info = layout_.elements[index];
    const SVGElement& e = *info.element;
    if (!isSVGElementNamed(e, "text") && !isSVGElementNamed(e, "tspan")) return;
    const uint32_t count = info.end - info.first;
    if (!count) return;
    auto lengths = [&](const char* name, SVGLengthMode mode, std::optional<double> SVGTextCharAttributes::*field) {
      const AtomicString& v = e.getAttribute(AtomicString(name));
      if (v.isNull()) return;
      std::vector<SVGLengthValue> list;
      if (!parseLengthList(v.view(), list)) return;   // an invalid list is as if it were not specified
      for (size_t k = 0; k < list.size() && k < count; ++k) {
        const double value = resolveTextLength(e, *info.style, list[k], mode);
        if (std::isfinite(value)) b_.attrs[info.first + k].*field = value;
      }
    };
    lengths("x", SVGLengthMode::Width, &SVGTextCharAttributes::x);
    lengths("y", SVGLengthMode::Height, &SVGTextCharAttributes::y);
    lengths("dx", SVGLengthMode::Width, &SVGTextCharAttributes::dx);
    lengths("dy", SVGLengthMode::Height, &SVGTextCharAttributes::dy);
    const AtomicString& r = e.getAttribute(AtomicString("rotate"));
    std::vector<double> rotate;
    if (!r.isNull() && parseNumberList(r.view(), rotate) && !rotate.empty()) {
      for (uint32_t k = 0; k < count; ++k) {
        const double value = rotate[std::min<size_t>(k, rotate.size() - 1)];
        if (std::isfinite(value)) b_.attrs[info.first + k].rotate = value;
      }
    }
  }

  SVGTextBuilder& b_;
  SVGTextLayout& layout_;
  std::vector<bool> collapsible_;   // per character: a collapsible space
};

}  // namespace

void collectSVGText(const SVGElement& text, SVGTextBuilder& b) {
  if (const style::ComputedStyle* s = text.computedStyle().get()) b.layout.vertical = !s->isHorizontalWritingMode();
  Collector(b).run(text);
}

}  // namespace web::svg
