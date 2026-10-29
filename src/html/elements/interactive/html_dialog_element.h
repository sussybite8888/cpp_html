// HTMLDialogElement (HTML §4.11.4): show/showModal/close/requestClose, the open dialogs list, the top layer and
// "blocked by a modal dialog", cancel/close events, the dialog focusing steps, the dialog close watcher with the
// closedby attribute, light dismiss, and the dialog command steps used by invokers (HTML §4.11.4, §6.12.4).
#pragma once

#include <vector>

#include "dom/event.h"
#include "html/elements/html_element.h"
#include "html/elements/interactive/close_watcher.h"

namespace web::html {

class HTMLDialogElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLDialogElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLDialogElement() override;

  // --- IDL (open is [Reflect]) --------------------------------------------------------------------------------
  const String& returnValue() const { return returnValue_; }
  void setReturnValue(const String& value) { returnValue_ = value; }
  String closedBy() const;  // "any" | "closerequest" | "none": the computed closed-by state's keyword
  void setClosedBy(const String& value);
  void show(ExceptionState& es);
  void showModal(ExceptionState& es);
  void close(const String& returnValue);  // a null String: no return value
  void requestClose(const String& returnValue);

  // --- algorithms --------------------------------------------------------------------------------------------
  enum class ClosedBy : uint8_t { Any, CloseRequest, None };
  ClosedBy computedClosedBy() const;  // HTML §4.11.4 "computed closed-by state"
  bool isModal() const { return isModal_; }
  // "Show a modal dialog" given this and source.
  void showModalDialog(dom::Element* source, ExceptionState& es);
  // "Close the dialog" with result (null: none) and source.
  void closeDialog(const String& result, dom::Element* source);
  // "Request to close the dialog" with returnValue (null: none) and source.
  void requestCloseDialog(const String& returnValue, dom::Element* source);
  // "Dialog focusing steps".
  void runDialogFocusingSteps();
  InternalCloseWatcher* closeWatcher() const { return closeWatcher_.get(); }

  // --- element hooks ------------------------------------------------------------------------------------------
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;

 private:
  void setupSteps();
  void cleanupSteps();
  void setCloseWatcher();
  void queueToggleEventTask(String oldState, const String& newState, dom::Element* source);
  String returnValue_ = String::emptyString();
  bool isModal_ = false;
  bool enableCloseWatcherForRequestClose_ = false;
  String requestCloseReturnValue_;
  RefPtr<dom::Element> requestCloseSource_, previouslyFocused_;
  RefPtr<InternalCloseWatcher> closeWatcher_;
  uint64_t toggleTask_ = 0;  // the dialog toggle task tracker's task id (0: none)
  String toggleOldState_;
};

// The dialog element `node` is, or null (dynamic class check: dialogs created before registration are plain).
HTMLDialogElement* asDialog(dom::Node* node);
// The Document's open dialogs list (HTML §4.11.4), in the order they opened.
const std::vector<RefPtr<HTMLDialogElement>>& openDialogs(dom::Document& document);
// "Blocked by a modal dialog": the topmost modal dialog in the top layer, or null. Every node that is not a flat-tree
// inclusive descendant of it is inert (HTML §6.3); style and focus consult isBlockedByModalDialog.
HTMLDialogElement* activeModalDialog(const dom::Document& document);
bool isBlockedByModalDialog(const dom::Node& node);
// "Light dismiss open dialogs" for a trusted pointerdown/pointerup (HTML §4.11.4.?). `pointIsOutside` reports
// whether the event's client point is outside the border box of the (modal) dialog it hit, i.e. on its ::backdrop.
using DialogBoundsQuery = bool (*)(dom::Event& event, HTMLDialogElement& dialog);
void lightDismissOpenDialogs(dom::Event& event, DialogBoundsQuery pointIsOutside);
// The dialog "is valid command steps" and "command steps" (HTML §4.11.4) for invokers.
bool isValidDialogCommand(const String& command);
void runDialogCommand(HTMLDialogElement& dialog, dom::Element& source, const String& command);

}  // namespace web::html
