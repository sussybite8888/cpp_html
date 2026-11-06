// C++ classes behind the generator test IDL (idl/test.idl, idl/test_partial.idl). They follow the
// conventions of docs/design/js.md section 6 the way module classes do: getters without ExceptionState,
// setters setFoo(value), operations with or without a trailing ExceptionState&, static create(...)
// constructors taking dom::ExecutionContext&, and the iterable/maplike/setlike contracts of section 5.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "base/atomic_string.h"
#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "dom/element.h"
#include "dom/event_target.h"
#include "dom/execution_context.h"
#include "js/async_iterator.h"
#include "js/binding_support.h"
#include "js/value.h"

namespace gentest {

using web::AtomicString;
using web::Bytes;
using web::ExceptionState;
using web::JSTracer;
using web::RefCounted;
using web::RefPtr;
using web::ScriptWrappable;
using web::String;
using web::WrapperRef;

class TestThing;
class TestChild;
class TestHidden;

enum class TestColor { Red, Green, DarkBlue, None };

// --- callbacks ----------------------------------------------------------------------------------------------

class TestCallback : public RefCounted<TestCallback> {
 public:
  ~TestCallback() override = default;
  virtual int32_t call(int32_t x, const String& s) = 0;
  virtual int32_t call(int32_t x, const String& s, ExceptionState& es) = 0;  // rethrows
  virtual void traceJS(JSTracer&) const {}
};
class TestVoidCallback : public RefCounted<TestVoidCallback> {
 public:
  ~TestVoidCallback() override = default;
  virtual void call(TestThing& thing) = 0;
  virtual void traceJS(JSTracer&) const {}
};
class TestSequenceCallback : public RefCounted<TestSequenceCallback> {
 public:
  ~TestSequenceCallback() override = default;
  virtual std::vector<String> call(const std::vector<int32_t>& values) = 0;
};
class TestCallbackInterface : public RefCounted<TestCallbackInterface> {
 public:
  ~TestCallbackInterface() override = default;
  virtual String handle(int32_t value) = 0;
};

// --- dictionaries (js.md section 6: defaulted members plain, others std::optional or nullable) ----------

struct TestInnerDict {
  String note;
  std::optional<String> cssNote;
};
struct TestBaseDict {
  int32_t baseValue = 0;
  std::optional<String> baseOnly;
};
struct TestDict : TestBaseDict {
  bool flag = true;
  std::optional<String> label = String("unset");
  std::optional<uint16_t> count;
  std::optional<std::vector<int32_t>> numbers;
  TestColor color = TestColor::Red;
  RefPtr<TestThing> thing;
  std::optional<std::vector<std::pair<String, int32_t>>> scores;
  std::optional<std::variant<int32_t, String>> either;
  RefPtr<TestCallback> callback;
  bool specifiedFlag = false;
  bool hasSpecifiedFlag = false;  // the "specified" form
  std::optional<int32_t> strictNumber;
  TestInnerDict inner;
};
struct TestRequiredDict {
  String id;
  std::optional<int32_t> extra;
};
struct TestFlattened {  // TestUnmappedBase's members are converted into this struct
  int32_t fromBase = 0;
  int32_t own = 0;
};
struct TestIterOptions {
  int32_t limit = 0;
};

// --- interfaces ---------------------------------------------------------------------------------------------

class TestGlobal final : public RefCounted<TestGlobal>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  String globalName() const { return name_; }
  void setGlobalName(const String& name) { name_ = name; }
  int32_t globalTwice(int32_t x) const { return 2 * x; }
  TestGlobal* selfRef() { return this; }
  int32_t replaceableCounter() const { return 11; }
  static unsigned reportedErrors;

 private:
  String overridden_, trusted_, trustedEmpty_, written_;
  String name_ = String("global");
};

class TestHidden final : public RefCounted<TestHidden>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  int32_t hiddenValue() const { return 99; }
};

class TestBase : public RefCounted<TestBase>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  int32_t baseAttr() const { return 5; }
};

class TestThing : public TestBase {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestThing> create(web::dom::ExecutionContext&, ExceptionState&);
  static RefPtr<TestThing> create(web::dom::ExecutionContext&, const String& name, ExceptionState& es);
  static RefPtr<TestThing> create(web::dom::ExecutionContext&, int32_t id, const String& name);
  ~TestThing() override;
  static int live;

  // attributes
  String name() const { return name_; }
  void setName(const String& v) { name_ = v; }
  int32_t id() const { return id_; }
  double ratio() const { return ratio_; }
  void setRatio(double v) { ratio_ = v; }
  double strictRatio() const { return strictRatio_; }
  void setStrictRatio(double v) { strictRatio_ = v; }
  int32_t enforced() const { return enforced_; }
  void setEnforced(int32_t v) { enforced_ = v; }
  uint8_t clamped() const { return clamped_; }
  void setClamped(uint8_t v) { clamped_ = v; }
  String nullToEmpty() const { return nullToEmpty_; }
  void setNullToEmpty(const String& v) { nullToEmpty_ = v; }
  String cssText() const { return cssText_; }
  void setCssText(const String& v) { cssText_ = v; }
  TestColor color() const { return color_; }
  void setColor(TestColor c) { color_ = c; }
  std::optional<TestColor> optionalColor() const { return optionalColor_; }
  void setOptionalColor(std::optional<TestColor> c) { optionalColor_ = c; }
  String maybeName() const { return maybeName_; }
  void setMaybeName(const String& v) { maybeName_ = v; }
  TestThing* peer() const { return peer_.get(); }
  void setPeer(TestThing* p) { peer_ = p; }
  String usv() const { return usv_; }
  void setUsv(const String& v) { usv_ = v; }
  std::string bytes() const { return bytes_; }
  void setBytes(const std::string& v) { bytes_ = v; }
  int64_t big() const { return big_; }
  void setBig(int64_t v) { big_ = v; }
  uint64_t ubig() const { return ubig_; }
  void setUbig(uint64_t v) { ubig_ = v; }
  std::optional<bool> maybeFlag() const { return maybeFlag_; }
  void setMaybeFlag(std::optional<bool> v) { maybeFlag_ = v; }
  std::optional<int16_t> maybeShort() const { return maybeShort_; }
  void setMaybeShort(std::optional<int16_t> v) { maybeShort_ = v; }
  TestChild& child();
  int32_t replaceable() const { return 3; }
  TestThing& forwarded() { return *this; }
  int32_t lenientSetter() const { return 4; }
  int32_t lenientThis() const { return 6; }
  TestHidden& hidden();
  static int32_t staticCounter() { return staticCounter_; }
  static void setStaticCounter(int32_t v) { staticCounter_ = v; }
  web::dom::EventListener* onping() const { return onping_.get(); }
  void setOnping(RefPtr<web::dom::EventListener> listener) { onping_ = std::move(listener); }
  // A manifest get / set takes over from [Reflect]; the TrustedHTML unions are plain strings.
  String overriddenGetter() const { return "override:" + overridden_; }
  void setOverriddenGetter(const String& v) { overridden_ = v; }
  TestChild& reflectedInterface();
  String trustedString() const { return trusted_; }
  void setTrustedString(const String& v) { trusted_ = v; }
  String trustedEmpty() const { return trustedEmpty_; }
  void setTrustedEmpty(const String& v) { trustedEmpty_ = v; }
  void writeAll(const std::vector<String>& parts) { written_ = String::number(unsigned(parts.size())); }
  String written() const { return written_; }
  int32_t hiddenMember() const { return 1; }
  void setHiddenMember(int32_t) {}
  // [Reflect] storage (an Element-like attribute map).
  const AtomicString& getAttribute(const AtomicString& name) const;
  void setAttribute(const AtomicString& name, const AtomicString& value, ExceptionState&) { attributes_[name] = value; }
  void removeAttribute(const AtomicString& name) { attributes_.erase(name); }

  // mixins and the shared mixin fragment claimed by this module
  int32_t mixinValue() const { return 21; }
  void mixinOp() { ++mixinCalls_; }
  String sharedA() const { return String("A"); }

  // operations
  static String staticHello(const String& who) { return String("hello ") + who; }
  RefPtr<TestChild> makeChild();
  TestThing* self() { return this; }
  String describe(int32_t n) { return String("long:") + String::number(n); }
  String describe(const String& s) { return String("string:") + s; }
  String describe(TestThing& t) { return String("thing:") + t.name(); }
  String describe(const std::vector<int32_t>& list) { return String("sequence:") + String::number(unsigned(list.size())); }
  String describe(const TestDict& d) { return String("dict:") + String::number(d.baseValue); }
  String describe(bool b, int32_t extra) { return String(b ? "bool:true:" : "bool:false:") + String::number(extra); }
  String describe(RefPtr<TestCallback> cb, int32_t extra);
  String pick(std::optional<int32_t> n) { return n ? String("n:") + String::number(*n) : String("none"); }
  String pick(TestThing* t, int32_t n) { return String(t ? "thing:" : "null:") + String::number(n); }
  int32_t sum(const std::vector<int32_t>& values);
  String optionals(std::optional<int32_t> a, const String& b, const TestDict& d);
  String takeDict(const TestDict& d);
  String takeRequired(const TestRequiredDict& d);
  String takeFlattened(const TestFlattened& d);
  TestDict roundTrip(const TestDict& d) { return d; }
  String unionArg(const std::variant<int32_t, String, RefPtr<TestThing>, std::vector<String>, RefPtr<TestCallback>>& u);
  String nullableUnion(const std::optional<std::variant<TestColor, int32_t>>& u);
  std::variant<int32_t, String> unionResult(bool asNumber);
  std::vector<String> sequenceResult() { return {String("a"), String("b")}; }
  std::vector<RefPtr<TestThing>> thingsResult() { return {RefPtr<TestThing>(this), peer_.refPtr()}; }
  std::vector<int32_t> frozenResult() { return {1, 2, 3}; }
  std::vector<std::pair<String, int32_t>> recordArg(const std::vector<std::pair<String, int32_t>>& r);
  std::vector<std::pair<String, String>> usvRecord(const std::vector<std::pair<String, String>>& r) { return r; }
  TestColor enumArg(TestColor c) { return c; }
  String nullableArgs(const std::optional<String>& s, TestThing* t, std::optional<int32_t> n);
  int32_t invokeCallback(RefPtr<TestCallback> cb, int32_t x) { return cb->call(x, String("cb")); }
  String invokeInterface(RefPtr<TestCallbackInterface> cb, int32_t v) { return cb->handle(v); }
  std::vector<String> invokeSequenceCallback(RefPtr<TestSequenceCallback> cb) { return cb->call({1, 2, 3}); }
  void storeCallback(RefPtr<TestVoidCallback> cb) { stored_ = std::move(cb); }
  void fireStored() {
    if (stored_) stored_->call(*this);
  }
  bool invokeRethrowing(RefPtr<TestCallback> cb, ExceptionState& es);
  RefPtr<web::Promise> asyncValue(int32_t x);
  RefPtr<web::Promise> asyncFail(const String& message, ExceptionState& es);
  RefPtr<web::Promise> asyncEnforced(int32_t x);
  RefPtr<web::Promise> asyncThing();
  RefPtr<web::Promise> passPromise(RefPtr<web::Promise> p) { return p; }
  void throwDOM(const String& name, ExceptionState& es);
  void throwType(const String& message, ExceptionState& es) { es.throwTypeError(message); }
  void throwRange(ExceptionState& es) { es.throwRangeError(String("out of range")); }
  web::js::ScriptValue echoAny(const web::js::ScriptValue& v) { return v; }
  web::js::ScriptValue echoObject(const web::js::ScriptValue& v) { return v; }
  Bytes copyBytes(const Bytes& b) { return b; }
  void fillBytes(web::js::ArrayBufferViewRef view, uint8_t value);
  Bytes reverseView(Bytes b);
  uint32_t detach(const Bytes& b) { return static_cast<uint32_t>(b.size()); }
  void unscopableOp() {}
  void ceOp() { ++ceCalls_; }
  void workerOnly() {}
  void secureOnly() {}
  void clampArg(uint8_t v, uint16_t w) { lastClamp_ = String::number(unsigned(v)) + String(",") + String::number(unsigned(w)); }
  String lastClamp() const { return lastClamp_; }

  void traceJS(JSTracer& tracer) const override;

 protected:
  TestThing() { ++live; }

 private:
  String name_ = String("thing");
  String overridden_, trusted_, trustedEmpty_, written_;
  int32_t id_ = 0;
  double ratio_ = 0;
  double strictRatio_ = 0;
  int32_t enforced_ = 0;
  uint8_t clamped_ = 0;
  String nullToEmpty_;
  String cssText_;
  TestColor color_ = TestColor::Red;
  std::optional<TestColor> optionalColor_;
  String maybeName_;
  WrapperRef<TestThing> peer_;
  String usv_;
  std::string bytes_;
  int64_t big_ = 0;
  uint64_t ubig_ = 0;
  std::optional<bool> maybeFlag_;
  std::optional<int16_t> maybeShort_;
  RefPtr<TestChild> child_;
  RefPtr<TestHidden> hidden_;
  RefPtr<TestVoidCallback> stored_;
  RefPtr<web::dom::EventListener> onping_;
  std::map<AtomicString, AtomicString> attributes_;
  int mixinCalls_ = 0;
  int ceCalls_ = 0;
  String lastClamp_;
  static int32_t staticCounter_;
};

class TestChild final : public TestThing {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestChild> create() { return web::adoptRef(new TestChild()); }
  String childOnly() const { return String("child"); }
  int32_t lenientPresent() const { return 12; }  // lenientMissing deliberately has no C++
};

class TestList : public RefCounted<TestList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestList> create(web::dom::ExecutionContext&) { return web::makeRef<TestList>(); }
  uint32_t length() const { return static_cast<uint32_t>(items_.size()); }
  TestThing* item(uint32_t index) const { return index < items_.size() ? items_[index].get() : nullptr; }
  TestThing* namedItem(const AtomicString& name) const;
  std::vector<String> supportedPropertyNames() const;
  void append(TestThing& thing) { items_.push_back(RefPtr<TestThing>(&thing)); }
  void removeLast() {
    if (!items_.empty()) items_.pop_back();
  }

 private:
  std::vector<RefPtr<TestThing>> items_;
};

// A derived legacy platform object: inherits the indexed and named getters and adds an indexed setter.
class TestSubList final : public TestList {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestSubList> create(web::dom::ExecutionContext&) { return web::makeRef<TestSubList>(); }
  void setItem(uint32_t index, TestThing* thing) {
    if (!thing) return;
    if (index == length()) append(*thing);
  }
};

class TestNamedMap final : public RefCounted<TestNamedMap>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestNamedMap> create(web::dom::ExecutionContext&) { return web::makeRef<TestNamedMap>(); }
  int32_t builtIn() const { return 1; }
  String namedItem(const AtomicString& name) const;
  void setNamedItem(const AtomicString& name, const String& value) { values_[name] = value; }
  bool deleteNamedItem(const AtomicString& name) { return values_.erase(name) > 0; }
  std::vector<AtomicString> supportedPropertyNames() const;

 private:
  std::map<AtomicString, String> values_;
};

class TestIndexedSetter final : public RefCounted<TestIndexedSetter>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestIndexedSetter> create(web::dom::ExecutionContext&) { return web::makeRef<TestIndexedSetter>(); }
  uint32_t length() const { return static_cast<uint32_t>(values_.size()); }
  int32_t item(uint32_t index) const { return index < values_.size() ? values_[index] : 0; }
  void setItem(uint32_t index, int32_t value, ExceptionState& es);

 private:
  std::vector<int32_t> values_{10, 20};
};

class TestAllLike final : public RefCounted<TestAllLike>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestAllLike> create(web::dom::ExecutionContext&);
  TestThing* item(const std::optional<String>& name) const;

 private:
  RefPtr<TestThing> only_;
};

class TestPairs final : public RefCounted<TestPairs>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestPairs> create(web::dom::ExecutionContext&) { return web::makeRef<TestPairs>(); }
  void set(const String& key, int32_t value);
  void remove(const String& key);
  size_t pairCount() const { return pairs_.size(); }
  std::pair<String, int32_t> pairAt(size_t i) const { return pairs_[i]; }

 private:
  std::vector<std::pair<String, int32_t>> pairs_;
};

class TestSet final : public RefCounted<TestSet>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestSet> create(web::dom::ExecutionContext&) { return web::makeRef<TestSet>(); }
  std::vector<String> setlikeEntries() const { return entries_; }
  bool setlikeHas(const String& v) const;
  void setlikeAdd(String v);
  bool setlikeDelete(const String& v);
  void setlikeClear() { entries_.clear(); }

 private:
  std::vector<String> entries_;
};

class TestReadonlySet final : public RefCounted<TestReadonlySet>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestReadonlySet> create(web::dom::ExecutionContext&) { return web::makeRef<TestReadonlySet>(); }
  std::vector<int32_t> setlikeEntries() const { return {1, 2, 3}; }
  bool setlikeHas(int32_t v) const { return v >= 1 && v <= 3; }
};

class TestMap final : public RefCounted<TestMap>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestMap> create(web::dom::ExecutionContext&) { return web::makeRef<TestMap>(); }
  std::vector<std::pair<String, int32_t>> maplikeEntries() const { return entries_; }
  std::optional<int32_t> maplikeGet(const String& key) const;
  bool maplikeHas(const String& key) const { return maplikeGet(key).has_value(); }
  void maplikeSet(String key, int32_t value);
  bool maplikeDelete(const String& key);
  void maplikeClear() { entries_.clear(); }

 private:
  std::vector<std::pair<String, int32_t>> entries_;
};

class TestStream final : public RefCounted<TestStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestStream> create(web::dom::ExecutionContext&) { return web::makeRef<TestStream>(); }
  RefPtr<web::js::AsyncIteratorSource> createAsyncIterator(const TestIterOptions& options, ExceptionState& es);
};

class TestStringified final : public RefCounted<TestStringified>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestStringified> create(web::dom::ExecutionContext&, const String& value);
  String toString() const { return String("stringified:") + value_; }

 private:
  String value_;
};

class TestHref final : public RefCounted<TestHref>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestHref> create(web::dom::ExecutionContext&, const String& href);
  String href() const { return href_; }
  void setHref(const String& v) { href_ = v; }

 private:
  String href_;
};

class TestUnforgeable final : public RefCounted<TestUnforgeable>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TestUnforgeable> create(web::dom::ExecutionContext&) { return web::makeRef<TestUnforgeable>(); }
  int32_t locked() const { return 7; }
  int32_t lockedOp() const { return 8; }
};

// Interfaces with only a constructor.
#define GENTEST_SIMPLE(Name)                                                                          \
  class Name final : public RefCounted<Name>, public ScriptWrappable {                               \
    DEFINE_WRAPPERTYPEINFO();                                                                         \
                                                                                                      \
   public:                                                                                            \
    static RefPtr<Name> create(web::dom::ExecutionContext&) { return web::makeRef<Name>(); }         \
  };
GENTEST_SIMPLE(TestAliased)
GENTEST_SIMPLE(TestNamespaced)
GENTEST_SIMPLE(TestWorkerOnly)
GENTEST_SIMPLE(TestSecureOnly)
GENTEST_SIMPLE(TestIsolatedOnly)
#undef GENTEST_SIMPLE

class TestFactoryProduct final : public RefCounted<TestFactoryProduct>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // [LegacyFactoryFunction=TestFactory(...)]: create<FactoryName>.
  static RefPtr<TestFactoryProduct> createTestFactory(web::dom::ExecutionContext&, int32_t size);
  int32_t size() const { return size_; }

 private:
  int32_t size_ = 0;
};

// The [HTMLConstructor] interface's class: never instantiated (dom creates GenericElement for custom element
// names), it only carries the HTMLElement WrapperTypeKey.
class TestHTMLElement final : public web::dom::Element {
  DEFINE_WRAPPERTYPEINFO();

 public:
  TestHTMLElement(web::dom::Document& document, const web::dom::QualifiedName& name) : Element(document, name) {}
};

// The TestNamespace namespace (free functions).
namespace ns {
int32_t twice(int32_t x);
String join(const std::vector<String>& parts, const String& separator);
String version();
}  // namespace ns

}  // namespace gentest
