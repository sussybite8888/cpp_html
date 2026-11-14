// LayoutTreeBuilder: keeps the box tree in sync with the flat tree after style recalc (docs/design/layout.md §3): one
// object per rendered element, LayoutText per rendered text node, anonymous boxes, generated content, markers,
// ::first-letter, the top layer. Created by w0-layout; owned by layout-tree. The code is in tree/*.cpp.
#pragma once

#include <memory>
#include <unordered_set>
#include <vector>

#include "style/style_engine.h"

namespace web::dom {
class Document;
class Element;
class Node;
class Text;
}  // namespace web::dom

namespace web::layout {

class LayoutBox;
class LayoutObject;
class LayoutText;
class LayoutView;

class LayoutTreeBuilder {
 public:
  explicit LayoutTreeBuilder(LayoutView&);
  // After style recalc: applies the style changes, reconciles the box tree with the flat tree when the DOM changed,
  // normalizes changed child lists (anonymous boxes, table and ruby fixup), updates the top layer and the counters.
  void update(dom::Document&, const std::vector<style::StyleRecalcChange>& changes);
  void rebuildAll(dom::Document&);  // first layout and full reattach
  void detachSubtree(dom::Node&);   // synchronous detach (LayoutDetachClient)
  // Character data changed (RenderingHost::textChanged): updates, creates or removes the node's LayoutText.
  void textChanged(dom::Text&);
  // DOM mutations do not always produce style changes (a new Text node, a replaced Text's data), so LayoutView::layout
  // calls this first: a no-op unless the document's tree version moved since the last sync.
  void syncIfDomChanged();

  // For the table and ruby fixups (table_fixup.h, ruby_fixup.h), which run after normalization and must be idempotent:
  // a new anonymous box whose style inherits from `parent` (CSS 2.1 §9.2.1.1, CSS Tables 3 §3.1).
  std::unique_ptr<LayoutBox> createAnonymousBox(const style::ComputedStyle& parent,
                                                style::EDisplay display = style::EDisplay::Block) const;
  LayoutView& view() const { return view_; }

  // Deeper boxes are not generated: the layout algorithms recurse per box, and a script can build a tree of any depth.
  // Parser-built trees stop at 512 elements; each may add one anonymous wrapper.
  static constexpr int kMaxTreeDepth = 1100;

 private:
  // Where children go while attaching or reconciling one flat-tree parent; display: contents shares its parent's.
  struct AttachContext {
    LayoutObject* parent = nullptr;      // the box tree parent
    LayoutObject* before = nullptr;      // the object to insert before (possibly inside an anonymous box of parent)
    LayoutObject* prevInFlow = nullptr;  // last in-flow object attached in this context (white space decisions)
    int depth = 0;
  };

  // tree/layout_tree_builder.cpp
  void attachNode(dom::Node&, AttachContext&);
  void attachElement(dom::Element&, AttachContext&);
  void attachText(dom::Text&, AttachContext&);
  void attachChildren(dom::Node&, AttachContext&);
  void attachElementContents(dom::Element&, LayoutObject& object, int depth);
  LayoutObject* insert(std::unique_ptr<LayoutObject>, AttachContext&);
  bool textIsRendered(const dom::Text&, const AttachContext&) const;
  void reconcileChildren(dom::Node&, AttachContext&, LayoutObject*& cursor, bool deep);
  void reconcileBox(dom::Element&, LayoutObject& object, bool deep, int depth);
  static int depthOf(const LayoutObject&);
  void reconcileFrom(dom::Element&);
  void moveToCursor(LayoutObject&, AttachContext&, LayoutObject*& cursor);
  void reconcileContentsPseudo(dom::Element&, dom::PseudoId, AttachContext&, LayoutObject*& cursor);
  void syncDocument(dom::Document&);
  void syncLogicalText(dom::Text&, LayoutText&);
  void applyStyleChange(const style::StyleRecalcChange&);
  bool markersOutOfDate(dom::Element&) const;
  void refreshDerivedStyles(dom::Element&, LayoutObject* object, const style::StyleDifference&);
  void destroyObject(LayoutObject&);
  void detachElementPseudos(dom::Element&);
  LayoutObject* layoutParentFor(const dom::Node&) const;
  void updateTopLayer(dom::Document&);
  bool inTopLayer(const dom::Element& e) const { return !topLayerElements_.empty() && topLayerElements_.count(&e); }
  void finish(bool countersMayHaveChanged = true);
  void markChildListChanged(LayoutObject&);
  void flushChildLists(LayoutObject&);

  // tree/anonymous_boxes.cpp
  void normalizeChildList(LayoutObject&);
  void normalizeBlockContainer(LayoutBox&);
  void normalizeFlexOrGridItems(LayoutBox&);
  void normalizeInline(LayoutObject&);
  void wrapRun(LayoutObject& parent, LayoutObject* first, LayoutObject* end);
  void unwrap(LayoutObject& parent, LayoutBox& wrapper);
  void moveChild(LayoutObject& child, LayoutObject& newParent, LayoutObject* before);

  // tree/generated_content.cpp
  struct MarkerPlan {
    std::shared_ptr<const style::ComputedStyle> style;
    RefPtr<style::StyleImage> image;
    bool generates = false;
    bool inside = false;
    bool normal = false;  // `content: normal`: the children come from list-style, not from `content`
    bool showsImage = false;
  };
  std::shared_ptr<const style::ComputedStyle> markerStyle(dom::Element&, const dom::PseudoKey&,
                                                          const style::ComputedStyle& itemStyle) const;
  MarkerPlan planMarker(dom::Element&, const dom::PseudoKey&, const style::ComputedStyle& itemStyle, const LayoutObject& item) const;
  static bool markerIsCurrent(const LayoutObject* existing, const MarkerPlan&);
  void attachMarker(dom::Element&, const dom::PseudoKey* outer, const style::ComputedStyle& itemStyle, LayoutObject&);
  LayoutObject* attachPseudo(dom::Element&, const dom::PseudoKey&, std::shared_ptr<const style::ComputedStyle>,
                             AttachContext&);
  void attachGeneratedContent(const style::ComputedStyle&, LayoutObject&);
  void attachNestedPseudos(dom::Element&, const dom::PseudoKey&, LayoutObject&, int depth);
  void attachStandardPseudo(dom::Element&, dom::PseudoId, AttachContext&);
  void attachScrollPseudos(dom::Element&, const style::ComputedStyle&, AttachContext&, bool preceding);
  void attachScrollMarkers(dom::Element& scroller, LayoutObject& group);
  void attachControlPseudos(dom::Element&, const style::ComputedStyle&, AttachContext&);
  void attachViewTransitionTree(dom::Element& root);
  std::shared_ptr<const style::ComputedStyle> resolveExtraPseudo(dom::Element&, const dom::PseudoKey&,
                                                                 const style::ComputedStyle& parent) const;

  // tree/first_letter.cpp
  void updateFirstLetter(dom::Element&, LayoutObject& box);
  void undoFirstLetter(LayoutObject& letterBox);
  std::shared_ptr<const style::ComputedStyle> firstLetterStyle(dom::Element&) const;
  LayoutText* findFirstLetterText(LayoutObject& box, size_t& length) const;

  LayoutView& view_;
  std::unordered_set<const dom::Element*> topLayerElements_;
  const dom::Element* attachingTopLayerElement_ = nullptr;
  uint64_t syncedTreeVersion_ = 0;
  bool built_ = false, needsDocumentSync_ = false;
};

// style::LayoutDetachClient: removal from the DOM detaches the subtree synchronously.
class LayoutTreeDetacher final : public style::LayoutDetachClient {
 public:
  explicit LayoutTreeDetacher(LayoutTreeBuilder& b) : builder_(b) {}
  void detachSubtree(dom::Node& node) override { builder_.detachSubtree(node); }

 private:
  LayoutTreeBuilder& builder_;
};

}  // namespace web::layout
