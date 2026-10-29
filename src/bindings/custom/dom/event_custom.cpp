// Events whose dictionaries or attributes name interfaces owned by other packages (DataTransfer, FormData, Storage,
// MessagePort, HTMLElement, ViewTransition, Animation, tracks): their constructors read the init dictionary by hand
// (WebIDL section 3.2.17: the inherited dictionary first, then the own members in lexicographic order), and the
// foreign object is kept as a WrappableRef found through the wrapper of the JS value. The attribute getters
// return the object's wrapper in the realm of `this`.
#include "bindings/custom/dom/dom_glue.h"
#include "generated/bindings/dom/conversions.h"
#include "generated/bindings/wrapper_types.h"
#include "js/wrapper.h"

namespace web::bindings::custom {

namespace {

// One dictionary object being read; every get() returns a new reference (undefined when absent).
class Dict {
 public:
  Dict(JSContext* ctx, JSValueConst v, ExceptionState& es) : ctx_(ctx), v_(v), es_(es) {
    if (!JS_IsUndefined(v) && !JS_IsNull(v) && !JS_IsObject(v))
      es.throwTypeError("The provided value is not of type 'EventInit'.");
    isObject_ = JS_IsObject(v);
  }
  JSValue get(const char* name) {
    if (!isObject_ || es_.hadException()) return JS_UNDEFINED;
    JSValue value = JS_GetPropertyStr(ctx_, v_, name);
    if (JS_IsException(value)) {
      js::capturePendingException(ctx_, es_);
      return JS_UNDEFINED;
    }
    return value;
  }
  // Calls `convert(value)` when the member is present, with the value freed afterwards.
  template <class F>
  void member(const char* name, F&& convert) {
    JSValue value = get(name);
    if (!JS_IsUndefined(value) && !es_.hadException()) convert(value);
    JS_FreeValue(ctx_, value);
  }
  void string(const char* name, String& out) {
    member(name, [&](JSValueConst v) { out = js::toDOMString(ctx_, v, es_); });
  }
  void nullableString(const char* name, String& out) {
    member(name, [&](JSValueConst v) { out = JS_IsNull(v) ? String() : js::toDOMString(ctx_, v, es_); });
  }
  void number(const char* name, double& out) {
    member(name, [&](JSValueConst v) { out = js::toDouble(ctx_, v, true, es_); });
  }
  void boolean(const char* name, bool& out) {
    member(name, [&](JSValueConst v) { out = js::toBoolean(ctx_, v, es_); });
  }
  void any(const char* name, JSValueSlot& out) {
    member(name, [&](JSValueConst v) { out = js::toScriptValue(ctx_, v).slot(); });
  }
  // A platform object of `interface` (null / undefined: empty, a TypeError when `required`).
  void object(const char* name, const char* interface, bool required, WrappableRef& out) {
    JSValue value = get(name);
    if (!es_.hadException()) {
      if (JS_IsNull(value) || JS_IsUndefined(value)) {
        if (required) es_.throwTypeError(String("Failed to read the '") + name + "' property: required member is undefined.");
      } else if (!wrappable(ctx_, value, interface, out)) {
        es_.throwTypeError(String("Failed to read the '") + name + "' property: The provided value is not of type '" +
                           interface + "'.");
      }
    }
    JS_FreeValue(ctx_, value);
  }
  static bool wrappable(JSContext* ctx, JSValueConst value, const char* interface, WrappableRef& out) {
    if (js::WrapperData* data = js::wrapperDataOf(value)) {
      const js::WrapperTypeInfo* want = js::wrapperTypeInfoByName(interface);  // null while that package is not merged
      if (want && !js::inheritsFrom(data->type, want)) return false;
      out = WrappableRef{RefPtr<RefCountedBase>(data->ref), data->object};
      return true;
    }
    return false;
  }
  ExceptionState& es() { return es_; }

 private:
  JSContext* ctx_;
  JSValueConst v_;
  ExceptionState& es_;
  bool isObject_ = false;
};

// `new E(type, init)` for the events below: the type, the dictionary through `read`, an untrusted event.
template <class E, class Read>
JSValue construct(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv, const js::WrapperTypeInfo& type,
                  const char* name, int required, Read&& read) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, name);
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  String prefix = String("Failed to construct '") + name + "': ";
  if (argc < required) return support::throwNotEnoughArguments(ctx, prefix.toUtf8().c_str(), required, argc);
  AtomicString eventType = js::toAtomicString(ctx, argv[0], es);
  typename E::Init init;
  if (!es.hadException()) {
    Dict dict(ctx, support::arg(argc, argv, 1), es);
    read(dict, init);
  }
  if (es.hadException()) {
    support::prefixException(es, prefix.toUtf8().c_str());
    return js::throwException(ctx, es);
  }
  RefPtr<E> event = E::create(eventType, init);
  event->setTrusted(false);
  return support::constructed(ctx, newTarget, type, event);
}

JSValue foreign(JSContext* ctx, JSValueConst thisVal, ScriptWrappable* object) {
  return object ? js::toJS(support::relevantRealm(ctx, thisVal), object) : JS_NULL;
}

template <class E, class Get>
JSValue foreignGetter(JSContext* ctx, JSValueConst thisVal, const js::WrapperTypeInfo& type, Get&& get) {
  ExceptionState es;
  auto* e = support::thisAs<E>(ctx, thisVal, &type, es);
  return e ? foreign(ctx, thisVal, get(*e)) : js::throwException(ctx, es);
}

}  // namespace

// --- UI Events InputEvent: InputEventInit's dataTransfer / targetRanges name interfaces of other packages ---------

JSValue InputEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::InputEvent>(ctx, newTarget, argc, argv, kInputEventWrapperTypeInfo, "InputEvent", 1,
                                    [&](Dict& d, dom::InputEvent::Init& init) {
    JSValueConst v = support::arg(argc, argv, 1);
    if (!DictionaryTraits<dom::UIEvent::Init>::fromJS(ctx, v, init, d.es())) return;
    d.nullableString("data", init.data);
    d.any("dataTransfer", init.dataTransfer);
    d.string("inputType", init.inputType);
    d.boolean("isComposing", init.isComposing);
    d.member("targetRanges", [&](JSValueConst ranges) {
      init.targetRanges = js::toSequence<RefPtr<dom::StaticRange>>(
          ctx, ranges,
          [](JSContext* c, JSValueConst item, ExceptionState& e) {
            return support::toRefPtr<dom::StaticRange>(c, item, &kStaticRangeWrapperTypeInfo, "StaticRange", e);
          },
          d.es());
    });
  });
}

JSValue InputEvent_get_dataTransfer(JSContext* ctx, JSValueConst thisVal) {  // DataTransfer? (stored as a script value)
  ExceptionState es;
  auto* e = support::thisAs<dom::InputEvent>(ctx, thisVal, &kInputEventWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  return e->dataTransfer().isEmpty() ? JS_NULL : js::dupSlot(ctx, e->dataTransfer());
}

// --- CSS Animations / Transitions ---------------------------------------------------------------------------------

JSValue AnimationEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::AnimationEvent>(ctx, newTarget, argc, argv, kAnimationEventWrapperTypeInfo, "AnimationEvent", 1,
                                        [&](Dict& d, dom::AnimationEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.object("animation", "CSSAnimation", false, init.animation);
    d.string("animationName", init.animationName);
    d.number("elapsedTime", init.elapsedTime);
    d.string("pseudoElement", init.pseudoElement);
  });
}
JSValue TransitionEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::TransitionEvent>(ctx, newTarget, argc, argv, kTransitionEventWrapperTypeInfo, "TransitionEvent", 1,
                                         [&](Dict& d, dom::TransitionEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.object("animation", "CSSTransition", false, init.animation);
    d.number("elapsedTime", init.elapsedTime);
    d.string("propertyName", init.propertyName);
    d.string("pseudoElement", init.pseudoElement);
  });
}

// --- HTML events ----------------------------------------------------------------------------------------------------

JSValue SubmitEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::SubmitEvent>(ctx, newTarget, argc, argv, kSubmitEventWrapperTypeInfo, "SubmitEvent", 1,
                                     [&](Dict& d, dom::SubmitEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    WrappableRef submitter;
    d.object("submitter", "HTMLElement", false, submitter);
    if (submitter.object) {
      auto* node = dynamic_cast<dom::Node*>(static_cast<dom::EventTarget*>(submitter.object));
      if (node && node->isHTMLElement()) init.submitter = static_cast<dom::Element*>(node);
      else d.es().throwTypeError("Failed to read the 'submitter' property: The provided value is not of type 'HTMLElement'.");
    }
  });
}
JSValue SubmitEvent_get_submitter(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::SubmitEvent>(ctx, thisVal, kSubmitEventWrapperTypeInfo, [](auto& e) { return e.submitter(); });
}

JSValue DragEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::DragEvent>(ctx, newTarget, argc, argv, kDragEventWrapperTypeInfo, "DragEvent", 1,
                                   [&](Dict& d, dom::DragEvent::Init& init) {
    if (!DictionaryTraits<dom::MouseEvent::Init>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.object("dataTransfer", "DataTransfer", false, init.dataTransfer);
  });
}
JSValue DragEvent_get_dataTransfer(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::DragEvent>(ctx, thisVal, kDragEventWrapperTypeInfo, [](auto& e) { return e.dataTransfer(); });
}

JSValue ClipboardEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::ClipboardEvent>(ctx, newTarget, argc, argv, kClipboardEventWrapperTypeInfo, "ClipboardEvent", 1,
                                        [&](Dict& d, dom::ClipboardEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.object("clipboardData", "DataTransfer", false, init.clipboardData);
  });
}
JSValue ClipboardEvent_get_clipboardData(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::ClipboardEvent>(ctx, thisVal, kClipboardEventWrapperTypeInfo, [](auto& e) { return e.clipboardData(); });
}

JSValue FormDataEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::FormDataEvent>(ctx, newTarget, argc, argv, kFormDataEventWrapperTypeInfo, "FormDataEvent", 2,
                                       [&](Dict& d, dom::FormDataEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.object("formData", "FormData", true, init.formData);
  });
}
JSValue FormDataEvent_get_formData(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::FormDataEvent>(ctx, thisVal, kFormDataEventWrapperTypeInfo, [](auto& e) { return e.formData(); });
}

JSValue TrackEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::TrackEvent>(ctx, newTarget, argc, argv, kTrackEventWrapperTypeInfo, "TrackEvent", 1,
                                    [&](Dict& d, dom::TrackEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.object("track", "TextTrack", false, init.track);  // VideoTrack, AudioTrack or TextTrack
  });
}
JSValue TrackEvent_get_track(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::TrackEvent>(ctx, thisVal, kTrackEventWrapperTypeInfo, [](auto& e) { return e.track(); });
}

JSValue PageRevealEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::PageRevealEvent>(ctx, newTarget, argc, argv, kPageRevealEventWrapperTypeInfo, "PageRevealEvent", 1,
                                         [&](Dict& d, dom::PageRevealEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.object("viewTransition", "ViewTransition", false, init.viewTransition);
  });
}
JSValue PageRevealEvent_get_viewTransition(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::PageRevealEvent>(ctx, thisVal, kPageRevealEventWrapperTypeInfo, [](auto& e) { return e.viewTransition(); });
}

// StorageEvent (HTML section 11.2.1): the key / oldValue / newValue strings are nullable.
JSValue StorageEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::StorageEvent>(ctx, newTarget, argc, argv, kStorageEventWrapperTypeInfo, "StorageEvent", 1,
                                      [&](Dict& d, dom::StorageEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.nullableString("key", init.key);
    d.nullableString("newValue", init.newValue);
    d.nullableString("oldValue", init.oldValue);
    WrappableRef area;
    d.object("storageArea", "Storage", false, area);
    init.storageAreaKeepAlive = area.keepAlive;
    init.storageArea = area.object;
    d.string("url", init.url);
  });
}
JSValue StorageEvent_get_storageArea(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::StorageEvent>(ctx, thisVal, kStorageEventWrapperTypeInfo, [](auto& e) { return e.storageArea(); });
}
JSValue StorageEvent_initStorageEvent(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'initStorageEvent' on 'StorageEvent': ";
  auto* e = support::thisAs<dom::StorageEvent>(ctx, thisVal, &kStorageEventWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  auto str = [&](int i, bool nullable) {
    if (support::missing(argc, argv, i)) return nullable ? String() : String::emptyString();
    return nullable && JS_IsNull(argv[i]) ? String() : js::toDOMString(ctx, argv[i], es);
  };
  AtomicString type = js::toAtomicString(ctx, argv[0], es);
  bool bubbles = !es.hadException() && !support::missing(argc, argv, 1) && js::toBoolean(ctx, argv[1], es);
  bool cancelable = !es.hadException() && !support::missing(argc, argv, 2) && js::toBoolean(ctx, argv[2], es);
  String key = es.hadException() ? String() : str(3, true), oldValue = es.hadException() ? String() : str(4, true),
         newValue = es.hadException() ? String() : str(5, true), url = es.hadException() ? String() : str(6, false);
  WrappableRef area;
  if (!es.hadException() && !support::missing(argc, argv, 7) && !JS_IsNull(argv[7]) &&
      !Dict::wrappable(ctx, argv[7], "Storage", area))
    es.throwTypeError("parameter 8 is not of type 'Storage'.");
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  e->initStorageEvent(type, bubbles, cancelable, key, oldValue, newValue, url, area);
  return JS_UNDEFINED;
}

// MessageEvent (HTML section 9.3): `source` is a WindowProxy or MessagePort, `ports` a sequence of MessagePorts.
namespace {
bool eventTargetOf(JSContext* ctx, JSValueConst v, RefPtr<dom::EventTarget>& out) {
  if (ScriptWrappable* window = support::unwrapInterface(ctx, v, &kWindowWrapperTypeInfo)) {
    out = static_cast<dom::EventTarget*>(window);
    return true;
  }
  WrappableRef ref;
  if (!Dict::wrappable(ctx, v, "MessagePort", ref) || !ref.object) return false;
  out = static_cast<dom::EventTarget*>(ref.object);
  return true;
}
std::vector<RefPtr<dom::EventTarget>> portsOf(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  return js::toSequence<RefPtr<dom::EventTarget>>(
      ctx, v,
      [](JSContext* c, JSValueConst item, ExceptionState& e) {
        RefPtr<dom::EventTarget> port;
        WrappableRef ref;
        if (Dict::wrappable(c, item, "MessagePort", ref) && ref.object) port = static_cast<dom::EventTarget*>(ref.object);
        else e.throwTypeError("The provided value is not of type 'MessagePort'.");
        return port;
      },
      es);
}
}  // namespace

JSValue MessageEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return construct<dom::MessageEvent>(ctx, newTarget, argc, argv, kMessageEventWrapperTypeInfo, "MessageEvent", 1,
                                      [&](Dict& d, dom::MessageEvent::Init& init) {
    if (!DictionaryTraits<dom::EventInit>::fromJS(ctx, support::arg(argc, argv, 1), init, d.es())) return;
    d.any("data", init.data);
    if (init.data.isEmpty()) init.data = js::ScriptValue::null().slot();
    d.string("lastEventId", init.lastEventId);
    d.string("origin", init.origin);
    d.member("ports", [&](JSValueConst v) { init.ports = portsOf(ctx, v, d.es()); });
    d.member("source", [&](JSValueConst v) {
      if (!JS_IsNull(v) && !eventTargetOf(ctx, v, init.source))
        d.es().throwTypeError("Failed to read the 'source' property: The provided value is not of type '(WindowProxy or MessagePort or ServiceWorker)'.");
    });
  });
}
JSValue MessageEvent_get_data(JSContext* ctx, JSValueConst thisVal) {
  ExceptionState es;
  auto* e = support::thisAs<dom::MessageEvent>(ctx, thisVal, &kMessageEventWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  return e->data().isEmpty() ? JS_NULL : js::dupSlot(ctx, e->data());
}
JSValue MessageEvent_get_source(JSContext* ctx, JSValueConst thisVal) {
  return foreignGetter<dom::MessageEvent>(ctx, thisVal, kMessageEventWrapperTypeInfo, [](auto& e) { return e.source(); });
}
JSValue MessageEvent_get_ports(JSContext* ctx, JSValueConst thisVal) {  // [SameObject] FrozenArray<MessagePort>
  ExceptionState es;
  auto* e = support::thisAs<dom::MessageEvent>(ctx, thisVal, &kMessageEventWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  std::vector<JSValue> items;
  js::Realm& realm = support::relevantRealm(ctx, thisVal);
  for (dom::EventTarget* port : e->ports()) items.push_back(js::toJS(realm, port));
  return js::toJSFrozenArray(ctx, std::move(items));
}
JSValue MessageEvent_initMessageEvent(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'initMessageEvent' on 'MessageEvent': ";
  auto* e = support::thisAs<dom::MessageEvent>(ctx, thisVal, &kMessageEventWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  AtomicString type = js::toAtomicString(ctx, argv[0], es);
  auto flag = [&](int i) { return !es.hadException() && !support::missing(argc, argv, i) && js::toBoolean(ctx, argv[i], es); };
  bool bubbles = flag(1), cancelable = flag(2);
  JSValueSlot data = support::missing(argc, argv, 3) ? js::ScriptValue::null().slot() : js::toScriptValue(ctx, argv[3]).slot();
  auto str = [&](int i) {
    return es.hadException() || support::missing(argc, argv, i) ? String::emptyString() : js::toDOMString(ctx, argv[i], es);
  };
  String origin = str(4), lastEventId = str(5);
  RefPtr<dom::EventTarget> source;
  if (!es.hadException() && !support::missing(argc, argv, 6) && !JS_IsNull(argv[6]) && !eventTargetOf(ctx, argv[6], source))
    es.throwTypeError("parameter 7 is not of type '(WindowProxy or MessagePort or ServiceWorker)'.");
  std::vector<RefPtr<dom::EventTarget>> ports;
  if (!es.hadException() && !support::missing(argc, argv, 7)) ports = portsOf(ctx, argv[7], es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  e->initMessageEvent(type, bubbles, cancelable, std::move(data), origin, lastEventId, source.get(), std::move(ports));
  return JS_UNDEFINED;
}

}  // namespace web::bindings::custom
