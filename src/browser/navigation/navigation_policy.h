// Who may navigate what, and which URLs a document may take without a navigation (HTML §7.4.2.1, §7.2.5, Blink's
// Frame::CanNavigate). Owner: browser-navigation.
#pragma once

#include <string>

#include "base/string.h"
#include "url/url.h"

namespace web::dom {
class Document;
}

namespace web::browser {

class Frame;

// The Frame of a document that is in one, else null.
Frame* frameOfDocument(dom::Document*);
// The frame and document of the script that is running (HTML's entry settings object), null when none runs.
dom::Document* entryDocument();
Frame* entryFrame();
Frame& topFrame(Frame&);
bool isDescendantFrame(Frame& descendant, Frame& ancestor);

// HTML §7.1.1 "same origin-domain", between two documents of this page (or a detached one).
bool sameOriginDomain(dom::Document& a, dom::Document& b);

// HTML §7.4.2.1 "allowed by sandboxing to navigate" plus Blink's Frame::CanNavigate: the framebusting intervention and the rule
// that a frame reaches only same-origin frames and its own descendants. Empty when allowed, otherwise the console message.
std::string navigationDeniedReason(Frame& source, Frame& target);

// HTML §7.2.5 "can have its URL rewritten".
bool canRewriteURL(dom::Document&, const url::URL& target);

// HTML §7.4.6.4 "find a potential indicated element" and §7.4.6.3 "scroll to the fragment". Sets :target; `scroll` false for a
// document whose scroll position is being restored instead.
void processFragment(Frame&, bool scroll);
// Scrolls `frame`'s viewport to `position`, after updating layout.
void scrollViewportTo(Frame&, float x, float y);

}  // namespace web::browser
