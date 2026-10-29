// HTML §6.12 the popover attribute, with the HTML §6.6 focus helpers dialog shares.
#include "html/elements/interactive/popover.h"

#include <algorithm>
#include <map>
#include <memory>

#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/interactive/close_watcher.h"
#include "html/elements/interactive/html_dialog_element.h"
#include "html/elements/interactive/interactive_names.h"

namespace web::html {

namespace {

const char kPopoverStateKey = 0;
AutofocusProcessedHook g_autofocusProcessed = nullptr;

// Per-element popover state (HTML §6.12.1): visibility, invoker, "showing or hiding", the toggle task tracker, the
// close watcher, "opened in popover mode", the previously focused element and the implicit anchor element.
struct PopoverData {
  RefPtr<HTMLElement> element;
  bool showing = false;
  bool showingOrHiding = false;
  PopoverState openedIn = PopoverState::None;
  RefPtr<dom::Element> invoker, implicitAnchor, previouslyFocused;
  RefPtr<InternalCloseWatcher> closeWatcher;
  uint64_t toggleTask = 0;  // non-zero: the queued toggle task's id
  String toggleOldState;
};

// The Document's showing auto popover list, showing hint popover list and popover pointerdown target.
struct PopoverDocumentState final : RefCountedBase {
  std::vector<RefPtr<HTMLElement>> autoList, hintList;
  RefPtr<dom::Element> pointerdownTarget;
  std::map<const dom::Element*, std::unique_ptr<PopoverData>> data;
  uint64_t nextTask = 0;
  ~PopoverDocumentState() override {
    for (auto& [el, d] : data)
      if (d->closeWatcher) d->closeWatcher->destroy();
  }
};

PopoverDocumentState& stateOf(dom::Document& document) {
  if (RefCountedBase* s = document.supplement(&kPopoverStateKey)) return static_cast<PopoverDocumentState&>(*s);
  RefPtr<PopoverDocumentState> state = adoptRef(new PopoverDocumentState());
  PopoverDocumentState& result = *state;
  document.setSupplement(&kPopoverStateKey, std::move(state));
  return result;
}

PopoverDocumentState* stateIfExists(const dom::Document& document) {
  return static_cast<PopoverDocumentState*>(document.supplement(&kPopoverStateKey));
}

PopoverData* dataOf(const dom::Element& element) {
  PopoverDocumentState* s = stateIfExists(element.document());
  if (!s) return nullptr;
  auto it = s->data.find(&element);
  return it == s->data.end() ? nullptr : it->second.get();
}

PopoverData& ensureData(HTMLElement& element) {
  PopoverDocumentState& s = stateOf(element.document());
  std::unique_ptr<PopoverData>& d = s.data[&element];
  if (!d) {
    d = std::make_unique<PopoverData>();
    d->element = &element;
  }
  return *d;
}

// Drops the element's entry once it holds nothing (hidden, no task, not mid-transition).
void releaseDataIfIdle(dom::Element& element) {
  PopoverDocumentState* s = stateIfExists(element.document());
  if (!s) return;
  auto it = s->data.find(&element);
  if (it == s->data.end()) return;
  PopoverData& d = *it->second;
  if (d.showing || d.showingOrHiding || d.toggleTask || d.closeWatcher || d.previouslyFocused) return;
  s->data.erase(it);
}

void eraseFrom(std::vector<RefPtr<HTMLElement>>& list, const dom::Element& element) {
  list.erase(std::remove_if(list.begin(), list.end(), [&](const RefPtr<HTMLElement>& e) { return e.get() == &element; }), list.end());
}

bool listContains(const std::vector<RefPtr<HTMLElement>>& list, const dom::Element* element) {
  return std::any_of(list.begin(), list.end(), [&](const RefPtr<HTMLElement>& e) { return e.get() == element; });
}

bool fullyActive(const dom::Document& document) { return document.host() != nullptr; }

bool isHTMLElement(const dom::Node* node) { return node && node->isElementNode() && static_cast<const dom::Element*>(node)->isHTMLElement(); }

// The removing steps of an arbitrary HTML element only run once html-elements-core calls popoverRemovingSteps; until
// then a popover that left its document is hidden (without events, as the removing steps do) at the next entry point.
void hideDisconnectedPopovers(dom::Document& document) {
  PopoverDocumentState* s = stateIfExists(document);
  if (!s) return;
  std::vector<RefPtr<HTMLElement>> stale;
  for (auto& [el, d] : s->data)
    if (d->showing && !d->showingOrHiding && (!d->element->isConnected() || &d->element->document() != &document))
      stale.push_back(d->element);
  for (const RefPtr<HTMLElement>& el : stale) {
    IgnoredExceptionState es;
    hidePopoverElement(*el, false, false, false, nullptr, es);
  }
}

// HTML §6.12.2 "queue a popover toggle event task" with the coalescing of its toggle task tracker.
void queuePopoverToggleEventTask(HTMLElement& element, String oldState, const String& newState, dom::Element* source) {
  PopoverDocumentState& s = stateOf(element.document());
  PopoverData& d = ensureData(element);
  if (d.toggleTask) oldState = d.toggleOldState;  // the earlier task is removed from the queue below
  uint64_t id = ++s.nextTask;
  d.toggleTask = id;
  d.toggleOldState = oldState;
  RefPtr<HTMLElement> target(&element);
  RefPtr<dom::Element> src(source);
  dom::Document& doc = element.document();
  doc.eventLoop().postTask(
      TaskSource::DOMManipulation,
      [target, src, oldState, newState, id] {
        PopoverData* data = dataOf(*target);
        if (!data || data->toggleTask != id) return;  // superseded by a later toggle task
        data->toggleTask = 0;
        dom::ToggleEvent::Init init;
        init.oldState = oldState;
        init.newState = newState;
        init.source = src.get();
        RefPtr<dom::ToggleEvent> event = makeRef<dom::ToggleEvent>(names::toggleEvent(), init);
        target->dispatchEvent(*event);
        releaseDataIfIdle(*target);
      },
      &doc.taskGroup());
}

// Fires beforetoggle (HTML §6.12.2 show step 9 / hide step 10.1); returns whether it was not canceled.
bool fireBeforeToggle(HTMLElement& element, bool cancelable, const char* oldState, const char* newState, dom::Element* source) {
  dom::ToggleEvent::Init init;
  init.cancelable = cancelable;
  init.oldState = oldState;
  init.newState = newState;
  init.source = source;
  RefPtr<dom::ToggleEvent> event = makeRef<dom::ToggleEvent>(names::beforetoggleEvent(), init);
  return element.dispatchEvent(*event);
}

// HTML §6.12.2 "nearest inclusive open popover".
HTMLElement* nearestInclusiveOpenPopover(dom::Node* node) {
  for (dom::Node* n = node; n; n = dom::FlatTreeTraversal::parent(*n)) {
    if (!isHTMLElement(n)) continue;
    auto* el = static_cast<HTMLElement*>(n);
    PopoverState st = popoverAttributeState(*el);
    if ((st == PopoverState::Auto || st == PopoverState::Hint) && isPopoverShowing(*el)) return el;
  }
  return nullptr;
}

dom::Element* associatedElementById(dom::Element& element, const dom::QualifiedName& attribute) {
  const AtomicString& id = element.getAttribute(attribute);
  if (id.isNull() || id.isEmpty()) return nullptr;
  return element.treeScope().getElementById(id);
}

// "Nearest inclusive target popover for given node" (light dismiss).
HTMLElement* nearestInclusiveTargetPopover(dom::Node* node) {
  for (dom::Node* n = node; n; n = dom::FlatTreeTraversal::parent(*n)) {
    HTMLElement* target = popoverTargetElement(*n);
    if (!target) continue;
    PopoverState st = popoverAttributeState(*target);
    if ((st == PopoverState::Auto || st == PopoverState::Hint) && isPopoverShowing(*target)) return target;
  }
  return nullptr;
}

// "Popover stack position".
size_t popoverStackPosition(dom::Document& document, const dom::Element* popover) {
  PopoverDocumentState& s = stateOf(document);
  for (size_t i = 0; i < s.hintList.size(); ++i)
    if (s.hintList[i].get() == popover) return i + s.autoList.size() + 1;
  for (size_t i = 0; i < s.autoList.size(); ++i)
    if (s.autoList[i].get() == popover) return i + 1;
  return 0;
}

// "Topmost clicked popover".
dom::Element* topmostClickedPopover(dom::Node& node) {
  HTMLElement* clicked = nearestInclusiveOpenPopover(&node);
  HTMLElement* target = nearestInclusiveTargetPopover(&node);
  dom::Document& doc = node.document();
  if (popoverStackPosition(doc, clicked) > popoverStackPosition(doc, target)) return clicked;
  return target;
}

// "Close entire popover list".
void closeEntirePopoverList(std::vector<RefPtr<HTMLElement>>& list, bool focusPreviousElement, bool fireEvents) {
  while (!list.empty()) {
    RefPtr<HTMLElement> last = list.back();
    IgnoredExceptionState es;
    size_t before = list.size();
    hidePopoverElement(*last, focusPreviousElement, fireEvents, false, nullptr, es);
    if (list.size() == before && !list.empty() && list.back() == last) eraseFrom(list, *last);  // never loop forever
  }
}

// "Hide popover stack until".
void hidePopoverStackUntil(HTMLElement& endpoint, std::vector<RefPtr<HTMLElement>>& list, bool focusPreviousElement, bool fireEvents) {
  RefPtr<HTMLElement> keep(&endpoint);
  bool repeatingHide = false;
  do {
    // "For each popover in popoverList, in reverse order: if popover is endpoint, break; set lastToHide to
    // popover": the lowest popover above the endpoint.
    RefPtr<HTMLElement> lastToHide;
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
      if (it->get() == &endpoint) break;
      lastToHide = *it;
    }
    if (!lastToHide) return;
    while (isPopoverShowing(*lastToHide) && !list.empty()) {
      RefPtr<HTMLElement> last = list.back();
      IgnoredExceptionState es;
      size_t before = list.size();
      hidePopoverElement(*last, focusPreviousElement, fireEvents, false, nullptr, es);
      if (list.size() == before && !list.empty() && list.back() == last) eraseFrom(list, *last);
    }
    repeatingHide = listContains(list, &endpoint) && list.back().get() != &endpoint;
    if (repeatingHide) fireEvents = false;
  } while (repeatingHide);
}

// "Topmost auto or hint popover".
HTMLElement* topmostAutoOrHintPopover(dom::Document& document) {
  PopoverDocumentState& s = stateOf(document);
  if (!s.hintList.empty()) return s.hintList.back().get();
  if (!s.autoList.empty()) return s.autoList.back().get();
  return nullptr;
}

// HTML §6.12.2 "popover focusing steps".
void popoverFocusingSteps(HTMLElement& subject) {
  if (HTMLDialogElement* dialog = asDialog(&subject)) {
    dialog->runDialogFocusingSteps();
    return;
  }
  dom::Element* control = subject.hasAttribute(names::autofocus()) ? &subject : autofocusDelegate(subject);
  if (!control) return;
  RefPtr<dom::Element> keep(control);
  runFocusingSteps(*control);
  autofocusProcessed(*control);
}

}  // namespace

// --- attribute state and IDL ------------------------------------------------------------------------------------

PopoverState popoverAttributeState(const dom::Element& element) {
  if (!element.isHTMLElement()) return PopoverState::None;
  const AtomicString& v = element.getAttribute(names::popover());
  if (v.isNull()) return PopoverState::None;
  if (v.isEmpty() || v.equalsIgnoringASCIICase(u"auto")) return PopoverState::Auto;
  if (v.equalsIgnoringASCIICase(u"hint")) return PopoverState::Hint;
  return PopoverState::Manual;
}

bool isPopoverShowing(const dom::Element& element) {
  PopoverData* d = dataOf(element);
  return d && d->showing;
}

dom::Element* popoverInvoker(const dom::Element& element) {
  PopoverData* d = dataOf(element);
  return d ? d->invoker.get() : nullptr;
}

dom::Element* popoverImplicitAnchor(const dom::Element& element) {
  PopoverData* d = dataOf(element);
  return d ? d->implicitAnchor.get() : nullptr;
}

const std::vector<RefPtr<HTMLElement>>& showingAutoPopovers(dom::Document& document) { return stateOf(document).autoList; }
const std::vector<RefPtr<HTMLElement>>& showingHintPopovers(dom::Document& document) { return stateOf(document).hintList; }

// HTML §6.12.2 showPopover(options): "show popover given this, true, and options["source"]".
void showPopover(HTMLElement& element, const ShowPopoverOptions& options, ExceptionState& es) {
  hideDisconnectedPopovers(element.document());
  showPopoverElement(element, true, options.source.get(), es);
}

// hidePopover(): "hide popover given this, true, true, true, and null".
void hidePopover(HTMLElement& element, ExceptionState& es) {
  hideDisconnectedPopovers(element.document());
  hidePopoverElement(element, true, true, true, nullptr, es);
}

// togglePopover(options): HTML §6.12.2.
bool togglePopover(HTMLElement& element, const std::variant<TogglePopoverOptions, bool>& options, ExceptionState& es) {
  hideDisconnectedPopovers(element.document());
  std::optional<bool> force;
  dom::Element* source = nullptr;
  if (const bool* b = std::get_if<bool>(&options)) {
    force = *b;
  } else {
    const auto& o = std::get<TogglePopoverOptions>(options);
    force = o.force;
    source = o.source.get();
  }
  // Steps 3-5.
  if (isPopoverShowing(element) && (!force || !*force))
    hidePopoverElement(element, true, true, true, nullptr, es);
  else if (!force || *force)
    showPopoverElement(element, true, source, es);
  else if (!checkPopoverValidity(element, false, true, nullptr, es) && es.hadException())
    return false;  // step 5: "check popover validity given this, false, true, and null" (only for its exceptions)
  if (es.hadException()) return false;
  // Step 6: "Return true if this's popover visibility state is showing; otherwise false."
  return isPopoverShowing(element);
}

// HTML §6.12.3 popoverTargetAction: enumerated, limited to known values, missing and invalid default "toggle".
String popoverTargetAction(dom::Element& element) {
  const AtomicString& v = element.getAttribute(names::popovertargetaction());
  if (v.equalsIgnoringASCIICase(u"show")) return "show";
  if (v.equalsIgnoringASCIICase(u"hide")) return "hide";
  return "toggle";
}

void setPopoverTargetAction(dom::Element& element, const String& value) {
  element.setAttribute(names::popovertargetaction(), AtomicString(value));
}

// HTML §6.12.3 "popover target element" of a node.
HTMLElement* popoverTargetElement(dom::Node& node) {
  if (!isHTMLElement(&node)) return nullptr;
  auto& el = static_cast<dom::Element&>(node);
  bool isButton = el.localName() == "button";
  if (!isButton && el.localName() == "input") {
    String type = el.getAttribute(names::type()).string().toLowerASCII();
    isButton = type == "button" || type == "reset" || type == "submit" || type == "image";
  }
  if (!isButton || el.isDisabledFormControl() || el.hasAttribute(names::disabled())) return nullptr;
  // A submit button with a form owner (approximated by a form ancestor or a form attribute) targets nothing.
  String type = el.getAttribute(names::type()).string().toLowerASCII();
  bool submit = el.localName() == "button" ? (type != "button" && type != "reset") : (type == "submit" || type == "image");
  if (submit) {
    for (dom::Element* p = el.parentElement(); p; p = p->parentElement())
      if (p->isHTMLElement() && p->localName() == "form") return nullptr;
    if (el.hasAttribute(dom::QualifiedName::attribute(AtomicString("form")))) return nullptr;
  }
  dom::Element* target = associatedElementById(el, names::popovertarget());
  if (!isHTMLElement(target) || popoverAttributeState(*target) == PopoverState::None) return nullptr;
  return static_cast<HTMLElement*>(target);
}


// --- algorithms -------------------------------------------------------------------------------------------------

// HTML §6.12.2 "check popover validity".
bool checkPopoverValidity(HTMLElement& element, bool expectedToBeShowing, bool throwExceptions, dom::Document* expectedDocument,
                          ExceptionState& es) {
  if (popoverAttributeState(element) == PopoverState::None) {
    if (throwExceptions)
      es.throwDOMException(DOMExceptionCode::NotSupportedError,
                           "Not supported on elements that do not have a valid value for the 'popover' attribute.");
    return false;
  }
  if (expectedToBeShowing != isPopoverShowing(element)) return false;
  HTMLDialogElement* dialog = asDialog(&element);
  bool modalDialog = dialog && dialog->isModal();
  if (!element.isConnected() || !fullyActive(element.document()) ||
      (expectedDocument && &element.document() != expectedDocument) || modalDialog ||
      element.document().fullscreenElement() == &element) {
    if (throwExceptions)
      es.throwDOMException(DOMExceptionCode::InvalidStateError,
                           "Invalid on popover elements which aren't connected, are modal dialogs or are fullscreen.");
    return false;
  }
  return true;
}

// HTML §6.12.2 "show popover".
void showPopoverElement(HTMLElement& element, bool throwExceptions, dom::Element* source, ExceptionState& es) {
  RefPtr<HTMLElement> keep(&element);
  RefPtr<dom::Element> keepSource(source);
  if (!checkPopoverValidity(element, false, throwExceptions, nullptr, es)) return;
  RefPtr<dom::Document> document(&element.document());
  PopoverData& data = ensureData(element);
  const bool nestedShow = data.showingOrHiding;
  const bool fireEvents = !nestedShow;
  data.showingOrHiding = true;
  auto cleanupShowingFlag = [&] {
    if (PopoverData* d = dataOf(element); d && !nestedShow) d->showingOrHiding = false;
    releaseDataIfIdle(element);
  };
  // Step 9.
  if (!fireBeforeToggle(element, true, "closed", "open", source)) return cleanupShowingFlag();
  // Step 10.
  if (!checkPopoverValidity(element, false, throwExceptions, document.get(), es)) return cleanupShowingFlag();
  bool shouldRestoreFocus = false;
  const PopoverState originalType = popoverAttributeState(element);
  PopoverState stackToAppendTo = PopoverState::None;
  PopoverDocumentState& s = stateOf(*document);
  HTMLElement* autoAncestor = topmostPopoverAncestor(element, s.autoList, source, true);
  HTMLElement* hintAncestor = topmostPopoverAncestor(element, s.hintList, source, true);
  RefPtr<HTMLElement> keepAuto(autoAncestor), keepHint(hintAncestor);
  if (originalType == PopoverState::Auto) {
    // Step 16.
    closeEntirePopoverList(s.hintList, shouldRestoreFocus, fireEvents);
    hideAllPopoversUntil(autoAncestor ? static_cast<dom::Node&>(*autoAncestor) : static_cast<dom::Node&>(*document), shouldRestoreFocus,
                         fireEvents);
    stackToAppendTo = PopoverState::Auto;
  }
  if (originalType == PopoverState::Hint) {
    // Step 17.
    if (hintAncestor) {
      hideAllPopoversUntil(*hintAncestor, shouldRestoreFocus, fireEvents);
      stackToAppendTo = PopoverState::Hint;
    } else {
      closeEntirePopoverList(s.hintList, shouldRestoreFocus, fireEvents);
      if (autoAncestor) {
        hideAllPopoversUntil(*autoAncestor, shouldRestoreFocus, fireEvents);
        stackToAppendTo = PopoverState::Auto;
      } else {
        stackToAppendTo = PopoverState::Hint;
      }
    }
  }
  if (originalType == PopoverState::Auto || originalType == PopoverState::Hint) {
    // Step 18.
    if (originalType != popoverAttributeState(element)) {
      if (throwExceptions)
        es.throwDOMException(DOMExceptionCode::InvalidStateError, "The popover attribute changed while showing the popover.");
      return cleanupShowingFlag();
    }
    if (!checkPopoverValidity(element, false, throwExceptions, document.get(), es)) return cleanupShowingFlag();
    if (!topmostAutoOrHintPopover(*document)) shouldRestoreFocus = true;
    PopoverData& d = ensureData(element);
    d.openedIn = stackToAppendTo;
    (stackToAppendTo == PopoverState::Auto ? s.autoList : s.hintList).push_back(&element);
    HTMLElement* raw = &element;
    d.closeWatcher = InternalCloseWatcher::establish(
        *document, [](bool) { return true; },
        [raw] {
          IgnoredExceptionState ignored;
          hidePopoverElement(*raw, true, true, false, nullptr, ignored);
        },
        [] { return true; });
  }
  PopoverData& d = ensureData(element);
  // Steps 19-24.
  d.previouslyFocused = nullptr;
  RefPtr<dom::Element> originallyFocused(document->focusedElement());
  document->addToTopLayer(element);
  d.showing = true;
  d.invoker = source;
  d.implicitAnchor = source;
  if (dom::RenderingHost* rendering = document->renderingHost()) rendering->pseudoStateChanged(element, dom::PseudoState::PopoverOpen);
  // Steps 25-26.
  popoverFocusingSteps(element);
  if (shouldRestoreFocus && popoverAttributeState(element) != PopoverState::None)
    if (PopoverData* after = dataOf(element)) after->previouslyFocused = originallyFocused;
  // Step 27.
  queuePopoverToggleEventTask(element, "closed", "open", source);
  cleanupShowingFlag();
}

// HTML §6.12.2 "hide popover".
void hidePopoverElement(HTMLElement& element, bool focusPreviousElement, bool fireEvents, bool throwExceptions,
                        dom::Element* source, ExceptionState& es) {
  RefPtr<HTMLElement> keep(&element);
  RefPtr<dom::Element> keepSource(source);
  // Step 1 (a popover that left its document is still hidden: the removing steps' "hide popover").
  bool detached = !element.isConnected() && isPopoverShowing(element);
  if (!detached && !checkPopoverValidity(element, true, throwExceptions, nullptr, es)) return;
  if (detached && popoverAttributeState(element) == PopoverState::None && throwExceptions) return;
  RefPtr<dom::Document> document(&element.document());
  PopoverDocumentState& s = stateOf(*document);
  PopoverData& data = ensureData(element);
  const bool nestedHide = data.showingOrHiding;
  data.showingOrHiding = true;
  if (nestedHide) fireEvents = false;
  auto cleanupSteps = [&] {
    if (PopoverData* d = dataOf(element)) {
      if (!nestedHide) d->showingOrHiding = false;
      if (d->closeWatcher) {
        d->closeWatcher->destroy();
        d->closeWatcher = nullptr;
      }
    }
    releaseDataIfIdle(element);
  };
  auto stillValid = [&] {
    if (!element.isConnected()) return isPopoverShowing(element);
    return checkPopoverValidity(element, true, throwExceptions, nullptr, es);
  };
  // Step 7.
  if (data.openedIn == PopoverState::Auto || data.openedIn == PopoverState::Hint) {
    hideAllPopoversUntil(element, focusPreviousElement, fireEvents);
    if (!stillValid()) return cleanupSteps();
  }
  // Steps 8-9.
  const bool autoListContainsElement = !s.autoList.empty() && s.autoList.back().get() == &element;
  if (PopoverData* d = dataOf(element)) d->invoker = nullptr;
  if (fireEvents) {
    // Step 10.
    fireBeforeToggle(element, false, "open", "closed", source);
    if (autoListContainsElement && (s.autoList.empty() || s.autoList.back().get() != &element))
      hideAllPopoversUntil(element, focusPreviousElement, false);
    if (!stillValid()) return cleanupSteps();
  }
  // Steps 10.4 and 11: no overlay transitions, so "request removal" and "remove immediately" are the same.
  document->removeFromTopLayer(element);
  eraseFrom(s.autoList, element);
  eraseFrom(s.hintList, element);
  PopoverData& d = ensureData(element);
  d.implicitAnchor = nullptr;
  d.openedIn = PopoverState::None;
  d.showing = false;
  if (dom::RenderingHost* rendering = document->renderingHost()) rendering->pseudoStateChanged(element, dom::PseudoState::PopoverOpen);
  // Step 14.
  if (fireEvents) queuePopoverToggleEventTask(element, "open", "closed", source);
  // Steps 15-16.
  if (RefPtr<dom::Element> previous = std::move(d.previouslyFocused)) {
    d.previouslyFocused = nullptr;
    if (focusPreviousElement && focusIsWithin(element)) runFocusingSteps(*previous);
  }
  cleanupSteps();
}

// HTML §6.12.2 "hide all popovers until".
void hideAllPopoversUntil(dom::Node& endpoint, bool focusPreviousElement, bool fireEvents) {
  RefPtr<dom::Node> keep(&endpoint);
  if (endpoint.isElementNode() && !isPopoverShowing(static_cast<dom::Element&>(endpoint))) return;
  dom::Document& document = endpoint.isDocumentNode() ? static_cast<dom::Document&>(endpoint) : endpoint.document();
  RefPtr<dom::Document> keepDocument(&document);
  PopoverDocumentState& s = stateOf(document);
  if (endpoint.isDocumentNode()) {
    closeEntirePopoverList(s.hintList, focusPreviousElement, fireEvents);
    closeEntirePopoverList(s.autoList, focusPreviousElement, fireEvents);
    return;
  }
  auto& el = static_cast<HTMLElement&>(endpoint);
  if (listContains(s.hintList, &el)) {
    hidePopoverStackUntil(el, s.hintList, focusPreviousElement, fireEvents);
    return;
  }
  closeEntirePopoverList(s.hintList, focusPreviousElement, fireEvents);
  if (!listContains(s.autoList, &el)) return;
  hidePopoverStackUntil(el, s.autoList, focusPreviousElement, fireEvents);
}

// HTML §6.12.2 "topmost popover ancestor".
HTMLElement* topmostPopoverAncestor(dom::Element& element, const std::vector<RefPtr<HTMLElement>>& popoverList, dom::Element* source,
                                    bool isPopover) {
  std::map<const dom::Element*, size_t> positions;
  size_t index = 0;
  for (const RefPtr<HTMLElement>& p : popoverList) positions[p.get()] = index++;
  if (isPopover) positions[&element] = index;
  ++index;
  HTMLElement* topmost = nullptr;
  const bool newIsHint = isPopover && popoverAttributeState(element) == PopoverState::Hint;
  auto checkAncestor = [&](dom::Node* candidate) {
    if (!candidate) return;
    bool okNesting = false;
    HTMLElement* candidateAncestor = nullptr;
    dom::Node* from = candidate;
    for (int guard = 0; !okNesting && guard < 100000; ++guard) {
      candidateAncestor = nearestInclusiveOpenPopover(from);
      if (!candidateAncestor || !positions.count(candidateAncestor)) return;
      okNesting = !isPopover || newIsHint || popoverAttributeState(*candidateAncestor) == PopoverState::Auto;
      if (!okNesting) {
        from = dom::FlatTreeTraversal::parent(*candidateAncestor);
        if (!from) return;
      }
    }
    if (!okNesting) return;
    if (!topmost || positions[topmost] < positions[candidateAncestor]) topmost = candidateAncestor;
  };
  checkAncestor(dom::FlatTreeTraversal::parent(element));
  checkAncestor(source);
  return topmost;
}

// HTML §6.12.2 "light dismiss open popovers".
void lightDismissOpenPopovers(dom::Event& event) {
  dom::EventTarget* targetTarget = event.target();
  if (!event.isTrusted() || !targetTarget || !targetTarget->isNode()) return;
  auto* target = static_cast<dom::Node*>(targetTarget);
  RefPtr<dom::Document> document(&target->document());
  hideDisconnectedPopovers(*document);
  if (!topmostAutoOrHintPopover(*document)) return;
  if (std::string_view(event.interfaceName()) != "PointerEvent") return;
  PopoverDocumentState& s = stateOf(*document);
  if (event.type() == "pointerdown") {
    s.pointerdownTarget = topmostClickedPopover(*target);
  } else if (event.type() == "pointerup") {
    RefPtr<dom::Element> ancestor(topmostClickedPopover(*target));
    const bool sameTarget = ancestor == s.pointerdownTarget;
    s.pointerdownTarget = nullptr;
    if (sameTarget) hideAllPopoversUntil(ancestor ? static_cast<dom::Node&>(*ancestor) : static_cast<dom::Node&>(*document), false, true);
  }
}

// "The popover attribute's attribute change steps": a showing popover whose attribute changed state is hidden.
void popoverAttributeChanged(HTMLElement& element, const AtomicString& oldValue, const AtomicString& newValue) {
  auto stateFor = [](const AtomicString& v) {
    if (v.isNull()) return PopoverState::None;
    if (v.isEmpty() || v.equalsIgnoringASCIICase(u"auto")) return PopoverState::Auto;
    if (v.equalsIgnoringASCIICase(u"hint")) return PopoverState::Hint;
    return PopoverState::Manual;
  };
  if (!isPopoverShowing(element) || stateFor(oldValue) == stateFor(newValue)) return;
  IgnoredExceptionState es;
  hidePopoverElement(element, true, true, false, nullptr, es);
}

// HTML element removing steps (HTML §6.12.1): "If removedNode's popover attribute is not in the No Popover state,
// then run the hide popover algorithm given removedNode, false, false, false, and null."
void popoverRemovingSteps(HTMLElement& element) {
  if (!isPopoverShowing(element)) return;
  IgnoredExceptionState es;
  hidePopoverElement(element, false, false, false, nullptr, es);
}

// --- focus (HTML §6.6) ----------------------------------------------------------------------------------------------

void runFocusingSteps(dom::Element& element) {
  RefPtr<dom::Element> keep(&element);
  if (element.isHTMLElement()) {
    static_cast<HTMLElement&>(element).focus();
    return;
  }
  if (!element.isFocusable()) return;
  if (element.document().host())
    element.document().host()->requestFocusChange(&element);
  else
    element.document().setFocusedElement(&element);
}

// "Autofocus delegate" (HTML §6.6.2) with focus trigger "other".
dom::Element* autofocusDelegate(dom::Node& root) {
  for (dom::Element* d = dom::ElementTraversal::firstWithin(root); d; d = dom::ElementTraversal::next(*d, &root)) {
    if (!d->hasAttribute(names::autofocus())) continue;
    if (d->isFocusable()) return d;
    if (dom::Element* delegate = d->isShadowHost() ? focusDelegate(*d) : nullptr) return delegate;
  }
  return nullptr;
}

// "Focus delegate" (HTML §6.6.2) with focus trigger "other".
dom::Element* focusDelegate(dom::Element& target) {
  dom::ShadowRoot* shadow = target.authorShadowRoot();
  if (shadow && !shadow->delegatesFocus()) return nullptr;
  dom::Node& whereToLook = shadow ? static_cast<dom::Node&>(*shadow) : static_cast<dom::Node&>(target);
  if (dom::Element* delegate = autofocusDelegate(whereToLook)) return delegate;
  const bool isDialog = target.isHTMLElement() && target.localName() == "dialog";
  for (dom::Element* d = dom::ElementTraversal::firstWithin(whereToLook); d; d = dom::ElementTraversal::next(*d, &whereToLook)) {
    if (isDialog ? d->isKeyboardFocusable() : d->isFocusable()) return d;
    if (!isDialog && d->authorShadowRoot() && d->authorShadowRoot()->delegatesFocus())
      if (dom::Element* inner = focusDelegate(*d)) return inner;
  }
  return nullptr;
}

bool focusIsWithin(dom::Element& element) {
  dom::Element* focused = element.document().focusedElement();
  return focused && element.isShadowIncludingInclusiveAncestorOf(*focused);
}

void setAutofocusProcessedHook(AutofocusProcessedHook hook) { g_autofocusProcessed = hook; }

// Dialog focusing steps 7-10 / popover focusing steps 7-10: "empty topDocument's autofocus candidates; set
// topDocument's autofocus processed flag" when the control's origin matches the top document's.
void autofocusProcessed(dom::Element& control) {
  if (g_autofocusProcessed) g_autofocusProcessed(control.document());
}

}  // namespace web::html
