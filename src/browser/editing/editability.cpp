// Editable content, blocks and text controls (HTML §6.8.5 "Making document regions editable", §4.10.18.8 text control
// selections) and the caret geometry the Editor reads from layout (CSSOM View §6.5 range rects, through the geometry
// mapper's text quads).
#include <algorithm>

#include "base/exception_state.h"
#include "browser/editing/editing_internal.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_textarea_element.h"
#include "html/forms/input_types.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "style/computed_style.h"

namespace web::browser::editing {

namespace {

const dom::Element* elementOf(const dom::Node& n) {
  return n.isElementNode() ? static_cast<const dom::Element*>(&n) : n.parentElement();
}

const style::ComputedStyle* styleOf(const dom::Node& n) {
  const dom::Element* e = elementOf(n);
  return e ? e->computedStyle().get() : nullptr;
}

html::HTMLInputElement* asInput(const dom::Element* e) {
  return dynamic_cast<html::HTMLInputElement*>(const_cast<dom::Element*>(e));
}

constexpr uint32_t kMapFlags = layout::kIncludeScroll | layout::kIncludeSticky | layout::kIncludeAnchorScroll;

std::optional<gfx::DoubleRect> boundsOf(const layout::LayoutObject& o, uint32_t extra = 0) {
  std::vector<gfx::DoubleQuad> quads = layout::mapLocalQuadsToViewport(o, kMapFlags | extra);
  if (quads.empty()) return std::nullopt;
  gfx::DoubleRect r = quads.front().boundingBox();
  for (size_t i = 1; i < quads.size(); ++i) {
    gfx::DoubleRect b = quads[i].boundingBox();
    r = gfx::DoubleRect::fromEdges(std::min(r.x, b.x), std::min(r.y, b.y), std::max(r.right(), b.right()),
                                   std::max(r.bottom(), b.bottom()));
  }
  return r;
}

double lineHeightOf(const dom::Node& n) {
  const style::ComputedStyle* s = styleOf(n);
  if (!s) return 16;
  const auto& m = s->primaryFontMetrics();
  double h = m.ascent + m.descent;
  return h > 0 ? h : s->computedFontSize() * 1.2;
}

std::optional<gfx::DoubleRect> textCaret(const dom::Text& t, unsigned offset, bool upstream) {
  const layout::LayoutObject* lo = t.layoutObject();
  if (!lo || !lo->isText()) return std::nullopt;
  offset = std::min(offset, t.length());
  std::vector<gfx::DoubleQuad> quads = layout::textQuads(static_cast<const layout::LayoutText&>(*lo), offset, offset, kMapFlags);
  if (quads.empty()) return std::nullopt;
  gfx::DoubleRect r = (upstream ? quads.front() : quads.back()).boundingBox();
  return gfx::DoubleRect(r.x, r.y, 0, r.height);
}

std::optional<gfx::DoubleRect> edgeOf(const dom::Node& n, bool atEnd, int depth);

std::optional<gfx::DoubleRect> childEdge(const dom::Node& n, bool atEnd, int depth) {
  if (depth > 64) return std::nullopt;
  for (const dom::Node* c = atEnd ? n.lastChild() : n.firstChild(); c; c = atEnd ? c->previousSibling() : c->nextSibling())
    if (auto r = edgeOf(*c, atEnd, depth + 1)) return r;
  return std::nullopt;
}

// The caret before (or after, `atEnd`) a node: text from its first (last) character, an atomic box from its edge, a
// container from its content.
std::optional<gfx::DoubleRect> edgeOf(const dom::Node& n, bool atEnd, int depth) {
  if (n.isTextNode()) {
    const auto& t = static_cast<const dom::Text&>(n);
    return textCaret(t, atEnd ? t.length() : 0, atEnd);
  }
  if (!n.isElementNode()) return std::nullopt;
  const layout::LayoutObject* lo = n.layoutObject();
  if (!lo || isAtomic(n) || isHTMLTag(n, "br")) {
    if (!lo) return childEdge(n, atEnd, depth);  // display: contents
    std::optional<gfx::DoubleRect> b = boundsOf(*lo);
    if (!b) return std::nullopt;
    if (isHTMLTag(n, "br")) return gfx::DoubleRect(b->x, b->y, 0, b->height);
    return gfx::DoubleRect(atEnd ? b->right() : b->x, b->y, 0, b->height);
  }
  if (auto r = childEdge(n, atEnd, depth)) return r;
  std::optional<gfx::DoubleRect> b = boundsOf(*lo, lo->isBox() ? layout::kUseContentBox : 0);
  if (!b) return std::nullopt;
  return gfx::DoubleRect(atEnd && !lo->isBox() ? b->right() : b->x, b->y, 0, std::min(b->height, lineHeightOf(n)));
}

}  // namespace

// --- positions --------------------------------------------------------------------------------------------------------

unsigned childIndex(const dom::Node& n) { return dom::nodeIndex(n); }

bool isValidPosition(const Position& p) { return p.node && p.offset <= dom::nodeLength(*p.node); }

int comparePositions(const Position& a, const Position& b) {
  if (!a.node || !b.node) return a.node ? 1 : b.node ? -1 : 0;
  return dom::compareBoundaryPoints(a, b);
}

// --- editability -------------------------------------------------------------------------------------------------------

bool isHTMLTag(const dom::Node& n, const char* name) {
  return n.isElementNode() && n.isHTMLElement() && static_cast<const dom::Element&>(n).localName() == name;
}

Editability editabilityOf(const dom::Node& node) {
  static const dom::QualifiedName kContentEditable = dom::QualifiedName::attribute(AtomicString("contenteditable"));
  for (const dom::Element* e = elementOf(node); e; e = e->parentElement()) {
    if (!e->isHTMLElement()) continue;
    const AtomicString& v = e->getAttribute(kContentEditable);
    if (v.isNull()) continue;
    if (v.isEmpty() || v.equalsIgnoringASCIICase(u"true")) return Editability::RichText;
    if (v.equalsIgnoringASCIICase(u"plaintext-only")) return Editability::PlaintextOnly;
    if (v.equalsIgnoringASCIICase(u"false")) return Editability::None;
    // An invalid value is the inherit state.
  }
  // designMode makes the document's own tree editable (not shadow trees, not the Document node itself).
  if (node.isInShadowTree() || node.isDocumentNode() || !node.isConnected()) return Editability::None;
  return node.document().designMode() == "on" ? Editability::RichText : Editability::None;
}

dom::Element* editingHostOf(const dom::Node& node) {
  if (!isEditable(node)) return nullptr;
  dom::Element* host = nullptr;
  int guard = 0;
  for (dom::Element* e = const_cast<dom::Element*>(elementOf(node)); e && guard < 4096; e = e->parentElement(), ++guard) {
    if (!isEditable(*e)) break;
    host = e;
  }
  return host;
}

dom::Element* nonEditableIslandOf(const dom::Node& node, const dom::Element& host) {
  if (&node == &host || !host.contains(&node)) return nullptr;
  // The chain below the host, top down: editability only changes at elements with a contenteditable attribute, so
  // the first non-editable element of the chain is the island.
  static const dom::QualifiedName kContentEditable = dom::QualifiedName::attribute(AtomicString("contenteditable"));
  std::vector<dom::Element*> chain;
  for (dom::Element* e = const_cast<dom::Element*>(elementOf(node)); e && e != &host && chain.size() < 4096; e = e->parentElement())
    chain.push_back(e);
  for (auto it = chain.rbegin(); it != chain.rend(); ++it)
    if ((*it)->hasAttribute(kContentEditable) && !isEditable(**it)) return *it;
  return nullptr;
}

Position clampToEditingHost(const Position& p, dom::Element& host, bool endSide) {
  if (!isValidPosition(p)) return p;
  if (!host.contains(p.node.get())) return endSide ? Position{&host, dom::nodeLength(host)} : Position{&host, 0};
  dom::Element* island = nonEditableIslandOf(*p.node, host);
  dom::ContainerNode* parent = island ? island->parentNode() : nullptr;
  if (!parent) return p;
  const unsigned index = childIndex(*island);
  return {parent, endSide ? index : index + 1};
}

bool isBlockLevel(const dom::Node& n) {
  if (!n.isElementNode()) return false;
  if (const layout::LayoutObject* lo = n.layoutObject()) return !lo->isText() && !lo->isInlineLevel();
  if (const style::ComputedStyle* s = static_cast<const dom::Element&>(n).computedStyle().get()) {
    switch (s->display()) {
      case style::EDisplay::Inline: case style::EDisplay::InlineBlock: case style::EDisplay::InlineTable:
      case style::EDisplay::InlineFlex: case style::EDisplay::InlineGrid: case style::EDisplay::WebkitInlineBox:
      case style::EDisplay::Contents: case style::EDisplay::None: case style::EDisplay::Ruby:
      case style::EDisplay::RubyText: case style::EDisplay::Math:
        return false;
      default:
        return true;
    }
  }
  static const char* const kBlocks[] = {"address", "article", "aside", "blockquote", "body", "dd", "details", "div", "dl",
                                        "dt", "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4",
                                        "h5", "h6", "header", "hr", "html", "li", "main", "nav", "ol", "p", "pre", "section",
                                        "summary", "table", "td", "th", "tr", "ul"};
  for (const char* tag : kBlocks)
    if (isHTMLTag(n, tag)) return true;
  return false;
}

bool isAtomic(const dom::Node& n) {
  if (!n.isElementNode()) return false;
  if (const layout::LayoutObject* lo = n.layoutObject(); lo && (lo->isReplaced() || lo->isForeign())) return true;
  static const char* const kAtomic[] = {"img", "input", "select", "textarea", "button", "meter", "progress", "iframe",
                                        "frame", "object", "embed", "video", "audio", "canvas", "hr"};
  for (const char* tag : kAtomic)
    if (isHTMLTag(n, tag)) return true;
  return n.isSVGElement() && !(n.parentNode() && n.parentNode()->isSVGElement());
}

dom::Element* enclosingBlock(const dom::Node& node, dom::Element* limit) {
  int guard = 0;
  for (dom::Element* e = const_cast<dom::Element*>(elementOf(node)); e && guard < 4096; e = e->parentElement(), ++guard) {
    if (e == limit) return limit;
    if (isBlockLevel(*e)) return e;
  }
  return limit;
}

bool collapsesWhiteSpace(const dom::Node& n) {
  const style::ComputedStyle* s = styleOf(n);
  if (!s) return true;
  return s->whiteSpaceCollapse() == style::EWhiteSpaceCollapse::Collapse ||
         s->whiteSpaceCollapse() == style::EWhiteSpaceCollapse::PreserveBreaks;
}

bool preservesNewlines(const dom::Node& n) {
  const style::ComputedStyle* s = styleOf(n);
  if (!s) return false;
  switch (s->whiteSpaceCollapse()) {
    case style::EWhiteSpaceCollapse::Preserve: case style::EWhiteSpaceCollapse::PreserveBreaks:
    case style::EWhiteSpaceCollapse::BreakSpaces:
      return true;
    default:
      return false;
  }
}

bool hasVisibleContent(const dom::Node& root, bool countBreaks) {
  int budget = 100000;
  for (const dom::Node* n = &root; n && budget-- > 0; n = dom::NodeTraversal::next(*n, &root)) {
    if (n->isTextNode()) {
      const String& data = static_cast<const dom::Text*>(n)->data();
      if (data.isEmpty()) continue;
      if (!collapsesWhiteSpace(*n)) return true;
      for (size_t i = 0; i < data.length(); ++i)
        if (data[i] != ' ' && data[i] != '\t' && data[i] != '\n' && data[i] != '\r' && data[i] != '\f') return true;
    } else if (n != &root && ((countBreaks && isHTMLTag(*n, "br")) || isAtomic(*n))) {
      return true;
    }
  }
  return false;
}

// --- text controls ------------------------------------------------------------------------------------------------------

bool isTextArea(const dom::Element* e) { return dynamic_cast<const html::HTMLTextAreaElement*>(e) != nullptr; }

bool isTextControl(const dom::Element* e) {
  if (isTextArea(e)) return true;
  html::HTMLInputElement* input = asInput(e);
  return input && (html::forms::isTextInputType(input->inputType()) || input->inputType() == html::forms::InputType::Number);
}

dom::Element* enclosingTextControl(const dom::Node* node) {
  for (int guard = 0; node && guard < 256; ++guard) {
    if (node->isElementNode() && isTextControl(static_cast<const dom::Element*>(node)))
      return const_cast<dom::Element*>(static_cast<const dom::Element*>(node));
    dom::ShadowRoot* root = node->containingShadowRoot();
    if (!root || !root->isUserAgent()) return nullptr;
    node = &root->host();
  }
  return nullptr;
}

TextControlState textControlState(dom::Element& e) {
  TextControlState s;
  if (auto* area = dynamic_cast<html::HTMLTextAreaElement*>(&e)) {
    s.value = area->value();
    s.start = area->selectionStart();
    s.end = area->selectionEnd();
    s.backward = area->selectionDirection() == "backward";
  } else if (html::HTMLInputElement* input = asInput(&e)) {
    s.value = input->value();
    s.start = input->selectionStart().value_or(static_cast<uint32_t>(s.value.length()));
    s.end = input->selectionEnd().value_or(static_cast<uint32_t>(s.value.length()));
    s.backward = input->selectionDirection() == "backward";
  }
  if (s.value.isNull()) s.value = String::emptyString();
  s.end = std::min<unsigned>(s.end, static_cast<unsigned>(s.value.length()));
  s.start = std::min(s.start, s.end);
  return s;
}

bool textControlIsMutable(dom::Element& e) {
  if (auto* area = dynamic_cast<html::HTMLTextAreaElement*>(&e)) return area->isMutable();
  html::HTMLInputElement* input = asInput(&e);
  return input && input->isMutable();
}

long textControlMaxLength(dom::Element& e) {
  if (auto* area = dynamic_cast<html::HTMLTextAreaElement*>(&e)) return area->maxLength();
  html::HTMLInputElement* input = asInput(&e);
  return input && html::forms::isTextInputType(input->inputType()) ? input->maxLength() : -1;
}

bool isPasswordField(dom::Element& e) {
  html::HTMLInputElement* input = asInput(&e);
  return input && input->inputType() == html::forms::InputType::Password;
}

void setTextControlSelection(dom::Element& e, unsigned start, unsigned end, bool backward) {
  ExceptionState es;
  const std::optional<String> direction = String(backward ? "backward" : "forward");
  if (auto* area = dynamic_cast<html::HTMLTextAreaElement*>(&e)) area->setSelectionRange(start, end, direction, es);
  else if (html::HTMLInputElement* input = asInput(&e); input && html::forms::selectionApplies(input->inputType()))
    input->setSelectionRange(start, end, direction, es);
}

void replaceTextControlRange(dom::Element& e, unsigned start, unsigned end, const String& text, bool selectInserted) {
  ExceptionState es;
  const html::SelectionMode mode = selectInserted ? html::SelectionMode::Select : html::SelectionMode::End;
  if (auto* area = dynamic_cast<html::HTMLTextAreaElement*>(&e)) {
    area->setRangeText(text, start, end, mode, es);
  } else if (html::HTMLInputElement* input = asInput(&e)) {
    if (html::forms::selectionApplies(input->inputType())) {
      input->setRangeText(text, start, end, mode, es);
    } else {
      // email and number have no selection API (§4.10.5.2.10): the value is set as a user edit, which fires `input`
      // itself (see the report: the inputType of that event is insertReplacementText).
      String value = input->value();
      start = std::min<unsigned>(start, static_cast<unsigned>(value.length()));
      end = std::clamp<unsigned>(end, start, static_cast<unsigned>(value.length()));
      input->setValueFromUserEdit(value.substring(0, start) + text.view() + value.substring(end).view());
    }
  }
}

dom::Element* innerEditor(dom::Element& control) {
  dom::ShadowRoot* root = control.userAgentShadowRoot();
  if (!root) return nullptr;
  for (dom::Element* e = dom::ElementTraversal::firstWithin(*root); e; e = dom::ElementTraversal::next(*e, root))
    if (e->idAttribute() == "inner-editor") return e;
  return nullptr;
}

dom::Text* innerEditorText(dom::Element& control) {
  dom::Element* editor = innerEditor(control);
  for (dom::Node* c = editor ? editor->firstChild() : nullptr; c; c = c->nextSibling())
    if (c->isTextNode()) return static_cast<dom::Text*>(c);
  return nullptr;
}

// --- geometry ------------------------------------------------------------------------------------------------------------

std::optional<gfx::DoubleRect> caretRectAt(const Position& p, bool upstream) {
  if (!isValidPosition(p) || !p.node->isConnected()) return std::nullopt;
  dom::Node& n = *p.node;
  if (n.isTextNode()) {
    if (auto r = textCaret(static_cast<dom::Text&>(n), p.offset, upstream)) return r;
    if (!n.parentNode()) return std::nullopt;
    return caretRectAt({n.parentNode(), childIndex(n) + (p.offset > 0 ? 1 : 0)}, upstream);
  }
  if (!n.isContainerNode()) return std::nullopt;
  dom::Node* after = dom::NodeTraversal::childAt(static_cast<dom::ContainerNode&>(n), p.offset);
  dom::Node* before = after ? after->previousSibling() : n.lastChild();
  for (int pass = 0; pass < 2; ++pass) {
    const bool useBefore = (pass == 0) == upstream;
    if (useBefore && before) {
      // After a <br> the caret is on the next line: only the box that follows tells where.
      if (!isHTMLTag(*before, "br"))
        if (auto r = edgeOf(*before, true, 0)) return r;
    } else if (!useBefore && after) {
      if (auto r = edgeOf(*after, false, 0)) return r;
    }
  }
  if (!n.layoutObject()) return std::nullopt;
  std::optional<gfx::DoubleRect> b = boundsOf(*n.layoutObject(), n.layoutObject()->isBox() ? layout::kUseContentBox : 0);
  if (!b) return std::nullopt;
  double y = b->y;
  if (before && isHTMLTag(*before, "br"))
    if (auto br = edgeOf(*before, false, 0)) y = br->bottom();
  return gfx::DoubleRect(b->x, y, 0, lineHeightOf(n));
}

std::optional<gfx::DoubleRect> textControlCaretRect(dom::Element& control, unsigned offset, bool upstream) {
  if (dom::Text* t = innerEditorText(control); t && t->length() > 0) {
    if (auto r = caretRectAt({t, std::min(offset, t->length())}, upstream)) return r;
  }
  dom::Element* editor = innerEditor(control);
  const layout::LayoutObject* lo = editor && editor->layoutObject() ? editor->layoutObject() : control.layoutObject();
  if (!lo) return std::nullopt;
  std::optional<gfx::DoubleRect> b = boundsOf(*lo, lo->isBox() ? layout::kUseContentBox : 0);
  if (!b) return std::nullopt;
  const double h = std::min(b->height > 0 ? b->height : lineHeightOf(control), lineHeightOf(editor ? *editor : control));
  return gfx::DoubleRect(b->x, b->y + std::max(0.0, (b->height - h) / 2 * (isTextArea(&control) ? 0 : 1)), 0, h);
}

std::vector<gfx::DoubleRect> rangeRects(const Position& start, const Position& end) {
  std::vector<gfx::DoubleRect> out;
  if (!isValidPosition(start) || !isValidPosition(end) || comparePositions(start, end) >= 0) return out;
  auto childAt = [](dom::Node& c, unsigned i) {
    return c.isContainerNode() ? dom::NodeTraversal::childAt(static_cast<dom::ContainerNode&>(c), i) : nullptr;
  };
  // The nodes the range touches, in tree order (as CSSOM View's range quads walk them).
  dom::Node* first = start.node->isCharacterDataNode() ? start.node.get()
                     : childAt(*start.node, start.offset) ? childAt(*start.node, start.offset)
                                                          : dom::NodeTraversal::nextSkippingChildren(*start.node);
  dom::Node* stop = end.node->isCharacterDataNode() ? dom::NodeTraversal::nextSkippingChildren(*end.node)
                    : childAt(*end.node, end.offset) ? childAt(*end.node, end.offset)
                                                     : dom::NodeTraversal::nextSkippingChildren(*end.node);
  int budget = 200000;
  for (dom::Node* n = first; n && n != stop && budget-- > 0;) {
    if (n->isTextNode()) {
      auto* t = static_cast<dom::Text*>(n);
      const unsigned a = n == start.node.get() ? start.offset : 0, b = n == end.node.get() ? end.offset : t->length();
      if (const layout::LayoutObject* lo = t->layoutObject(); lo && lo->isText() && a < b)
        for (const gfx::DoubleQuad& q : layout::textQuads(static_cast<const layout::LayoutText&>(*lo), a, b, kMapFlags))
          if (gfx::DoubleRect r = q.boundingBox(); r.width > 0) out.push_back(r);
    } else if (isAtomic(*n) && n->layoutObject() && !n->contains(end.node.get())) {
      if (auto b = boundsOf(*n->layoutObject())) out.push_back(*b);
      n = dom::NodeTraversal::nextSkippingChildren(*n);
      continue;
    }
    n = dom::NodeTraversal::next(*n);
  }
  return out;
}

}  // namespace web::browser::editing
