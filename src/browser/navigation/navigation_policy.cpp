// Navigation permissions and fragment scrolling. Owner: browser-navigation.
#include "browser/navigation/navigation_policy.h"

#include <algorithm>

#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "html/frame_owner.h"
#include "js/realm.h"
#include "layout/cssom_view.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser {

Frame* frameOfDocument(dom::Document* document) {
  return document && document->host() ? static_cast<Frame*>(document->host()) : nullptr;
}

dom::Document* entryDocument() {
  js::Realm* realm = js::Realm::entry();
  return realm ? realm->document() : nullptr;
}

Frame* entryFrame() { return frameOfDocument(entryDocument()); }

Frame& topFrame(Frame& frame) {
  Frame* f = &frame;
  while (f->parent()) f = f->parent();
  return *f;
}

bool isDescendantFrame(Frame& descendant, Frame& ancestor) {
  for (Frame* f = descendant.parent(); f; f = f->parent())
    if (f == &ancestor) return true;
  return false;
}

bool sameOriginDomain(dom::Document& a, dom::Document& b) {
  if (&a == &b) return true;
  Frame* fa = frameOfDocument(&a);
  Frame* fb = frameOfDocument(&b);
  if (fa && fb && fa->document() == &a && fb->document() == &b) return fa->isSameOrigin(*fb);
  return a.origin() == b.origin() && a.origin() != "null";
}

std::string navigationDeniedReason(Frame& source, Frame& target) {
  if (&source == &target) return {};
  uint32_t flags = source.loader().sandboxFlags();
  Frame& top = topFrame(source);
  bool descendant = isDescendantFrame(target, source);
  if ((flags & html::kSandboxNavigation) && !descendant && &target != &top)
    return "The frame attempting navigation is sandboxed, and is therefore disallowed from navigating its ancestors.";
  if (&target == &top) {
    Window* window = source.windowIfExists();
    bool transient = window && window->hasTransientActivation();
    if (flags & (transient ? html::kSandboxTopLevelNavigationWithUserActivation : html::kSandboxTopLevelNavigationWithoutUserActivation))
      return "The frame attempting navigation of the top-level window is sandboxed, but the flag of 'allow-top-navigation' is not set.";
    // Blink's framebusting intervention: a cross-origin frame needs a user gesture to navigate the top level.
    if (!source.isSameOrigin(target) && !(window && window->hasStickyActivation()))
      return "The frame attempting navigation is targeting its top-level window, but is neither same-origin with its target nor has it "
             "received a user gesture.";
    return {};
  }
  if (descendant || source.isSameOrigin(target)) return {};
  return "The frame attempting navigation is neither same-origin with the target, nor is it the target's parent or opener.";
}

bool canRewriteURL(dom::Document& document, const url::URL& target) {
  const url::URL& current = document.url();
  if (current.scheme() != target.scheme() || current.username() != target.username() || current.password() != target.password() ||
      current.serializeHost() != target.serializeHost())
    return false;
  if (target.isHttpFamily()) return true;
  if (current.serializePath() != target.serializePath()) return false;
  if (target.isFileURL()) return true;
  return current.query() == target.query();
}

namespace {

struct IndicatedPart {
  dom::Element* element = nullptr;
  bool top = false;
};

// §7.4.6.4 "find a potential indicated element": an id, then the first <a> with that name.
dom::Element* findPotentialIndicatedElement(dom::Document& document, const String& fragment) {
  AtomicString name(fragment);
  if (dom::Element* byId = document.getElementById(name)) return byId;
  for (dom::Element* e = dom::ElementTraversal::firstWithin(document); e; e = dom::ElementTraversal::next(*e))
    if (e->isHTMLElement() && e->localName() == "a" && e->getAttribute(dom::QualifiedName::attribute(AtomicString("name"))) == name) return e;
  return nullptr;
}

// §7.4.6.4 "select the indicated part".
IndicatedPart selectIndicatedPart(dom::Document& document, std::string fragment) {
  // Scroll to Text Fragment: Chrome removes the fragment directive before anything else sees the fragment.
  if (size_t directive = fragment.find(":~:"); directive != std::string::npos) fragment.resize(directive);
  if (fragment.empty()) return {nullptr, true};
  if (dom::Element* e = findPotentialIndicatedElement(document, String::fromUtf8(fragment))) return {e, false};
  String decoded = url::percentDecodeToString(fragment);
  if (dom::Element* e = findPotentialIndicatedElement(document, decoded)) return {e, false};
  if (decoded.equalsIgnoringASCIICase(u"top")) return {nullptr, true};
  return {};
}

// An empty inline (`<a name=x></a>`) has no box to report; where it sits is where the next box in the document starts.
RefPtr<dom::DOMRect> rectForScrolling(dom::Element& element) {
  RefPtr<dom::DOMRect> rect = layout::getBoundingClientRect(element);
  auto empty = [](const dom::DOMRect& r) { return r.width() == 0 && r.height() == 0 && r.top() == 0 && r.left() == 0; };
  dom::Element* next = &element;
  for (int tries = 0; rect && empty(*rect) && tries < 64; ++tries) {
    next = dom::ElementTraversal::next(*next);
    if (!next) break;
    if (next->layoutObject()) rect = layout::getBoundingClientRect(*next);
  }
  return rect;
}

// CSSOM View §6.6 "scroll an element into view" with block start and inline nearest, which is what §7.4.6.3 asks for. ScrollManager's
// is browser-scrolling's; this one handles what a fragment needs: each scroll container on the way, innermost first.
void scrollElementToStart(Frame& frame, dom::Element& element) {
  frame.updateStyleAndLayout();
  if (!frame.hasLayoutView() || !element.layoutObject()) return;  // display: none: nothing to show, as in Chrome
  Page& page = frame.page();
  RefPtr<dom::DOMRect> rect;
  for (layout::LayoutObject* o = element.layoutObject()->parent(); o && !o->isView(); o = o->parent()) {
    if (!o->isBox()) continue;
    auto* box = static_cast<layout::LayoutBox*>(o);
    layout::ScrollableArea* area = box->scrollableArea();
    auto* owner = o->node() && o->node()->isElementNode() ? static_cast<dom::Element*>(o->node()) : nullptr;
    if (!area || !owner) continue;
    rect = rectForScrolling(element);
    RefPtr<dom::DOMRect> outer = layout::getBoundingClientRect(*owner);
    if (!rect || !outer) continue;
    float y = area->scrollOffset().y + static_cast<float>(rect->top() - outer->top() - layout::clientTop(*owner));
    float x = area->scrollOffset().x;
    double left = rect->left() - outer->left() - layout::clientLeft(*owner);
    double overflow = left + rect->width() - layout::clientWidth(*owner);
    if (left < 0) x += static_cast<float>(left);
    else if (overflow > 0) x += static_cast<float>(std::min(left, overflow));
    page.scrollManager().scrollTo(*area, gfx::Point(x, y), ScrollBehavior::Instant);
  }
  rect = rectForScrolling(element);
  if (!rect) return;
  layout::ScrollableArea& viewport = frame.layoutView().viewportScroller();
  gfx::IntSize size = frame.frameViewportSize();
  float x = viewport.scrollOffset().x;
  if (rect->left() < 0) x += static_cast<float>(rect->left());
  else if (rect->right() > size.width) x += static_cast<float>(std::min(rect->left(), rect->right() - size.width));
  page.scrollManager().scrollTo(viewport, gfx::Point(x, viewport.scrollOffset().y + static_cast<float>(rect->top())), ScrollBehavior::Instant);
  frame.scheduleRenderingUpdate();
}

}  // namespace

void scrollViewportTo(Frame& frame, float x, float y) {
  frame.updateStyleAndLayout();
  if (!frame.hasLayoutView()) return;
  frame.page().scrollManager().scrollTo(frame.layoutView().viewportScroller(), gfx::Point(x, y), ScrollBehavior::Instant);
  frame.scheduleRenderingUpdate();
}

// §7.4.6.3 "scroll to the fragment" and "try to scroll to the fragment"; :target follows the indicated element.
void processFragment(Frame& frame, bool scroll) {
  RefPtr<dom::Document> document = frame.document();
  if (!document) return;
  const std::optional<std::string>& fragment = document->url().fragment();
  if (!fragment) {
    document->setCSSTarget(nullptr);
    return;
  }
  IndicatedPart part = selectIndicatedPart(*document, *fragment);
  document->setCSSTarget(part.element);
  if (!scroll) return;
  if (part.element) {
    RefPtr<dom::Element> keep(part.element);
    scrollElementToStart(frame, *keep);
  } else if (part.top) {
    scrollViewportTo(frame, 0, 0);
  }
}

}  // namespace web::browser
