# Skeleton inventory (generated 2026-10-15 by a Haiku survey agent)

Facts about what exists on disk, for the architect writing ARCHITECTURE.md / STATUS.md / WORKPLAN.md. Part 1 is the condensed survey; Part 2 is the raw declaration dump (grep of every header's public declarations, with line numbers).

# Part 1 — condensed survey

## Inventory (condensed)

**Build system**
- `CMakeLists.txt`: C/CXX project, C++20. Options: `CPP_HTML_ENABLE_JS` (ON), `CPP_HTML_BUILD_TESTS`, `CPP_HTML_BUILD_APPS`, `CPP_HTML_WARNINGS_AS_ERRORS`, `CPP_HTML_ENABLE_CURL`. Requires `../cpp_canvas/canvas.h`. Adds `third_party/cmake` (builds `cpp_canvas`, `quickjs`, `brotlidec`). Module order: base unicode encoding url gfx codec fonts loader dom html css style layout paint js webapi canvas2d svg browser. Defines a `loc` target that runs `tools/loc.py`, which is missing.
- `cmake/CppHtmlModule.cmake`: `cpp_html_add_module(name DEPENDS… LINK… NO_TESTS)` globs `src/<name>/**/*.cpp|c|cc` (excluding `/test/`), builds static `web_<name>`, and builds `test_<name>` from `src/<name>/test/*.cpp` as `<name>_unit`.
- `cmake/Generators.cmake`: `cpp_html_add_generator(target script INPUTS… OUTPUTS… ARGS…)` writes to `${build}/generated/`. Registers the seven generators below.
- Per-module CMakeLists (one line each):
  - base: no deps
  - unicode: base
  - encoding: base, unicode
  - url: base, unicode, encoding
  - gfx: base, LINK cpp_canvas
  - codec: base, gfx, LINK brotlidec
  - fonts: base, unicode, gfx, codec
  - loader: base, url, encoding, codec, LINK libcurl if enabled
  - dom: base, unicode, url, loader, gfx
  - html: base, unicode, encoding, url, dom
  - css: base, unicode, url, gfx
  - style: base, css, dom, html, fonts, gfx
  - layout: base, style, fonts, gfx, dom, html
  - paint: base, layout, gfx, fonts, codec
  - js: base, dom, html, css, style, layout, paint, loader, LINK quickjs; adds generated bindings when JS is enabled
  - webapi: base, dom, html, css, style, layout, loader, js, encoding, url
  - canvas2d: base, dom, html, gfx, fonts, js
  - svg: base, dom, html, css, style, layout, paint, gfx, fonts
  - browser: base, dom, html, css, style, layout, paint, js, webapi, canvas2d, svg, loader, fonts, gfx, codec
- All of these glob, so no source list needs editing.

**Module status**
- Real: base, gfx, codec (png, inflate, brotli wrapper), url, encoding, unicode/properties, html/elements/html_element.cpp, dom core (node, element, document, event dispatch, attr, character_data, collections, tree_scope, traversal).
- Stub or partial:
  - `dom/dom_stubs.cpp` (1281 lines): Range/Selection, mutation observers, NodeIterator/TreeWalker, custom elements and AbortSignal are minimal. `Range::surroundContents` throws NotSupported.
  - `fonts/fonts_stub.cpp` (821): TrueType glyf, cmap 4/12, hmtx only. No CFF, variable, color, WOFF, or shaping.
  - `html/parser/parser_stub.cpp` (1146): small subset. No adoption agency, foster parenting, or foreign content. `tokenizer.h` and `tree_builder.h` have no .cpp at all.
  - `loader/loader_stub.cpp` (319): file, data, about, blob work. http(s) returns NetworkError.
  - `unicode/unicode_stubs.cpp` (205): bidi (LTR only), line break, normalization (identity), segmentation, IDNA (ASCII).
  - `codec/decoders_stub.cpp` (24): jpeg, gif, webp, bmp return nullopt.
  - `gfx/gradient.cpp` (conic geometry stub); `gfx/path.cpp` (SVG path parse rejects input).
  - `encoding/encoding.cpp`: unimplemented decoders fall back to windows-1252.
- Empty placeholder modules: css, style, layout, paint, js, webapi, browser, svg, canvas2d. Each has a CMakeLists.txt and empty subdirectories only, with no headers and no sources. The "1-line placeholder header" described in the task does not exist on disk.

**Headers (76 total, about 7140 lines)**
- base: `RefPtr`/`WeakPtr`/`RefCounted` (ref_counted.h); `String`/`StringImpl`/`StringBuilder` (string.h, with `replace`, `split`, `toLowerASCII`, `toInt`, `toDouble`, and more); `AtomicString`; `ByteReader`/`ByteWriter`/`SharedBuffer`; `JsonValue` (`parse`, `serialize`, `get`, `set`); `EventLoop` (`postTask`, `postDelayedTask`, `queueMicrotask`, `runUntilIdle`, `setVirtualTime`); `ExceptionState` and `DOMExceptionCode`; `file.h` path and file helpers; `base64`; `crc32`/`adler32`; `utf.h` UTF-8/16 conversion; `string_utils.h` (HTML integer/float parsing, `toHex`); `time.h`; `log.h`; `script_wrappable.h` (`JSTracer`, `ScriptWrappable`).
- codec: `image_decoder.h` (`ImageHeader`, `sniffImageFormat`, `decodeImage`); `inflate.h` (`Inflater`, `inflateRaw/Zlib/Gzip/Auto`, `deflateRaw/Zlib/Gzip`); `png.h` (`isPng`, `readPngInfo`, `decodePng`, `encodePng`); `brotli.h`; `jpeg.h`, `gif.h`, `webp.h`, `bmp.h` (decode and header functions, currently stubs).
- gfx: `geometry.h` (`PointT`, `SizeT`, `RectT`, `RoundedRect`); `color.h`; `matrix.h` (`AffineTransform`, `Transform`); `path.h` (`Path`, `Path2D`, `StrokeStyle`); `gradient.h`; `bitmap.h`; `image.h` (`Image`, `BitmapImage`); `canvas_ext.h` (`Canvas`, `ExtCanvas`, `Paint`, `Shadow`, `BlendMode`, `FilterOp`, `LayerOptions`); `layout_unit.h` (`LayoutUnit`).
- url: `URL` (`parse`, `origin`, `toString`), `Host`, `EncodeSet`, `DataURLResult`.
- encoding: `TextDecoder`, `EncodingId`, `ErrorMode`.
- unicode: `bidi.h` (`BidiParagraph`, `VisualRun`); `line_break.h` (`LineBreaker`, `LineBreakOptions`); `normalize.h`; `properties.h`; `segmentation.h`; `idna.h`.
- fonts: `FontDatabase` (`instance`, `addDirectory`, `matchStyle`, `fallbackFor`, `load`); `Font`/`FontCache`/`FontList`/`WebFontProvider`; `FontData`/`FontMetrics`/`VariationAxis`; `shaper.h` (`ShapeResult`, `ShapedGlyph`, `ShapeOptions`, `Run`).
- loader: `ResourceFetcher` (`fetch`, `fetchSync`, `cancelAll`, `setPolicy`), `Resource`, `ResourceRequest`/`Response`, `HttpHeaders`, `FetchPolicy`, `CookieJar`, `MemoryCache`, `BlobRegistry`, `ResourceClient`.
- dom: `Node` (`ChildrenChange`, `StyleChangeType`, `NodeType`); `ContainerNode`; `Element` (attributes, `attachShadow`, `closest`, `matches`, `PseudoId`); `Document` (`create`, `createElement*`, `createRange`, `createNodeIterator`, `createTreeWalker`, `importNode`, `adoptNode`, `Init`); `Document::Host` interfaces (`DocumentHost`, `ScriptHost`, `SelectorEngine`, `RenderingHost`); `EventTarget`, `Event`, `CustomEvent`; `ui_events.h` (`MouseEvent`, `PointerEvent`, `WheelEvent`, `KeyboardEvent`, and about 15 more); `MutationObserver`; `CustomElementRegistry`; `AbortController`/`AbortSignal`; `Attr`, `NamedNodeMap`; `Text`, `Comment`, `CDATASection`; `DOMTokenList`, `HTMLCollection`, `DOMStringMap`; `DocumentType`, `DOMImplementation`; `TreeScope`; `Range`; traversal (`NodeFilter`, `NodeIterator`, `TreeWalker`); `node_traversal.h` (flat-tree helpers).
- html: `HTMLElement` (~40 reflected properties, `click`, `focus`, popover methods); `HTMLDocumentParser`; `Tokenizer` and `TreeBuilder` (API only); `serializer.h`.
- Not yet on disk: no headers for css, style, layout, paint, js, webapi, browser, svg, canvas2d.

**Generators (`tools/gen/`, Python stdlib, all share `genlib.py`)**
- `gen_css_properties.py`: webref css JSON plus `css_property_overrides.json` → `css/property_ids.h`, `property_table.inc`, `keyword_ids.h`, `keyword_table.inc`.
- `gen_element_tables.py`: webref element JSON plus `attribute_names.txt` → `dom/element_names.{h,inc}`, `dom/attribute_names.{h,inc}`.
- `gen_entities.py`: WHATWG entities → `html/entity_table.inc`.
- `gen_encodings.py`: WHATWG encodings and indexes → `encoding/encoding_labels.inc`, `single_byte_indexes.inc`, `multi_byte_indexes.inc`.
- `gen_unicode.py`: UCD text files → `unicode/ucd_tables.h`, `ucd_tables.inc`, `idna_table.inc`.
- `gen_ua_stylesheets.py`: chromium-ua CSS → `style/ua_stylesheets.inc`.
- `gen_bindings.py`: webref IDL plus `src/*/manifests/*.json` → `bindings/registry.{h,cpp}`, `dictionaries.h`, `enums.h`. Currently emits only the registry stub. Some interfaces such as `normalize` are throwing stubs.
- A stray `tools/gen/__pycache__/` exists.

**Tests**
- `tests/framework`: `test.h` (`TEST` macro, `EXPECT_*`/`ASSERT_*`, `EXPECT_NEAR`, `ASSERT_OR_RETURN`), `test.cpp` (registry, glob filter, colored output), `test_main.cpp`.
- `tests/conformance/html5lib/html5lib_runner.cpp` (342 lines): tokenizer and tree-construction modes. Real.
- `tests/conformance/css_parsing/` and `tests/conformance/url/`: empty. Their runners are referenced in `tests/CMakeLists.txt` but missing.
- `src/*/test/*.cpp`: 10 unit-test files, about 962 lines, covering base, codec, dom, encoding, fonts, gfx, html, loader, unicode, and url.
- `tests/pages/`: only `basic/blank.html`. `css/`, `forms/`, `layout/`, `text/` are empty.

**apps and tools**
- `apps/html_render`, `apps/html_compare`, `apps/html_web`: CMakeLists only, with no `main.cpp`. `html_web` also has `shell.html` (31 lines) for the Emscripten build.
- `tools/chrome/`: empty.
- Referenced but missing: `tools/run_pages.py` (used by ctest `reference_pages`) and `tools/loc.py`.

**Config-level breakage**
- Configure will likely fail for the empty modules: CMake errors on `add_library` with no sources, which affects css, style, layout, paint, webapi, browser, svg, canvas2d, and probably js.
- Missing `main.cpp` files and conformance runners will fail the build.

## Big picture

1. Real and usable: base library (strings, JSON, bytes, event loop, files, utf), gfx geometry, color, matrix and path types, PNG and inflate/deflate codecs, WHATWG URL parser, encoding labels and indexes, Unicode property tables.
2. Real but incomplete: DOM core (node, element, document, events, attr, character data, collections, tree scope, traversal) with `dom_stubs.cpp` covering Range, mutation observers, custom elements and AbortSignal.
3. Stubbed: HTML parser (small subset, no tokenizer or tree builder files), font loading (TrueType only, no shaping), loader (http not wired), bidi, line breaking, normalization, IDNA, jpeg/gif/webp/bmp decoders.
4. Empty placeholder modules with only CMakeLists: css, style, layout, paint, js, webapi, browser, svg, canvas2d. No headers exist for any of them.
5. Generators are real for css properties, element and attribute names, entities, encodings, Unicode, and UA stylesheets. The bindings generator emits only a registry stub.
6. Test framework is real. html5lib tokenizer and tree-construction runner is real. css_parsing and url runners are missing.
7. Apps have no `main.cpp`. The `reference_pages` test needs the missing `tools/run_pages.py`.
8. `cpp_canvas` integration is wired through `gfx` (`canvas_ext.cpp`, 368 lines). It is the only path to painting, and nothing above gfx uses it yet.
9. Missing across the board: CSS parsing, selector matching and cascade (`css`, `style`), layout (`layout/*`), paint (`paint`), JavaScript bindings and manifests (`js`), web APIs (`webapi`), browser shell and input (`browser`), SVG (`svg`), canvas 2D (`canvas2d`).
10. Missing tools: `tools/loc.py` (used by the `loc` target), `tools/run_pages.py` (used by `reference_pages`), and `tools/chrome/` (empty).
11. Line counts: about 12.2k lines of non-test src `.cpp`, about 7.1k lines of non-test src `.h`, about 1k lines of test code, about 22.5k lines total across src, apps, tools, tests, and cmake. This excludes third_party.
12. Stub markers: `dom_stubs.cpp` has the only explicit "Not implemented" throw. The others use comments that name their stub status.
13. Declarations: 76 headers, about 615 top-level and class declarations. Full method signatures are in `decls2.txt`.
14. The build's first real milestone is to add `main.cpp` for at least `html_render`, add the two missing conformance runners, and give each empty module at least one `.cpp` so CMake accepts it.
15. The generated `bindings/registry.cpp` is wired in `src/js/CMakeLists.txt` via `target_sources`, so the JS module depends on the bindings generator producing output before any real JS code exists.
16. Pre-existing docs: `docs/cpp_canvas_capabilities.md` and `docs/fable_architect_notes.md` exist. The top-level CMakeLists comment mentions `ARCHITECTURE.md`, which is not present.
17. Vendored data is present under `third_party/`: quickjs, brotli, webref, unicode, whatwg, chromium-ua, cmake. Not inspected in detail.
18. Test corpora under `tests/data/` were not inspected.
19. Nothing in `src/` was compiled or run. All findings come from reading files.
20. Recommended next step: fix the missing-file references and empty-module configure failures first, then write the design docs for the nine missing modules.

# Part 2 — declaration dump (file: line: declaration)

```
== src/base/assert.h
24:    if (!(cond)) ::web::fatalError(__FILE__, __LINE__, "CHECK(" #cond ")"); \
29:    if (!(cond)) ::web::fatalError(__FILE__, __LINE__, msg); \
== src/base/atomic_string.h
19:class AtomicString 
58:struct AtomicStringHash 
69:struct hash<web::AtomicString> 
22:  AtomicString(const String& s);
23:  AtomicString(StringView s);
26:  static AtomicString fromUtf8(std::string_view utf8) { return AtomicString(String::fromUtf8(utf8)); }
32:  operator StringView() const { return string_.view(); }
33:  StringView view() const { return string_.view(); }
34:  StringImpl* impl() const { return string_.impl(); }
35:  bool isNull() const { return string_.isNull(); }
36:  bool isEmpty() const { return string_.isEmpty(); }
37:  size_t length() const { return string_.length(); }
38:  uint32_t hash() const { return string_.hash(); }
39:  std::string toUtf8() const { return string_.toUtf8(); }
42:  AtomicString toLowerASCII() const;
43:  bool equalsIgnoringASCIICase(StringView s) const { return string_.equalsIgnoringASCIICase(s); }
45:  static const AtomicString& null();
46:  static const AtomicString& empty();
59:  size_t operator()(const AtomicString& s) const { return s.hash(); }
63:size_t atomicStringTableSize();
70:  size_t operator()(const web::AtomicString& s) const { return s.hash(); }
== src/base/base.h
== src/base/base64.h
13:std::string base64Encode(ByteSpan data);
14:std::optional<Bytes> base64Decode(std::string_view text);           // strict
15:std::optional<Bytes> forgivingBase64Decode(std::string_view text);  // Infra
16:std::string base64UrlEncode(ByteSpan data, bool pad = false);
== src/base/bytes.h
26:class SharedBuffer : public ThreadSafeRefCounted<SharedBuffer> 
41:class ByteReader 
136:class ByteWriter 
21:inline ByteSpan asBytes(std::string_view s) { return ByteSpan(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
22:inline std::string_view asStringView(ByteSpan b) { return std::string_view(reinterpret_cast<const char*>(b.data()), b.size()); }
28:  static RefPtr<SharedBuffer> create(Bytes bytes) { return adoptRef(new SharedBuffer(std::move(bytes))); }
29:  static RefPtr<SharedBuffer> create(ByteSpan bytes) { return create(Bytes(bytes.begin(), bytes.end())); }
30:  static RefPtr<SharedBuffer> create(std::string_view s) { return create(asBytes(s)); }
32:  const uint8_t* data() const { return bytes_.data(); }
33:  size_t size() const { return bytes_.size(); }
53:  void skip(size_t n) { seek(pos_ + n); }
57:    if (pos_ + 1 > data_.size()) return fail();
61:    if (pos_ + 2 > data_.size()) return fail();
66:  int16_t i16be() { return static_cast<int16_t>(u16be()); }
68:    if (pos_ + 3 > data_.size()) return fail();
74:    if (pos_ + 4 > data_.size()) return fail();
80:  int32_t i32be() { return static_cast<int32_t>(u32be()); }
86:    if (pos_ + 2 > data_.size()) return fail();
92:    if (pos_ + 4 > data_.size()) return fail();
101:  uint32_t tag() { return u32be(); }
105:      fail();
112:  std::string_view ascii(size_t n) { return asStringView(bytes(n)); }
117:  int16_t i16beAt(size_t at) const { return static_cast<int16_t>(u16beAt(at)); }
139:  size_t size() const { return out_.size(); }
140:  void u8(uint8_t v) { out_.push_back(v); }
146:    u16be(static_cast<uint16_t>(v >> 16));
147:    u16be(static_cast<uint16_t>(v));
154:    u16le(static_cast<uint16_t>(v));
155:    u16le(static_cast<uint16_t>(v >> 16));
157:  void append(ByteSpan b) { out_.insert(out_.end(), b.begin(), b.end()); }
158:  void append(std::string_view s) { append(asBytes(s)); }
165:uint32_t crc32(ByteSpan data, uint32_t seed = 0);
166:uint32_t adler32(ByteSpan data, uint32_t seed = 1);
== src/base/event_loop.h
31:enum class TaskSource : uint8_t 
49:class EventLoop 
108:  struct Timer 
51:  EventLoop();
52:  ~EventLoop();
57:  void postTask(TaskSource source, Task task);
59:  TimerId postDelayedTask(TaskSource source, double delaySeconds, Task task);
61:  TimerId postRepeatingTask(TaskSource source, double intervalSeconds, Task task);
62:  void cancelTimer(TimerId id);
63:  void queueMicrotask(Task task);
65:  void postCrossThread(Task task);
70:  size_t runReadyTasks();
72:  bool runOneTask();
73:  void performMicrotaskCheckpoint();
77:  bool runUntilIdle(double maxSeconds = 1e9);
79:  void waitForWork(double maxWaitSeconds);
80:  bool hasPendingWork() const;  // tasks or timers (not idle callbacks)
81:  bool hasReadyTasks() const;
83:  std::optional<double> nextTimerDeadline() const;
84:  size_t pendingTimerCount() const { return timers_.size(); }
90:  double now() const;
91:  void setVirtualTime(bool enabled);
92:  bool virtualTimeEnabled() const { return virtualTime_.has_value(); }
93:  void advanceVirtualTime(double seconds);
97:  void setMicrotaskRunner(std::function<void()> runner) { microtaskRunner_ = std::move(runner); }
100:  void setAfterTaskHook(std::function<void()> hook) { afterTask_ = std::move(hook); }
102:  void runCppMicrotasks();
105:  void postIdleTask(Task task) { idleTasks_.push_back(std::move(task)); }
115:  void drainCrossThread();
116:  std::optional<Timer> takeDueTimer();
== src/base/exception_state.h
20:enum class DOMExceptionCode : uint8_t 
62:class ExceptionState 
58:const char* domExceptionName(DOMExceptionCode code);
59:uint16_t domExceptionLegacyCode(DOMExceptionCode code);
60:const char* domExceptionDefaultMessage(DOMExceptionCode code);
75:  void throwDOMException(DOMExceptionCode code, String message = String());
76:  void throwTypeError(String message);
77:  void throwRangeError(String message);
78:  void throwSecurityError(String message);
85:  void takeFrom(ExceptionState& other);
== src/base/file.h
14:std::optional<Bytes> readFile(const std::string& path);
15:std::optional<std::string> readTextFile(const std::string& path);
16:bool writeFile(const std::string& path, ByteSpan data);
17:bool writeTextFile(const std::string& path, std::string_view text);
18:bool fileExists(const std::string& path);
19:bool isDirectory(const std::string& path);
21:std::vector<std::string> listDirectory(const std::string& path);
22:std::string pathDirectory(std::string_view path);
23:std::string pathBasename(std::string_view path);
24:std::string pathExtension(std::string_view path);  // lowercase, without the dot
25:std::string joinPath(std::string_view a, std::string_view b);
26:std::string absolutePath(const std::string& path);
27:std::string currentDirectory();
28:std::string homeDirectory();
31:std::string pathToFileURL(const std::string& absolutePath);
32:std::optional<std::string> fileURLToPath(std::string_view url);
== src/base/hash.h
== src/base/json.h
22:class JsonValue 
40:  static JsonValue array() { return JsonValue(Array()); }
41:  static JsonValue object() { return JsonValue(Object()); }
62:  const JsonValue& get(std::string_view key) const;
63:  bool has(std::string_view key) const;
64:  JsonValue& set(std::string key, JsonValue v);  // replaces or appends
68:  void push(JsonValue v) { array_.push_back(std::move(v)); }
72:  std::string serialize(int indent = 0) const;
77:  static std::optional<JsonValue> parse(std::string_view text, std::string* error = nullptr);
91:std::string jsonQuote(std::string_view s);
== src/base/log.h
17:class LogMessage 
14:LogLevel logThreshold();
15:void setLogThreshold(LogLevel level);
19:  LogMessage(LogLevel level, const char* file, int line);
20:  ~LogMessage();
== src/base/numeric.h
15:  static_assert(std::is_arithmetic_v<To> && std::is_arithmetic_v<From>);
18:    if (v <= static_cast<From>(std::numeric_limits<To>::min())) return std::numeric_limits<To>::min();
19:    if (v >= static_cast<From>(std::numeric_limits<To>::max())) return std::numeric_limits<To>::max();
24:    if (c < static_cast<Common>(std::numeric_limits<To>::min())) return std::numeric_limits<To>::min();
25:    if (c > static_cast<Common>(std::numeric_limits<To>::max())) return std::numeric_limits<To>::max();
39:inline double roundHalfAwayFromZero(double v) { return v < 0 ? -std::floor(-v + 0.5) : std::floor(v + 0.5); }
43:inline int snapToPixel(double v) { return static_cast<int>(std::floor(v + 0.5)); }
== src/base/ref_counted.h
30:class RefCountedBase 
52:class ThreadSafeRefCountedBase 
68:class RefPtr 
179:struct WeakFlag : public RefCounted<WeakFlag> 
185:class WeakPtr 
204:class WeakPtrFactory 
231:struct hash<web::RefPtr<T>> 
39:    DCHECK(refCount_ > 0);
55:  void ref() const { refCount_.fetch_add(1, std::memory_order_relaxed); }
73:    if (ptr_) ptr_->ref();
75:  RefPtr(T& r) : ptr_(&r) { ptr_->ref(); }
77:    if (ptr_) ptr_->ref();
82:    if (ptr_) ptr_->ref();
87:    if (ptr_) ptr_->deref();
91:    RefPtr tmp(o);
92:    swap(tmp);
96:    RefPtr tmp(std::move(o));
97:    swap(tmp);
101:    RefPtr tmp(p);
102:    swap(tmp);
106:    reset();
112:    DCHECK(ptr_);
116:    DCHECK(ptr_);
134:  void swap(RefPtr& o) noexcept { std::swap(ptr_, o.ptr_); }
162:  if (p) p->ref();
207:  ~WeakPtrFactory() { invalidate(); }
212:    if (!flag_) flag_ = makeRef<internal::WeakFlag>();
232:  size_t operator()(const web::RefPtr<T>& p) const { return std::hash<T*>()(p.get()); }
== src/base/script_wrappable.h
32:class JSTracer 
42:class ScriptWrappable 
37:  virtual void trace(const void* valueHandle) = 0;
39:  virtual void traceWrapper(const class ScriptWrappable& other) = 0;
== src/base/string.h
37:class StringImpl : public RefCounted<StringImpl> 
66:class String 
169:class StringBuilder 
200:struct StringHash 
212:struct hash<web::String> 
39:  static RefPtr<StringImpl> create(StringView s);
40:  static RefPtr<StringImpl> createUninitialized(size_t length, char16_t*& data);
41:  static StringImpl& empty();
45:  StringView view() const { return StringView(data_, length_); }
47:    if (!hash_) hash_ = stringHash(view());
53:  ~StringImpl() override;
56:  static void operator delete(void* p) { ::operator delete(p); }
74:  String(StringView s);
78:  String(const char* latin1);
79:  String(std::string_view latin1, int /*latin1 tag*/);
82:  static String fromUtf8(std::string_view utf8);
83:  static String fromLatin1(std::string_view latin1);
84:  static String fromCodePoint(CodePoint c);
85:  static const String& emptyString();
88:  static String number(double v);
89:  static String number(int v);
90:  static String number(unsigned v);
91:  static String number(int64_t v);
92:  static String number(uint64_t v);
98:  StringView view() const { return impl_ ? impl_->view() : StringView(); }
99:  operator StringView() const { return view(); }
102:  StringImpl* impl() const { return impl_.get(); }
105:  std::string toUtf8() const { return impl_ ? utf16ToUtf8(view()) : std::string(); }
106:  std::u16string toU16() const { return std::u16string(view()); }
108:  String substring(size_t pos, size_t len = std::u16string_view::npos) const;
109:  String left(size_t n) const { return substring(0, n); }
110:  String right(size_t n) const { return substring(length() - std::min(n, length())); }
111:  size_t find(char16_t c, size_t from = 0) const { return view().find(c, from); }
112:  size_t find(StringView s, size_t from = 0) const { return view().find(s, from); }
113:  size_t reverseFind(char16_t c) const { return view().rfind(c); }
118:  bool startsWithIgnoringASCIICase(StringView s) const;
119:  bool equalsIgnoringASCIICase(StringView s) const;
121:  String toLowerASCII() const;  // ASCII lowercase (HTML/CSS case-insensitivity)
122:  String toUpperASCII() const;
123:  String toLowerUnicode() const;  // full Unicode simple lowercase (text-transform)
124:  String toUpperUnicode() const;
127:  String stripWhitespace() const;
130:  std::vector<String> splitOnWhitespace() const;
131:  std::vector<String> split(char16_t separator, bool keepEmpty = false) const;
132:  String replace(char16_t from, char16_t to) const;
133:  String replace(StringView from, StringView to) const;
135:  String toWellFormed() const;
136:  bool isAllASCII() const;
140:  std::optional<int> toInt() const;
141:  std::optional<double> toDouble() const;
172:  void reserve(size_t n) { buffer_.reserve(n); }
173:  void append(char16_t c) { buffer_.push_back(c); }
174:  void append(StringView s) { buffer_.append(s); }
175:  void append(const String& s) { buffer_.append(s.view()); }
176:  void append(const char* latin1);
177:  void appendLatin1(std::string_view s);
178:  void appendUtf8(std::string_view s);
179:  void appendCodePoint(CodePoint c) { appendUtf16(buffer_, c); }
180:  void appendNumber(double v) { append(String::number(v)); }
181:  void appendNumber(int v) { append(String::number(v)); }
182:  void appendNumber(unsigned v) { append(String::number(v)); }
183:  void appendNumber(int64_t v) { append(String::number(v)); }
184:  void appendNumber(uint64_t v) { append(String::number(v)); }
185:  size_t length() const { return buffer_.size(); }
186:  bool isEmpty() const { return buffer_.empty(); }
187:  void clear() { buffer_.clear(); }
188:  void resize(size_t n) { buffer_.resize(n); }
192:  String toString() const { return String(StringView(buffer_)); }
194:  String releaseString();
201:  size_t operator()(const String& s) const { return s.hash(); }
206:void setUnicodeCaseMappers(String (*lower)(const String&), String (*upper)(const String&));
213:  size_t operator()(const web::String& s) const { return s.hash(); }
== src/base/string_utils.h
51:struct HTMLDimension 
17:constexpr bool isASCIIHexDigit(uint32_t c) { return isASCIIDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
20:constexpr bool isASCIIAlpha(uint32_t c) { return isASCIIUpper(c) || isASCIILower(c); }
21:constexpr bool isASCIIAlphanumeric(uint32_t c) { return isASCIIAlpha(c) || isASCIIDigit(c); }
26:  if (isASCIIDigit(c)) return static_cast<int>(c - '0');
27:  if (c >= 'a' && c <= 'f') return static_cast<int>(c - 'a' + 10);
28:  if (c >= 'A' && c <= 'F') return static_cast<int>(c - 'A' + 10);
33:constexpr bool isControl(uint32_t c) { return isC0Control(c) || (c >= 0x7F && c <= 0x9F); }
38:bool equalIgnoringASCIICase(StringView a, StringView b);
39:bool equalIgnoringASCIICase(std::string_view a, std::string_view b);
40:std::string toASCIILowerString(std::string_view s);
41:std::string toASCIIUpperString(std::string_view s);
42:std::string stripASCIIWhitespace(std::string_view s);
46:std::optional<int> parseHTMLInteger(StringView s);
47:std::optional<unsigned> parseHTMLNonNegativeInteger(StringView s);
48:std::optional<double> parseHTMLFloatingPointNumber(StringView s);
55:std::optional<HTMLDimension> parseHTMLDimension(StringView s);
57:std::optional<int64_t> parseInteger(std::string_view s);
61:std::string ecmaScriptNumberToString(double v);
64:std::optional<double> parseDouble(std::string_view s, size_t* consumed = nullptr);
67:std::string toHex(uint64_t v, int minDigits = 1, bool upper = true);
== src/base/time.h
13:double monotonicNow();
15:double wallClockNow();
== src/base/utf.h
23:constexpr bool isScalarValue(uint32_t c) { return c <= kMaxCodePoint && !isSurrogate(c); }
27:constexpr char16_t leadSurrogate(CodePoint c) { return static_cast<char16_t>(0xD800 + ((c - 0x10000) >> 10)); }
28:constexpr char16_t trailSurrogate(CodePoint c) { return static_cast<char16_t>(0xDC00 + ((c - 0x10000) & 0x3FF)); }
34:  if (isLeadSurrogate(c) && i < s.size() && isTrailSurrogate(s[i])) return combineSurrogates(c, s[i++]);
41:  if (isTrailSurrogate(c) && i > 0 && isLeadSurrogate(s[i - 1])) return combineSurrogates(s[--i], c);
56:CodePoint decodeUtf8(std::string_view s, size_t& i);
58:void appendUtf8(std::string& out, CodePoint c);
61:std::string utf16ToUtf8(std::u16string_view s);
62:std::u16string utf8ToUtf16(std::string_view s);
65:std::u16string latin1ToUtf16(std::string_view s);
68:size_t utf16CodePointCount(std::u16string_view s);
== src/codec/bmp.h
13:std::optional<ImageHeader> readBmpHeader(ByteSpan data);
14:RefPtr<gfx::BitmapImage> decodeBmp(ByteSpan data);
== src/codec/brotli.h
13:std::optional<Bytes> brotliDecode(ByteSpan data, size_t expectedSize = 0);
== src/codec/gif.h
15:std::optional<ImageHeader> readGifHeader(ByteSpan data);
16:RefPtr<gfx::BitmapImage> decodeGif(ByteSpan data);
== src/codec/image_decoder.h
26:struct ImageHeader 
23:ImageFormat sniffImageFormat(ByteSpan data);
24:const char* mimeTypeFor(ImageFormat format);
34:std::optional<ImageHeader> readImageHeader(ByteSpan data);
37:RefPtr<gfx::BitmapImage> decodeImage(ByteSpan data, float densityHint = 1);
== src/codec/inflate.h
29:class Inflater 
16:std::optional<Bytes> inflateRaw(ByteSpan deflateData);
17:std::optional<Bytes> inflateZlib(ByteSpan zlibData);
18:std::optional<Bytes> inflateGzip(ByteSpan gzipData);
20:std::optional<Bytes> inflateAuto(ByteSpan data);
24:Bytes deflateRaw(ByteSpan data, int level = 6);
25:Bytes deflateZlib(ByteSpan data, int level = 6);
26:Bytes deflateGzip(ByteSpan data, int level = 6);
32:  explicit Inflater(Format format = Format::Auto);
33:  ~Inflater();
35:  bool feed(ByteSpan input, Bytes& out);
36:  bool finished() const;
37:  bool failed() const;
== src/codec/jpeg.h
15:std::optional<ImageHeader> readJpegHeader(ByteSpan data);
16:RefPtr<gfx::BitmapImage> decodeJpeg(ByteSpan data);
18:Bytes encodeJpeg(const gfx::Bitmap& bitmap, float quality = 0.92f);
== src/codec/png.h
17:struct PngInfo 
25:bool isPng(ByteSpan data);
26:std::optional<PngInfo> readPngInfo(ByteSpan data);
27:RefPtr<gfx::Bitmap> decodePng(ByteSpan data);
29:RefPtr<gfx::BitmapImage> decodePngImage(ByteSpan data);
30:Bytes encodePng(const gfx::Bitmap& bitmap, int compressionLevel = 6);
== src/codec/webp.h
14:std::optional<ImageHeader> readWebPHeader(ByteSpan data);
15:RefPtr<gfx::BitmapImage> decodeWebP(ByteSpan data);
== src/dom/abort_controller.h
13:class AbortSignal final : public EventTarget 
46:class AbortController final : public RefCounted<AbortController>, public ScriptWrappable 
15:  static RefPtr<AbortSignal> create(Document& document);
16:  static RefPtr<AbortSignal> abort(Document& document, void* reasonHandle);
17:  static RefPtr<AbortSignal> timeout(Document& document, double milliseconds);
18:  static RefPtr<AbortSignal> any(Document& document, const std::vector<RefPtr<AbortSignal>>& signals);
22:  void throwIfAborted(ExceptionState& es) const;
25:  void signalAbort(void* reasonHandle);
28:  size_t addAlgorithm(Algorithm algorithm);
29:  void removeAlgorithm(size_t handle);
31:  bool hasPendingActivity() const override { return !aborted_ && (hasEventListeners(AtomicString("abort")) || !algorithms_.empty()); }
32:  void traceJS(JSTracer& tracer) const override;
48:  static RefPtr<AbortController> create(Document& document);
50:  void abort(void* reasonHandle) { signal_->signalAbort(reasonHandle); }
51:  void traceJS(JSTracer& tracer) const override;
== src/dom/attr.h
13:class Attr final : public Node 
42:class NamedNodeMap final : public RefCounted<NamedNodeMap>, public ScriptWrappable 
15:  static RefPtr<Attr> create(Document& document, const QualifiedName& name, const AtomicString& value);
16:  static RefPtr<Attr> createForElement(Element& element, const QualifiedName& name);
18:  const AtomicString& localName() const { return name_.localName(); }
19:  const AtomicString& namespaceURI() const { return name_.namespaceURI(); }
20:  const AtomicString& prefix() const { return name_.prefix(); }
21:  String name() const { return name_.toString(); }
22:  String nodeName() const override { return name(); }
23:  const AtomicString& value() const;
24:  void setValue(const AtomicString& value);
25:  String nodeValue() const override { return value().string(); }
26:  void setNodeValue(const String& v, ExceptionState&) override { setValue(AtomicString(v)); }
27:  String textContent() const override { return value().string(); }
28:  void setTextContent(const String& v, ExceptionState&) override { setValue(AtomicString(v)); }
30:  void setOwnerElement(Element* e, const AtomicString& detachedValue);
32:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
33:  const ScriptWrappable* wrapperOwner() const override;
36:  Attr(Document& document, const QualifiedName& name, const AtomicString& value, Element* element);
46:  unsigned length() const { return static_cast<unsigned>(element_->attributeCount()); }
47:  Attr* item(unsigned index);
48:  Attr* getNamedItem(const AtomicString& qualifiedName);
49:  Attr* getNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName);
50:  RefPtr<Attr> setNamedItem(Attr& attr, ExceptionState& es);
51:  RefPtr<Attr> setNamedItemNS(Attr& attr, ExceptionState& es) { return setNamedItem(attr, es); }
52:  RefPtr<Attr> removeNamedItem(const AtomicString& qualifiedName, ExceptionState& es);
53:  RefPtr<Attr> removeNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName, ExceptionState& es);
54:  std::vector<String> supportedPropertyNames() const;
55:  const ScriptWrappable* wrapperOwner() const override;
== src/dom/character_data.h
8:class CharacterData : public Node 
33:class Text : public CharacterData 
47:class CDATASection final : public Text 
57:class Comment final : public CharacterData 
67:class ProcessingInstruction final : public CharacterData 
11:  void setData(const String& data);  // DOM "replace data" with offset 0, count length
12:  unsigned length() const { return static_cast<unsigned>(data_.length()); }
13:  String substringData(unsigned offset, unsigned count, ExceptionState& es) const;
14:  void appendData(const String& data);
15:  void insertData(unsigned offset, const String& data, ExceptionState& es);
16:  void deleteData(unsigned offset, unsigned count, ExceptionState& es);
17:  void replaceData(unsigned offset, unsigned count, const String& data, ExceptionState& es);
19:  void parserAppendData(StringView data);
21:  void setNodeValue(const String& v, ExceptionState&) override { setData(v); }
23:  void setTextContent(const String& v, ExceptionState&) override { setData(v); }
29:  void replaceDataInternal(unsigned offset, unsigned count, const String& data);
35:  static RefPtr<Text> create(Document& document, const String& data);
37:  RefPtr<Text> splitText(unsigned offset, ExceptionState& es);
38:  String wholeText() const;
39:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
41:  bool containsOnlyWhitespace() const;
49:  static RefPtr<CDATASection> create(Document& document, const String& data);
51:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
59:  static RefPtr<Comment> create(Document& document, const String& data);
61:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
69:  static RefPtr<ProcessingInstruction> create(Document& document, const String& target, const String& data);
72:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
== src/dom/collections.h
18:class NodeList : public RefCounted<NodeList>, public ScriptWrappable 
28:class StaticNodeList final : public NodeList 
41:class ChildNodeList final : public NodeList 
56:enum class CollectionType : uint8_t 
62:class HTMLCollection : public RefCounted<HTMLCollection>, public ScriptWrappable 
88:class DOMTokenList final : public RefCounted<DOMTokenList>, public ScriptWrappable 
113:class DOMStringMap final : public RefCounted<DOMStringMap>, public ScriptWrappable 
21:  virtual unsigned length() const = 0;
22:  virtual Node* item(unsigned index) const = 0;
30:  static RefPtr<StaticNodeList> create(std::vector<RefPtr<Node>> nodes) { return adoptRef(new StaticNodeList(std::move(nodes))); }
31:  unsigned length() const override { return static_cast<unsigned>(nodes_.size()); }
44:  unsigned length() const override;
45:  Node* item(unsigned index) const override;
48:  const ScriptWrappable* wrapperOwner() const override;
65:  HTMLCollection(ContainerNode& root, CollectionType type, Filter filter, bool subtree = true);
67:  unsigned length() const;
68:  Element* item(unsigned index) const;
70:  Element* namedItem(const AtomicString& name) const;
71:  std::vector<String> supportedPropertyNames() const;
74:  const std::vector<Element*>& elements() const;  // cached vector
75:  const ScriptWrappable* wrapperOwner() const override;
78:  void invalidateCacheIfNeeded() const;
90:  DOMTokenList(Element& element, const QualifiedName& attribute, std::function<bool(const String&)> supportedTokens = nullptr);
91:  unsigned length() const;
92:  String item(unsigned index) const;
93:  bool contains(const String& token) const;
94:  void add(const std::vector<String>& tokens, ExceptionState& es);
95:  void remove(const std::vector<String>& tokens, ExceptionState& es);
96:  bool toggle(const String& token, std::optional<bool> force, ExceptionState& es);
97:  bool replace(const String& token, const String& newToken, ExceptionState& es);
98:  bool supports(const String& token, ExceptionState& es) const;
99:  String value() const;
100:  void setValue(const String& v);
101:  std::vector<String> tokens() const;  // ordered set
102:  const ScriptWrappable* wrapperOwner() const override;
105:  bool validateToken(const String& token, ExceptionState& es) const;
106:  void updateAttribute(const std::vector<String>& tokens);
116:  std::vector<String> names() const;  // camelCased property names
117:  String get(const String& name, bool& found) const;
118:  void set(const String& name, const String& value, ExceptionState& es);
119:  bool remove(const String& name);
120:  static String toAttributeName(const String& property, ExceptionState& es);  // "fooBar" -> "data-foo-bar"
121:  static String toPropertyName(const String& attribute);                      // "data-foo-bar" -> "fooBar"
122:  const ScriptWrappable* wrapperOwner() const override;
== src/dom/custom_elements.h
20:class CustomElementConstructor : public RefCounted<CustomElementConstructor> 
35:class CustomElementDefinition : public RefCounted<CustomElementDefinition> 
52:class CustomElementRegistry final : public RefCounted<CustomElementRegistry>, public ScriptWrappable 
54:  struct DefineOptions 
81:class CustomElementReactionQueue 
95:class CEReactionsScope 
26:  virtual bool construct(Element& element, ExceptionState& es) = 0;
28:  virtual RefPtr<Element> createElement(Document& document, ExceptionState& es) = 0;
29:  virtual void invokeCallback(const char* name, Element& element, const std::vector<String>& args) = 0;
30:  virtual bool hasCallback(const char* name) const = 0;
31:  virtual bool isSameConstructor(const CustomElementConstructor& other) const = 0;
49:  bool observesAttribute(const AtomicString& attr) const;
57:  CustomElementRegistry();
60:  CustomElementDefinition* get(const AtomicString& name) const;
61:  CustomElementDefinition* lookup(const AtomicString& namespaceURI, const AtomicString& localName, const AtomicString& isValue) const;
62:  CustomElementDefinition* definitionForConstructor(const CustomElementConstructor& ctor) const;
63:  AtomicString getName(const CustomElementConstructor& ctor) const;
65:  void addWhenDefinedCallback(const AtomicString& name, std::function<void()> callback);
66:  void upgrade(Node& root);
70:  void tryToUpgrade(Element& element);
71:  static bool isValidCustomElementName(const AtomicString& name);
72:  void traceJS(JSTracer& tracer) const override;
84:  static void enqueueCallbackReaction(Element& element, const char* callback, std::vector<String> args);
85:  static void enqueueUpgradeReaction(Element& element, CustomElementDefinition& definition);
87:  static void invokeReactions(Element& element);
89:  static void processBackupQueue();
90:  static void elementWillBeDestroyed(Element& element);
97:  CEReactionsScope();
98:  ~CEReactionsScope();
99:  static CEReactionsScope* current();
100:  void enqueue(Element& element);
108:void upgradeElement(Element& element, CustomElementDefinition& definition);
== src/dom/document.h
68:class DocumentHost 
95:class ScriptHost 
121:class SelectorEngine 
124:  class Compiled : public RefCounted<Compiled> 
137:class RenderingHost 
163:class Document : public ContainerNode, public TreeScope 
165:  struct Init 
71:  virtual EventLoop& eventLoop() = 0;
72:  virtual loader::ResourceFetcher& fetcher() = 0;
74:  virtual EventTarget* windowEventTarget() = 0;
75:  virtual gfx::IntSize viewportSize() const = 0;
76:  virtual float deviceScaleFactor() const = 0;
77:  virtual bool isTopLevel() const = 0;
78:  virtual bool hasFocus() const = 0;
80:  virtual void scheduleRenderingUpdate() = 0;
82:  virtual void updateStyleAndLayout() = 0;
83:  virtual void navigate(const url::URL& url, const String& target, bool replace) = 0;
84:  virtual String userAgent() const = 0;
98:  virtual bool scriptingEnabled() const = 0;
101:  virtual bool runClassicScript(Document& doc, const String& source, const url::URL& sourceUrl, bool mutedErrors) = 0;
105:  virtual void runInlineModuleScript(Document& doc, const String& source, const url::URL& baseUrl, std::function<void(bool ok)> done) = 0;
110:  virtual std::optional<String> runJavascriptUrl(Document& doc, const String& source) = 0;
112:  virtual void documentDetached(Document& doc) = 0;
114:  virtual void performMicrotaskCheckpoint() = 0;
117:  virtual void reportException(Document& doc, const String& message, const url::URL& url, int line, int column) = 0;
129:  virtual RefPtr<Compiled> compile(const String& selectors, Document& document, ExceptionState& es) = 0;
131:  virtual bool matches(const Compiled& selectors, Element& element, const Node* scope) = 0;
133:  virtual void queryAll(const Compiled& selectors, ContainerNode& root, std::vector<Element*>& out, bool firstOnly) = 0;
141:  virtual void nodeWillBeDestroyed(Node& node) = 0;
142:  virtual void subtreeRemoved(Node& root) = 0;
144:  virtual void styleInvalidated(Node& node, StyleChangeType type) = 0;
146:  virtual void attributeChanged(Element& element, const QualifiedName& name) = 0;
149:  virtual void pseudoStateChanged(Element& element, const char* pseudoClass) = 0;
151:  virtual void textChanged(CharacterData& node) = 0;
153:  virtual void styleSheetsChanged(Document& document) = 0;
159:void registerElementFactory(const AtomicString& namespaceURI, ElementFactoryFn factory);
172:  static RefPtr<Document> create(const Init& init);
174:  static RefPtr<Document> createHTML(const url::URL& url = url::URL::parse(std::string_view("about:blank")));
175:  ~Document() override;
179:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
184:  void setURL(const url::URL& url);
185:  const url::URL& baseURL() const;  // document base URL (fallback base + <base>)
186:  void setBaseElementURL(const url::URL& url);  // from <base href>
187:  String documentURI() const { return url_.toString(); }
188:  String URL() const { return url_.toString(); }
189:  String origin() const { return String::fromLatin1(url_.origin()); }
193:  bool isSVGDocument() const;
202:  void setReadyState(DocumentReadyState s);
205:  String cookie(ExceptionState& es) const;
206:  void setCookie(const String& value, ExceptionState& es);
207:  String lastModified() const;
208:  String title() const;
209:  void setTitle(const String& title);
210:  String dir() const;
211:  void setDir(const String& dir);
213:  void setDesignMode(const String& v);
216:  void setVisible(bool v);
217:  bool hasFocus() const;
220:  DocumentType* doctype() const;
221:  Element* documentElement() const;
222:  Element* body() const;          // first <body> or <frameset> child of html
223:  void setBody(RefPtr<Element> body, ExceptionState& es);
224:  Element* head() const;
225:  Element* titleElement() const;
226:  DOMImplementation& implementation();
227:  Element* scrollingElement();     // CSSOM View: body in quirks mode, html otherwise
228:  Element* activeElement() const;  // focused element retargeted, body fallback
229:  Element* focusedElement() const { return focusedElement_.get(); }
230:  void setFocusedElement(RefPtr<Element> element);  // browser focus controller
231:  Element* hoverElement() const { return hoverElement_.get(); }
232:  void setHoverElement(RefPtr<Element> element);
233:  Element* activeHoverElement() const { return activeElement_.get(); }
234:  void setActiveHoverElement(RefPtr<Element> element);
236:  Element* fullscreenElement() const { return fullscreenElement_.get(); }
237:  void setFullscreenElement(RefPtr<Element> element) { fullscreenElement_ = std::move(element); }
238:  Element* cssTarget() const { return cssTarget_.get(); }  // :target
239:  void setCSSTarget(RefPtr<Element> element);
242:  void addToTopLayer(Element& element);
243:  void removeFromTopLayer(Element& element);
246:  RefPtr<Element> createElement(const AtomicString& localName, ExceptionState& es);
247:  RefPtr<Element> createElement(const AtomicString& localName, const AtomicString& isValue, ExceptionState& es);
248:  RefPtr<Element> createElementNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, ExceptionState& es);
254:  RefPtr<DocumentFragment> createDocumentFragment();
255:  RefPtr<Text> createTextNode(const String& data);
256:  RefPtr<CDATASection> createCDATASection(const String& data, ExceptionState& es);
257:  RefPtr<Comment> createComment(const String& data);
258:  RefPtr<ProcessingInstruction> createProcessingInstruction(const String& target, const String& data, ExceptionState& es);
259:  RefPtr<Attr> createAttribute(const AtomicString& localName, ExceptionState& es);
260:  RefPtr<Attr> createAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, ExceptionState& es);
261:  RefPtr<Node> importNode(Node& node, bool deep, ExceptionState& es);
262:  RefPtr<Node> adoptNode(Node& node, ExceptionState& es);
263:  RefPtr<Event> createEvent(const String& interfaceName, ExceptionState& es);
264:  RefPtr<Range> createRange();
265:  RefPtr<NodeIterator> createNodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
266:  RefPtr<TreeWalker> createTreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
268:  void adoptNodeInternal(Node& node);
271:  RefPtr<HTMLCollection> getElementsByName(const AtomicString& name);
272:  RefPtr<HTMLCollection> images();
273:  RefPtr<HTMLCollection> embeds();
274:  RefPtr<HTMLCollection> plugins();
275:  RefPtr<HTMLCollection> links();
276:  RefPtr<HTMLCollection> forms();
277:  RefPtr<HTMLCollection> scripts();
278:  RefPtr<HTMLCollection> anchors();
279:  RefPtr<HTMLCollection> applets();
280:  RefPtr<HTMLCollection> all();  // HTMLAllCollection semantics via bindings
292:  EventLoop* eventLoop() const;  // host's loop, or a document-owned fallback loop for inert docs
293:  loader::ResourceFetcher* fetcher() const;
295:  CustomElementRegistry* customElementRegistry() const { return customElements_.get(); }
296:  void setCustomElementRegistry(RefPtr<CustomElementRegistry> r);
304:  void attachRange(Range& range);
305:  void detachRange(Range& range);
312:  Document& ensureTemplateDocument();
321:  void setStyleSheetsDirty(bool v);
324:  void updateStyleAndLayoutIfNeeded();
328:  void removePendingStylesheet();
331:  RefCountedBase* styleSheetListData() const { return styleSheetList_.get(); }
332:  void setStyleSheetListData(RefPtr<RefCountedBase> d) { styleSheetList_ = std::move(d); }
343:  void decrementLoadEventDelayCount();
345:  void setDocumentHasLoadEventPending(std::function<void()> fire) { fireLoad_ = std::move(fire); }
352:  EventTarget* eventParent(Event& event) override;
353:  void dispatchWindowEvent(const AtomicString& type);
355:  void finishedParsing();
357:  void traceJS(JSTracer& tracer) const override;
360:  explicit Document(const Init& init);
== src/dom/document_type.h
10:class DocumentType final : public Node 
25:class DOMImplementation : public ScriptWrappable 
12:  static RefPtr<DocumentType> create(Document& document, const String& name, const String& publicId, const String& systemId);
17:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
28:  RefPtr<DocumentType> createDocumentType(const String& qualifiedName, const String& publicId, const String& systemId, ExceptionState& es);
29:  RefPtr<Document> createDocument(const AtomicString& namespaceURI, const String& qualifiedName, DocumentType* doctype, ExceptionState& es);
30:  RefPtr<Document> createHTMLDocument(const String& title);
32:  const ScriptWrappable* wrapperOwner() const override;
== src/dom/element.h
32:struct Attribute 
41:struct ShadowRootInit 
50:struct AttributeModification 
57:class Element : public ContainerNode 
162:  enum class PseudoId : uint8_t 
231:class PresentationalHintCollector 
59:  ~Element() override;
63:  const AtomicString& localName() const { return tagName_.localName(); }
64:  const AtomicString& namespaceURI() const { return tagName_.namespaceURI(); }
65:  const AtomicString& prefix() const { return tagName_.prefix(); }
67:  String tagName() const;
68:  String nodeName() const override { return tagName(); }
72:  bool isHTMLElement() const override { return tagName_.isHTML(); }
75:  bool hasAttributes() const { return !attributes_.empty(); }
77:  size_t attributeCount() const { return attributes_.size(); }
80:  bool hasAttribute(const AtomicString& qualifiedName) const;  // DOM semantics (lowercases for HTML)
81:  const AtomicString& getAttribute(const QualifiedName& name) const;  // null AtomicString if absent
82:  const AtomicString& getAttribute(const AtomicString& qualifiedName) const;
83:  const AtomicString& getAttributeNS(const AtomicString& namespaceURI, const AtomicString& localName) const;
86:  const AtomicString& classAttribute() const;
87:  const AtomicString& slotAttribute() const;
88:  bool hasID() const { return !id_.isEmpty(); }
89:  bool hasClass() const;
90:  const std::vector<AtomicString>& classNames() const;  // split, cached
91:  void setAttribute(const QualifiedName& name, const AtomicString& value);
92:  void setAttribute(const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es);
93:  void setAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es);
94:  void removeAttribute(const QualifiedName& name);
95:  void removeAttribute(const AtomicString& qualifiedName);
96:  void removeAttributeNS(const AtomicString& namespaceURI, const AtomicString& localName);
97:  bool toggleAttribute(const AtomicString& qualifiedName, std::optional<bool> force, ExceptionState& es);
98:  std::vector<String> getAttributeNames() const;
100:  Attr* getAttributeNode(const AtomicString& qualifiedName);
101:  Attr* getAttributeNodeNS(const AtomicString& namespaceURI, const AtomicString& localName);
102:  RefPtr<Attr> setAttributeNode(Attr& attr, ExceptionState& es);
103:  RefPtr<Attr> removeAttributeNode(Attr& attr, ExceptionState& es);
104:  NamedNodeMap* attributesMap();  // live NamedNodeMap wrapper (lazy)
107:  bool booleanAttribute(const QualifiedName& name) const { return hasAttribute(name); }
108:  void setBooleanAttribute(const QualifiedName& name, bool value);
109:  int integerAttribute(const QualifiedName& name, int defaultValue) const;
110:  unsigned unsignedIntegerAttribute(const QualifiedName& name, unsigned defaultValue) const;
111:  void setIntegerAttribute(const QualifiedName& name, int value);
112:  String urlAttribute(const QualifiedName& name) const;  // resolved against base URL
114:  void parserSetAttributes(std::vector<Attribute> attributes);
116:  virtual void attributeChanged(const AttributeModification& mod);
125:  void setId(const AtomicString& id);
126:  String className() const;
127:  void setClassName(const String& v);
128:  DOMTokenList* classList();
129:  DOMTokenList* part();
130:  String slot() const;
131:  void setSlot(const String& v);
132:  bool matches(const String& selectors, ExceptionState& es);
133:  Element* closest(const String& selectors, ExceptionState& es);
134:  bool webkitMatchesSelector(const String& selectors, ExceptionState& es) { return matches(selectors, es); }
135:  Element* previousElementSibling() const;
136:  Element* nextElementSibling() const;
138:  Element* insertAdjacentElement(const String& where, Element& element, ExceptionState& es);
139:  void insertAdjacentText(const String& where, const String& data, ExceptionState& es);
142:  RefPtr<ShadowRoot> attachShadow(const ShadowRootInit& init, ExceptionState& es);
143:  ShadowRoot* shadowRoot() const;          // open roots only (IDL); null for closed
144:  ShadowRoot* authorShadowRoot() const;    // any author root
145:  ShadowRoot* userAgentShadowRoot() const; // UA root for form controls etc.
146:  ShadowRoot& ensureUserAgentShadowRoot();
147:  bool isShadowHost() const { return authorShadowRoot() || userAgentShadowRoot(); }
150:  virtual bool isValidShadowHost() const;  // DOM §4.9 attachShadow element list
153:  CustomElementDefinition* customElementDefinition() const;
154:  void setCustomElementDefinition(CustomElementDefinition* def);
155:  const AtomicString& isValue() const;  // the `is` attribute value captured at creation
156:  void setIsValue(const AtomicString& v);
157:  bool isDefined() const;  // :defined
166:  const std::shared_ptr<const style::ComputedStyle>& pseudoElementStyle(PseudoId id) const;
167:  void setPseudoElementStyle(PseudoId id, std::shared_ptr<const style::ComputedStyle> style);
168:  layout::LayoutObject* pseudoElementLayoutObject(PseudoId id) const;
169:  void setPseudoElementLayoutObject(PseudoId id, layout::LayoutObject* o);
171:  RefCountedBase* animationData() const;
172:  void setAnimationData(RefPtr<RefCountedBase> data);
174:  RefCountedBase* inlineStyleData() const;
175:  void setInlineStyleData(RefPtr<RefCountedBase> data);
177:  AtomicString computeInheritedLanguage() const;
180:  virtual TextDirection directionality() const;
183:  virtual bool supportsFocus() const { return hasAttribute(QualifiedName::attribute(AtomicString("tabindex"))); }
184:  virtual bool isFocusable() const;  // supportsFocus && rendered && not inert/disabled
186:  virtual int tabIndex() const;
194:  virtual bool isInert() const;
200:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
206:  void traceJS(JSTracer& tracer) const override;
207:  TextDirection directionalityForContent() const;
210:  Element(Document& document, const QualifiedName& tagName);
211:  const Attribute* findAttribute(const QualifiedName& name) const;
212:  Attribute* findAttribute(const QualifiedName& name);
213:  const Attribute* findAttributeByQualifiedName(const AtomicString& qualifiedName) const;
214:  ElementRareData& ensureRareData();
215:  ElementRareData* rareData() const { return rareData_.get(); }
216:  void setAttributeInternal(size_t index, const AtomicString& value, AttributeModification::Reason reason);
217:  void appendAttributeInternal(const QualifiedName& name, const AtomicString& value, AttributeModification::Reason reason);
218:  void removeAttributeInternal(size_t index, AttributeModification::Reason reason);
235:  virtual void add(const char* property, const String& value) = 0;
237:  void addDimension(const char* property, const AtomicString& attrValue);
238:  void addColor(const char* property, const AtomicString& attrValue);
== src/dom/event.h
18:struct EventInit 
24:class Event : public RefCounted<Event>, public ScriptWrappable 
75:  struct PathItem 
116:class CustomEvent : public Event 
28:  Event(const AtomicString& type, const EventInit& init = {});
32:  ~Event() override;
35:  EventTarget* target() const { return target_.get(); }
37:  EventTarget* srcElement() const { return target(); }
47:    if (!v) preventDefault();
59:  void initEvent(const AtomicString& type, bool bubbles, bool cancelable);
61:  std::vector<EventTarget*> composedPath() const;
95:  void clearPath() { path_.clear(); }
96:  void resetAfterDispatch();
100:  void traceJS(JSTracer& tracer) const override;
124:  void traceJS(JSTracer& tracer) const override;
== src/dom/event_target.h
33:class EventListener : public RefCounted<EventListener> 
45:class NativeEventListener : public EventListener 
56:struct AddEventListenerOptions 
68:struct RegisteredListener 
82:class EventTarget : public RefCounted<EventTarget>, public ScriptWrappable 
36:  virtual void handleEvent(EventTarget& currentTarget, Event& event) = 0;
48:  void handleEvent(EventTarget&, Event& event) override { fn_(event); }
57:  AddEventListenerOptions();
58:  AddEventListenerOptions(const AddEventListenerOptions&);
60:  ~AddEventListenerOptions();
69:  RegisteredListener();
70:  RegisteredListener(const RegisteredListener&);
71:  RegisteredListener(RegisteredListener&&) noexcept;
74:  ~RegisteredListener();
84:  ~EventTarget() override;
86:  void addEventListener(const AtomicString& type, RefPtr<EventListener> listener, const AddEventListenerOptions& options = {});
87:  void addEventListener(const AtomicString& type, RefPtr<EventListener> listener, bool capture);
88:  void removeEventListener(const AtomicString& type, const EventListener& listener, bool capture);
90:  bool dispatchEvent(Event& event);
91:  bool dispatchEvent(Event& event, ExceptionState& es);  // throws InvalidStateError when already dispatching
93:  bool dispatchSimpleEvent(const AtomicString& type, bool bubbles = false, bool cancelable = false);
95:  bool hasEventListeners(const AtomicString& type) const;
96:  bool hasAnyEventListeners() const { return !listeners_.empty(); }
99:  void removeAllEventListeners();
115:  void traceJS(JSTracer& tracer) const override;
== src/dom/events/ui_events.h
21:class UIEvent : public Event 
23:  struct Init : EventInit 
40:struct EventModifierInit : UIEvent::Init 
45:class MouseEvent : public UIEvent 
47:  struct Init : EventModifierInit 
99:class PointerEvent final : public MouseEvent 
101:  struct Init : MouseEvent::Init 
132:class WheelEvent final : public MouseEvent 
134:  struct Init : MouseEvent::Init 
150:class KeyboardEvent final : public UIEvent 
152:  struct Init : EventModifierInit 
181:class FocusEvent final : public UIEvent 
183:  struct Init : UIEvent::Init 
196:class InputEvent final : public UIEvent 
198:  struct Init : UIEvent::Init 
217:class CompositionEvent final : public UIEvent 
219:  struct Init : UIEvent::Init 
232:class ProgressEvent final : public Event 
246:class ErrorEvent final : public Event 
248:  struct Init : EventInit 
266:class HashChangeEvent final : public Event 
278:class PageTransitionEvent final : public Event 
288:class BeforeUnloadEvent final : public Event 
299:class AnimationEvent final : public Event 
315:class TransitionEvent final : public Event 
331:class ToggleEvent final : public Event 
343:class SubmitEvent final : public Event 
353:class PopStateEvent final : public Event 
30:  EventTarget* view() const { return view_.get(); }
32:  void initUIEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail);
54:  MouseEvent(const AtomicString& type, const Init& init);
63:  double pageX() const;  // client + scroll offset of the document (set by dispatcher)
64:  double pageY() const;
69:  double offsetX() const;  // relative to target's padding edge; computed via hook
70:  double offsetY() const;
77:  bool getModifierState(const String& key) const;
80:  EventTarget* relatedTarget() const override { return relatedTarget_.get(); }
87:  static void setOffsetResolver(OffsetResolver r);
88:  void traceJS(JSTracer& tracer) const override;
110:  PointerEvent(const AtomicString& type, const Init& init);
170:  bool getModifierState(const String& key) const;
189:  EventTarget* relatedTarget() const override { return relatedTarget_.get(); }
260:  void traceJS(JSTracer& tracer) const override;
347:  Element* submitter() const { return submitter_.get(); }
360:  void traceJS(JSTracer& tracer) const override;
== src/dom/mutation_observer.h
15:struct MutationObserverInit 
26:class MutationRecord final : public RefCounted<MutationRecord>, public ScriptWrappable 
38:class MutationCallback : public RefCounted<MutationCallback> 
45:class MutationObserver final : public RefCounted<MutationObserver>, public ScriptWrappable 
57:  struct Registration 
35:  String typeName() const;
41:  virtual void call(const std::vector<RefPtr<MutationRecord>>& records, MutationObserver& observer) = 0;
47:  explicit MutationObserver(RefPtr<MutationCallback> callback);
48:  ~MutationObserver() override;
49:  void observe(Node& target, const MutationObserverInit& options, ExceptionState& es);
50:  void disconnect();
51:  std::vector<RefPtr<MutationRecord>> takeRecords();
53:  void enqueueRecord(RefPtr<MutationRecord> record);
54:  bool hasPendingActivity() const override { return !records_.empty() || !nodes_.empty(); }
55:  void traceJS(JSTracer& tracer) const override;
64:  static const std::vector<Registration*>* registrationsFor(const Node& node);
66:  static void queueAttributeRecord(Element& target, const QualifiedName& name, const AtomicString& oldValue);
67:  static void queueCharacterDataRecord(CharacterData& target, const String& oldValue);
71:  static void deliverAll();
72:  static void nodeWillBeDestroyed(Node& node);
== src/dom/node.h
61:enum class NodeType : uint16_t 
74:enum class StyleChangeType : uint8_t 
81:struct GetRootNodeOptions 
85:class Node : public EventTarget 
168:  struct ChildrenChange 
262:class ContainerNode : public Node 
87:  ~Node() override;
91:  virtual String nodeName() const = 0;
92:  virtual String nodeValue() const { return String(); }
94:  virtual String textContent() const;
95:  virtual void setTextContent(const String& value, ExceptionState& es);
112:  Element* parentElement() const;
113:  Node* firstChild() const { return firstChild_.get(); }
116:  Node* nextSibling() const { return next_.get(); }
118:  size_t childCount() const;
119:  NodeList* childNodes();  // live
120:  bool contains(const Node* other) const;  // inclusive descendant
121:  bool isDescendantOf(const Node* ancestor) const;
123:  Node* getRootNode(const GetRootNodeOptions& options = {}) const;
126:  Document* ownerDocument() const;                   // null for a Document itself
128:  ShadowRoot* containingShadowRoot() const;
130:  Node* shadowIncludingRoot() const;
132:  Element* shadowHost() const;  // for ShadowRoot nodes; else null
133:  uint16_t compareDocumentPosition(const Node& other) const;
134:  bool isEqualNode(const Node* other) const;
138:  RefPtr<Node> insertBefore(RefPtr<Node> node, Node* child, ExceptionState& es);
139:  RefPtr<Node> appendChild(RefPtr<Node> node, ExceptionState& es);
140:  RefPtr<Node> replaceChild(RefPtr<Node> node, Node& child, ExceptionState& es);
141:  RefPtr<Node> removeChild(Node& child, ExceptionState& es);
145:  void appendChildInternal(RefPtr<Node> node, bool suppressObservers = false);
146:  void insertBeforeInternal(RefPtr<Node> node, Node* child, bool suppressObservers = false);
147:  void removeChildInternal(Node& child, bool suppressObservers = false);
148:  void removeAllChildren();
149:  void remove();  // ChildNode.remove()
150:  void normalize();
151:  RefPtr<Node> cloneNode(bool deep, ExceptionState& es);
157:  virtual RefPtr<Node> cloneNodeSelf(Document& document) const = 0;
159:  void replaceAllChildren(RefPtr<Node> node);
162:  String lookupPrefix(const AtomicString& namespaceURI) const;
163:  AtomicString lookupNamespaceURI(const AtomicString& prefix) const;
164:  bool isDefaultNamespace(const AtomicString& namespaceURI) const;
165:  String baseURI() const;
186:  void setComputedStyle(std::shared_ptr<const style::ComputedStyle> s) { computedStyle_ = std::move(s); }
194:  void setNeedsStyleRecalc(StyleChangeType type = StyleChangeType::LocalChange);
202:  uint64_t domTreeVersion() const;
205:  bool hasEventTargetData() const { return hasAnyEventListeners(); }
210:  void setHovered(bool v);
211:  void setActive(bool v);
212:  void setFocused(bool v);
221:  EventTarget* eventParent(Event& event) override;
222:  const ScriptWrappable* wrapperOwner() const override;
223:  void traceJS(JSTracer& tracer) const override;
226:  Node(Document& document, NodeType type);
228:  void setFirstChild(RefPtr<Node> n) { firstChild_ = std::move(n); }
238:  void setTreeScopeRecursively(TreeScope& scope, bool connected, bool inShadow);
239:  void notifyInserted(ContainerNode& insertionPoint);
240:  void notifyRemoved(ContainerNode& insertionPoint);
265:  Element* firstElementChild() const;
266:  Element* lastElementChild() const;
267:  unsigned childElementCount() const;
268:  HTMLCollection* children();  // live
270:  void prepend(std::vector<RefPtr<Node>> nodes, ExceptionState& es);
271:  void append(std::vector<RefPtr<Node>> nodes, ExceptionState& es);
272:  void replaceChildren(std::vector<RefPtr<Node>> nodes, ExceptionState& es);
274:  Element* querySelector(const String& selectors, ExceptionState& es);
275:  RefPtr<NodeList> querySelectorAll(const String& selectors, ExceptionState& es);
277:  RefPtr<HTMLCollection> getElementsByTagName(const AtomicString& qualifiedName);
278:  RefPtr<HTMLCollection> getElementsByTagNameNS(const AtomicString& namespaceURI, const AtomicString& localName);
279:  RefPtr<HTMLCollection> getElementsByClassName(const String& classNames);
282:  bool checkPreInsertionValidity(const Node& node, const Node* child, ExceptionState& es) const;
== src/dom/node_traversal.h
13:Node* next(const Node& node, const Node* stayWithin = nullptr);
14:Node* nextSkippingChildren(const Node& node, const Node* stayWithin = nullptr);
15:Node* previous(const Node& node, const Node* stayWithin = nullptr);
16:Node* previousPostOrder(const Node& node, const Node* stayWithin = nullptr);
17:Node* nextPostOrder(const Node& node, const Node* stayWithin = nullptr);
18:Node* lastWithin(const Node& node);  // deepest last descendant
19:Node* firstWithin(const Node& node) { return node.firstChild(); }
20:Node* childAt(const ContainerNode& parent, unsigned index);
21:unsigned index(const Node& node);  // index among siblings
22:Node* commonAncestor(const Node& a, const Node& b);
23:bool precedes(const Node& a, const Node& b);  // tree order
27:Element* firstChild(const Node& parent);
28:Element* lastChild(const Node& parent);
29:Element* nextSibling(const Node& node);
30:Element* previousSibling(const Node& node);
31:Element* next(const Node& node, const Node* stayWithin = nullptr);  // pre-order element
32:Element* nextSkippingChildren(const Node& node, const Node* stayWithin = nullptr);
33:Element* previous(const Node& node, const Node* stayWithin = nullptr);
34:Element* firstWithin(const Node& root);
35:Element* lastWithin(const Node& root);
41:ContainerNode* parent(const Node& node);  // flat-tree parent (slot's host's shadow root, etc.)
42:Node* firstChild(const Node& node);
43:Node* lastChild(const Node& node);
44:Node* nextSibling(const Node& node);
45:Node* previousSibling(const Node& node);
46:Node* next(const Node& node, const Node* stayWithin = nullptr);  // pre-order
47:Node* nextSkippingChildren(const Node& node, const Node* stayWithin = nullptr);
48:Element* parentElement(const Node& node);
49:Element* firstChildElement(const Node& node);
50:Element* nextSiblingElement(const Node& node);
51:Element* previousSiblingElement(const Node& node);
52:bool contains(const Node& ancestor, const Node& descendant);
54:std::vector<Node*> children(const Node& node);
56:bool isInFlatTree(const Node& node);
61:Node* next(const Node& node, const Node* stayWithin = nullptr);
62:Node* parent(const Node& node);  // shadow root -> host
== src/dom/qualified_name.h
11:class QualifiedName 
42:struct QualifiedNameHash 
17:  static QualifiedName html(const AtomicString& localName) { return QualifiedName(AtomicString::null(), localName, ns_names::kHTML); }
19:  static QualifiedName attribute(const AtomicString& localName) { return QualifiedName(AtomicString::null(), localName, AtomicString::null()); }
24:  bool hasPrefix() const { return !prefix_.isNull(); }
26:  String toString() const { return hasPrefix() ? prefix_.string() + StringView(u":") + localName_.string() : localName_.string(); }
43:  size_t operator()(const QualifiedName& q) const { return q.localName().hash() * 31 + q.namespaceURI().hash(); }
== src/dom/range.h
20:struct BoundaryPoint 
30:class AbstractRange : public RefCounted<AbstractRange>, public ScriptWrappable 
46:class StaticRange final : public AbstractRange 
52:class Range final : public AbstractRange 
102:class Selection final : public RefCounted<Selection>, public ScriptWrappable 
26:int compareBoundaryPoints(const BoundaryPoint& a, const BoundaryPoint& b);
27:unsigned nodeLength(const Node& node);  // DOM "length" of a node
28:unsigned nodeIndex(const Node& node);   // index in parent
33:  Node* startContainer() const { return start_.node.get(); }
35:  Node* endContainer() const { return end_.node.get(); }
48:  static RefPtr<StaticRange> create(const BoundaryPoint& start, const BoundaryPoint& end, ExceptionState& es);
49:  bool valid() const;  // StaticRange.valid (DOM §5.4)
54:  static RefPtr<Range> create(Document& document);  // collapsed at (document, 0)
55:  ~Range() override;
58:  Node* commonAncestorContainer() const;
60:  void setStart(Node& node, unsigned offset, ExceptionState& es);
61:  void setEnd(Node& node, unsigned offset, ExceptionState& es);
62:  void setStartBefore(Node& node, ExceptionState& es);
63:  void setStartAfter(Node& node, ExceptionState& es);
64:  void setEndBefore(Node& node, ExceptionState& es);
65:  void setEndAfter(Node& node, ExceptionState& es);
66:  void collapse(bool toStart);
67:  void selectNode(Node& node, ExceptionState& es);
68:  void selectNodeContents(Node& node, ExceptionState& es);
70:  short compareBoundaryPointsWith(CompareHow how, const Range& source, ExceptionState& es) const;
71:  void deleteContents(ExceptionState& es);
72:  RefPtr<DocumentFragment> extractContents(ExceptionState& es);
73:  RefPtr<DocumentFragment> cloneContents(ExceptionState& es);
74:  void insertNode(RefPtr<Node> node, ExceptionState& es);
75:  void surroundContents(RefPtr<Node> newParent, ExceptionState& es);
76:  RefPtr<Range> cloneRange() const;
78:  bool isPointInRange(const Node& node, unsigned offset, ExceptionState& es) const;
79:  short comparePoint(const Node& node, unsigned offset, ExceptionState& es) const;
80:  bool intersectsNode(const Node& node) const;
81:  String toString() const;
89:  void nodeWillBeRemoved(Node& node);
90:  void didInsertNode(Node& parent, unsigned index, unsigned count);
91:  void didReplaceData(Node& node, unsigned offset, unsigned count, unsigned dataLength);
92:  void didSplitText(Text& oldNode, Text& newNode, unsigned offset);
93:  void didMergeText(Text& removed, Text& into, unsigned offsetInto);
96:  explicit Range(Document& document);
97:  void setBoundary(BoundaryPoint& bp, Node& node, unsigned offset, bool isStart, ExceptionState& es);
104:  explicit Selection(Document& document);
105:  Node* anchorNode() const;
106:  unsigned anchorOffset() const;
107:  Node* focusNode() const;
108:  unsigned focusOffset() const;
109:  bool isCollapsed() const;
111:  String type() const;  // "None" | "Caret" | "Range"
112:  String direction() const;  // "forward" | "backward" | "none"
113:  Range* getRangeAt(unsigned index, ExceptionState& es) const;
114:  void addRange(Range& range);
115:  void removeRange(Range& range, ExceptionState& es);
116:  void removeAllRanges();
117:  void empty() { removeAllRanges(); }
118:  void collapse(Node* node, unsigned offset, ExceptionState& es);
119:  void setPosition(Node* node, unsigned offset, ExceptionState& es) { collapse(node, offset, es); }
120:  void collapseToStart(ExceptionState& es);
121:  void collapseToEnd(ExceptionState& es);
122:  void extend(Node& node, unsigned offset, ExceptionState& es);
123:  void setBaseAndExtent(Node& anchor, unsigned anchorOffset, Node& focus, unsigned focusOffset, ExceptionState& es);
124:  void selectAllChildren(Node& node, ExceptionState& es);
125:  void modify(const String& alter, const String& direction, const String& granularity);  // browser/editing
126:  void deleteFromDocument(ExceptionState& es);
127:  bool containsNode(const Node& node, bool allowPartialContainment) const;
128:  String toString() const;
131:  Range* range() const { return range_.get(); }
133:  void didChange();
134:  const ScriptWrappable* wrapperOwner() const override;
== src/dom/shadow_root.h
16:class DocumentFragment : public ContainerNode 
32:class ShadowRoot final : public DocumentFragment, public TreeScope 
18:  static RefPtr<DocumentFragment> create(Document& document);
20:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
34:  static RefPtr<ShadowRoot> create(Document& document, Element& host, const ShadowRootInit& init, bool userAgent);
35:  ~ShadowRoot() override;
54:  void recalcSlotAssignment();
56:  Element* slotForName(const AtomicString& name) const;
58:  Element* assignedSlotFor(const Node& slottable) const;
60:  void setManualAssignment(Element& slot, std::vector<RefPtr<Node>> nodes);
61:  void didAddSlot(Element& slot);
62:  void didRemoveSlot(Element& slot);
65:  RefPtr<Node> cloneNodeSelf(Document& document) const override;
66:  const ScriptWrappable* wrapperOwner() const override;
67:  EventTarget* eventParent(Event& event) override;
70:  ShadowRoot(Document& document, Element& host, const ShadowRootInit& init, bool userAgent);
== src/dom/traversal_api.h
8:class NodeFilter : public RefCounted<NodeFilter> 
11:  enum : uint32_t 
22:class NodeIterator final : public RefCounted<NodeIterator>, public ScriptWrappable 
48:class TreeWalker final : public RefCounted<TreeWalker>, public ScriptWrappable 
18:  virtual uint16_t acceptNode(Node& node, ExceptionState& es) = 0;
24:  NodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
25:  ~NodeIterator() override;
27:  Node* referenceNode() const { return reference_.get(); }
30:  NodeFilter* filter() const { return filter_.get(); }
31:  Node* nextNode(ExceptionState& es);
32:  Node* previousNode(ExceptionState& es);
35:  void nodeWillBeRemoved(Node& node);
36:  void traceJS(JSTracer& tracer) const override;
39:  Node* traverse(bool forward, ExceptionState& es);
40:  uint16_t filterNode(Node& node, ExceptionState& es);
50:  TreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
53:  NodeFilter* filter() const { return filter_.get(); }
54:  Node* currentNode() const { return current_.get(); }
56:  Node* parentNode(ExceptionState& es);
57:  Node* firstChild(ExceptionState& es);
58:  Node* lastChild(ExceptionState& es);
59:  Node* previousSibling(ExceptionState& es);
60:  Node* nextSibling(ExceptionState& es);
61:  Node* previousNode(ExceptionState& es);
62:  Node* nextNode(ExceptionState& es);
63:  void traceJS(JSTracer& tracer) const override;
66:  uint16_t filterNode(Node& node, ExceptionState& es);
67:  Node* traverseChildren(bool first, ExceptionState& es);
68:  Node* traverseSiblings(bool next, ExceptionState& es);
== src/dom/tree_scope.h
21:class TreeScope 
30:  Element* getElementById(const AtomicString& id) const;
31:  const std::vector<Element*>* elementsById(const AtomicString& id) const;
32:  bool containsMultipleElementsWithId(const AtomicString& id) const;
33:  void addElementById(const AtomicString& id, Element& element);
34:  void removeElementById(const AtomicString& id, Element& element);
36:  Node* retarget(Node& a, const Node& b) const;
38:  void addElementByName(const AtomicString& name, Element& element);
39:  void removeElementByName(const AtomicString& name, Element& element);
40:  const std::vector<Element*>* elementsByName(const AtomicString& name) const;
42:  RefCountedBase* adoptedStyleSheetsData() const { return adoptedStyleSheets_.get(); }
43:  void setAdoptedStyleSheetsData(RefPtr<RefCountedBase> d) { adoptedStyleSheets_ = std::move(d); }
45:  std::vector<TreeScope*> ancestorScopes();
== src/encoding/encoding.h
23:enum class EncodingId : uint8_t 
42:class TextDecoder 
32:std::optional<EncodingId> encodingForLabel(std::string_view label);
33:std::optional<EncodingId> encodingForLabel(StringView label);
34:const char* encodingName(EncodingId id);  // canonical name, e.g. "UTF-8", "windows-1252"
36:bool isSingleByte(EncodingId id);
38:std::optional<EncodingId> sniffBOM(ByteSpan bytes, size_t* bomLength);
40:EncodingId outputEncoding(EncodingId id);
45:  TextDecoder(EncodingId encoding, ErrorMode mode = ErrorMode::Replacement, bool ignoreBOM = false);
46:  ~TextDecoder();
55:  bool decode(ByteSpan input, StringBuilder& out, bool stream);
58:    decode(input, b, false);
61:  void reset();
72:String decode(ByteSpan bytes, EncodingId fallback = EncodingId::Utf8);
74:String utf8Decode(ByteSpan bytes);
75:std::optional<String> utf8DecodeOrFail(ByteSpan bytes);
76:std::string utf8Encode(StringView s);  // lone surrogates -> U+FFFD
81:Bytes encodeLegacy(StringView s, EncodingId encoding, bool htmlErrorMode);
== src/fonts/font.h
22:struct ScaledMetrics 
37:class Font : public RefCounted<Font> 
67:class FontList : public RefCounted<FontList> 
94:class WebFontProvider 
105:class FontCache 
39:  Font(RefPtr<FontData> data, float size, bool syntheticBold, bool syntheticItalic, float obliqueSkew);
51:  const gfx::Path& glyphPath(GlyphId g) const;
52:  gfx::Rect glyphBoundsPx(GlyphId g) const;  // y down
69:  explicit FontList(FontDescription description);
72:  const Font& primaryFont() const;
76:  RefPtr<Font> fontForCodePoint(uint32_t cp, unicode::Script script);
101:  virtual RefPtr<FontData> matchWebFont(const FontDescription& desc, const String& family, bool& stillLoading) = 0;
107:  static FontCache& instance();
108:  RefPtr<Font> font(RefPtr<FontData> data, float size, bool syntheticBold, bool syntheticItalic, float obliqueSkew);
109:  RefPtr<FontList> fontList(const FontDescription& desc, WebFontProvider* webFonts);
110:  void setWebFontGeneration(uint32_t generation);  // invalidates FontLists using web fonts
111:  void clear();
115:  FontCache();
== src/fonts/font_data.h
41:struct FontMetrics 
60:struct FontStyleInfo 
75:struct VariationAxis 
81:struct ColorGlyphLayer 
86:class FontData : public RefCounted<FontData> 
90:  static RefPtr<FontData> loadFromMemory(RefPtr<SharedBuffer> bytes, int faceIndex = 0);
91:  static RefPtr<FontData> loadFromFile(const std::string& path, int faceIndex = 0);
93:  static int faceCount(ByteSpan bytes);
95:  static bool sniff(ByteSpan bytes);
97:  ~FontData() override;
102:  bool hasTable(uint32_t tag) const;
103:  ByteSpan table(uint32_t tag) const;  // empty span if absent
107:  GlyphId glyphForCodePoint(uint32_t cp) const;
108:  GlyphId glyphForCodePointWithVariation(uint32_t cp, uint32_t variationSelector) const;
113:  int advance(GlyphId g) const;
114:  int verticalAdvance(GlyphId g) const;  // vmtx or ascent+descent fallback
116:  const gfx::Path& outline(GlyphId g) const;
117:  gfx::Rect glyphBounds(GlyphId g) const;  // font units, y up
119:  bool hasColorGlyph(GlyphId g) const;
121:  RefPtr<gfx::Bitmap> colorBitmap(GlyphId g, float pixelSize, float* scaleOut, gfx::Point* offsetOut) const;
124:  std::vector<ColorGlyphLayer> colorLayers(GlyphId g) const;
125:  gfx::Color paletteColor(int palette, int index) const;
126:  bool paintColorGlyph(GlyphId g, gfx::ExtCanvas& canvas, float pixelSize, gfx::Color foreground) const;
132:  RefPtr<FontData> instance(const std::vector<std::pair<uint32_t, float>>& coordinates) const;
136:  ByteSpan gsub() const { return table(0x47535542); }
137:  ByteSpan gpos() const { return table(0x47504F53); }
138:  ByteSpan gdef() const { return table(0x47444546); }
139:  ByteSpan morx() const { return table(0x6D6F7278); }
140:  ByteSpan kerx() const { return table(0x6B657278); }
141:  ByteSpan kern() const { return table(0x6B65726E); }
== src/fonts/font_database.h
43:struct FontDescription 
57:struct FaceRecord 
73:class FontDatabase 
75:  static FontDatabase& instance();
78:  void ensureScanned();
79:  void addFile(const std::string& path);
80:  void addDirectory(const std::string& path);
84:  size_t faceCount() const { return faces_.size(); }
89:  std::vector<const FaceRecord*> facesForFamily(const String& family) const;
90:  bool hasFamily(const String& family) const;
92:  const FaceRecord* matchStyle(const std::vector<const FaceRecord*>& candidates, const FontDescription& desc) const;
94:  static String genericFamilyName(const String& generic, const String& language);
97:  const FaceRecord* fallbackFor(uint32_t codePoint, unicode::Script script, const FontDescription& desc) const;
99:  RefPtr<FontData> load(const FaceRecord& record, const std::vector<std::pair<uint32_t, float>>& variations = {}) const;
== src/fonts/shaper.h
37:struct Feature 
45:struct ShapeOptions 
56:struct ShapedGlyph 
64:struct ShapeResult 
84:struct Run 
72:  float positionForOffset(size_t offset) const;
75:  size_t offsetForPosition(float x) const;
77:  std::vector<size_t> safeBreakOffsets() const;
82:ShapeResult shape(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options);
92:std::vector<Run> itemize(StringView text, const std::vector<uint8_t>& bidiLevels, FontList& fonts);
== src/gfx/bitmap.h
20:class Bitmap : public RefCounted<Bitmap> 
23:  Bitmap(int width, int height);  // zero-initialised (transparent black)
24:  Bitmap(int width, int height, Bytes rgba);  // takes ownership; size must be w*h*4
25:  static RefPtr<Bitmap> create(int width, int height) { return makeRef<Bitmap>(width, height); }
32:  uint8_t* data() { return pixels_.data(); }
33:  const uint8_t* data() const { return pixels_.data(); }
36:  uint8_t* row(int y) { return pixels_.data() + static_cast<size_t>(y) * stride(); }
37:  const uint8_t* row(int y) const { return pixels_.data() + static_cast<size_t>(y) * stride(); }
50:  void fill(Color c);
51:  void clear() { fill(Color::transparent()); }
52:  RefPtr<Bitmap> clone() const;
53:  RefPtr<Bitmap> cropped(const IntRect& r) const;
55:  RefPtr<Bitmap> scaled(int newWidth, int newHeight, bool bilinear) const;
57:  bool isOpaque() const;
59:  void premultiply();
60:  void unpremultiply();
62:  void compositeSourceOver(const Bitmap& src, int dx, int dy, float opacity = 1);
== src/gfx/canvas_ext.h
58:enum class BlendMode : uint8_t 
67:struct FilterOp 
77:struct Paint 
93:struct Shadow 
101:struct LayerOptions 
115:class ExtCanvas 
161:  struct GlyphDraw 
118:  explicit ExtCanvas(::Canvas& target);
119:  ~ExtCanvas();
124:  int width() const;
125:  int height() const;
128:  void save();
129:  void restore();
130:  void setTransform(const AffineTransform& t);  // absolute, device space
131:  void concatTransform(const AffineTransform& t);
132:  const AffineTransform& transform() const;
133:  void clipRect(const Rect& r);                   // in current user space
134:  void clipPath(const Path& p, FillRule rule = FillRule::NonZero);
135:  void clipRoundedRect(const RoundedRect& r);
136:  void clipOutRoundedRect(const RoundedRect& r);  // inverse clip (for outlines/shadows)
137:  IntRect clipBounds() const;                     // device-space bounds of the current clip
138:  void setGlobalAlpha(float a);
139:  float globalAlpha() const;
142:  void clear(Color c);
143:  void fillRect(const Rect& r, const Paint& paint);
144:  void fillRect(const Rect& r, Color c) { fillRect(r, Paint::solid(c)); }
145:  void fillRoundedRect(const RoundedRect& r, const Paint& paint);
146:  void fillPath(const Path& p, const Paint& paint, FillRule rule = FillRule::NonZero);
147:  void strokePath(const Path& p, const Paint& paint, const StrokeStyle& style);
148:  void strokeRect(const Rect& r, Color c, float width);
154:               Rect(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())));
158:  void drawBitmapProjective(const Bitmap& bitmap, const Transform& transform, float opacity = 1, bool smooth = true);
165:  void drawGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint);
166:  void strokeGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint, const StrokeStyle& style);
171:  void drawBoxShadow(const RoundedRect& box, const Shadow& shadow);
173:  void drawPathShadow(const Path& p, const Shadow& shadow, FillRule rule = FillRule::NonZero);
175:  static void blur(Bitmap& bitmap, float sigma);
176:  static void applyFilters(Bitmap& bitmap, const FilterChain& filters);
178:  static Color blendPixel(Color src, Color dst, BlendMode mode);
183:  void beginLayer(const LayerOptions& options);
184:  void endLayer();
185:  int layerDepth() const;
188:  RefPtr<Bitmap> readPixels(const IntRect& r) const;
190:  void writePixels(const Bitmap& bitmap, IntPoint at);
192:  ::Canvas& scratchCanvas(int width, int height);
== src/gfx/color.h
22:struct Color 
34:  static constexpr Color transparent() { return Color(0, 0, 0, 0); }
35:  static constexpr Color black() { return Color(0, 0, 0, 1); }
36:  static constexpr Color white() { return Color(1, 1, 1, 1); }
43:  uint8_t r8() const { return to8(r); }
44:  uint8_t g8() const { return to8(g); }
45:  uint8_t b8() const { return to8(b); }
46:  uint8_t a8() const { return to8(a); }
47:  uint32_t toRGBA32() const { return (uint32_t(r8()) << 24) | (uint32_t(g8()) << 16) | (uint32_t(b8()) << 8) | a8(); }
48:  Color withAlpha(float alpha) const { return Color(r, g, b, alpha); }
49:  Color multipliedAlpha(float factor) const { return Color(r, g, b, a * factor); }
51:  Color blendedOnto(const Color& below) const;
53:  std::string serialize() const;
55:  static float srgbToLinear(float c);
56:  static float linearToSrgb(float c);
68:std::optional<Color> namedColor(std::string_view lowercaseName);
71:std::optional<Color> systemColor(std::string_view lowercaseName);
== src/gfx/color_space.h
17:Components fromSrgb(const Color& c, ColorSpace space);
18:Color toSrgb(const Components& v, ColorSpace space);
20:Components convert(const Components& v, ColorSpace from, ColorSpace to);
22:bool isHueComponent(ColorSpace space, int index);
25:Color gamutMapToSrgb(const Components& v, ColorSpace space);
28:float relativeLuminance(const Color& c);
== src/gfx/geometry.h
18:struct PointT 
43:struct SizeT 
65:struct RectT 
175:struct BoxEdgesT 
194:struct RoundedRect 
47:  constexpr bool isEmpty() const { return width <= T(0) || height <= T(0); }
48:  constexpr bool isZero() const { return width == T(0) && height == T(0); }
79:  constexpr bool isEmpty() const { return width <= T(0) || height <= T(0); }
94:  void move(PointT<T> d) { move(d.x, d.y); }
115:  bool contains(PointT<T> p) const { return p.x >= x && p.x < right() && p.y >= y && p.y < bottom(); }
116:  bool contains(const RectT& o) const { return o.x >= x && o.right() <= right() && o.y >= y && o.bottom() <= bottom(); }
122:    if (r <= l || b <= t) return RectT();
125:  void intersect(const RectT& o) { *this = intersection(o); }
136:  void unite(const RectT& o) { *this = unionRect(o); }
165:IntRect pixelSnappedIntRect(const LayoutRect& r);
182:  constexpr bool isZero() const { return top == T(0) && right == T(0) && bottom == T(0) && left == T(0); }
201:  void constrainRadii();
204:  RoundedRect inset(const BoxEdges& edges) const;
== src/gfx/gradient.h
25:struct ColorStop 
30:struct Gradient 
49:  Color colorAt(float t) const;
51:  Color colorAtDevicePoint(Point p) const;
53:  bool isSolid() const;
57:Color interpolateColors(const Color& a, const Color& b, float t, ColorSpace space, HueMethod hue, bool premultiplied);
== src/gfx/image.h
20:struct IntrinsicSize 
29:class Image : public RefCounted<Image> 
47:class BitmapImage : public Image 
49:  struct Frame 
32:  virtual IntrinsicSize intrinsicSize() const = 0;
35:  virtual Size concreteObjectSize(Size defaultObjectSize) const;
44:  virtual void draw(ExtCanvas& canvas, const Rect& dest, const Rect& src, bool smooth, double time) const = 0;
53:  static RefPtr<BitmapImage> create(RefPtr<Bitmap> bitmap);
54:  static RefPtr<BitmapImage> createAnimated(std::vector<Frame> frames, int loopCount /* 0 = forever */);
56:  IntrinsicSize intrinsicSize() const override;
59:  RefPtr<Bitmap> frameAt(double time) const override;
60:  size_t frameCount() const override { return frames_.size(); }
61:  bool isOpaque() const override;
62:  void draw(ExtCanvas& canvas, const Rect& dest, const Rect& src, bool smooth, double time) const override;
== src/gfx/layout_unit.h
20:class LayoutUnit 
137:struct hash<web::gfx::LayoutUnit> 
39:  static LayoutUnit fromFloatCeil(float v) { return fromRawValue(clampFloat(std::ceil(v * kFixedPointDenominator))); }
40:  static LayoutUnit fromFloatFloor(float v) { return fromRawValue(clampFloat(std::floor(v * kFixedPointDenominator))); }
41:  static LayoutUnit fromFloatRound(float v) { return fromRawValue(clampFloat(std::round(v * kFixedPointDenominator))); }
42:  static constexpr LayoutUnit max() { return fromRawValue(kRawMax); }
43:  static constexpr LayoutUnit min() { return fromRawValue(kRawMin); }
44:  static constexpr LayoutUnit epsilon() { return fromRawValue(1); }
46:  static constexpr LayoutUnit nearlyMax() { return fromRawValue(kRawMax - kFixedPointDenominator / 2); }
53:  int floor() const { return value_ >= 0 ? value_ / kFixedPointDenominator : -((-value_ + kFixedPointDenominator - 1) / kFixedPointDenominator); }
54:  int ceil() const { return value_ >= 0 ? (value_ + kFixedPointDenominator - 1) / kFixedPointDenominator : -((-value_) / kFixedPointDenominator); }
56:  LayoutUnit fraction() const { return fromRawValue(value_ - floor() * kFixedPointDenominator); }
57:  constexpr LayoutUnit abs() const { return fromRawValue(value_ < 0 ? -value_ : value_); }
118:inline LayoutUnit layoutClamp(LayoutUnit v, LayoutUnit lo, LayoutUnit hi) { return layoutMin(layoutMax(v, lo), hi); }
138:  size_t operator()(web::gfx::LayoutUnit u) const { return std::hash<int32_t>()(u.rawValue()); }
== src/gfx/matrix.h
22:struct AffineTransform 
55:class Transform 
100:  struct Decomposed 
32:  static AffineTransform rotation(double radians);
37:  bool preservesAxisAlignment() const { return (b == 0 && c == 0) || (a == 0 && d == 0); }
38:  double xScale() const;  // length of the transformed unit x vector
39:  double yScale() const;
40:  std::optional<AffineTransform> inverse() const;
43:  AffineTransform& preTranslate(double tx, double ty);
44:  AffineTransform& preScale(double sx, double sy);
45:  AffineTransform& preRotate(double radians);
51:  Rect mapRect(const Rect& r) const;  // bounding box of the mapped corners
57:  Transform();  // identity
58:  static Transform fromAffine(const AffineTransform& t);
59:  static Transform translation(double x, double y, double z = 0);
60:  static Transform scaling(double x, double y, double z = 1);
61:  static Transform rotation(double x, double y, double z, double radians);  // rotate3d
62:  static Transform skew(double radiansX, double radiansY);
63:  static Transform perspective(double depth);
65:  static Transform fromColumnMajor(const std::array<double, 16>& m);
71:  bool isIdentity() const;
72:  bool isIdentityOrTranslation() const;
73:  bool isAffine() const;  // no 3D or perspective component (m13 m23 m31 m32 m33 m34 m43 trivial)
74:  bool is2dTranslation() const;
75:  bool hasPerspective() const;
76:  bool isInvertible() const;
77:  bool isFlat() const;  // z row/column are identity (used for 3D rendering context flattening)
78:  std::optional<Transform> inverse() const;
79:  AffineTransform toAffine() const;  // valid when isAffine()
82:  Transform& preConcat(const Transform& other);   // *this = *this * other
83:  Transform& postConcat(const Transform& other);  // *this = other * *this
84:  Transform& translate(double x, double y, double z = 0);
85:  Transform& scale(double x, double y, double z = 1);
86:  Transform& rotate(double x, double y, double z, double radians);
87:  Transform& applyPerspective(double depth);
89:  Transform& applyTransformOrigin(double ox, double oy, double oz);
90:  void flattenTo2d();
94:  std::optional<DoublePoint> mapPoint(DoublePoint p) const;
95:  Rect mapRect(const Rect& r) const;  // bounding box; clips points behind the eye to the rect edge
97:  std::array<DoublePoint, 4> mapQuad(const Rect& r) const;
103:  std::optional<Decomposed> decompose() const;
104:  static Transform recompose(const Decomposed& d);
105:  static std::optional<Transform> interpolate(const Transform& from, const Transform& to, double progress);
== src/gfx/path.h
21:struct StrokeStyle 
30:class Path 
33:  struct Element 
39:  bool isEmpty() const { return elements_.empty(); }
41:  void clear() { elements_.clear(); }
43:  void moveTo(Point p);
44:  void lineTo(Point p);
45:  void quadTo(Point control, Point end);
46:  void cubicTo(Point c1, Point c2, Point end);
47:  void close();
49:  void arcTo(Size radii, float xAxisRotationDegrees, bool largeArc, bool sweep, Point end);
51:  void arc(Point center, float radius, float startAngle, float endAngle, bool anticlockwise);
52:  void ellipse(Point center, Size radii, float rotation, float startAngle, float endAngle, bool anticlockwise);
53:  void addRect(const Rect& r);
54:  void addRoundedRect(const RoundedRect& r);
55:  void addEllipse(const Rect& bounds);
56:  void addPath(const Path& other, const AffineTransform& transform = AffineTransform());
60:  Path transformed(const AffineTransform& t) const;
61:  void transform(const AffineTransform& t);
62:  Rect bounds() const;  // tight bounds of the flattened geometry (control points for curves: conservative)
63:  bool contains(Point p, FillRule rule = FillRule::NonZero) const;
65:  std::vector<std::vector<Point>> flatten(float tolerance = 0.25f) const;
67:  Rect strokeBounds(const StrokeStyle& style) const;
71:  bool parseSvgPathData(std::string_view d);
72:  std::string toSvgPathData() const;
75:  ::Path2D toPath2D() const;
76:  void appendToPath2D(::Path2D& out) const;
== src/html/elements/html_element.h
27:class HTMLElement : public dom::Element 
117:class HTMLUnknownElement final : public HTMLElement 
126:class ElementClassRegistry 
29:  HTMLElement(dom::Document& document, const dom::QualifiedName& name);
30:  ~HTMLElement() override;
33:  String title() const;
34:  String lang() const;
35:  bool translate() const;
36:  void setTranslate(bool v);
37:  String dir() const;  // "ltr" | "rtl" | "auto" | ""
38:  void setDir(const String& v);
39:  bool hidden() const;
40:  void setHidden(bool v);
41:  bool inert() const;
42:  void setInert(bool v);
43:  String accessKey() const;
44:  bool draggable() const;
45:  void setDraggable(bool v);
46:  bool spellcheck() const;
47:  void setSpellcheck(bool v);
48:  String autocapitalize() const;
49:  void setAutocapitalize(const String& v);
50:  bool autofocus() const;
51:  String contentEditable() const;  // "true" | "false" | "plaintext-only" | "inherit"
52:  void setContentEditable(const String& v, ExceptionState& es);
53:  bool isContentEditable() const;
54:  String enterKeyHint() const;
55:  String inputMode() const;
56:  String popover() const;  // "auto" | "manual" | "hint" | null
57:  void setPopover(const String& v);
58:  String nonce() const;
59:  void setNonce(const String& v);
62:  void setInnerText(const String& text);
63:  void setOuterText(const String& text, ExceptionState& es);
64:  dom::DOMStringMap* dataset();
67:  void click();
69:  void focus(bool preventScroll = false, bool focusVisible = false);
70:  void blur();
72:  void showPopover(ExceptionState& es);
73:  void hidePopover(ExceptionState& es);
74:  bool togglePopover(std::optional<bool> force, ExceptionState& es);
77:  TextDirection directionality() const override;
78:  int tabIndex() const override;
79:  bool supportsFocus() const override;
80:  bool isInteractiveContent() const override;
101:  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
102:  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
103:  void attributeChanged(const dom::AttributeModification& mod) override;
104:  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
105:  void traceJS(JSTracer& tracer) const override;
109:  void dispatchSimulatedClick();
129:  void add(const AtomicString& localName, HTMLElementFactoryFn factory);
132:    add(localName, [](dom::Document& d, const dom::QualifiedName& n, bool) -> RefPtr<HTMLElement> { return adoptRef(new T(d, n)); });
134:  HTMLElementFactoryFn* lookup(const AtomicString& localName);
143:void registerHTMLElements();
144:ElementClassRegistry& elementClassRegistry();
== src/html/parser/html_parser.h
36:class HTMLDocumentParser 
38:  struct Options 
81:struct SniffedEncoding 
43:  HTMLDocumentParser(dom::Document& document, const Options& options);
44:  ~HTMLDocumentParser();
47:  void appendBytes(ByteSpan bytes);
49:  void append(StringView text);
52:  bool insert(StringView text);
54:  void finish();
55:  bool isFinished() const;
56:  bool isPaused() const;  // waiting for a script / stylesheet
58:  void pump();
60:  void stop();  // abort parsing (navigation)
61:  bool hasInsertionPoint() const;
62:  int scriptNestingLevel() const;
63:  encoding::EncodingId encoding() const;
73:RefPtr<dom::DocumentFragment> parseFragment(dom::Element& contextElement, StringView markup, bool allowDeclarativeShadowRoots = false);
75:void parseDocument(dom::Document& document, StringView markup);
76:RefPtr<dom::Document> parseHTMLString(StringView markup, const url::URL& url);
78:std::optional<encoding::EncodingId> prescanForEncoding(ByteSpan firstBytes);
85:SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport, bool prescanOnly);
== src/html/parser/tokenizer.h
25:enum class TokenizerState : uint8_t 
44:struct TokenAttribute 
49:struct Token 
72:struct ParseError 
78:class InputStream 
107:class Tokenizer 
69:  const String* attribute(StringView name) const;
80:  void append(StringView text);          // network / document.write at end
81:  void insertAtCurrentPosition(StringView text);  // document.write while parsing
84:  bool hasMore() const { return pos_ < buffer_.size(); }
91:  StringView view(size_t from, size_t to) const { return StringView(buffer_).substr(from, to - from); }
92:  char16_t consume();
93:  void unconsume(size_t n = 1);
95:  bool lookAheadIgnoringCase(const char* ascii) const;
96:  bool lookAhead(const char* ascii) const;
97:  void discardConsumed();  // drops buffer_[0..pos_) to bound memory
109:  explicit Tokenizer(InputStream& input);
112:  Token next();
123:  void clearErrors() { errors_.clear(); }
127:  static size_t matchNamedEntity(StringView text, uint32_t& first, uint32_t& second);
== src/html/parser/tree_builder.h
34:enum class InsertionMode : uint8_t 
40:struct TreeBuilderOptions 
51:class TreeBuilder 
55:  TreeBuilder(dom::Document& document, Tokenizer& tokenizer, const TreeBuilderOptions& options);
56:  ~TreeBuilder();
61:  Result processToken(Token& token);
63:  RefPtr<dom::Element> takeScriptToProcess();
65:  dom::Element* fragmentRoot() const { return fragmentRoot_.get(); }
67:  bool adjustedCurrentNodeIsForeign() const;
100:String dumpTreeForTests(const dom::Node& root, int indent = 0);
== src/html/serializer.h
19:struct SerializeOptions 
26:String serializeFragment(const dom::Node& node, const SerializeOptions& options = {});
28:String serializeNode(const dom::Node& node, const SerializeOptions& options = {});
30:String escapeString(StringView text, bool attributeMode);
32:String serializeXML(const dom::Node& node, bool requireWellFormed, ExceptionState& es);
35:String innerHTML(const dom::Element& element);
36:void setInnerHTML(dom::Element& element, const String& markup, ExceptionState& es);
37:String outerHTML(const dom::Element& element);
38:void setOuterHTML(dom::Element& element, const String& markup, ExceptionState& es);
39:void insertAdjacentHTML(dom::Element& element, const String& where, const String& markup, ExceptionState& es);
40:void setHTMLUnsafe(dom::Element& element, const String& markup);
41:String getHTML(const dom::Element& element, const SerializeOptions& options);
43:String shadowRootInnerHTML(const dom::ShadowRoot& root);
44:void setShadowRootInnerHTML(dom::ShadowRoot& root, const String& markup, ExceptionState& es);
46:RefPtr<dom::DocumentFragment> createContextualFragment(dom::Range& range, const String& markup, ExceptionState& es);
== src/loader/blob_registry.h
14:struct BlobData 
20:class BlobRegistry 
22:  static BlobRegistry& instance();
24:  std::string registerBlob(BlobData data);
25:  void revoke(const std::string& blobUrl);
26:  std::optional<BlobData> lookup(const std::string& blobUrl) const;
27:  void revokeAllForOrigin(const std::string& origin);
== src/loader/cookie_jar.h
14:struct Cookie 
22:class CookieJar 
25:  bool setCookieFromHeader(const url::URL& url, const std::string& setCookie, bool fromHttp);
27:  std::string cookieHeader(const url::URL& url, bool sameSiteContext, bool forHttp) const;
29:  std::string documentCookie(const url::URL& documentUrl) const;
30:  bool setDocumentCookie(const url::URL& documentUrl, const std::string& value);
31:  void clear();
== src/loader/memory_cache.h
17:class MemoryCache 
19:  struct Entry 
25:  RefPtr<Resource> lookup(const url::URL& url, CacheMode mode, bool& needsRevalidation);
26:  void store(const url::URL& url, RefPtr<Resource> resource, double now);
27:  void remove(const url::URL& url);
28:  void clear();
30:  size_t size() const { return entries_.size(); }
33:  void evictIfNeeded();
== src/loader/resource_loader.h
42:enum class ResourceType : uint8_t 
51:enum class ReferrerPolicy : uint8_t 
57:struct HttpHeaders 
67:struct ResourceRequest 
88:struct ResourceResponse 
103:enum class LoadError : uint8_t 
110:class ResourceClient 
121:class Resource : public RefCounted<Resource> 
156:class FetchPolicy 
163:class ResourceFetcher 
59:  std::optional<std::string> get(std::string_view name) const;  // combined with ", "
60:  std::vector<std::string> getAll(std::string_view name) const;
61:  void set(std::string name, std::string value);
62:  void append(std::string name, std::string value);
63:  void remove(std::string_view name);
64:  bool has(std::string_view name) const;
115:  virtual void loadFinished(Resource&) = 0;
116:  virtual void loadFailed(Resource&, LoadError) = 0;
129:  RefPtr<SharedBuffer> data() const;
130:  ByteSpan dataSpan() const;
131:  void addClient(ResourceClient* client);
132:  void removeClient(ResourceClient* client);
133:  void cancel();
136:  String decodedText(const std::string& fallbackCharset = "utf-8") const;
141:  friend void loadLocalResource(Resource&);
160:  virtual std::string userAgent() const;  // Chrome macOS UA string
165:  explicit ResourceFetcher(EventLoop& loop);
166:  ~ResourceFetcher();
170:  RefPtr<Resource> fetch(const ResourceRequest& request, ResourceClient* client);
172:  RefPtr<Resource> fetchSync(const ResourceRequest& request);
173:  void cancelAll();
174:  CookieJar& cookieJar();
175:  MemoryCache& cache();
176:  void setPolicy(std::unique_ptr<FetchPolicy> policy);
177:  FetchPolicy& policy();
178:  size_t inflightCount() const;
190:std::string sniffMimeType(ByteSpan header, const std::string& contentTypeHeader, const url::URL& url, bool noSniff);
192:void parseContentType(const std::string& contentType, std::string& essence, std::string& charset);
== src/unicode/bidi.h
25:struct BidiParagraph 
35:struct VisualRun 
31:BidiParagraph resolveLevels(StringView paragraph, const Direction* forcedDirection);
33:Direction detectBaseDirection(StringView text, bool* foundStrong = nullptr);
44:std::vector<VisualRun> reorderLine(const std::vector<uint8_t>& levels, size_t start, size_t end);
== src/unicode/idna.h
15:std::optional<std::string> domainToASCII(const String& domain, bool beStrict = false);
16:std::optional<String> domainToUnicode(std::string_view asciiDomain, bool beStrict = false);
17:std::optional<std::string> punycodeEncode(StringView label);
18:std::optional<String> punycodeDecode(std::string_view label);
== src/unicode/line_break.h
24:struct LineBreakOptions 
35:class LineBreaker 
37:  LineBreaker(StringView text, const LineBreakOptions& options);
41:  size_t next(size_t i) const;
43:  size_t previous(size_t i) const;
52:std::vector<size_t> hyphenationPoints(StringView word, const char* language);
== src/unicode/normalize.h
12:String normalize(const String& s, NormalizationForm form);
15:bool isNormalized(const String& s, NormalizationForm form);
17:void decompose(uint32_t cp, bool compat, std::u16string& out);
19:uint32_t composePair(uint32_t first, uint32_t second);
== src/unicode/properties.h
16:inline GeneralCategory generalCategory(uint32_t cp) { return static_cast<GeneralCategory>(ucdRecord(cp).generalCategory); }
17:inline BidiClass bidiClass(uint32_t cp) { return static_cast<BidiClass>(ucdRecord(cp).bidiClass); }
18:inline LineBreakClass lineBreakClass(uint32_t cp) { return static_cast<LineBreakClass>(ucdRecord(cp).lineBreak); }
19:inline EastAsianWidth eastAsianWidth(uint32_t cp) { return static_cast<EastAsianWidth>(ucdRecord(cp).eastAsianWidth); }
20:inline Script script(uint32_t cp) { return static_cast<Script>(ucdRecord(cp).script); }
21:inline GraphemeBreak graphemeBreak(uint32_t cp) { return static_cast<GraphemeBreak>(ucdRecord(cp).graphemeBreak); }
22:inline WordBreak wordBreak(uint32_t cp) { return static_cast<WordBreak>(ucdRecord(cp).wordBreak); }
23:inline SentenceBreak sentenceBreak(uint32_t cp) { return static_cast<SentenceBreak>(ucdRecord(cp).sentenceBreak); }
27:inline bool isWhiteSpace(uint32_t cp) { return hasFlag(cp, kFlagWhiteSpace); }
28:inline bool isDefaultIgnorable(uint32_t cp) { return hasFlag(cp, kFlagDefaultIgnorable); }
29:inline bool isExtendedPictographic(uint32_t cp) { return hasFlag(cp, kFlagExtendedPictographic); }
30:inline bool isEmojiPresentation(uint32_t cp) { return hasFlag(cp, kFlagEmojiPresentation); }
31:inline bool isEmojiModifier(uint32_t cp) { return hasFlag(cp, kFlagEmojiModifier); }
32:inline bool isEmojiModifierBase(uint32_t cp) { return hasFlag(cp, kFlagEmojiModifierBase); }
33:inline bool isEmoji(uint32_t cp) { return hasFlag(cp, kFlagEmoji); }
34:inline bool isBidiMirrored(uint32_t cp) { return hasFlag(cp, kFlagBidiMirrored); }
35:inline bool isJoinControl(uint32_t cp) { return hasFlag(cp, kFlagJoinControl); }
36:inline bool isVariationSelector(uint32_t cp) { return hasFlag(cp, kFlagVariationSelector); }
37:inline bool isAlphabetic(uint32_t cp) { return hasFlag(cp, kFlagAlphabetic); }
38:inline bool isIdeographic(uint32_t cp) { return hasFlag(cp, kFlagIdeographicProp); }
39:inline bool isNoncharacter(uint32_t cp) { return hasFlag(cp, kFlagNoncharacterCodePoint); }
76:bool isRtlScript(Script s);
78:bool isComplexScript(Script s);
81:uint32_t toLowerSimple(uint32_t cp);
82:uint32_t toUpperSimple(uint32_t cp);
83:uint32_t toTitleSimple(uint32_t cp);
84:uint32_t caseFold(uint32_t cp);  // CaseFolding.txt C+S
85:uint32_t bidiMirror(uint32_t cp);  // BidiMirroring.txt, or cp itself
87:uint32_t bidiPairedBracket(uint32_t cp, bool& isOpen);
91:String toLower(const String& s);
92:String toUpper(const String& s);
95:String toTitleCaseWords(const String& s);
96:String toFullWidth(const String& s);
97:String toFullSizeKana(const String& s);
101:void installCaseMappers();
== src/unicode/segmentation.h
16:std::vector<size_t> graphemeBoundaries(StringView text);
18:size_t nextGraphemeBoundary(StringView text, size_t i);
19:size_t previousGraphemeBoundary(StringView text, size_t i);
20:bool isGraphemeBoundary(StringView text, size_t i);
22:std::vector<size_t> wordBoundaries(StringView text);
23:std::vector<size_t> sentenceBoundaries(StringView text);
26:bool isWordLike(StringView text, size_t start, size_t end);
== src/url/url.h
25:struct Host 
35:class URL 
129:struct DataURLResult 
31:  std::string serialize() const;
40:  static URL parse(StringView input, const URL* base = nullptr);
41:  static URL parse(std::string_view asciiInput, const URL* base = nullptr);
42:  static URL fromFilePath(const std::string& absolutePath);
58:  bool isSpecial() const;
59:  bool includesCredentials() const { return !username_.empty() || !password_.empty(); }
60:  bool cannotHaveUsernamePasswordPort() const;
61:  std::optional<uint16_t> defaultPort() const;  // for the scheme
64:  std::string serialize(bool excludeFragment = false) const;
65:  std::string serializePath() const;
66:  std::string serializeHost() const;  // host with port
67:  std::string origin() const;         // ASCII serialization of the origin ("null" for opaque)
68:  bool isSameOrigin(const URL& other) const;
69:  String toString() const { return String::fromLatin1(serialize()); }
72:  std::string href() const { return serialize(); }
74:  std::string hostname() const;
75:  std::string portString() const;
76:  std::string pathname() const;
77:  std::string search() const;  // "?q" or ""
78:  std::string hash() const;    // "#f" or ""
82:  bool setHref(StringView v);
83:  void setProtocol(StringView v);
84:  void setUsername(StringView v);
85:  void setPassword(StringView v);
86:  void setHost(StringView v);
87:  void setHostname(StringView v);
88:  void setPort(StringView v);
89:  void setPathname(StringView v);
90:  void setSearch(StringView v);
91:  void setHash(StringView v);
94:  URL withoutFragment() const;
100:  std::optional<std::string> toFilePath() const;
119:std::string percentEncode(std::string_view utf8, EncodeSet set, bool spaceAsPlus = false);
120:std::string percentEncode(StringView s, EncodeSet set, bool spaceAsPlus = false);
121:std::string percentDecode(std::string_view s);  // bytes out (may be invalid UTF-8)
122:String percentDecodeToString(std::string_view s);  // UTF-8 decode without BOM
125:std::vector<std::pair<String, String>> parseFormUrlEncoded(std::string_view bytes);
126:std::string serializeFormUrlEncoded(const std::vector<std::pair<String, String>>& tuples);
133:std::optional<DataURLResult> processDataURL(const URL& url);
136:std::optional<Host> parseHost(std::string_view input, bool isNotSpecial);

```
