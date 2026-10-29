// The table model's DOM interfaces (HTML §4.9): table, caption, col/colgroup, thead/tbody/tfoot, tr, td/th, with the
// legacy presentational attributes of HTML §15.3.8 (Blink's HTMLTableElement, HTMLTablePartElement, HTMLTableCellElement).
#pragma once

#include "dom/collections.h"
#include "html/elements/html_element.h"

namespace web::dom {
class HTMLCollection;
}

namespace web::html {

class HTMLTableCaptionElement;
class HTMLTableSectionElement;
class HTMLTableRowElement;
class HTMLTableCellElement;

class HTMLTableElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTableElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLTableElement() override;

  HTMLTableCaptionElement* caption() const;
  void setCaption(HTMLTableCaptionElement* value, ExceptionState& es);
  RefPtr<HTMLTableCaptionElement> createCaption();
  void deleteCaption();
  HTMLTableSectionElement* tHead() const;
  void setTHead(HTMLTableSectionElement* value, ExceptionState& es);
  RefPtr<HTMLTableSectionElement> createTHead();
  void deleteTHead();
  HTMLTableSectionElement* tFoot() const;
  void setTFoot(HTMLTableSectionElement* value, ExceptionState& es);
  RefPtr<HTMLTableSectionElement> createTFoot();
  void deleteTFoot();
  dom::HTMLCollection* tBodies();
  RefPtr<HTMLTableSectionElement> createTBody();
  dom::HTMLCollection* rows();
  RefPtr<HTMLTableRowElement> insertRow(ExceptionState& es) { return insertRow(-1, es); }
  RefPtr<HTMLTableRowElement> insertRow(int index, ExceptionState& es);
  void deleteRow(int index, ExceptionState& es);

  // The rows of the table in the order of the `rows` collection (HTML §4.9.1): the head's rows, the body rows and
  // direct tr children in tree order, then the foot's rows.
  std::vector<HTMLTableRowElement*> orderedRows() const;

  bool isTableElement() const override { return true; }
  void attributeChanged(const dom::AttributeModification& mod) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 private:
  RefPtr<dom::HTMLCollection> tBodies_, rows_;
};

class HTMLTableCaptionElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTableCaptionElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

// col and colgroup.
class HTMLTableColElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTableColElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  unsigned span() const;  // clamped to 1..1000, default 1
  void setSpan(unsigned value);
  // Binding-facing reflection shim for [ReflectDefault=1, ReflectRange=(1, 1000)] span.
  const AtomicString& getAttribute(const AtomicString& name) const;
  using HTMLElement::getAttribute;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

// thead, tbody, tfoot.
class HTMLTableSectionElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTableSectionElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLTableSectionElement() override;
  dom::HTMLCollection* rows();
  RefPtr<HTMLTableRowElement> insertRow(ExceptionState& es) { return insertRow(-1, es); }
  RefPtr<HTMLTableRowElement> insertRow(int index, ExceptionState& es);
  void deleteRow(int index, ExceptionState& es);
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 private:
  RefPtr<dom::HTMLCollection> rows_;
};

class HTMLTableRowElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTableRowElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLTableRowElement() override;
  int rowIndex() const;         // position in the table's rows collection, -1 outside a table
  int sectionRowIndex() const;  // position in the parent's tr children, -1 outside table/thead/tbody/tfoot
  dom::HTMLCollection* cells();
  RefPtr<HTMLTableCellElement> insertCell(ExceptionState& es) { return insertCell(-1, es); }
  RefPtr<HTMLTableCellElement> insertCell(int index, ExceptionState& es);
  void deleteCell(int index, ExceptionState& es);
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 private:
  RefPtr<dom::HTMLCollection> cells_;
};

// td and th.
class HTMLTableCellElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTableCellElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  unsigned colSpan() const;  // 1..1000, default 1 (HTML §4.9.11)
  void setColSpan(unsigned value);
  unsigned rowSpan() const;  // 0..65534, default 1
  void setRowSpan(unsigned value);
  int cellIndex() const;     // position in the parent tr's cells, -1 outside a tr
  String scope() const;      // limited to only known values: row, col, rowgroup, colgroup, auto
  void setScope(const String& value);
  // Binding-facing reflection shim for the clamped colSpan / rowSpan.
  const AtomicString& getAttribute(const AtomicString& name) const;
  using HTMLElement::getAttribute;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

}  // namespace web::html
