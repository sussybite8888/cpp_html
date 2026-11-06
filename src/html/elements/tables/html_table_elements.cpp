#include "html/elements/tables/html_table_elements.h"

#include <algorithm>

#include "base/string_utils.h"
#include "dom/collections.h"
#include "dom/node_traversal.h"
#include "generated/dom/element_names.h"
#include "html/elements/sections/core_support.h"

namespace web::html {

using dom::Element;
using dom::QualifiedName;

namespace {

bool isTag(const dom::Node* n, const char* name) {
  return n && n->isElementNode() && static_cast<const Element*>(n)->isHTMLElement() && static_cast<const Element*>(n)->localName() == name;
}
bool isSection(const dom::Node* n) { return isTag(n, "thead") || isTag(n, "tbody") || isTag(n, "tfoot"); }

Element* firstChildTag(const Element& parent, const char* name) {
  for (dom::Node* c = parent.firstChild(); c; c = c->nextSibling())
    if (isTag(c, name)) return static_cast<Element*>(c);
  return nullptr;
}

RefPtr<Element> createHTML(dom::Document& document, const AtomicString& name) {
  return document.createElement(QualifiedName::html(name), false);
}

void indexError(ExceptionState& es, int index, int lo, int hiExclusive, bool inclusiveHigh) {
  es.throwDOMException(DOMExceptionCode::IndexSizeError, "The provided index (" + String::number(index) + ") is outside the range [" +
                                                             String::number(lo) + ", " + String::number(hiExclusive) + (inclusiveHigh ? "]." : ")."));
}

// Direct tr children of `parent`.
std::vector<Element*> rowChildren(const Element& parent) {
  std::vector<Element*> rows;
  for (dom::Node* c = parent.firstChild(); c; c = c->nextSibling())
    if (isTag(c, "tr")) rows.push_back(static_cast<Element*>(c));
  return rows;
}

bool nameIn(const QualifiedName& name, std::initializer_list<const char*> names) {
  if (!name.namespaceURI().isNull()) return false;
  for (const char* n : names)
    if (name.localName() == n) return true;
  return false;
}

// HTMLTablePartElement hints (Blink): bgcolor, background, align, valign, height of rows, row groups and cells.
void addTablePartHints(dom::PresentationalHintCollector& out, const Element& e, bool height) {
  core::addColorHint(out, "background-color", e.getAttribute(CORE_ATTR("bgcolor")));
  core::addBackgroundHint(out, e, e.getAttribute(CORE_ATTR("background")));
  const AtomicString& align = e.getAttribute(CORE_ATTR("align"));
  if (align.equalsIgnoringASCIICase(u"absmiddle")) out.add("text-align", "center");  // Blink: HTMLTablePartElement
  else core::addAlignTextHint(out, align);
  const AtomicString& valign = e.getAttribute(CORE_ATTR("valign"));
  if (!valign.isNull() && !valign.isEmpty()) out.add("vertical-align", valign.string());
  if (height) core::addDimensionHint(out, "height", e.getAttribute(CORE_ATTR("height")));
}

// The border width of table[border] (Blink ParseBorderWidthAttribute): the empty string and an unparsable value count as 1.
unsigned tableBorderWidth(const Element& table) {
  const AtomicString& v = table.getAttribute(CORE_ATTR("border"));
  if (v.isNull()) return 0;
  if (v.isEmpty()) return 1;
  std::optional<unsigned> n = parseHTMLNonNegativeInteger(v.view());
  return n ? *n : 1;
}

// Blink String::ToInt over cellpadding: the leading (signed) decimal integer after ASCII whitespace, 0 when there is none.
int leadingInt(StringView v) {
  size_t i = 0;
  while (i < v.length() && (v[i] == ' ' || v[i] == '\t' || v[i] == '\n' || v[i] == '\f' || v[i] == '\r')) ++i;
  bool neg = false;
  if (i < v.length() && (v[i] == '+' || v[i] == '-')) neg = v[i++] == '-';
  long long n = 0;
  for (; i < v.length() && v[i] >= '0' && v[i] <= '9'; ++i) {
    n = n * 10 + (v[i] - '0');
    if (n > 0x80000000LL) return 0;  // Blink's ToInt reports overflow as 0
  }
  if (neg ? n > 0x80000000LL : n > 0x7fffffffLL) return 0;
  return static_cast<int>(neg ? -n : n);
}

enum class Rules { Unset, None, Groups, All, Cols, Rows };

// The recognized values of table[rules] (HTML §15.3.8); anything else counts as unset.
Rules parseRules(const AtomicString& v) {
  if (v.equalsIgnoringASCIICase(u"none")) return Rules::None;
  if (v.equalsIgnoringASCIICase(u"groups")) return Rules::Groups;
  if (v.equalsIgnoringASCIICase(u"all")) return Rules::All;
  if (v.equalsIgnoringASCIICase(u"cols")) return Rules::Cols;
  if (v.equalsIgnoringASCIICase(u"rows")) return Rules::Rows;
  return Rules::Unset;
}

}  // namespace

// --- table --------------------------------------------------------------------------------------------------------------------

HTMLTableElement::~HTMLTableElement() = default;

HTMLTableCaptionElement* HTMLTableElement::caption() const {
  return dynamic_cast<HTMLTableCaptionElement*>(firstChildTag(*this, "caption"));
}
void HTMLTableElement::setCaption(HTMLTableCaptionElement* value, ExceptionState& es) {
  deleteCaption();
  if (value) insertBefore(RefPtr<dom::Node>(value), firstChild(), es);
}
RefPtr<HTMLTableCaptionElement> HTMLTableElement::createCaption() {
  if (HTMLTableCaptionElement* existing = caption()) return existing;
  RefPtr<Element> created = createHTML(document(), html_names::kCaption);
  IgnoredExceptionState es;
  insertBefore(created, firstChild(), es);
  return RefPtr<HTMLTableCaptionElement>(dynamic_cast<HTMLTableCaptionElement*>(created.get()));
}
void HTMLTableElement::deleteCaption() {
  if (Element* c = firstChildTag(*this, "caption")) removeChildInternal(*c);
}

HTMLTableSectionElement* HTMLTableElement::tHead() const { return dynamic_cast<HTMLTableSectionElement*>(firstChildTag(*this, "thead")); }
HTMLTableSectionElement* HTMLTableElement::tFoot() const { return dynamic_cast<HTMLTableSectionElement*>(firstChildTag(*this, "tfoot")); }

void HTMLTableElement::setTHead(HTMLTableSectionElement* value, ExceptionState& es) {
  if (value && !isTag(value, "thead")) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The new table header element is not a 'THEAD' element.");
    return;
  }
  deleteTHead();
  if (!value) return;
  // HTML §4.9.1: before the first child element that is neither a caption nor a colgroup.
  dom::Node* reference = firstChild();
  while (reference && !(reference->isElementNode() && !isTag(reference, "caption") && !isTag(reference, "colgroup"))) reference = reference->nextSibling();
  insertBefore(RefPtr<dom::Node>(value), reference, es);
}
RefPtr<HTMLTableSectionElement> HTMLTableElement::createTHead() {
  if (HTMLTableSectionElement* existing = tHead()) return existing;
  RefPtr<Element> created = createHTML(document(), html_names::kThead);
  RefPtr<HTMLTableSectionElement> section(dynamic_cast<HTMLTableSectionElement*>(created.get()));
  IgnoredExceptionState es;
  setTHead(section.get(), es);
  return section;
}
void HTMLTableElement::deleteTHead() {
  if (Element* h = firstChildTag(*this, "thead")) removeChildInternal(*h);
}
void HTMLTableElement::setTFoot(HTMLTableSectionElement* value, ExceptionState& es) {
  if (value && !isTag(value, "tfoot")) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The new table footer element is not a 'TFOOT' element.");
    return;
  }
  deleteTFoot();
  if (value) appendChild(RefPtr<dom::Node>(value), es);
}
RefPtr<HTMLTableSectionElement> HTMLTableElement::createTFoot() {
  if (HTMLTableSectionElement* existing = tFoot()) return existing;
  RefPtr<Element> created = createHTML(document(), html_names::kTfoot);
  RefPtr<HTMLTableSectionElement> section(dynamic_cast<HTMLTableSectionElement*>(created.get()));
  IgnoredExceptionState es;
  appendChild(created, es);
  return section;
}
void HTMLTableElement::deleteTFoot() {
  if (Element* f = firstChildTag(*this, "tfoot")) removeChildInternal(*f);
}

dom::HTMLCollection* HTMLTableElement::tBodies() {
  if (!tBodies_) {
    tBodies_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::TBodies, [](const Element& e) { return isTag(&e, "tbody"); }, false);
    tBodies_->releaseRootKeepAlive();
  }
  return tBodies_.get();
}

RefPtr<HTMLTableSectionElement> HTMLTableElement::createTBody() {
  RefPtr<Element> created = createHTML(document(), html_names::kTbody);
  // After the last tbody child, else at the end (HTML §4.9.1 createTBody).
  dom::Node* after = nullptr;
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (isTag(c, "tbody")) after = c;
  IgnoredExceptionState es;
  insertBefore(created, after ? after->nextSibling() : nullptr, es);
  return RefPtr<HTMLTableSectionElement>(dynamic_cast<HTMLTableSectionElement*>(created.get()));
}

dom::HTMLCollection* HTMLTableElement::rows() {
  if (!rows_) {
    const Element* table = this;
    rows_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::TableRows,
                                         [table](const Element& e) {
                                           if (!isTag(&e, "tr")) return false;
                                           const dom::ContainerNode* p = e.parentNode();
                                           return p == table || (isSection(p) && p->parentNode() == table);
                                         });
    rows_->setReorder([table](std::vector<Element*>& list) {
      // HTML §4.9.1 table.rows: the rows of thead children first, then the tbody and direct tr rows in tree order, then tfoot.
      auto rank = [table](const Element* row) {
        const dom::ContainerNode* p = row->parentNode();
        if (p == table) return 1;
        return isTag(p, "thead") ? 0 : isTag(p, "tfoot") ? 2 : 1;
      };
      std::stable_sort(list.begin(), list.end(), [&](const Element* a, const Element* b) { return rank(a) < rank(b); });
    });
    rows_->releaseRootKeepAlive();
  }
  return rows_.get();
}

std::vector<HTMLTableRowElement*> HTMLTableElement::orderedRows() const {
  std::vector<Element*> list;
  auto addRows = [&](const Element& parent) {
    for (Element* r : rowChildren(parent)) list.push_back(r);
  };
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (isTag(c, "thead")) addRows(*static_cast<Element*>(c));
  for (dom::Node* c = firstChild(); c; c = c->nextSibling()) {
    if (isTag(c, "tbody")) addRows(*static_cast<Element*>(c));
    else if (isTag(c, "tr")) list.push_back(static_cast<Element*>(c));
  }
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (isTag(c, "tfoot")) addRows(*static_cast<Element*>(c));
  std::vector<HTMLTableRowElement*> out;
  for (Element* e : list)
    if (auto* row = dynamic_cast<HTMLTableRowElement*>(e)) out.push_back(row);
  return out;
}

RefPtr<HTMLTableRowElement> HTMLTableElement::insertRow(int index, ExceptionState& es) {
  std::vector<HTMLTableRowElement*> rows = orderedRows();
  int count = static_cast<int>(rows.size());
  if (index < -1 || index > count) {
    indexError(es, index, -1, count, true);
    return nullptr;
  }
  RefPtr<Element> row = createHTML(document(), html_names::kTr);
  if (rows.empty()) {
    Element* body = nullptr;
    for (dom::Node* c = firstChild(); c; c = c->nextSibling())
      if (isTag(c, "tbody")) body = static_cast<Element*>(c);
    RefPtr<Element> created;
    if (!body) {
      created = createHTML(document(), html_names::kTbody);
      appendChild(created, es);
      body = created.get();
    }
    body->appendChild(row, es);
  } else if (index == -1 || index == count) {
    rows.back()->parentNode()->appendChild(row, es);
  } else {
    rows[index]->parentNode()->insertBefore(row, rows[index], es);
  }
  return RefPtr<HTMLTableRowElement>(dynamic_cast<HTMLTableRowElement*>(row.get()));
}

void HTMLTableElement::deleteRow(int index, ExceptionState& es) {
  std::vector<HTMLTableRowElement*> rows = orderedRows();
  int count = static_cast<int>(rows.size());
  if (index < -1 || index >= count) {
    indexError(es, index, -1, count, false);
    return;
  }
  if (count == 0) return;
  HTMLTableRowElement* row = rows[index == -1 ? count - 1 : index];
  row->parentNode()->removeChild(*row, es);
}

void HTMLTableElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  // The cells inherit their padding, borders and spacing from these attributes (they read them in their hints).
  if (nameIn(mod.name, {"cellpadding", "border", "rules", "frame", "bordercolor"})) setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

bool HTMLTableElement::isPresentationAttribute(const QualifiedName& name) const {
  return nameIn(name, {"width", "height", "bgcolor", "background", "bordercolor", "align", "cellspacing", "border", "frame", "rules"}) ||
         HTMLElement::isPresentationAttribute(name);
}

void HTMLTableElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  core::addDimensionHint(out, "width", getAttribute(CORE_ATTR("width")));
  core::addDimensionHint(out, "height", getAttribute(CORE_ATTR("height")));
  core::addColorHint(out, "background-color", getAttribute(CORE_ATTR("bgcolor")));
  core::addBackgroundHint(out, *this, getAttribute(CORE_ATTR("background")));
  core::addColorHint(out, "border-color", getAttribute(CORE_ATTR("bordercolor")));
  core::addPixelHint(out, "border-spacing", getAttribute(CORE_ATTR("cellspacing")));
  const AtomicString& align = getAttribute(CORE_ATTR("align"));
  if (align.equalsIgnoringASCIICase(u"center")) {
    out.add("margin-left", "auto");
    out.add("margin-right", "auto");
  } else if (align.equalsIgnoringASCIICase(u"left") || align.equalsIgnoringASCIICase(u"right")) {
    out.add("float", align.string().toLowerASCII());
  }
  unsigned border = tableBorderWidth(*this);
  const AtomicString& frame = getAttribute(CORE_ATTR("frame"));
  const bool hasBorderColor = !getAttribute(CORE_ATTR("bordercolor")).isEmpty();
  if (border == 0 && frame.isNull()) {
    // Blink AdditionalPresentationAttributeStyle: without border or frame the table has no border (bordercolor alone draws
    // none, as Chrome shows); a recognized rules value makes it hidden so that it wins border-conflict resolution over the cells.
    if (parseRules(getAttribute(CORE_ATTR("rules"))) != Rules::Unset) out.add("border-style", "hidden");
    return;
  }
  if (border > 0 || !frame.isNull()) {
    // HTML §15.3.8: border width from the border attribute (1 when only frame is given); frame picks the sides.
    out.add("border-width", String::number(border > 0 ? border : 1) + "px");
    // Blink: bordercolor makes the border solid, otherwise outset.
    String sides[4] = {hasBorderColor ? "solid" : "outset", hasBorderColor ? "solid" : "outset", hasBorderColor ? "solid" : "outset",
                       hasBorderColor ? "solid" : "outset"};  // top right bottom left
    if (!frame.isNull()) {
      auto only = [&](bool t, bool r, bool b, bool l) {  // Blink: excluded sides are hidden, not none
        sides[0] = t ? "solid" : "hidden";
        sides[1] = r ? "solid" : "hidden";
        sides[2] = b ? "solid" : "hidden";
        sides[3] = l ? "solid" : "hidden";
      };
      if (frame.equalsIgnoringASCIICase(u"void")) only(0, 0, 0, 0);
      else if (frame.equalsIgnoringASCIICase(u"above")) only(1, 0, 0, 0);
      else if (frame.equalsIgnoringASCIICase(u"below")) only(0, 0, 1, 0);
      else if (frame.equalsIgnoringASCIICase(u"hsides")) only(1, 0, 1, 0);
      else if (frame.equalsIgnoringASCIICase(u"vsides")) only(0, 1, 0, 1);
      else if (frame.equalsIgnoringASCIICase(u"lhs")) only(0, 0, 0, 1);
      else if (frame.equalsIgnoringASCIICase(u"rhs")) only(0, 1, 0, 0);
      else only(1, 1, 1, 1);  // box, border, and anything else
    }
    out.add("border-top-style", sides[0]);
    out.add("border-right-style", sides[1]);
    out.add("border-bottom-style", sides[2]);
    out.add("border-left-style", sides[3]);
  }
}

// --- caption, col ---------------------------------------------------------------------------------------------------------

bool HTMLTableCaptionElement::isPresentationAttribute(const QualifiedName& name) const {
  return nameIn(name, {"align"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLTableCaptionElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  const AtomicString& align = getAttribute(CORE_ATTR("align"));
  if (!align.isNull() && !align.isEmpty()) out.add("caption-side", align.string());
}

unsigned HTMLTableColElement::span() const { return core::reflectedUnsigned(*this, CORE_ATTR("span"), 1, 1, 1000); }
void HTMLTableColElement::setSpan(unsigned value) { core::setReflectedUnsigned(*this, CORE_ATTR("span"), value, 1, 1, 1000); }
const AtomicString& HTMLTableColElement::getAttribute(const AtomicString& name) const {
  if (name == "span") {
    static thread_local AtomicString clamped;
    clamped = AtomicString(String::number(span()));
    return clamped;
  }
  return Element::getAttribute(name);
}
bool HTMLTableColElement::isPresentationAttribute(const QualifiedName& name) const {
  return nameIn(name, {"width", "align", "valign"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLTableColElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  core::addDimensionHint(out, "width", HTMLElement::getAttribute(CORE_ATTR("width")));
  core::addAlignTextHint(out, HTMLElement::getAttribute(CORE_ATTR("align")));
  const AtomicString& valign = HTMLElement::getAttribute(CORE_ATTR("valign"));
  if (!valign.isNull() && !valign.isEmpty()) out.add("vertical-align", valign.string());
}

// --- sections and rows ------------------------------------------------------------------------------------------------

HTMLTableSectionElement::~HTMLTableSectionElement() = default;

dom::HTMLCollection* HTMLTableSectionElement::rows() {
  if (!rows_) {
    rows_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::TableRows, [](const Element& e) { return isTag(&e, "tr"); }, false);
    rows_->releaseRootKeepAlive();
  }
  return rows_.get();
}

RefPtr<HTMLTableRowElement> HTMLTableSectionElement::insertRow(int index, ExceptionState& es) {
  std::vector<Element*> rows = rowChildren(*this);
  int count = static_cast<int>(rows.size());
  if (index < -1 || index > count) {
    indexError(es, index, -1, count, true);
    return nullptr;
  }
  RefPtr<Element> row = createHTML(document(), html_names::kTr);
  insertBefore(row, index == -1 || index == count ? nullptr : rows[index], es);
  return RefPtr<HTMLTableRowElement>(dynamic_cast<HTMLTableRowElement*>(row.get()));
}

void HTMLTableSectionElement::deleteRow(int index, ExceptionState& es) {
  std::vector<Element*> rows = rowChildren(*this);
  int count = static_cast<int>(rows.size());
  if (index < -1 || index >= count) {
    indexError(es, index, -1, count, false);
    return;
  }
  if (count == 0) return;
  removeChild(*rows[index == -1 ? count - 1 : index], es);
}

bool HTMLTableSectionElement::isPresentationAttribute(const QualifiedName& name) const {
  return nameIn(name, {"bgcolor", "background", "align", "valign"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLTableSectionElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  addTablePartHints(out, *this, false);
}

HTMLTableRowElement::~HTMLTableRowElement() = default;

int HTMLTableRowElement::rowIndex() const {
  // The nearest table ancestor (a row's parent is a table or one of its sections).
  const dom::ContainerNode* p = parentNode();
  if (isSection(p)) p = p->parentNode();
  if (!isTag(p, "table")) return -1;
  auto* table = dynamic_cast<const HTMLTableElement*>(p);
  if (!table) return -1;
  std::vector<HTMLTableRowElement*> rows = table->orderedRows();
  for (size_t i = 0; i < rows.size(); ++i)
    if (rows[i] == this) return static_cast<int>(i);
  return -1;
}

int HTMLTableRowElement::sectionRowIndex() const {
  const dom::ContainerNode* p = parentNode();
  if (!isSection(p) && !isTag(p, "table")) return -1;
  int i = 0;
  for (const dom::Node* c = p->firstChild(); c; c = c->nextSibling()) {
    if (c == this) return i;
    if (isTag(c, "tr")) ++i;
  }
  return -1;
}

dom::HTMLCollection* HTMLTableRowElement::cells() {
  if (!cells_) {
    cells_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::TableCells, [](const Element& e) { return isTag(&e, "td") || isTag(&e, "th"); }, false);
    cells_->releaseRootKeepAlive();
  }
  return cells_.get();
}

RefPtr<HTMLTableCellElement> HTMLTableRowElement::insertCell(int index, ExceptionState& es) {
  std::vector<Element*> cells;
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (isTag(c, "td") || isTag(c, "th")) cells.push_back(static_cast<Element*>(c));
  int count = static_cast<int>(cells.size());
  if (index < -1 || index > count) {
    indexError(es, index, -1, count, true);
    return nullptr;
  }
  RefPtr<Element> cell = createHTML(document(), html_names::kTd);
  insertBefore(cell, index == -1 || index == count ? nullptr : cells[index], es);
  return RefPtr<HTMLTableCellElement>(dynamic_cast<HTMLTableCellElement*>(cell.get()));
}

void HTMLTableRowElement::deleteCell(int index, ExceptionState& es) {
  std::vector<Element*> cells;
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (isTag(c, "td") || isTag(c, "th")) cells.push_back(static_cast<Element*>(c));
  int count = static_cast<int>(cells.size());
  if (index < -1 || index >= count) {
    indexError(es, index, -1, count, false);
    return;
  }
  if (count == 0) return;
  removeChild(*cells[index == -1 ? count - 1 : index], es);
}

bool HTMLTableRowElement::isPresentationAttribute(const QualifiedName& name) const {
  return nameIn(name, {"bgcolor", "background", "align", "valign", "height"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLTableRowElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  addTablePartHints(out, *this, true);
}

// --- cells ---------------------------------------------------------------------------------------------------------------------

unsigned HTMLTableCellElement::colSpan() const { return core::reflectedUnsigned(*this, CORE_ATTR("colspan"), 1, 1, 1000); }
void HTMLTableCellElement::setColSpan(unsigned value) { core::setReflectedUnsigned(*this, CORE_ATTR("colspan"), value, 1, 1, 1000); }
unsigned HTMLTableCellElement::rowSpan() const { return core::reflectedUnsigned(*this, CORE_ATTR("rowspan"), 1, 0, 65534); }
void HTMLTableCellElement::setRowSpan(unsigned value) { core::setReflectedUnsigned(*this, CORE_ATTR("rowspan"), value, 1, 0, 65534); }

const AtomicString& HTMLTableCellElement::getAttribute(const AtomicString& name) const {
  if (name == "colspan" || name == "rowspan") {
    static thread_local AtomicString clamped;
    clamped = AtomicString(String::number(name == "colspan" ? colSpan() : rowSpan()));
    return clamped;
  }
  return Element::getAttribute(name);
}

int HTMLTableCellElement::cellIndex() const {
  if (!isTag(parentNode(), "tr")) return -1;
  int i = 0;
  for (const dom::Node* c = parentNode()->firstChild(); c; c = c->nextSibling()) {
    if (c == this) return i;
    if (isTag(c, "td") || isTag(c, "th")) ++i;
  }
  return -1;
}

String HTMLTableCellElement::scope() const {
  return core::enumerated(*this, CORE_ATTR("scope"), {"row", "col", "rowgroup", "colgroup"}, nullptr, nullptr);  // Chrome does not know `auto`
}
void HTMLTableCellElement::setScope(const String& value) { setAttribute(CORE_ATTR("scope"), AtomicString(value)); }

bool HTMLTableCellElement::isPresentationAttribute(const QualifiedName& name) const {
  return nameIn(name, {"bgcolor", "background", "align", "valign", "height", "width", "nowrap"}) || HTMLElement::isPresentationAttribute(name);
}

void HTMLTableCellElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  addTablePartHints(out, *this, true);
  core::addDimensionHint(out, "width", HTMLElement::getAttribute(CORE_ATTR("width")));
  if (hasAttribute(CORE_ATTR("nowrap"))) out.add("white-space", "nowrap");
  // The enclosing table's cellpadding and border/rules decide the cell's padding and borders (HTML §15.3.8).
  Element* table = core::closestHTMLAncestor(*this, "table");
  if (!table) return;
  // Blink keeps padding_ = 1 until cellpadding says otherwise (an empty value resets it to 1, a bad one gives 0).
  const AtomicString& padding = table->getAttribute(CORE_ATTR("cellpadding"));
  int padPx = padding.isNull() || padding.isEmpty() ? 1 : std::max(0, leadingInt(padding.view()));
  out.add("padding", String::number(padPx) + "px");
  // Blink HTMLTableElement::CreateSharedCellStyle / GetCellBorders: rules decides, else the table border (solid with
  // bordercolor, inset otherwise); the cell border color is inherited from the table.
  Rules rules = parseRules(table->getAttribute(CORE_ATTR("rules")));
  bool border = tableBorderWidth(*table) > 0;
  bool solid = rules == Rules::All || rules == Rules::Cols || rules == Rules::Rows;
  bool tableBorder = rules == Rules::Unset && border;
  if (!solid && !tableBorder) return;
  out.add("border-width", "1px");
  String style = (solid || !table->getAttribute(CORE_ATTR("bordercolor")).isEmpty()) ? "solid" : "inset";
  if (rules == Rules::Rows) {
    out.add("border-left-style", "none");
    out.add("border-right-style", "none");
    out.add("border-top-style", style);
    out.add("border-bottom-style", style);
  } else if (rules == Rules::Cols) {
    out.add("border-top-style", "none");
    out.add("border-bottom-style", "none");
    out.add("border-left-style", style);
    out.add("border-right-style", style);
  } else {
    out.add("border-style", style);
  }
  out.add("border-color", "inherit");
}

}  // namespace web::html
