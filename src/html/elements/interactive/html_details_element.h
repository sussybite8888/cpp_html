// HTMLDetailsElement and the summary element (HTML §4.11.1, §4.11.2): the details toggle event task with its task
// tracker, the exclusive accordion of the details name group, the UA shadow tree (a summary slot with a default
// "Details" summary, and the content slot that is the ::details-content pseudo-element), and summary activation.
#pragma once

#include "html/elements/html_element.h"

namespace web::html {

class HTMLDetailsElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLDetailsElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLDetailsElement() override;
  // name and open are [Reflect] members.
  bool isOpen() const;
  // The summary for this details: its first summary element child (HTML §4.11.2), or null.
  dom::Element* summaryForDetails() const;
  // The UA shadow tree's slots (created with the element).
  dom::Element* summarySlot() const { return summarySlot_.get(); }
  dom::Element* contentSlot() const { return contentSlot_.get(); }

  // Builds the UA shadow tree (the element factory calls it right after construction).
  void ensureShadowTree() { buildShadowTree(); }
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void childrenChanged(const ChildrenChange& change) override;

 private:
  void buildShadowTree();
  // Assigns the summary for this details to the summary slot and every other slottable child to the content slot
  // (Blink's HTMLDetailsElement::ManuallyAssignSlots).
  void assignSlots();
  void updateContentVisibility();
  void queueToggleEventTask(String oldState, const String& newState);
  // HTML §4.11.1 "ensure details exclusivity by closing other elements if needed" / "... the given element ...".
  void closeOtherElementsInGroup();
  void closeThisIfGroupHasOpenElement();
  RefPtr<dom::Element> summarySlot_, contentSlot_;
  uint64_t toggleTask_ = 0;
  String toggleOldState_;
};

class HTMLSummaryElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO_AS(HTMLElement);

 public:
  HTMLSummaryElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  // "The summary for its parent details": the parent is a details element and this is its first summary child.
  bool isSummaryForParentDetails() const;
  // HTML §4.11.2 activation behavior: toggles the parent details' open attribute.
  bool hasActivationBehavior() const override { return isSummaryForParentDetails(); }
  void activationBehavior(dom::Event& event) override;
  // Chrome: the summary for its parent details is focusable (tab index 0) and interactive.
  bool supportsFocus() const override;
  int tabIndex() const override;
  bool isInteractiveContent() const override { return isSummaryForParentDetails(); }
};

}  // namespace web::html
