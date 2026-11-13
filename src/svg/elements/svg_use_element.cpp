// <use> (SVG 2 §5.6 "The use element"): the instance tree. The element's closed user-agent shadow root holds a clone
// of the referenced element; a <symbol> becomes an <svg> with the symbol's attributes and children, and the use's
// width/height override those of a referenced <svg> or <symbol>. The instance is rebuilt (lazily, in a task) when
// the reference or anything inside the referenced subtree changes, nested uses are instantiated recursively, and
// cycles, depth and size are limited so hostile documents stay bounded.
#include <algorithm>
#include <unordered_map>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/embedded/embedded_support.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"

namespace web::svg {
namespace {

// Limits (Blink bounds `use` nesting the same way): a use may instantiate at most kMaxNodes elements in one build
// across all its nested uses, nested to at most kMaxDepth levels.
constexpr int kMaxDepth = 24;
constexpr size_t kMaxNodes = 4096;

thread_local int gDepth = 0;
thread_local size_t gBudget = 0;

// Which uses reference which targets (by id string and by element), per document, so that a change in the document
// invalidates exactly the uses it can affect without scanning them all.
struct UseRegistry {
  std::unordered_map<AtomicString, std::vector<SVGUseElement*>> byFragment;
  std::unordered_map<const dom::Element*, std::vector<SVGUseElement*>> byTarget;
};
std::unordered_map<const dom::Document*, UseRegistry>& registries() {
  static auto* r = new std::unordered_map<const dom::Document*, UseRegistry>();
  return *r;
}

template <class K>
void eraseUse(std::unordered_map<K, std::vector<SVGUseElement*>>& map, const K& key, SVGUseElement* use) {
  auto it = map.find(key);
  if (it == map.end()) return;
  auto& v = it->second;
  v.erase(std::remove(v.begin(), v.end(), use), v.end());
  if (v.empty()) map.erase(it);
}

// The fragment of a same-document reference "#id" (SVG 2 §5.6: only fragment-only IRIs are same-document), else null.
AtomicString fragmentOf(const String& href) {
  if (href.length() < 2 || href.view()[0] != u'#') return AtomicString();
  return AtomicString(href.substring(1));
}

void forEachElement(dom::Element& root, const std::function<void(dom::Element&)>& fn) {
  fn(root);
  for (dom::Element* e = dom::ElementTraversal::firstWithin(root); e; e = dom::ElementTraversal::next(*e, &root)) fn(*e);
}

}  // namespace

struct SVGUseElement::State {
  bool dirty = true, queued = false, connected = false;
  // What this use (a top-level one: uses inside an instance register with their outermost host) depends on, so the
  // registry can invalidate it: the ids it references and the elements those resolved to.
  std::vector<AtomicString> fragments;
  std::vector<const dom::Element*> targets;
};

SVGUseElement::SVGUseElement(dom::Document& document, const dom::QualifiedName& name)
    : SVGGraphicsElement(document, name), state_(std::make_unique<State>()) {}

SVGUseElement::~SVGUseElement() { clearRegistrations(); }

void SVGUseElement::clearRegistrations() {
  if (state_->fragments.empty() && state_->targets.empty()) return;
  auto it = registries().find(&document());
  if (it != registries().end()) {
    for (const AtomicString& f : state_->fragments) eraseUse(it->second.byFragment, f, this);
    for (const dom::Element* t : state_->targets) eraseUse(it->second.byTarget, t, this);
    if (it->second.byFragment.empty() && it->second.byTarget.empty()) registries().erase(it);
  }
  state_->fragments.clear();
  state_->targets.clear();
}

void SVGUseElement::addRegistration(const AtomicString& fragment, const dom::Element* target) {
  UseRegistry& registry = registries()[&document()];
  auto add = [this](std::vector<SVGUseElement*>& v) {
    if (std::find(v.begin(), v.end(), this) == v.end()) v.push_back(this);
  };
  if (!fragment.isNull() && std::find(state_->fragments.begin(), state_->fragments.end(), fragment) == state_->fragments.end()) {
    state_->fragments.push_back(fragment);
    add(registry.byFragment[fragment]);
  }
  if (target && std::find(state_->targets.begin(), state_->targets.end(), target) == state_->targets.end()) {
    state_->targets.push_back(target);
    add(registry.byTarget[target]);
  }
}

// The use whose instance contains this one (itself for a use in the document).
SVGUseElement* SVGUseElement::outermostUse() {
  SVGUseElement* use = this;
  while (use->correspondingElement()) {
    dom::ShadowRoot* root = use->containingShadowRoot();
    auto* host = root ? dynamic_cast<SVGUseElement*>(root->shadowHost()) : nullptr;
    if (!host) break;
    use = host;
  }
  return use;
}

// SVG 2 §5.6: "href" resolves in the tree scope of the use element; an instance's own use elements resolve in the scope
// of the use they were cloned from (they live in a shadow tree but reference the original document).
SVGElement* SVGUseElement::targetElement() const {
  AtomicString id = fragmentOf(const_cast<SVGUseElement*>(this)->hrefProperty()->baseVal());
  if (id.isNull()) return nullptr;
  const dom::TreeScope& scope = correspondingElement() ? correspondingElement()->treeScope() : treeScope();
  dom::Element* e = scope.getElementById(id);
  return e && e->isSVGElement() ? static_cast<SVGElement*>(e) : nullptr;
}

bool SVGUseElement::hasInstanceTree() const {
  dom::ShadowRoot* root = userAgentShadowRoot();
  return root && root->hasChildNodes();
}

void SVGUseElement::insertedInto(dom::ContainerNode& insertionPoint) {
  SVGGraphicsElement::insertedInto(insertionPoint);
  // A use inside another use's instance is instantiated by the build that created the instance (the insertion
  // notification of a node that a callback just added to the subtree being inserted would otherwise rebuild it).
  if (!isConnected() || correspondingElement()) return;
  state_->connected = true;
  invalidateInstanceTree();
}

void SVGUseElement::removedFrom(dom::ContainerNode& insertionPoint) {
  SVGGraphicsElement::removedFrom(insertionPoint);
  if (isConnected()) return;
  state_->connected = false;
  // Release the instance and the registrations of a use that left the document.
  if (dom::ShadowRoot* root = userAgentShadowRoot()) root->removeAllChildren();
  clearRegistrations();
  state_->dirty = true;
}

void SVGUseElement::svgAttributeChanged(const dom::QualifiedName& name) {
  const AtomicString& local = name.localName();
  if (local == "href" || local == "width" || local == "height") invalidateInstanceTree();
  // x and y only move the instance (localTransform); the tree is unchanged.
}

void SVGUseElement::invalidateInstanceTree() {
  state_->dirty = true;
  if (state_->queued || !isConnected()) return;
  if (gDepth > 0) return;  // inside a build: the enclosing build instantiates its nested uses itself
  // A document with no browsing-context host (a DOMParser or image document, a unit test) has no task loop to wait
  // for, and nothing else would build the instance: build now.
  if (!document().host()) {
    updateInstanceTree();
    return;
  }
  state_->queued = true;
  html::embedded::queueElementTask(*this, [this] {
    state_->queued = false;
    if (state_->dirty && isConnected()) updateInstanceTree();
  });
}

gfx::AffineTransform SVGUseElement::localTransform() const {
  return SVGGraphicsElement::localTransform() * gfx::AffineTransform::translation(lengthValue("x", 0, SVGLengthMode::Width), lengthValue("y", 0, SVGLengthMode::Height));
}

std::optional<gfx::DoubleRect> SVGUseElement::objectBoundingBox() const {
  dom::ShadowRoot* root = userAgentShadowRoot();
  dom::Element* child = root ? dom::ElementTraversal::firstWithin(*root) : nullptr;
  auto* g = dynamic_cast<SVGGraphicsElement*>(child);
  if (!g) return std::nullopt;
  std::optional<gfx::DoubleRect> box = g->objectBoundingBox();
  if (!box) return std::nullopt;
  gfx::AffineTransform m = g->localTransform();
  gfx::DoublePoint a = m.map(gfx::DoublePoint{box->x, box->y}), b = m.map(gfx::DoublePoint{box->x + box->width, box->y + box->height});
  return gfx::DoubleRect(std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x), std::abs(b.y - a.y));
}

namespace {

// SVG 2 §5.6 "use element cycles": following the references of every use in `root`'s subtree must never reach a use
// that is already being followed, nor an element that contains one (the use would instantiate itself). A three-colour
// depth-first search, so a document of nested uses is checked in time linear in the number of uses.
enum class Mark : uint8_t { InProgress = 1, Done = 2 };

bool referencesCycle(SVGElement& root, std::unordered_map<const dom::Element*, Mark>& marks, std::vector<const dom::Element*>& path, int depth) {
  if (depth > kMaxDepth) return true;
  bool cyclic = false;
  forEachElement(root, [&](dom::Element& e) {
    if (cyclic) return;
    auto* use = dynamic_cast<SVGUseElement*>(&e);
    if (!use) return;
    auto it = marks.find(use);
    if (it != marks.end()) {
      cyclic = it->second == Mark::InProgress;
      return;
    }
    SVGElement* target = use->targetElement();
    if (!target) {
      marks[use] = Mark::Done;
      return;
    }
    for (const dom::Element* p : path)
      if (target->contains(p)) {
        cyclic = true;
        return;
      }
    if (target->contains(use)) {
      cyclic = true;
      return;
    }
    marks[use] = Mark::InProgress;
    path.push_back(use);
    if (referencesCycle(*target, marks, path, depth + 1)) cyclic = true;
    path.pop_back();
    marks[use] = Mark::Done;
  });
  return cyclic;
}

size_t subtreeSize(const dom::Element& root) {
  size_t n = 1;
  for (const dom::Element* e = dom::ElementTraversal::firstWithin(root); e; e = dom::ElementTraversal::next(*e, &root)) ++n;
  return n;
}

// Mirrors the original subtree onto its clone: each clone element remembers the element it stands for.
void linkCorresponding(dom::Element& original, dom::Element& clone) {
  if (original.isSVGElement() && clone.isSVGElement()) static_cast<SVGElement&>(clone).setCorrespondingElement(static_cast<SVGElement*>(&original));
  dom::Element* o = original.firstElementChild();
  dom::Element* c = clone.firstElementChild();
  for (; o && c; o = o->nextElementSibling(), c = c->nextElementSibling()) linkCorresponding(*o, *c);
}

}  // namespace

void SVGUseElement::updateInstanceTree() {
  state_->dirty = false;
  dom::ShadowRoot* root = userAgentShadowRoot();
  if (root && root->hasChildNodes()) root->removeAllChildren();

  // Re-register under the current reference; uses inside an instance register with their outermost host, which is
  // what gets rebuilt when anything they depend on changes.
  SVGUseElement* owner = outermostUse();
  if (owner == this) clearRegistrations();
  AtomicString fragment = fragmentOf(hrefProperty()->baseVal());
  SVGElement* target = targetElement();
  if (isConnected()) owner->addRegistration(fragment, target);
  if (!target || !isConnected()) return;

  // §5.6: a use that references an ancestor of itself, or that takes part in a cycle, has no instance.
  const dom::Element* self = correspondingElement() ? correspondingElement() : this;
  if (target == self || target->contains(self)) return;
  std::vector<const dom::Element*> path{self};
  std::unordered_map<const dom::Element*, Mark> marks;
  if (referencesCycle(*target, marks, path, 0)) return;

  if (gDepth == 0) gBudget = kMaxNodes;
  size_t size = subtreeSize(*target);
  if (gDepth >= kMaxDepth || size > gBudget) return;
  gBudget -= size;

  RefPtr<dom::Node> clone = target->cloneNode(true);
  if (!clone || !clone->isElementNode()) return;
  RefPtr<dom::Element> instance = static_cast<dom::Element*>(clone.get());
  linkCorresponding(*target, *instance);

  AtomicString width = getAttribute(dom::QualifiedName::attribute(AtomicString("width")));
  AtomicString height = getAttribute(dom::QualifiedName::attribute(AtomicString("height")));
  if (target->hasLocalName("symbol")) {
    // The symbol becomes an svg element with the symbol's attributes and children (§5.6 "symbol").
    IgnoredExceptionState es;
    RefPtr<dom::Element> svg = document().createElementNS(ns_names::kSVG, AtomicString("svg"), es);
    if (!svg) return;
    for (const dom::Attribute& a : instance->attributes()) svg->setAttribute(a.name, a.value);
    while (dom::Node* child = instance->firstChild()) svg->appendChildInternal(child, true);
    static_cast<SVGElement&>(*svg).setCorrespondingElement(static_cast<SVGElement*>(target));
    instance = svg;
  }
  if (target->hasLocalName("symbol") || target->hasLocalName("svg")) {
    // The use's width/height override the referenced element's (an absent one leaves it).
    if (!width.isNull()) instance->setAttribute(dom::QualifiedName::attribute(AtomicString("width")), width);
    if (!height.isNull()) instance->setAttribute(dom::QualifiedName::attribute(AtomicString("height")), height);
  }

  dom::ShadowRoot& shadow = ensureUserAgentShadowRoot();
  ++gDepth;
  shadow.appendChildInternal(instance, true);
  // Nested uses of the instance are instantiated now, inside this build's limits.
  forEachElement(*instance, [](dom::Element& e) {
    if (auto* nested = dynamic_cast<SVGUseElement*>(&e)) nested->updateInstanceTree();
  });
  --gDepth;
  setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

// An insertion, removal or change of `changed` invalidates the uses that reference it by id, and the uses whose
// target (or a target of an instance's nested use) is `changed` or one of its ancestors.
void SVGUseElement::targetChanged(dom::Document& document, const dom::Element& changed) {
  auto it = registries().find(&document);
  if (it == registries().end()) return;
  std::vector<SVGUseElement*> affected;
  if (changed.hasID()) {
    auto f = it->second.byFragment.find(changed.idAttribute());
    if (f != it->second.byFragment.end()) affected = f->second;
  }
  for (const dom::Element* e = &changed; e; e = e->parentElement()) {
    auto t = it->second.byTarget.find(e);
    if (t != it->second.byTarget.end()) affected.insert(affected.end(), t->second.begin(), t->second.end());
  }
  for (SVGUseElement* use : affected)
    if (use != &changed) use->invalidateInstanceTree();
}

}  // namespace web::svg
