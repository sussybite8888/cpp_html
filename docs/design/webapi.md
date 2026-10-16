# webapi module design

Namespace `web::webapi`, library `web_webapi`, depends on base, dom, html, css, style, layout, loader, js, encoding,
url. Web platform APIs that are neither DOM core nor CSSOM nor rendering: Fetch, XHR, Streams, Compression, File API,
FormData, URL objects, Encoding objects, Web Storage, IndexedDB, observers (Intersection, Resize, Performance),
High Resolution Time and performance timelines, Console, Web Crypto (subset), Channel Messaging, BroadcastChannel,
postMessage plumbing, Dedicated Workers, Web Locks, WebSocket, EventSource, and deterministic denial stubs. Every class
is `RefCounted` + `ScriptWrappable` (with `DEFINE_WRAPPERTYPEINFO()`; EventTargets derive from `dom::EventTarget`),
exposed through manifests in `src/webapi/manifests/<area>.json`. C++ APIs take `ExceptionState&` and return
`RefPtr<web::Promise>` for promises; constructors and global functions take `dom::ExecutionContext&` (never a
Document: most of these interfaces are exposed to workers too, ARCHITECTURE.md §6.10). Code that must hold arbitrary
JS values (stream chunks, message data) uses `js::ValueHandle` / `js::ScriptValue` (JSValueSlot-backed, public js
headers only; no QuickJS types, so webapi builds with JS off). Main thread only; worker globals run on the main thread
in their own runtime and TaskGroup.

The event classes `MessageEvent`, `CloseEvent` and `StorageEvent` are **dom's** (`dom/events/`, implemented by
dom-event-interfaces, manifests by bindings-dom); webapi creates and dispatches them but declares no event class of
its own for them.

## 1. Areas, files, key types

| Dir | Spec | Key C++ types and members |
|---|---|---|
| `url/` | URL Standard §6, URLPattern | `DOMURL` (IDL `URL`: `create(ctx, url, base, es)`, `parse`, `canParse`, `href`/setters over `url::URL`, `origin` (`"file://"` for file: URLs, as Chrome), `searchParams()` [SameObject], `createObjectURL(Blob&)`/`revokeObjectURL` via `loader::BlobRegistry`); `URLSearchParams` (list of pairs, `append/delete/get/getAll/has/set/sort/size`, pair iterable, update steps that write back to the owning DOMURL); `URLPattern` (compile per URLPattern spec using the url parser) |
| `encoding/` | Encoding §7 | `TextEncoder` (`encode`, `encodeInto` with `bufferMode: inPlace`), `TextDecoder` (wraps `encoding::TextDecoder`, `fatal`, `ignoreBOM`, streaming `decode(input, {stream})`). The stream variants live in `streams/` |
| `file/` | File API | `Blob` (immutable `RefPtr<SharedBuffer>` parts flattened lazily, `size`, `type`, `slice`, `text()`, `arrayBuffer()`, `bytes()`, `stream()`), `File` (name, lastModified), `FileList`, `FileReader` (EventTarget, readAs*, events, `abort`), blob URL store integration |
| `formdata/` | XHR §4.3 | `FormData` (entries of `String` or `File`, constructor from `HTMLFormElement` + submitter via `html::constructEntryList`), pair iterable; multipart/urlencoded encoders shared with form submission (`encodeMultipart`, `encodeUrlEncoded`) |
| `fetch/` | Fetch, Beacon | `Headers` (guard, sorted combined pair iteration, forbidden names), `Request`, `Response` (`json()` via `js::ScriptPromiseResolver` + `JS_ParseJSON`, `error()`, `redirect()`), `BodyBuffer` (§1.1), `fetch(ExecutionContext&, RequestInfo, RequestInit, es) -> Promise<Response>` on `loader::ResourceFetcher` with CORS/credentials/redirect/referrer/cache/integrity/keepalive/signal handling, opaque and opaque-redirect responses; `navigator.sendBeacon` (keepalive POST) |
| `xhr/` | XHR | `XMLHttpRequest` (EventTarget; states, `open/send/abort`, sync mode via `fetchSync` (main thread allowed as Chrome with deprecation), `responseType` "", text, json, arraybuffer, blob, document (HTML via html parser, XML via xml parser), `overrideMimeType`, timeout, `withCredentials`, upload events via `XMLHttpRequestUpload`, progress events, `responseURL`, `getAllResponseHeaders`) |
| `streams/` | Streams, Encoding §7 streams | `ReadableStream` (default and byte sources, readers incl. BYOB with `bufferMode: transfer`, tee, pipeTo/pipeThrough, async iteration, `from`), `ReadableStreamDefaultController`, `ReadableByteStreamController`, `WritableStream` + writer + controller, `TransformStream` + controller, `ByteLengthQueuingStrategy`, `CountQueuingStrategy`, **`TextEncoderStream` and `TextDecoderStream`** (`streams/text_streams.{h,cpp}`, manifest entries in `streams.json`); native C++ sources (fetch bodies, Blob.stream) implement `UnderlyingSource` (§1.1) |
| `compression/` | Compression | `CompressionStream`/`DecompressionStream` for gzip, deflate, deflate-raw (codec inflate/deflate) |
| `storage/` | HTML §12, Storage | `Storage` (`localStorage`, `sessionStorage`: in-memory `StorageArea`s of the Page's `StorageNamespace`, keyed by `ExecutionContext::storageKey()` so every file: page shares `"file://"`; quota 5 MB; named properties); `StorageEvent` (dom) dispatch to other same-key windows of the Page; `navigator.storage` (`StorageManager.estimate` with fixed quota, `persisted` false, `persist` false) |
| `indexeddb/` | IndexedDB 3 | in-memory engine per storage key: `IDBFactory` (`open`, `deleteDatabase`, `databases`, `cmp`), `IDBDatabase`, `IDBTransaction` (auto-commit at task end, scheduling), `IDBObjectStore`, `IDBIndex`, `IDBCursor(WithValue)`, `IDBKeyRange`, `IDBRequest`/`IDBOpenDBRequest` (results through `ScriptPromiseResolver`-style JS values), version change events; values stored as structured-serialized data; keys per the key comparison rules |
| `observers/` | Intersection Observer, Resize Observer | `IntersectionObserver` (root, rootMargin, scrollMargin, thresholds, `observe/unobserve/disconnect/takeRecords`, entries computed in the update-the-rendering step from `layout::mapLocalQuadsToViewport(..., kApplyClips)`), `IntersectionObserverEntry`; `ResizeObserver` (content/border/device-pixel-content box, depth-limited loop, `ResizeObserverEntry`, `ResizeObserverSize`); controllers in §1.1 |
| `performance/` | HR Time, Performance Timeline, User Timing, Navigation/Resource/Paint Timing, Event Timing (subset) | `Performance` (`now`, `timeOrigin`, `mark/measure/clearMarks/clearMeasures`, `getEntries*`, `toJSON` via `[Default]`), `PerformanceEntry` subclasses (`PerformanceMark`, `PerformanceMeasure`, `PerformanceNavigationTiming`, `PerformanceResourceTiming`, `PerformancePaintTiming`), `PerformanceObserver` (buffered, supportedEntryTypes), `PerformanceTimeline` (§1.1); times from the EventLoop clock (virtual in headless) |
| `console/` | Console | `console.*` namespace: log/info/warn/error/debug/trace/assert/count/countReset/group/groupCollapsed/groupEnd/table/time/timeLog/timeEnd/dir/dirxml with format specifiers; sink = stderr (filtered by `--log-level`) plus a capture buffer for tests. Replaces the wave-0 bootstrap console (js.md §10) |
| `crypto/` | Web Crypto (subset) | `Crypto` (`getRandomValues` with `bufferMode: inPlace`, returns its argument; `randomUUID`; RNG injected through `Crypto::setRandomSource(std::function<void(std::span<uint8_t>)>)`, seeded deterministically under `--deterministic`), `SubtleCrypto.digest` (SHA-1, SHA-256, SHA-384, SHA-512 in-tree); other SubtleCrypto methods reject with NotSupportedError |
| `messaging/` | HTML §9.4-§9.5 | `MessageChannel`, `MessagePort` (entangled through a `MessagePortChannel`, queued until start/onmessage, transfer), `BroadcastChannel` (same Page, same storage key), `window.postMessage` plumbing (targetOrigin checks, structured clone, transfer) used by browser's Window; dispatches `dom::MessageEvent` |
| `workers/` | HTML §10, Web Locks | `Worker` (EventTarget; `postMessage`, `terminate`, `onerror`/`onmessage`), `WorkerGlobalScope`/`DedicatedWorkerGlobalScope` (implements `dom::ExecutionContext`; own `js::Runtime` and `js::Realm` on the main thread, its own `TaskGroup` on the page loop; `importScripts`, timers through `dom::DOMTimerManager`, `fetch`, `console`, `self.location`, `navigator` subset), module workers; `navigator.locks` (`LockManager` request/query with exclusive/shared modes, `ifAvailable`, `steal`, `signal`, per storage key across the Page's windows and workers); SharedWorker and ServiceWorker not exposed |
| `websocket/` | WebSockets, RFC 6455 | `WebSocket` with an **in-tree RFC 6455 client** (HTTP/1.1 upgrade handshake with `Sec-WebSocket-Key`/`Accept`, framing, masking, fragmentation, ping/pong, close handshake, UTF-8 validation) over a raw connection: libcurl `CURLOPT_CONNECT_ONLY` + `curl_easy_send`/`curl_easy_recv` (TLS for wss) on the network thread, or plain BSD sockets for `ws:` when libcurl is absent; binaryType blob/arraybuffer; dispatches `dom::CloseEvent` |
| `eventsource/` | HTML §9.2 | `EventSource` (streaming parser of `text/event-stream`, reconnection with retry, lastEventId) |
| `stubs/` | various | deterministic denial stubs: `Permissions.query` -> `PermissionStatus{state: "denied"}`, `Geolocation` (error callback `PERMISSION_DENIED`), `Notification.permission` "denied" / `requestPermission` -> "denied", `navigator.vibrate` -> false, `navigator.clipboard.readText` rejects (`writeText` works through browser's in-process clipboard), `Element.requestFullscreen` / `requestPointerLock` / `screen.orientation.lock` reject (NotAllowedError / NotSupportedError as Chrome headless) |

### 1.1 Cross-package declarations (wave 0, w0-webapi-browser)

```cpp
namespace web::webapi {
// --- observers (browser calls these from update the rendering, ARCHITECTURE.md §8.4 steps 13 and 15) ---
class ResizeObserverController {          // one per Document
 public:
  static ResizeObserverController& of(dom::Document&);
  void gatherActiveObservationsAtDepth(size_t depth);   // HTML "gather active resize observations at depth"
  bool hasActiveObservations() const;
  size_t broadcastActiveObservations();                 // returns the shallowest depth broadcast
  bool hasSkippedObservations() const;
  void deliverLoopLimitError();                         // "ResizeObserver loop completed with undelivered notifications."
};
class IntersectionObserverController {
 public:
  static IntersectionObserverController& of(dom::Document&);
  void updateObservations(dom::Document&, double timestamp);   // "run the update intersection observations steps"
  bool needsUpdate() const;
};
// --- fetch bodies ---
enum class BodyConsumeType : uint8_t { Text, Json, ArrayBuffer, Blob, FormData, Bytes };
class BodyBuffer {                         // Body mixin storage (Request, Response)
 public:
  std::variant<std::monostate, Bytes, RefPtr<Blob>, RefPtr<FormData>, RefPtr<ReadableStream>> source;
  bool used = false; String contentType;
  RefPtr<Promise> consume(dom::ExecutionContext&, BodyConsumeType);   // sets used; locks/reads the stream
  BodyBuffer tee(dom::ExecutionContext&);                              // clone(): tees a stream source
  RefPtr<ReadableStream> stream(dom::ExecutionContext&);               // body getter (lazy for non-stream sources)
};
// --- streams: native producers ---
class ReadableStreamController;            // default or byte controller (enqueue, close, error, desiredSize)
class UnderlyingSource : public RefCounted<UnderlyingSource> {
 public:
  virtual ~UnderlyingSource() = default;
  virtual void start(ReadableStreamController&) {}
  virtual RefPtr<Promise> pull(ReadableStreamController&) = 0;
  virtual RefPtr<Promise> cancel(const JSValueSlot& reason) = 0;
  virtual bool isByteSource() const { return false; }
};
class UnderlyingSink : public RefCounted<UnderlyingSink> {
 public:
  virtual RefPtr<Promise> write(const js::ScriptValue& chunk, class WritableStreamDefaultController&) = 0;
  virtual RefPtr<Promise> close() = 0; virtual RefPtr<Promise> abort(const JSValueSlot& reason) = 0;
};
// --- storage (owned by browser::Page, one namespace per Page) ---
class StorageArea : public RefCounted<StorageArea> {    // one per (storage key, local|session)
 public:
  size_t length() const; String key(size_t) const; String getItem(const String&) const;
  bool setItem(const String&, const String&, ExceptionState&);   // QuotaExceededError at 5 MB
  void removeItem(const String&); void clear();
};
class StorageNamespace {
 public:
  RefPtr<StorageArea> localArea(const std::string& storageKey);
  RefPtr<StorageArea> sessionArea(const std::string& storageKey, uint64_t topLevelBrowsingContextId);
  void dispatchStorageEvent(const std::string& storageKey, dom::Document& source, const String& key,
                            const String& oldValue, const String& newValue, bool isLocal);
};
// --- performance ---
class PerformanceTimeline {                // per ExecutionContext
 public:
  static PerformanceTimeline& of(dom::ExecutionContext&);
  void queueEntry(RefPtr<PerformanceEntry>);   // buffers and notifies PerformanceObservers (task)
  double now() const; double timeOrigin() const;
};
// --- messaging across runtimes (page <-> worker) ---
class MessagePortChannel final : public ThreadSafeRefCounted<MessagePortChannel> {
 public:
  void postMessage(int fromSide, RefPtr<SerializedScriptValue>, std::vector<RefPtr<MessagePortChannel>> ports);
  void setReceiver(int side, dom::ExecutionContext*, std::function<void(RefPtr<SerializedScriptValue>,
                   std::vector<RefPtr<MessagePortChannel>>)>);   // delivers as tasks in the receiver's TaskGroup
  void close(int side);
};
}
```

## 2. Cross-module contracts

- **loader**: fetch and XHR create `loader::ResourceRequest`s with mode/credentials/redirect/referrer policy and
  consume `ResourceClient` callbacks; the CORS check happens in loader-http; `file:` restrictions follow
  ARCHITECTURE.md §12 (storage keys: `"file://"` for every file: document).
- **html**: FormData uses `html::constructEntryList(dom::Element& form, dom::Element* submitter, ExceptionState&)`
  declared in `html/forms/entry_list.h`; XHR document responses use `html::parseHTMLString` / the XML parser.
- **layout**: observers read geometry only through the layout geometry mapper (`layout/geometry/geometry_mapper.h`)
  and CSSOM View functions; ResizeObserver needs content/border box sizes and device-pixel content box (snapped with
  the DSF).
- **browser**: the Window exposes `localStorage`, `sessionStorage`, `indexedDB`, `performance`, `crypto`, `fetch`,
  `console`, `structuredClone`, `postMessage`; browser calls `IntersectionObserverController::updateObservations` and
  the `ResizeObserverController` loop in the update-the-rendering steps (ARCHITECTURE.md §8.4) and records
  navigation/paint timing entries through `PerformanceTimeline::queueEntry`; `browser::Page` owns the
  `StorageNamespace`.
- **pending activity** (ActiveScriptWrappable, ARCHITECTURE.md §6.5): these classes override
  `mayHavePendingActivity()` to return true and report `hasPendingActivity()`: XMLHttpRequest (in flight), FileReader
  (reading), WebSocket/EventSource (open or connecting), MessagePort (started with a receiver), BroadcastChannel (not
  closed), Worker (until terminated), IntersectionObserver/ResizeObserver/PerformanceObserver (while observing),
  IDBRequest/IDBTransaction/IDBDatabase, ReadableStream readers fed by native sources, fetch (until the response
  promise settles).
