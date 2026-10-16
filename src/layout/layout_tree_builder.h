// LayoutTreeBuilder: keeps the box tree in sync with the flat tree after style recalc (docs/design/layout.md §3).
// Created by w0-layout (naive: one box per rendered element, LayoutText per rendered text node, ::before/::after,
// no anonymous boxes); owned afterwards by layout-tree.
#pragma once

#include <memory>
#include <vector>

#include "style/style_engine.h"

namespace web::dom {
class Document;
class Element;
class Node;
class Text;
}  // namespace web::dom

namespace web::layout {

class LayoutObject;
class LayoutView;

class LayoutTreeBuilder {
 public:
  explicit LayoutTreeBuilder(LayoutView&);
  // After style recalc: attach new boxes, detach removed ones, reattach on display/content changes, update styles.
  void update(dom::Document&, const std::vector<style::StyleRecalcChange>& changes);
  void rebuildAll(dom::Document&);  // first layout and full reattach
  void detachSubtree(dom::Node&);   // synchronous detach (LayoutDetachClient)
  // Character data changed (RenderingHost::textChanged): updates or (re)creates the node's LayoutText.
  void textChanged(dom::Text&);
  LayoutView& view() const { return view_; }

 private:
  void attach(dom::Node&, LayoutObject& parent, LayoutObject* before);
  void attachChildren(dom::Node& node, LayoutObject& parent, LayoutObject* before);
  void attachPseudo(dom::Element&, dom::PseudoId, LayoutObject& parent);
  void reattach(dom::Element&);
  void syncSubtree(dom::Node&);
  bool textIsRendered(const dom::Text&) const;
  LayoutObject* layoutParentFor(const dom::Node&) const;
  LayoutObject* nextLayoutSibling(const dom::Node&, const LayoutObject& parent) const;
  LayoutView& view_;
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
