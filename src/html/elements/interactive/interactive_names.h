// Attribute and event names used by the html-interactive-scripting elements (details, dialog, popover, invokers,
// script, template, slot), interned once each. Several names (closedby, commandfor, command, pseudo,
// shadowrootslotassignment) are not in the generated attr_names table: the per-package attribute_names_*.txt glob
// only looks two directory levels below src/.
#pragma once

#include "base/atomic_string.h"
#include "base/string.h"
#include "dom/qualified_name.h"

namespace web::html::names {

#define HIS_ATTR(fn, text)                                                                 \
  inline const dom::QualifiedName& fn() {                                                  \
    static const dom::QualifiedName q = dom::QualifiedName::attribute(AtomicString(text)); \
    return q;                                                                              \
  }
HIS_ATTR(src, "src")
HIS_ATTR(type, "type")
HIS_ATTR(language, "language")
HIS_ATTR(async, "async")
HIS_ATTR(defer, "defer")
HIS_ATTR(nomodule, "nomodule")
HIS_ATTR(crossorigin, "crossorigin")
HIS_ATTR(integrity, "integrity")
HIS_ATTR(referrerpolicy, "referrerpolicy")
HIS_ATTR(fetchpriority, "fetchpriority")
HIS_ATTR(charset, "charset")
HIS_ATTR(event, "event")
HIS_ATTR(forAttr, "for")
HIS_ATTR(blocking, "blocking")
HIS_ATTR(nonce, "nonce")
HIS_ATTR(name, "name")
HIS_ATTR(open, "open")
HIS_ATTR(closedby, "closedby")
HIS_ATTR(popover, "popover")
HIS_ATTR(popovertarget, "popovertarget")
HIS_ATTR(popovertargetaction, "popovertargetaction")
HIS_ATTR(commandfor, "commandfor")
HIS_ATTR(command, "command")
HIS_ATTR(autofocus, "autofocus")
HIS_ATTR(disabled, "disabled")
HIS_ATTR(id, "id")
HIS_ATTR(pseudo, "pseudo")
HIS_ATTR(style, "style")
HIS_ATTR(shadowrootmode, "shadowrootmode")
HIS_ATTR(shadowrootslotassignment, "shadowrootslotassignment")
#undef HIS_ATTR

#define HIS_ATOM(fn, text)                         \
  inline const AtomicString& fn() {                \
    static const AtomicString a = AtomicString(text); \
    return a;                                      \
  }
HIS_ATOM(toggleEvent, "toggle")
HIS_ATOM(beforetoggleEvent, "beforetoggle")
HIS_ATOM(cancelEvent, "cancel")
HIS_ATOM(closeEvent, "close")
HIS_ATOM(commandEvent, "command")
HIS_ATOM(loadEvent, "load")
HIS_ATOM(errorEvent, "error")
#undef HIS_ATOM

}  // namespace web::html::names
