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

}  // namespace web::browser
