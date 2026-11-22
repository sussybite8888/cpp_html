// Builds the `data` slot of a MessageEvent from C++ (a string, an ArrayBuffer or a Blob) in the context's realm, through
// the structured-clone byte format: webapi cannot include QuickJS, and structured deserialization is the public way to
// create JS values from C++ (js/structured_clone.h). Without scripting the slot stays empty (reads as null).
#pragma once

#include "dom/execution_context.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

enum class MessageDataKind : uint8_t { String, ArrayBuffer, Blob };
JSValueSlot makeMessageData(dom::ExecutionContext& context, MessageDataKind kind, const String& text, RefPtr<SharedBuffer> bytes);

}  // namespace web::webapi
