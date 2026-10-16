#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/tree_builder.h"
#include "html/serializer.h"

using namespace web;
using namespace web::html;

TEST(HtmlParser, ParsesSimpleDocument) {
  RefPtr<dom::Document> doc = parseHTMLString(u"<!DOCTYPE html><html><head><title>T</title></head><body class=x><p>Hello <b>bold</b></p><p>Two</body></html>",
                                              url::URL::parse(std::string_view("about:blank")));
  EXPECT_FALSE(doc->inQuirksMode());
  EXPECT_EQ(doc->title(), String("T"));
  ASSERT_TRUE(doc->body() != nullptr);
  EXPECT_EQ(doc->body()->className(), String("x"));
  EXPECT_EQ(doc->body()->childElementCount(), 2u);
  EXPECT_EQ(innerHTML(*doc->body()), String("<p>Hello <b>bold</b></p><p>Two</p>"));
  EXPECT_TRUE(doc->body()->firstElementChild()->isHTMLElement());
  EXPECT_TRUE(static_cast<HTMLElement*>(doc->body()->firstElementChild()) != nullptr);
}

TEST(HtmlParser, QuirksAndEntities) {
  RefPtr<dom::Document> doc = parseHTMLString(u"<p>a &amp; b &lt;c&gt; &copy &#169; &#x41;</p>", url::URL::parse(std::string_view("about:blank")));
  EXPECT_TRUE(doc->inQuirksMode());
  EXPECT_EQ(doc->body()->textContent(), String(u"a & b <c> © © A"));
  uint32_t first = 0, second = 0;
  EXPECT_EQ(Tokenizer::matchNamedEntity(u"amp;x", first, second), 4u);
  EXPECT_EQ(first, static_cast<uint32_t>('&'));
  EXPECT_EQ(Tokenizer::matchNamedEntity(u"notin;", first, second), 6u);
  EXPECT_EQ(first, 0x2209u);
}

TEST(HtmlParser, FragmentsAndSerialization) {
  RefPtr<dom::Document> doc = parseHTMLString(u"<div id=d></div>", url::URL::parse(std::string_view("about:blank")));
  dom::Element* div = doc->getElementById(AtomicString("d"));
  ASSERT_TRUE(div != nullptr);
  ExceptionState es;
  setInnerHTML(*div, "<span title='a\"b'>x &amp; y</span><br>", es);
  EXPECT_EQ(div->childCount(), 2u);
  EXPECT_EQ(innerHTML(*div), String("<span title=\"a&quot;b\">x &amp; y</span><br>"));
  EXPECT_EQ(outerHTML(*div), String("<div id=\"d\"><span title=\"a&quot;b\">x &amp; y</span><br></div>"));
  insertAdjacentHTML(*div, "afterbegin", "<i>first</i>", es);
  EXPECT_EQ(div->firstChild()->nodeName(), String("I"));
  String dump = dumpTreeForTests(*doc);
  EXPECT_TRUE(dump.startsWith(u"| <html>"));
}

TEST(HtmlParser, EncodingSniffing) {
  std::string html = "<html><head><meta charset=\"iso-8859-2\"></head><body>x</body></html>";
  auto enc = prescanForEncoding(asBytes(html));
  ASSERT_TRUE(enc.has_value());
  EXPECT_EQ(*enc, encoding::EncodingId::Iso88592);
  const uint8_t bom[] = {0xEF, 0xBB, 0xBF, '<', 'p', '>'};
  EXPECT_EQ(sniffEncoding(ByteSpan(bom, 6), std::nullopt, false).encoding, encoding::EncodingId::Utf8);
  EXPECT_EQ(sniffEncoding(asBytes("<p>plain"), std::nullopt, false).encoding, encoding::EncodingId::Windows1252);
}
