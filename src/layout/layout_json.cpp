// Layout JSON writer (ARCHITECTURE.md §14). Created by w0-layout; owned afterwards by layout-cssom-view-json.
#include "layout/layout_json.h"

#include <cmath>
#include <map>

#include "css/om/css_style_declaration.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "layout/cssom_view.h"
#include "layout/foreign_layout.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed/computed_style_declaration.h"

namespace web::layout {

namespace {

// ARCHITECTURE.md §14.2: every geometric value is rounded to the nearest 1/64 px.
double r64(double v) { return std::round(v * 64) / 64; }

JsonValue rectJson(double x, double y, double w, double h) {
  return JsonValue(JsonValue::Array{r64(x), r64(y), r64(w), r64(h)});
}

// Pseudo-elements that generate boxes (highlight pseudos and ::first-line do not).
const char* pseudoName(dom::PseudoId id) {
  using P = dom::PseudoId;
  static const std::pair<P, const char*> names[] = {{P::Before, "::before"}, {P::After, "::after"},
      {P::Marker, "::marker"}, {P::FirstLetter, "::first-letter"}, {P::Backdrop, "::backdrop"},
      {P::Placeholder, "::placeholder"}, {P::FileSelectorButton, "::file-selector-button"},
      {P::ScrollMarker, "::scroll-marker"}, {P::ScrollMarkerGroup, "::scroll-marker-group"},
      {P::ScrollButton, "::scroll-button"}, {P::Column, "::column"}, {P::DetailsContent, "::details-content"},
      {P::Picker, "::picker"}, {P::PickerIcon, "::picker-icon"}, {P::Checkmark, "::checkmark"},
      {P::ViewTransition, "::view-transition"}, {P::ViewTransitionGroup, "::view-transition-group"},
      {P::ViewTransitionImagePair, "::view-transition-image-pair"}, {P::ViewTransitionOld, "::view-transition-old"},
      {P::ViewTransitionNew, "::view-transition-new"}};
  for (const auto& [p, name] : names)
    if (p == id) return name;
  return nullptr;
}

std::string pseudoType(const dom::PseudoKey& key) {
  const char* name = pseudoName(key.id);
  if (!name) return {};
  std::string s = key.parent ? pseudoType(*key.parent) + name : name;
  if (!key.argument.isNull()) s += "(" + key.argument.toUtf8() + ")";
  return s;
}

const char* namespaceTag(const dom::Element& e) {
  const AtomicString& ns = e.namespaceURI();
  if (ns == AtomicString("http://www.w3.org/1999/xhtml")) return nullptr;
  if (ns == AtomicString("http://www.w3.org/2000/svg")) return "svg";
  if (ns == AtomicString("http://www.w3.org/1998/Math/MathML")) return "math";
  return "other";
}

bool isFrameOwner(const dom::Element& e) {
  if (!e.isHTMLElement()) return false;
  const AtomicString& n = e.localName();
  return n == AtomicString("iframe") || n == AtomicString("frame") || n == AtomicString("object") ||
         n == AtomicString("embed");
}

// One text box as Chrome reports it (DOMSnapshot textBoxes, Blink's LayoutText::GetTextBoxInfo): the part of a text fragment
// that one OffsetMapping unit covers, so a fragment with collapsed white space inside gives several boxes. `rect` is in
// viewport coordinates, [start, end) are DOM offsets in the Text node.
struct TextBox {
  gfx::DoubleRect rect;
  uint32_t start, end;
};

void collectTextBoxes(const LayoutText& lt, std::vector<TextBox>& out) {
  constexpr uint32_t kFlags = kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll;
  const bool horizontal = lt.parent() ? lt.parent()->style().isHorizontalWritingMode() : true;
  for (const InlineFragmentRef& ref : lt.fragmentRefs()) {
    PhysicalRect rect;
    const PhysicalFragment* f = resolveInlineFragmentRef(ref, &rect);
    if (!f || !f->isText() || f->layoutObject() != &lt) continue;
    const auto& tf = static_cast<const PhysicalTextFragment&>(*f);
    const OffsetMapping* mapping = tf.itemsData() ? tf.itemsData()->offsetMapping.get() : nullptr;
    if (!mapping) {
      out.push_back({mapLocalRectToAncestor(lt, rect, nullptr, kFlags).boundingBox(), tf.startOffset(), tf.endOffset()});
      continue;
    }
    const auto pieces = mapping->textBoxPieces(lt, tf.startOffset(), tf.endOffset());
    const ShapeResultView& shape = tf.shape();
    for (const auto& piece : pieces) {
      PhysicalRect r = rect;
      if (shape.result && (piece.contentStart != tf.startOffset() || piece.contentEnd != tf.endOffset())) {
        // The piece is a sub-range of the fragment: its edges are the glyph positions of the range ends.
        const float base = shape.result->positionForOffset(tf.startOffset());
        const float a = shape.result->positionForOffset(piece.contentStart) - base,
                    b = shape.result->positionForOffset(piece.contentEnd) - base;
        const LayoutUnit lo = LayoutUnit::fromFloatRound(std::min(a, b)), hi = LayoutUnit::fromFloatRound(std::max(a, b));
        if (horizontal) {
          r.offset.left += lo;
          r.size.width = hi - lo;
        } else {
          r.offset.top += lo;
          r.size.height = hi - lo;
        }
      }
      out.push_back({mapLocalRectToAncestor(lt, r, nullptr, kFlags).boundingBox(), piece.domStart, piece.domEnd});
    }
  }
}

class Dumper {
 public:
  Dumper(dom::Document& d, LayoutView& v, const LayoutJsonOptions& o) : doc_(d), view_(v), options_(o) {
    gfx::Point s = view_.viewportScroller().scrollOffset();
    scrollX_ = s.x;
    scrollY_ = s.y;
    properties_ = options_.styleProperties.empty() ? defaultLayoutJsonStyleProperties() : options_.styleProperties;
  }

  JsonValue run(const LayoutJsonPageInfo& info) {
    JsonValue root = JsonValue::object();
    root.set("format", "cpp_html-layout");
    root.set("version", 1);
    root.set("generator", info.generator.isNull() ? std::string("html_render 0.1") : info.generator.toUtf8());
    root.set("url", info.url.toUtf8());
    JsonValue viewport = JsonValue::object();
    viewport.set("width", info.viewportWidth);
    viewport.set("height", info.viewportHeight);
    viewport.set("deviceScaleFactor", static_cast<double>(info.deviceScaleFactor));
    root.set("viewport", std::move(viewport));
    root.set("document", documentJson());
    JsonValue names = JsonValue::array();
    for (css::PropertyId id : properties_) names.push(std::string(css::propertyName(id)));
    root.set("styleProperties", std::move(names));
    if (dom::Element* e = doc_.documentElement()) visit(*e, -1, "");
    root.set("nodes", JsonValue(std::move(nodes_)));
    if (!frames_.empty()) root.set("frames", JsonValue(std::move(frames_)));
    return root;
  }

 private:
  JsonValue documentJson() {
    JsonValue d = JsonValue::object();
    double sw = view_.documentRect().width.toDouble(), sh = view_.documentRect().height.toDouble();
    if (dom::Element* se = scrollingElement(doc_)) {
      sw = scrollWidth(*se);
      sh = scrollHeight(*se);
    }
    d.set("scrollWidth", r64(sw));
    d.set("scrollHeight", r64(sh));
    d.set("scrollX", r64(scrollX_));
    d.set("scrollY", r64(scrollY_));
    d.set("compatMode", doc_.compatMode().toUtf8());
    d.set("title", doc_.title().toUtf8());
    return d;
  }

  // ARCHITECTURE.md §14.2 path segment: name[k], k = 1-based index among same-namespace, same-name siblings.
  static std::string segment(const dom::Element& e) {
    unsigned k = 1;
    for (dom::Element* s = dom::ElementTraversal::previousSibling(e); s; s = dom::ElementTraversal::previousSibling(*s))
      if (s->localName() == e.localName() && s->namespaceURI() == e.namespaceURI()) ++k;
    const char* ns = namespaceTag(e);
    std::string prefix = ns && (std::string(ns) == "svg" || std::string(ns) == "math") ? std::string(ns) + ":" : "";
    return prefix + e.localName().toUtf8() + "[" + std::to_string(k) + "]";
  }

  void visit(dom::Element& e, int parent, const std::string& parentPath) {
    const int index = static_cast<int>(nodes_.size());
    const std::string path = parentPath + "/" + segment(e);
    nodes_.push_back(nodeJson(e, index, parent, path));
    if (options_.dumpChildFrame && isFrameOwner(e)) {
      JsonValue child = options_.dumpChildFrame(e);
      if (child.isObject()) {
        JsonValue frame = JsonValue::object();
        frame.set("ownerIndex", index);
        for (auto& [k, v] : child.asObject()) frame.set(k, v);
        frames_.push_back(std::move(frame));
      }
    }
    for (dom::Element* c = dom::ElementTraversal::firstChild(e); c; c = dom::ElementTraversal::nextSibling(*c))
      visit(*c, index, path);
    if (options_.includeShadow) {
      if (dom::ShadowRoot* root = e.shadowRoot()) {
        for (dom::Element* c = dom::ElementTraversal::firstChild(*root); c; c = dom::ElementTraversal::nextSibling(*c))
          visit(*c, index, path + "/#shadow-root");
      }
    }
  }

  JsonValue offsetRect(const gfx::DoubleRect& r) const {
    return rectJson(r.x + scrollX_, r.y + scrollY_, r.width, r.height);
  }

  JsonValue nodeJson(dom::Element& e, int index, int parent, const std::string& path) {
    JsonValue n = JsonValue::object();
    n.set("index", index);
    n.set("parent", parent);
    n.set("path", path);
    n.set("tag", e.localName().toUtf8());
    if (const char* ns = namespaceTag(e)) n.set("ns", ns);
    const AtomicString& id = e.getAttribute(AtomicString("id"));
    if (!id.isNull()) n.set("id", id.toUtf8());
    const AtomicString& cls = e.getAttribute(AtomicString("class"));
    if (!cls.isNull()) n.set("class", cls.toUtf8());

    RefPtr<dom::DOMRectList> rects = getClientRects(e);
    if (rects->length() == 0) {
      n.set("box", nullptr);
    } else {
      RefPtr<dom::DOMRect> b = getBoundingClientRect(e);
      JsonValue box = offsetRect({b->x(), b->y(), b->width(), b->height()});
      JsonValue list = JsonValue::array();
      for (unsigned i = 0; i < rects->length(); ++i) {
        dom::DOMRect* r = rects->item(i);
        list.push(offsetRect({r->x(), r->y(), r->width(), r->height()}));
      }
      const bool onlyBox = list.size() == 1 && list[0] == box;
      n.set("box", box);
      if (!onlyBox) n.set("rects", std::move(list));
    }
    // layout_dump.js: a box (not an inline, table row, row group or column) whose computed overflow-x or overflow-y is
    // auto, scroll or hidden.
    const LayoutObject* o = e.layoutObject();
    if (o && !o->isText() && rects->length() > 0) {
      using style::EOverflow;
      using style::EDisplay;
      auto scrolls = [](EOverflow v) {
        return v == EOverflow::Auto || v == EOverflow::Scroll || v == EOverflow::Hidden;
      };
      const EDisplay d = o->style().display();
      const bool nonContainer = d == EDisplay::Inline || d == EDisplay::Contents || d == EDisplay::None ||
                                d == EDisplay::TableRow || d == EDisplay::TableRowGroup || d == EDisplay::TableHeaderGroup ||
                                d == EDisplay::TableFooterGroup || d == EDisplay::TableColumn || d == EDisplay::TableColumnGroup;
      if (!nonContainer && (scrolls(o->style().overflowX()) || scrolls(o->style().overflowY()))) {
        n.set("scroll", JsonValue(JsonValue::Array{r64(scrollLeft(e)), r64(scrollTop(e)), r64(scrollWidth(e)),
                                                   r64(scrollHeight(e)), r64(clientWidth(e)), r64(clientHeight(e))}));
      }
    }
    if (options_.includeStyle) n.set("style", styleJson(e));
    if (options_.includeText) {
      JsonValue text = textJson(e);
      if (text.size()) n.set("text", std::move(text));
    }
    JsonValue pseudo = pseudoJson(e);
    if (pseudo.size()) n.set("pseudo", std::move(pseudo));
    if (options_.includeFonts) {
      JsonValue fonts = fontsJson(e);
      if (fonts.size()) n.set("fonts", std::move(fonts));
    }
    return n;
  }

  JsonValue styleJson(dom::Element& e) {
    JsonValue list = JsonValue::array();
    RefPtr<css::CSSStyleDeclaration> decl;
    if (doc_.renderingHost()) decl = style::getComputedStyle(e, String());
    for (css::PropertyId id : properties_) {
      String name = String::fromLatin1(css::propertyName(id));
      list.push(decl ? decl->getPropertyValue(name).toUtf8() : std::string());
    }
    return list;
  }

  // One entry per child Text node that has boxes, one fragment per text box (a PhysicalTextFragment cut by the units of
  // its OffsetMapping, as Chrome's DOMSnapshot reports them), [x, y, w, h, start, end]. The boxes of a ::first-letter
  // belong to the Text node too (they come first), as the reference attributes them. Text inside <option> has none.
  JsonValue textJson(dom::Element& e) {
    JsonValue list = JsonValue::array();
    if (e.isHTMLElement() && e.localName() == AtomicString("option")) return list;
    unsigned child = 0;
    for (dom::Node* c = e.firstChild(); c; c = c->nextSibling(), ++child) {
      if (c->isTextNode() && (!c->layoutObject() || !c->layoutObject()->isText())) {
        // Text of a foreign subtree (SVG text) has no CSS fragments: its provider answers with the quads of the characters.
        const LayoutObject* owner = e.layoutObject();
        const ForeignGeometryProvider* provider = owner && owner->isForeign() ? foreignGeometryProviderFor(*owner) : nullptr;
        if (!provider) continue;
        const auto* text = static_cast<const dom::Text*>(c);
        std::optional<gfx::DoubleRect> united;
        for (const gfx::DoubleQuad& q : provider->textQuads(*owner, *text, 0, text->length())) {
          gfx::DoubleRect r = q.boundingBox();
          united = united ? united->uniteEvenIfEmpty(r) : r;
        }
        if (!united) continue;
        // The provider's quads are in the space of the foreign root box; the mapper takes them to the viewport.
        const LayoutBox* root = owner->parentBox();
        if (!root) continue;
        const PhysicalRect local{{LayoutUnit::fromFloatRound(static_cast<float>(united->x)),
                                  LayoutUnit::fromFloatRound(static_cast<float>(united->y))},
                                 {LayoutUnit::fromFloatRound(static_cast<float>(united->width)),
                                  LayoutUnit::fromFloatRound(static_cast<float>(united->height))}};
        JsonValue fr = offsetRect(mapLocalRectToAncestor(*root, local, nullptr,
                                                         kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll).boundingBox());
        fr.push(0);
        fr.push(text->length());
        JsonValue fragments = JsonValue::array();
        fragments.push(std::move(fr));
        JsonValue entry = JsonValue::object();
        entry.set("child", child);
        entry.set("length", text->length());
        entry.set("fragments", std::move(fragments));
        list.push(std::move(entry));
        continue;
      }
      if (!c->isTextNode()) continue;
      const auto& lt = static_cast<const LayoutText&>(*c->layoutObject());
      std::vector<TextBox> boxes;
      // firstLetterPart() is the ::first-letter box split off this text; its text object holds the letters.
      if (const LayoutObject* part = lt.firstLetterPart()) {
        for (const LayoutObject* d = part->isText() ? part : part->firstChild(); d; d = d->nextInPreOrder(part))
          if (d->isText()) collectTextBoxes(static_cast<const LayoutText&>(*d), boxes);
      }
      collectTextBoxes(lt, boxes);
      if (boxes.empty()) continue;
      JsonValue fragments = JsonValue::array();
      for (const TextBox& b : boxes) {
        JsonValue fr = offsetRect(b.rect);
        fr.push(b.start);
        fr.push(b.end);
        fragments.push(std::move(fr));
      }
      JsonValue entry = JsonValue::object();
      entry.set("child", child);
      entry.set("length", static_cast<dom::Text*>(c)->length());
      entry.set("fragments", std::move(fragments));
      list.push(std::move(entry));
    }
    return list;
  }

  // Pseudo-elements with a box. Chrome's DOMSnapshot gives a pseudo the bounds of its last text layout object (its own
  // box is lost when it has none: [0, 0, 0, 0]); the text rects are those of its generated text. The text of a
  // ::first-letter is reported under the Text node, so its list is empty.
  JsonValue pseudoJson(dom::Element& e) {
    JsonValue list = JsonValue::array();
    e.forEachPseudoElementData([&](const dom::PseudoKey& key, const std::shared_ptr<const style::ComputedStyle>&,
                                   LayoutObject* o) {
      std::string type = pseudoType(key);
      if (!o || type.empty()) return;
      if (!o->isBox() && !o->isInline() && !o->isText()) return;
      const bool firstLetter = key.id == dom::PseudoId::FirstLetter;
      std::vector<TextBox> boxes;
      auto visitText = [&](const LayoutObject& d) {
        if (d.isText() && (firstLetter || !d.node())) collectTextBoxes(static_cast<const LayoutText&>(d), boxes);
      };
      visitText(*o);
      for (const LayoutObject* d = o->firstChild(); d; d = d->nextInPreOrder(o)) visitText(*d);
      if (o->isBox() && static_cast<const LayoutBox*>(o)->firstFragment() == nullptr && boxes.empty() && !o->isInline())
        return;  // no box at all (display: none cannot get here; content-visibility skipped)
      JsonValue entry = JsonValue::object();
      entry.set("type", type);
      entry.set("box", boxes.empty() ? rectJson(0, 0, 0, 0) : offsetRect(boxes.back().rect));
      JsonValue text = JsonValue::array();
      if (!firstLetter)
        for (const TextBox& b : boxes) text.push(offsetRect(b.rect));
      entry.set("text", std::move(text));
      list.push(std::move(entry));
    });
    return list;
  }

  // Fonts used by the element's own text fragments (fonts-database compares them with CSS.getPlatformFontsForNode).
  JsonValue fontsJson(dom::Element& e) {
    std::map<const fonts::Font*, unsigned> glyphs;
    std::vector<const fonts::Font*> order;
    for (dom::Node* c = e.firstChild(); c; c = c->nextSibling()) {
      if (!c->layoutObject() || !c->layoutObject()->isText()) continue;
      for (const InlineFragmentRef& ref : static_cast<const LayoutText*>(c->layoutObject())->fragmentRefs()) {
        const PhysicalFragment* f = resolveInlineFragmentRef(ref, nullptr);
        if (!f || !f->isText()) continue;
        const ShapeResultView& s = static_cast<const PhysicalTextFragment&>(*f).shape();
        if (!s.result || !s.result->font) continue;
        const fonts::Font* font = s.result->font.get();
        if (!glyphs.count(font)) order.push_back(font);
        glyphs[font] += s.endGlyph - s.startGlyph;
      }
    }
    JsonValue list = JsonValue::array();
    for (const fonts::Font* f : order) {
      JsonValue entry = JsonValue::object();
      entry.set("family", f->data().styleInfo().family.toUtf8());
      entry.set("postScriptName", f->data().styleInfo().postScriptName.toUtf8());
      entry.set("glyphs", glyphs[f]);
      list.push(std::move(entry));
    }
    return list;
  }

  dom::Document& doc_;
  LayoutView& view_;
  const LayoutJsonOptions& options_;
  std::vector<css::PropertyId> properties_;
  double scrollX_ = 0, scrollY_ = 0;
  JsonValue::Array nodes_, frames_;
};

void serializeWithNodeLines(const JsonValue& v, std::string& out) {
  if (!v.isObject()) {
    out += v.serialize(0);
    return;
  }
  out.push_back('{');
  bool first = true;
  for (const auto& [key, value] : v.asObject()) {
    if (!first) out.push_back(',');
    first = false;
    out += JsonValue(key).serialize(0);
    out.push_back(':');
    if ((key == "nodes" || key == "frames") && value.isArray() && value.size()) {
      out += "[\n";
      for (size_t i = 0; i < value.size(); ++i) {
        if (i) out += ",\n";
        if (key == "frames") serializeWithNodeLines(value[i], out);
        else out += value[i].serialize(0);
      }
      out += "\n]";
    } else {
      out += value.serialize(0);
    }
  }
  out.push_back('}');
}

}  // namespace

const std::vector<css::PropertyId>& defaultLayoutJsonStyleProperties() {
  static const std::vector<css::PropertyId> ids = [] {
    static const char* const names[] = {"display", "position", "float", "clear", "box-sizing", "width", "height",
        "margin-top", "margin-right", "margin-bottom", "margin-left", "padding-top", "padding-right", "padding-bottom",
        "padding-left", "border-top-width", "border-right-width", "border-bottom-width", "border-left-width",
        "writing-mode", "direction", "color", "background-color", "font-family", "font-size", "font-weight",
        "font-style", "line-height", "text-align", "white-space", "visibility", "opacity", "z-index", "overflow-x",
        "overflow-y", "transform"};
    std::vector<css::PropertyId> v;
    for (const char* n : names)
      if (css::PropertyId id = css::propertyIdFromName(std::string_view(n)); id != css::PropertyId::Invalid)
        v.push_back(id);
    return v;
  }();
  return ids;
}

JsonValue dumpLayoutJson(dom::Document& document, LayoutView& view, const LayoutJsonPageInfo& info,
                         const LayoutJsonOptions& options) {
  document.updateStyleAndLayoutIfNeeded();
  return Dumper(document, view, options).run(info);
}

std::string serializeLayoutJson(const JsonValue& v) {
  std::string out;
  serializeWithNodeLines(v, out);
  out.push_back('\n');
  return out;
}

}  // namespace web::layout
