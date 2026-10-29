// HTMLDialogElement (HTML §4.11.4).
#include "html/elements/interactive/html_dialog_element.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "html/elements/interactive/close_watcher.h"
#include "html/elements/interactive/interactive_names.h"
#include "html/elements/interactive/popover.h"

namespace web::html {

namespace {

const char kOpenDialogsKey = 0;

struct DialogDocumentState final : RefCountedBase {
  std::vector<RefPtr<HTMLDialogElement>> openDialogs;
  RefPtr<dom::Element> pointerdownTarget;  // "dialog pointerdown target"
};

DialogDocumentState& stateOf(dom::Document& document) {
  if (RefCountedBase* s = document.supplement(&kOpenDialogsKey)) return static_cast<DialogDocumentState&>(*s);
  RefPtr<DialogDocumentState> state = adoptRef(new DialogDocumentState());
  DialogDocumentState& result = *state;
  document.setSupplement(&kOpenDialogsKey, std::move(state));
  return result;
}

bool fullyActive(const dom::Document& document) { return document.host() != nullptr; }

bool fireBeforeToggle(HTMLElement& element, bool cancelable, const char* oldState, const char* newState, dom::Element* source) {
  dom::ToggleEvent::Init init;
  init.cancelable = cancelable;
  init.oldState = oldState;
  init.newState = newState;
  init.source = source;
  RefPtr<dom::ToggleEvent> event = makeRef<dom::ToggleEvent>(names::beforetoggleEvent(), init);
  return element.dispatchEvent(*event);
}

void notifyPseudo(dom::Element& element, dom::PseudoState state) {
  if (dom::RenderingHost* rendering = element.document().renderingHost()) rendering->pseudoStateChanged(element, state);
}

// Inertness of the rest of the document changes with the modal dialog: everything restyles.
void invalidateInertness(dom::Document& document) {
  if (dom::Element* root = document.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

// Hides the popovers a newly shown dialog is not nested in (show steps 11-14 / show a modal dialog steps 18-21).
void hidePopoversForDialog(HTMLDialogElement& dialog) {
  dom::Document& document = dialog.document();
  HTMLElement* hideUntil = topmostPopoverAncestor(dialog, showingHintPopovers(document), nullptr, false);
  if (!hideUntil) hideUntil = topmostPopoverAncestor(dialog, showingAutoPopovers(document), nullptr, false);
  RefPtr<dom::Node> endpoint = hideUntil ? static_cast<dom::Node*>(hideUntil) : static_cast<dom::Node*>(&document);
  hideAllPopoversUntil(*endpoint, false, true);
}

}  // namespace

HTMLDialogElement* asDialog(dom::Node* node) {
  if (!node || !node->isElementNode() || !static_cast<dom::Element*>(node)->isHTMLElement()) return nullptr;
  return dynamic_cast<HTMLDialogElement*>(node);
}

HTMLDialogElement::~HTMLDialogElement() {
  if (closeWatcher_) closeWatcher_->destroy();
}

String HTMLDialogElement::closedBy() const {
  switch (computedClosedBy()) {
    case ClosedBy::Any: return "any";
    case ClosedBy::CloseRequest: return "closerequest";
    case ClosedBy::None: return "none";
  }
  return "none";
}

void HTMLDialogElement::setClosedBy(const String& value) { setAttribute(names::closedby(), AtomicString(value)); }

// HTML §4.11.4 "computed closed-by state": the closedby attribute's state, whose Auto state (missing and invalid
// values) is Close Request for a modal dialog and None otherwise.
HTMLDialogElement::ClosedBy HTMLDialogElement::computedClosedBy() const {
  const AtomicString& v = getAttribute(names::closedby());
  if (v.equalsIgnoringASCIICase(u"any")) return ClosedBy::Any;
  if (v.equalsIgnoringASCIICase(u"closerequest")) return ClosedBy::CloseRequest;
  if (v.equalsIgnoringASCIICase(u"none")) return ClosedBy::None;
  return isModal_ ? ClosedBy::CloseRequest : ClosedBy::None;
}

// HTML §4.11.4 show().
void HTMLDialogElement::show(ExceptionState& es) {
  RefPtr<HTMLDialogElement> keep(this);
  if (hasAttribute(names::open()) && !isModal_) return;
  if (hasAttribute(names::open())) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The dialog is already open as a modal dialog, and therefore cannot be opened as a non-modal dialog.");
    return;
  }
  if (!fireBeforeToggle(*this, true, "closed", "open", nullptr)) return;
  if (hasAttribute(names::open())) return;
  queueToggleEventTask("closed", "open", nullptr);
  setAttribute(names::open(), AtomicString::empty());  // the attribute change steps run the dialog setup steps
  previouslyFocused_ = document().focusedElement();
  hidePopoversForDialog(*this);
  runDialogFocusingSteps();
}

void HTMLDialogElement::showModal(ExceptionState& es) { showModalDialog(nullptr, es); }

// HTML §4.11.4 "show a modal dialog".
void HTMLDialogElement::showModalDialog(dom::Element* source, ExceptionState& es) {
  RefPtr<HTMLDialogElement> keep(this);
  RefPtr<dom::Element> keepSource(source);
  if (hasAttribute(names::open()) && isModal_) return;
  if (hasAttribute(names::open())) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The element already has an 'open' attribute, and therefore cannot be opened modally.");
    return;
  }
  if (!fullyActive(document())) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The element's document is not fully active.");
    return;
  }
  if (!isConnected()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The element is not in a Document.");
    return;
  }
  if (isPopoverShowing(*this)) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The element is already open as a Popover, and therefore cannot be opened as a modal dialog.");
    return;
  }
  if (!fireBeforeToggle(*this, true, "closed", "open", source)) return;
  if (hasAttribute(names::open()) || !isConnected() || isPopoverShowing(*this)) return;
  queueToggleEventTask("closed", "open", source);
  isModal_ = true;  // before the setup steps, so the close watcher's enabled state sees the modal Auto state
  setAttribute(names::open(), AtomicString::empty());
  notifyPseudo(*this, dom::PseudoState::Modal);
  dom::Document& doc = document();
  const auto& topLayer = doc.topLayerElements();
  if (std::none_of(topLayer.begin(), topLayer.end(), [&](const RefPtr<dom::Element>& e) { return e.get() == this; }))
    doc.addToTopLayer(*this);
  invalidateInertness(doc);
  // The setup steps set the close watcher; a dialog that was open non-modally and re-shown has one already.
  if (!closeWatcher_) setCloseWatcher();
  previouslyFocused_ = doc.focusedElement();
  hidePopoversForDialog(*this);
  runDialogFocusingSteps();
}

// HTML §4.11.4 close(returnValue): "close the dialog this with returnValue and null".
void HTMLDialogElement::close(const String& returnValue) { closeDialog(returnValue, nullptr); }

// HTML §4.11.4 requestClose(returnValue).
void HTMLDialogElement::requestClose(const String& returnValue) { requestCloseDialog(returnValue, nullptr); }

// HTML §4.11.4 "close the dialog".
void HTMLDialogElement::closeDialog(const String& result, dom::Element* source) {
  RefPtr<HTMLDialogElement> keep(this);
  RefPtr<dom::Element> keepSource(source);
  if (!hasAttribute(names::open())) return;
  fireBeforeToggle(*this, false, "open", "closed", source);
  if (!hasAttribute(names::open())) return;
  queueToggleEventTask("open", "closed", source);
  const bool wasModal = isModal_;
  isModal_ = false;  // the removal below must not take the "open attribute removed while modal" path
  removeAttribute(names::open());  // the attribute change steps run the dialog cleanup steps
  dom::Document& doc = document();
  if (wasModal) {
    doc.removeFromTopLayer(*this);
    notifyPseudo(*this, dom::PseudoState::Modal);
    invalidateInertness(doc);
  }
  if (!result.isNull()) returnValue_ = result;
  requestCloseReturnValue_ = String();
  requestCloseSource_ = nullptr;
  if (RefPtr<dom::Element> element = std::move(previouslyFocused_)) {
    previouslyFocused_ = nullptr;
    if (focusIsWithin(*this) || wasModal) runFocusingSteps(*element);
  }
  // Spec: a user interaction task. Chrome fires close at the next animation frame, after the toggle task queued
  // above; a DOM manipulation task keeps that order here.
  RefPtr<HTMLDialogElement> target(this);
  doc.eventLoop().postTask(
      TaskSource::DOMManipulation, [target] { target->dispatchSimpleEvent(names::closeEvent()); }, &doc.taskGroup());
  if (closeWatcher_) {
    closeWatcher_->destroy();
    closeWatcher_ = nullptr;
  }
}

// HTML §4.11.4 "request to close the dialog".
void HTMLDialogElement::requestCloseDialog(const String& returnValue, dom::Element* source) {
  RefPtr<HTMLDialogElement> keep(this);
  if (!hasAttribute(names::open())) return;
  if (!isConnected() || !fullyActive(document())) return;
  if (!closeWatcher_) setCloseWatcher();
  enableCloseWatcherForRequestClose_ = true;
  requestCloseReturnValue_ = returnValue;
  requestCloseSource_ = source;
  RefPtr<InternalCloseWatcher> watcher = closeWatcher_;
  watcher->requestClose(false);
  enableCloseWatcherForRequestClose_ = false;
}

// HTML §4.11.4 "set the dialog close watcher".
void HTMLDialogElement::setCloseWatcher() {
  if (closeWatcher_) closeWatcher_->destroy();
  HTMLDialogElement* self = this;
  closeWatcher_ = InternalCloseWatcher::establish(
      document(),
      [self](bool canPreventClose) {
        RefPtr<HTMLDialogElement> keep(self);
        RefPtr<dom::Event> event = dom::Event::create(names::cancelEvent(), false, canPreventClose);
        return self->dispatchEvent(*event);
      },
      [self] {
        RefPtr<HTMLDialogElement> keep(self);
        RefPtr<dom::Element> source = self->requestCloseSource_;
        self->closeDialog(self->requestCloseReturnValue_, source.get());
      },
      [self] { return self->enableCloseWatcherForRequestClose_ || self->computedClosedBy() != ClosedBy::None; });
}

// HTML §4.11.4 "dialog setup steps".
void HTMLDialogElement::setupSteps() {
  std::vector<RefPtr<HTMLDialogElement>>& list = stateOf(document()).openDialogs;
  if (std::none_of(list.begin(), list.end(), [&](const RefPtr<HTMLDialogElement>& d) { return d.get() == this; }))
    list.push_back(this);
  setCloseWatcher();
}

// HTML §4.11.4 "dialog cleanup steps".
void HTMLDialogElement::cleanupSteps() {
  std::vector<RefPtr<HTMLDialogElement>>& list = stateOf(document()).openDialogs;
  list.erase(std::remove_if(list.begin(), list.end(), [&](const RefPtr<HTMLDialogElement>& d) { return d.get() == this; }), list.end());
  if (closeWatcher_) {
    closeWatcher_->destroy();
    closeWatcher_ = nullptr;
  }
}

// HTML §4.11.4 "the dialog HTML element attribute change steps".
void HTMLDialogElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull() || mod.name.localName() != names::open().localName()) return;
  notifyPseudo(*this, dom::PseudoState::Open);
  if (!isConnected()) return;
  if (mod.newValue.isNull() && !mod.oldValue.isNull()) {
    cleanupSteps();
    // Chrome parity: removing the attribute from a modal dialog takes it out of the top layer without events.
    if (isModal_) {
      isModal_ = false;
      document().removeFromTopLayer(*this);
      notifyPseudo(*this, dom::PseudoState::Modal);
      invalidateInertness(document());
    }
  } else if (!mod.newValue.isNull() && mod.oldValue.isNull()) {
    setupSteps();
  }
}

// HTML §4.11.4 "the dialog HTML element insertion steps".
void HTMLDialogElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (insertionPoint.isConnected() && hasAttribute(names::open()) && !closeWatcher_) setupSteps();
}

// HTML §4.11.4 "the dialog HTML element removing steps".
void HTMLDialogElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  if (isConnected()) return;
  popoverRemovingSteps(*this);
  if (closeWatcher_ || hasAttribute(names::open())) cleanupSteps();
  if (isModal_) {
    insertionPoint.document().removeFromTopLayer(*this);
    isModal_ = false;
    notifyPseudo(*this, dom::PseudoState::Modal);
    invalidateInertness(insertionPoint.document());
  }
}

// HTML §4.11.4 "dialog focusing steps".
void HTMLDialogElement::runDialogFocusingSteps() {
  RefPtr<HTMLDialogElement> keep(this);
  dom::Element* control = hasAttribute(names::autofocus()) ? this : nullptr;
  if (!control) control = focusDelegate(*this);
  if (!control) control = this;
  RefPtr<dom::Element> keepControl(control);
  if (control->isFocusable()) {
    runFocusingSteps(*control);
  } else if (isModal_) {
    // Blink (HTMLDialogElement::SetFocusForDialog): nothing focusable in a modal dialog resets the focus.
    if (document().host())
      document().host()->requestFocusChange(nullptr);
    else
      document().setFocusedElement(nullptr);
  }
  autofocusProcessed(*control);
}

// HTML §4.11.4 "queue a dialog toggle event task" with its toggle task tracker.
void HTMLDialogElement::queueToggleEventTask(String oldState, const String& newState, dom::Element* source) {
  static uint64_t nextTask = 0;
  if (toggleTask_) oldState = toggleOldState_;
  uint64_t id = ++nextTask;
  toggleTask_ = id;
  toggleOldState_ = oldState;
  RefPtr<HTMLDialogElement> target(this);
  RefPtr<dom::Element> src(source);
  document().eventLoop().postTask(
      TaskSource::DOMManipulation,
      [target, src, oldState, newState, id] {
        if (target->toggleTask_ != id) return;
        target->toggleTask_ = 0;
        dom::ToggleEvent::Init init;
        init.oldState = oldState;
        init.newState = newState;
        init.source = src.get();
        RefPtr<dom::ToggleEvent> event = makeRef<dom::ToggleEvent>(names::toggleEvent(), init);
        target->dispatchEvent(*event);
      },
      &document().taskGroup());
}

// --- document-level ---------------------------------------------------------------------------------------------

const std::vector<RefPtr<HTMLDialogElement>>& openDialogs(dom::Document& document) { return stateOf(document).openDialogs; }

HTMLDialogElement* activeModalDialog(const dom::Document& document) {
  const auto& topLayer = document.topLayerElements();
  for (auto it = topLayer.rbegin(); it != topLayer.rend(); ++it)
    if (HTMLDialogElement* dialog = asDialog(it->get()); dialog && dialog->isModal()) return dialog;
  return nullptr;
}

// HTML §6.3 "blocked by a modal dialog": every connected node except the dialog and its flat tree descendants is
// inert. Top layer elements above the dialog (popovers it opened) are not (Blink's StyleAdjuster).
bool isBlockedByModalDialog(const dom::Node& node) {
  if (!node.isConnected()) return false;
  HTMLDialogElement* modal = activeModalDialog(node.document());
  if (!modal) return false;
  if (dom::FlatTreeTraversal::contains(*modal, node)) return false;
  const auto& topLayer = node.document().topLayerElements();
  bool above = false;
  for (const RefPtr<dom::Element>& e : topLayer) {
    if (above && dom::FlatTreeTraversal::contains(*e, node)) return false;
    if (e.get() == modal) above = true;
  }
  return true;
}

// HTML §4.11.4 "light dismiss open dialogs" with "nearest clicked dialog".
void lightDismissOpenDialogs(dom::Event& event, DialogBoundsQuery pointIsOutside) {
  dom::EventTarget* t = event.target();
  if (!event.isTrusted() || !t || !t->isNode()) return;
  auto* target = static_cast<dom::Node*>(t);
  RefPtr<dom::Document> document(&target->document());
  DialogDocumentState& state = stateOf(*document);
  if (state.openDialogs.empty()) return;
  // "Nearest clicked dialog": a click on a modal dialog's ::backdrop (outside its box) is on no dialog.
  RefPtr<HTMLDialogElement> ancestor;
  HTMLDialogElement* hit = asDialog(target);
  if (!(hit && hit->hasAttribute(names::open()) && hit->isModal() && pointIsOutside && pointIsOutside(event, *hit))) {
    for (dom::Node* n = target; n; n = dom::FlatTreeTraversal::parent(*n))
      if (HTMLDialogElement* d = asDialog(n); d && d->hasAttribute(names::open())) {
        ancestor = d;
        break;
      }
  }
  if (event.type() == "pointerdown") {
    state.pointerdownTarget = ancestor;
  } else if (event.type() == "pointerup") {
    const bool sameTarget = ancestor.get() == state.pointerdownTarget.get();
    state.pointerdownTarget = nullptr;
    if (!sameTarget) return;
    RefPtr<HTMLDialogElement> topmost = state.openDialogs.back();
    if (ancestor == topmost || topmost->computedClosedBy() != HTMLDialogElement::ClosedBy::Any) return;
    if (InternalCloseWatcher* watcher = topmost->closeWatcher()) watcher->requestClose(false);
  }
}

// HTML §4.11.4: the dialog element's "is valid command steps" and "command steps".
bool isValidDialogCommand(const String& command) {
  return command.equalsIgnoringASCIICase(u"close") || command.equalsIgnoringASCIICase(u"request-close") ||
         command.equalsIgnoringASCIICase(u"show-modal");
}

void runDialogCommand(HTMLDialogElement& dialog, dom::Element& source, const String& command) {
  RefPtr<HTMLDialogElement> keep(&dialog);
  if (isPopoverShowing(dialog)) return;
  const AtomicString& value = source.getAttribute(dom::QualifiedName::attribute(AtomicString("value")));
  String optionalValue = value.isNull() ? String() : value.string();  // the button's "optional value"
  if (command.equalsIgnoringASCIICase(u"close") && dialog.hasAttribute(names::open())) {
    dialog.closeDialog(optionalValue, &source);
  } else if (command.equalsIgnoringASCIICase(u"request-close") && dialog.hasAttribute(names::open())) {
    dialog.requestCloseDialog(optionalValue, &source);
  } else if (command.equalsIgnoringASCIICase(u"show-modal") && !dialog.hasAttribute(names::open())) {
    IgnoredExceptionState es;
    dialog.showModalDialog(&source, es);
  }
}

}  // namespace web::html
