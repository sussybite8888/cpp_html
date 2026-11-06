// Behaviour of the generator test classes (test_classes.h, test_extra.h).
#include "test_classes.h"

#include <algorithm>

#include "test_extra.h"
#include "url/url.h"

namespace gentest {

unsigned TestGlobal::reportedErrors = 0;
int TestThing::live = 0;
int32_t TestThing::staticCounter_ = 0;

RefPtr<TestThing> TestThing::create(web::dom::ExecutionContext&, ExceptionState&) {
  return web::adoptRef(new TestThing());
}

RefPtr<TestThing> TestThing::create(web::dom::ExecutionContext&, const String& name, ExceptionState& es) {
  if (name == "throw") {
    es.throwDOMException(web::DOMExceptionCode::SyntaxError, String("bad name"));
    return nullptr;
  }
  RefPtr<TestThing> t = web::adoptRef(new TestThing());
  t->name_ = name;
  return t;
}

RefPtr<TestThing> TestThing::create(web::dom::ExecutionContext&, int32_t id, const String& name) {
  RefPtr<TestThing> t = web::adoptRef(new TestThing());
  t->id_ = id;
  t->name_ = name;
  return t;
}

TestThing::~TestThing() { --live; }

TestChild& TestThing::reflectedInterface() { return child(); }
TestChild& TestThing::child() {
  if (!child_) child_ = TestChild::create();
  return *child_;
}

TestHidden& TestThing::hidden() {
  if (!hidden_) hidden_ = web::makeRef<TestHidden>();
  return *hidden_;
}

const AtomicString& TestThing::getAttribute(const AtomicString& name) const {
  static const AtomicString null;
  auto it = attributes_.find(name);
  return it == attributes_.end() ? null : it->second;
}

RefPtr<TestChild> TestThing::makeChild() { return TestChild::create(); }

String TestThing::describe(RefPtr<TestCallback> cb, int32_t extra) {
  return String("callback:") + String::number(cb->call(extra, String("d")));
}

int32_t TestThing::sum(const std::vector<int32_t>& values) {
  int32_t total = 0;
  for (int32_t v : values) total += v;
  return total;
}

String TestThing::optionals(std::optional<int32_t> a, const String& b, const TestDict& d) {
  return (a ? String::number(*a) : String("absent")) + String("|") + b + String("|") + String::number(d.baseValue);
}

String TestThing::takeDict(const TestDict& d) {
  // A compact, order-stable description of every member form (js.md section 6).
  String out = String("base=") + String::number(d.baseValue);
  out = out + String(";baseOnly=") + (d.baseOnly ? *d.baseOnly : String("-"));
  out = out + String(";flag=") + String(d.flag ? "true" : "false");
  out = out + String(";label=") + (d.label ? *d.label : String("null"));
  out = out + String(";count=") + (d.count ? String::number(unsigned(*d.count)) : String("-"));
  out = out + String(";numbers=") + (d.numbers ? String::number(unsigned(d.numbers->size())) : String("-"));
  const char* colors[] = {"red", "green", "dark-blue", ""};
  out = out + String(";color=") + String(colors[static_cast<int>(d.color)]);
  out = out + String(";thing=") + (d.thing ? d.thing->name() : String("-"));
  out = out + String(";scores=") + (d.scores ? String::number(unsigned(d.scores->size())) : String("-"));
  if (!d.either) out = out + String(";either=-");
  else if (d.either->index() == 0) out = out + String(";either=long:") + String::number(std::get<0>(*d.either));
  else out = out + String(";either=string:") + std::get<1>(*d.either);
  out = out + String(";callback=") + String(d.callback ? "yes" : "-");
  out = out + String(";specified=") + String(d.hasSpecifiedFlag ? (d.specifiedFlag ? "true" : "false") : "-");
  out = out + String(";strict=") + (d.strictNumber ? String::number(*d.strictNumber) : String("-"));
  out = out + String(";inner=") + d.inner.note;
  return out;
}

String TestThing::takeRequired(const TestRequiredDict& d) {
  return d.id + String(":") + (d.extra ? String::number(*d.extra) : String("-"));
}

String TestThing::takeFlattened(const TestFlattened& d) {
  return String::number(d.fromBase) + String(",") + String::number(d.own);
}

String TestThing::unionArg(
    const std::variant<int32_t, String, RefPtr<TestThing>, std::vector<String>, RefPtr<TestCallback>>& u) {
  switch (u.index()) {
    case 0: return String("long:") + String::number(std::get<0>(u));
    case 1: return String("string:") + std::get<1>(u);
    case 2: return String("thing:") + std::get<2>(u)->name();
    case 3: return String("sequence:") + String::number(unsigned(std::get<3>(u).size()));
    default: return String("callback:") + String::number(std::get<4>(u)->call(1, String("u")));
  }
}

String TestThing::nullableUnion(const std::optional<std::variant<TestColor, int32_t>>& u) {
  if (!u) return String("null");
  if (u->index() == 0) return String("color:") + String::number(static_cast<int>(std::get<0>(*u)));
  return String("long:") + String::number(std::get<1>(*u));
}

std::variant<int32_t, String> TestThing::unionResult(bool asNumber) {
  if (asNumber) return int32_t(42);
  return String("forty-two");
}

std::vector<std::pair<String, int32_t>> TestThing::recordArg(const std::vector<std::pair<String, int32_t>>& r) {
  std::vector<std::pair<String, int32_t>> out;
  for (const auto& [k, v] : r) out.emplace_back(k + String("!"), v * 2);
  return out;
}

String TestThing::nullableArgs(const std::optional<String>& s, TestThing* t, std::optional<int32_t> n) {
  return (s ? *s : String("null")) + String(",") + (t ? t->name() : String("null")) + String(",") +
         (n ? String::number(*n) : String("null"));
}

bool TestThing::invokeRethrowing(RefPtr<TestCallback> cb, ExceptionState& es) {
  cb->call(1, String("rethrow"), es);
  return !es.hadException();
}

RefPtr<web::Promise> TestThing::asyncValue(int32_t x) { return web::Promise::resolved(web::PromiseValue(double(x) * 2)); }

RefPtr<web::Promise> TestThing::asyncFail(const String& message, ExceptionState& es) {
  es.throwDOMException(web::DOMExceptionCode::InvalidStateError, message);
  return nullptr;
}

RefPtr<web::Promise> TestThing::asyncEnforced(int32_t x) { return web::Promise::resolved(web::PromiseValue(double(x))); }

RefPtr<web::Promise> TestThing::asyncThing() {
  RefPtr<web::Promise> p = web::Promise::create();
  p->resolve(web::PromiseValue(web::WrappableRef::of(this)));
  return p;
}

void TestThing::throwDOM(const String& name, ExceptionState& es) {
  for (int c = 1; c <= static_cast<int>(web::DOMExceptionCode::DataCloneError); ++c) {
    auto code = static_cast<web::DOMExceptionCode>(c);
    if (name == web::domExceptionName(code)) {
      es.throwDOMException(code, String("thrown ") + name);
      return;
    }
  }
  es.throwDOMException(web::DOMExceptionCode::NotFoundError, String("unknown name"));
}

void TestThing::fillBytes(web::js::ArrayBufferViewRef view, uint8_t value) {
  std::fill(view.bytes.begin(), view.bytes.end(), value);
}

Bytes TestThing::reverseView(Bytes b) {
  std::reverse(b.begin(), b.end());
  return b;
}

void TestThing::traceJS(JSTracer& tracer) const {
  tracer.trace(peer_);
  if (stored_) stored_->traceJS(tracer);
  if (onping_) onping_->traceJS(tracer);
}

TestThing* TestList::namedItem(const AtomicString& name) const {
  for (const auto& t : items_)
    if (t->name() == name.string()) return t.get();
  return nullptr;
}

std::vector<String> TestList::supportedPropertyNames() const {
  std::vector<String> out;
  for (const auto& t : items_) out.push_back(t->name());
  return out;
}

String TestNamedMap::namedItem(const AtomicString& name) const {
  auto it = values_.find(name);
  return it == values_.end() ? String() : it->second;
}

std::vector<AtomicString> TestNamedMap::supportedPropertyNames() const {
  std::vector<AtomicString> out;
  for (const auto& [k, v] : values_) out.push_back(k);
  return out;
}

void TestIndexedSetter::setItem(uint32_t index, int32_t value, ExceptionState& es) {
  if (index > values_.size()) {
    es.throwDOMException(web::DOMExceptionCode::IndexSizeError, String("index too large"));
    return;
  }
  if (index == values_.size()) values_.push_back(value);
  else values_[index] = value;
}

RefPtr<TestAllLike> TestAllLike::create(web::dom::ExecutionContext& context) {
  RefPtr<TestAllLike> all = web::makeRef<TestAllLike>();
  ExceptionState es;
  all->only_ = TestThing::create(context, String("only"), es);
  return all;
}

TestThing* TestAllLike::item(const std::optional<String>& name) const {
  if (!name || *name != only_->name()) return nullptr;
  return only_.get();
}

void TestPairs::set(const String& key, int32_t value) {
  for (auto& p : pairs_) {
    if (p.first == key) {
      p.second = value;
      return;
    }
  }
  pairs_.emplace_back(key, value);
}

void TestPairs::remove(const String& key) {
  pairs_.erase(std::remove_if(pairs_.begin(), pairs_.end(), [&](const auto& p) { return p.first == key; }), pairs_.end());
}

bool TestSet::setlikeHas(const String& v) const { return std::find(entries_.begin(), entries_.end(), v) != entries_.end(); }

void TestSet::setlikeAdd(String v) {
  if (!setlikeHas(v)) entries_.push_back(std::move(v));
}

bool TestSet::setlikeDelete(const String& v) {
  auto it = std::find(entries_.begin(), entries_.end(), v);
  if (it == entries_.end()) return false;
  entries_.erase(it);
  return true;
}

std::optional<int32_t> TestMap::maplikeGet(const String& key) const {
  for (const auto& [k, v] : entries_)
    if (k == key) return v;
  return std::nullopt;
}

void TestMap::maplikeSet(String key, int32_t value) {
  for (auto& [k, v] : entries_) {
    if (k == key) {
      v = value;
      return;
    }
  }
  entries_.emplace_back(std::move(key), value);
}

bool TestMap::maplikeDelete(const String& key) {
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    if (it->first == key) {
      entries_.erase(it);
      return true;
    }
  }
  return false;
}

namespace {
// Yields 1..limit, then ends (resolving with PromiseNull).
class CountingSource final : public web::js::AsyncIteratorSource {
 public:
  explicit CountingSource(int32_t limit) : limit_(limit) {}
  RefPtr<web::Promise> next() override {
    if (next_ > limit_ || closed_) return web::Promise::resolved(web::PromiseValue(web::PromiseNull()));
    return web::Promise::resolved(web::PromiseValue(double(next_++)));
  }
  RefPtr<web::Promise> returnSteps(web::JSValueSlot) override {
    closed_ = true;
    return web::Promise::resolved(web::PromiseValue());
  }

 private:
  int32_t limit_;
  int32_t next_ = 1;
  bool closed_ = false;
};
}  // namespace

RefPtr<web::js::AsyncIteratorSource> TestStream::createAsyncIterator(const TestIterOptions& options, ExceptionState& es) {
  if (options.limit < 0) {
    es.throwRangeError(String("negative limit"));
    return nullptr;
  }
  return web::adoptRef(new CountingSource(options.limit));
}

RefPtr<TestStringified> TestStringified::create(web::dom::ExecutionContext&, const String& value) {
  RefPtr<TestStringified> s = web::makeRef<TestStringified>();
  s->value_ = value;
  return s;
}

RefPtr<TestHref> TestHref::create(web::dom::ExecutionContext&, const String& href) {
  RefPtr<TestHref> h = web::makeRef<TestHref>();
  h->href_ = href;
  return h;
}

RefPtr<TestFactoryProduct> TestFactoryProduct::createTestFactory(web::dom::ExecutionContext&, int32_t size) {
  RefPtr<TestFactoryProduct> p = web::makeRef<TestFactoryProduct>();
  p->size_ = size;
  return p;
}

namespace ns {
int32_t twice(int32_t x) { return 2 * x; }
String join(const std::vector<String>& parts, const String& separator) {
  String out = String("");
  for (size_t i = 0; i < parts.size(); ++i) out = out + (i ? separator : String("")) + parts[i];
  return out;
}
String version() { return String("1.0"); }
}  // namespace ns

namespace extra {
String partialAttr(TestThing& thing) { return String("partial:") + thing.name(); }
int32_t partialOp(TestThing&, int32_t x) { return x + 100; }
ExtraEnum extraEnum(TestThing&, ExtraEnum e) { return e == ExtraEnum::One ? ExtraEnum::Two : ExtraEnum::One; }
String sharedB(const TestThing&) { return String("B"); }
int32_t globalMixinOp(web::dom::ExecutionContext&, int32_t x) { return x * 10; }
String contextUrl(web::dom::ExecutionContext& context) { return String::fromUtf8(context.url().serialize()); }
}  // namespace extra

}  // namespace gentest
