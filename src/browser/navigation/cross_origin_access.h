// HTML §7.2.3: a Window that reaches script of another origin arrives as js::CrossOriginWindowProxy. The bindings of contentWindow
// and MessageEvent.source convert a browser::Window straight to its global, so this wraps those getters in a frame's realm once the
// page has more than one frame. js::toJS doing the check itself would make this unnecessary (contract request to js-runtime-gc).
// Owner: browser-navigation.
#pragma once

namespace web::js {
class Realm;
}

namespace web::browser {

void installCrossOriginAccess(js::Realm&);

// HTML §8.4.1: nothing tells the browser that a document was opened, and html::documentOpen loses the origin and gets no entry document
// (contract requests to html-parser and html-interactive-scripting). So Document.prototype's open, write and writeln run
// FrameLoader::didOpenDocument around it. Every frame's realm needs this.
void installDocumentOpenSteps(js::Realm&);

}  // namespace web::browser
