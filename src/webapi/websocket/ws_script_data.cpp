// See ws_script_data.h. The tag bytes are those of js/structured_clone.cpp (kString 5, kArrayBuffer 14, kPlatformObject
// 22) behind its 6-byte header; a Blob travels as a platform object whose fields are Blob::serializableOps()'s
// (type string, attachment index of the SharedBuffer).
#include "webapi/websocket/ws_script_data.h"

#include "js/structured_clone.h"

#if CPP_HTML_ENABLE_JS
#include "js/realm.h"
#endif

namespace web::webapi {

JSValueSlot makeMessageData(dom::ExecutionContext& context, MessageDataKind kind, const String& text, RefPtr<SharedBuffer> bytes) {
#if CPP_HTML_ENABLE_JS
  js::Realm* realm = js::Realm::forExecutionContext(context);
  if (!realm || !realm->isAlive()) return JSValueSlot();
  RefPtr<js::SerializedScriptValue> value = js::SerializedScriptValue::create(Bytes{0xFE, 1, 0, 0, 0, 0});
  js::SerializedWriter w(*value);
  switch (kind) {
    case MessageDataKind::String:
      w.writeUint8(5);
      w.writeString(text);
      break;
    case MessageDataKind::ArrayBuffer:
      w.writeUint8(14);
      w.writeBytes(bytes ? bytes->span() : ByteSpan());
      break;
    case MessageDataKind::Blob: {
      w.writeUint8(22);
      w.writeString(String("Blob"));
      size_t lengthAt = value->data().size();
      w.writeUint32(0);
      w.writeString(text);  // the Blob's type
      w.writeUint32(w.addAttachment(bytes ? bytes : SharedBuffer::create(Bytes())));
      auto length = static_cast<uint32_t>(value->data().size() - lengthAt - 4);
      for (int i = 0; i < 4; ++i) value->mutableData()[lengthAt + static_cast<size_t>(i)] = static_cast<uint8_t>(length >> (8 * i));
      break;
    }
  }
  ExceptionState es;
  js::ScriptValue result = js::StructuredSerializer::deserialize(*realm, *value, es);
  return es.hadException() ? JSValueSlot() : result.slot();
#else
  (void)context, (void)kind, (void)text, (void)bytes;
  return JSValueSlot();
#endif
}

}  // namespace web::webapi
