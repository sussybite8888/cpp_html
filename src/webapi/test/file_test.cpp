// Blob / File / FileList / FileReader (File API §3-§6).
#include "base/event_loop.h"
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/file/blob.h"

using namespace web;
using namespace web::webapi;

namespace {
RefPtr<dom::Document> makeDocument() { return dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/"))); }
}  // namespace

TEST(Blob, PartsTypeAndSlice) {
  auto b = Blob::create({String(StringView(u"abé")), Bytes{1, 2}, Blob::create({String("z")}, {})}, {String("Text/HTML")});
  EXPECT_EQ(b->size(), 2u + 2 + 2 + 1);
  EXPECT_EQ(b->type(), String("text/html"));
  EXPECT_EQ(Blob::create({String("x")}, {String(StringView(u"aé"))})->type(), String(""));
  EXPECT_EQ(Blob::create({String("a\r\nb\rc\nd")}, {String(), EndingType::Native})->size(), 7u);
  EXPECT_EQ(Blob::create({String("a\r\nb")}, {})->size(), 4u);
  EXPECT_EQ(Blob::create({String(StringView(u"\xD800"))}, {})->size(), 3u);
  auto s = Blob::create({String("0123456789")}, {String("a/b")});
  EXPECT_EQ(s->slice(std::nullopt, std::nullopt, std::nullopt)->size(), 10u);
  EXPECT_EQ(s->slice(-3, std::nullopt, std::nullopt)->size(), 3u);
  EXPECT_EQ(s->slice(2, 5, String("X/Y"))->type(), String("x/y"));
  EXPECT_EQ(s->slice(5, 2, std::nullopt)->size(), 0u);
  EXPECT_EQ(s->slice(-100, 100, std::nullopt)->size(), 10u);
  EXPECT_EQ(s->slice(0, std::nullopt, std::nullopt)->type(), String(""));
  EXPECT_EQ(s->slice(3, 5, std::nullopt)->data()->bytes(), (Bytes{'3', '4'}));
}

TEST(Blob, TextArrayBufferAndBytesSettle) {
  auto b = Blob::create({Bytes{0xEF, 0xBB, 0xBF, 'A', 0xFF}}, {});
  RefPtr<Promise> t = b->text();
  ASSERT_TRUE(t->state() == Promise::State::Fulfilled);
  EXPECT_EQ(std::get<String>(t->value()), String(StringView(u"A�")));
  RefPtr<Promise> a = b->arrayBuffer();
  EXPECT_EQ(std::get<Bytes>(a->value()).size(), 5u);
  EXPECT_TRUE(b->bytes()->state() == Promise::State::Fulfilled);
}

TEST(File, NameTypeAndFileList) {
  auto doc = makeDocument();
  ExceptionState es;
  FilePropertyBag bag;
  bag.type = "Text/Plain";
  bag.lastModified = 99;
  auto f = File::create(*doc, {String("abc")}, "dir/name.txt", bag, es);
  EXPECT_EQ(f->name(), String("dir:name.txt"));
  EXPECT_EQ(f->type(), String("text/plain"));
  EXPECT_EQ(f->lastModified(), 99);
  EXPECT_EQ(f->size(), 3u);
  EXPECT_TRUE(f->isFile());
  auto defaulted = File::create(*doc, {}, "x", {}, es);
  EXPECT_GT(defaulted->lastModified(), 1600000000000);
  auto list = FileList::create({f});
  EXPECT_EQ(list->length(), 1u);
  EXPECT_TRUE(list->item(0) == f.get());
  EXPECT_TRUE(list->item(1) == nullptr);
}

namespace {
struct Recorder {
  std::vector<std::string> events;
  void listen(FileReader& r) {
    for (const char* type : {"loadstart", "progress", "load", "abort", "error", "loadend"})
      r.addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>([this, type](dom::Event&) { events.push_back(type); }));
  }
};
}  // namespace

TEST(FileReader, EventSequenceAndResults) {
  auto doc = makeDocument();
  ExceptionState es;
  auto r = FileReader::create(*doc, es);
  Recorder rec;
  rec.listen(*r);
  EXPECT_EQ(r->readyState(), 0);
  r->readAsText(*Blob::create({String(StringView(u"hé"))}, {}), std::nullopt, es);
  EXPECT_EQ(r->readyState(), 1);
  EXPECT_TRUE(r->hasPendingActivity());
  ExceptionState busy;
  r->readAsText(*Blob::create({String("x")}, {}), std::nullopt, busy);
  EXPECT_TRUE(busy.hadException());
  EXPECT_TRUE(busy.code() == DOMExceptionCode::InvalidStateError);
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(r->readyState(), 2);
  EXPECT_FALSE(r->hasPendingActivity());
  ASSERT_TRUE(r->result().has_value());
  EXPECT_EQ(std::get<String>(*r->result()), String(StringView(u"hé")));
  EXPECT_EQ(rec.events, (std::vector<std::string>{"loadstart", "progress", "load", "loadend"}));

  r->readAsDataURL(*Blob::create({String("hi")}, {String("text/plain")}), es);
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(std::get<String>(*r->result()), String("data:text/plain;base64,aGk="));
  r->readAsBinaryString(*Blob::create({Bytes{0xFF, 0x00}}, {}), es);
  doc->eventLoop().runUntilIdle(10);
  {
    String bin = std::get<String>(*r->result());
    ASSERT_EQ(bin.length(), 2u);
    EXPECT_EQ(bin[0], char16_t(0xFF));
    EXPECT_EQ(bin[1], char16_t(0));
  }
  r->readAsArrayBuffer(*Blob::create({String("abc")}, {}), es);
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(std::get<Bytes>(*r->result()).size(), 3u);
  r->readAsText(*Blob::create({Bytes{0xE9}}, {}), String("latin1"), es);
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(std::get<String>(*r->result()), String(StringView(u"é")));
}

TEST(FileReader, AbortAndChunkedProgress) {
  auto doc = makeDocument();
  ExceptionState es;
  auto r = FileReader::create(*doc, es);
  Recorder rec;
  rec.listen(*r);
  r->abort();  // EMPTY: nothing fires
  EXPECT_TRUE(rec.events.empty());
  r->readAsText(*Blob::create({String("x")}, {}), std::nullopt, es);
  r->abort();
  EXPECT_EQ(r->readyState(), 2);
  EXPECT_FALSE(r->result().has_value());
  EXPECT_EQ(rec.events, (std::vector<std::string>{"abort", "loadend"}));
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(rec.events.size(), 2u);  // the aborted read's queued tasks do nothing
  rec.events.clear();
  Bytes big(FileReader::kChunkBytes * 2 + 5, 7);
  r->readAsArrayBuffer(*Blob::create({big}, {}), es);
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(rec.events, (std::vector<std::string>{"loadstart", "progress", "progress", "progress", "load", "loadend"}));
  EXPECT_EQ(std::get<Bytes>(*r->result()).size(), big.size());
}
