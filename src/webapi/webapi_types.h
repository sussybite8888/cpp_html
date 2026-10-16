// Shared includes and forward declarations of the webapi module (docs/design/webapi.md). Every area header
// (url/, encoding/, file/, formdata/, fetch/, xhr/, streams/, compression/, storage/, indexeddb/, observers/,
// performance/, console/, crypto/, messaging/, workers/, websocket/, eventsource/, stubs/) includes it.
//
// Conventions (webapi.md introduction, docs/design/js.md §6): every class is RefCounted + ScriptWrappable with
// DEFINE_WRAPPERTYPEINFO() (EventTargets derive from dom::EventTarget); constructors are
// `static RefPtr<T> create(dom::ExecutionContext&, args..., ExceptionState&)`; promise-returning operations return
// RefPtr<web::Promise> and never throw (WebIDL §3.6.9: an exception becomes a rejected promise); arbitrary JS
// values are js::ScriptValue / js::ValueHandle (no QuickJS types, so webapi builds with JS off).
//
// Wave 0 (w0-webapi-browser) declares the contracts; stub bodies return neutral values and are replaced by the
// owning packages listed in each area header.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "dom/event_target.h"
#include "js/value.h"

namespace web::dom {
class Document;
class Element;
class ExecutionContext;
class AbortSignal;
}  // namespace web::dom

namespace web::js {
class SerializedScriptValue;
}

namespace web::webapi {

class Blob;
class File;
class FormData;
class ReadableStream;
class WritableStream;
class URLSearchParams;
class PerformanceEntry;
class MessagePort;

using js::SerializedScriptValue;

// An event handler IDL attribute value (onload, onmessage, ...): the listener created by the bindings, or null.
// Classes keep one per handler name and register it with addEventListener on first set (dom/event_target.h).
using EventHandlerRef = RefPtr<dom::EventListener>;

}  // namespace web::webapi
