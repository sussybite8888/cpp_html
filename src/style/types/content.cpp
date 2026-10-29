// ContentItem equality and the quote lookup of CSS Content 3 §3.2.
#include "style/types/content.h"

namespace web::style {

bool ContentItem::operator==(const ContentItem& o) const {
  if (kind != o.kind || text != o.text || counterName != o.counterName || counterStyle != o.counterStyle ||
      hasCounterStyle != o.hasCounterStyle)
    return false;
  if (image && o.image) return image == o.image || image->equals(*o.image);
  return !image && !o.image && css::valuesEqual(imageValue.get(), o.imageValue.get());
}

namespace {
const String& emptyQuote() {
  static const String s;
  return s;
}
const String& defaultQuote(size_t depth, bool open) {
  static const String q[4] = {String::fromUtf8("\xE2\x80\x9C"), String::fromUtf8("\xE2\x80\x9D"),
                              String::fromUtf8("\xE2\x80\x98"), String::fromUtf8("\xE2\x80\x99")};
  return q[(depth == 0 ? 0 : 2) + (open ? 0 : 1)];
}
}  // namespace

const String& QuotesData::open(size_t depth) const {
  if (mode == Mode::None) return emptyQuote();
  if (mode == Mode::Auto || pairs.empty()) return defaultQuote(depth, true);
  return pairs[depth < pairs.size() ? depth : pairs.size() - 1].first;
}

const String& QuotesData::close(size_t depth) const {
  if (mode == Mode::None) return emptyQuote();
  if (mode == Mode::Auto || pairs.empty()) return defaultQuote(depth, false);
  return pairs[depth < pairs.size() ? depth : pairs.size() - 1].second;
}

}  // namespace web::style

#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"

namespace web::style {

ListStyleType listStyleTypeFromValue(const css::CSSValue& v) {
  switch (v.kind()) {
    case css::CSSValue::Kind::String: return ListStyleType::fromString(v.to<css::CSSStringValue>().value());
    case css::CSSValue::Kind::CustomIdent: return ListStyleType::counterStyle(v.to<css::CSSCustomIdentValue>().value());
    case css::CSSValue::Kind::Function:
      if (v.to<css::CSSFunctionValue>().name() == css::FunctionName::Symbols) return ListStyleType::symbols(v.cssText());
      break;
    case css::CSSValue::Kind::Keyword: {
      css::Keyword k = v.to<css::CSSKeywordValue>().keyword();
      if (k == css::Keyword::None) return ListStyleType::none();
      return ListStyleType::counterStyle(AtomicString(v.cssText()));   // a predefined counter style (disc, decimal, ...)
    }
    default: break;
  }
  return ListStyleType::counterStyle("disc");
}

RefPtr<const css::CSSValue> listStyleTypeValue(const ListStyleType& t) {
  switch (t.kind) {
    case ListStyleType::Kind::None: return css::CSSKeywordValue::get(css::Keyword::None);
    case ListStyleType::Kind::String: return css::CSSStringValue::create(t.string);
    case ListStyleType::Kind::Symbols: {
      RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(t.string.view());
      css::ParserContext ctx;
      ctx.mode = css::ParserMode::UserAgent;
      if (RefPtr<const css::CSSValue> v = css::parseLonghandValue(css::PropertyId::ListStyleType, tokens->range(), ctx))
        return v;
      return css::CSSKeywordValue::get(css::Keyword::None);
    }
    case ListStyleType::Kind::CounterStyle: {
      css::Keyword k = css::keywordFromName(t.name.view());
      if (k != css::Keyword::Invalid) return css::CSSKeywordValue::get(k);   // predefined styles stay keywords
      return css::CSSCustomIdentValue::create(t.name);
    }
  }
  return css::CSSKeywordValue::get(css::Keyword::None);
}

namespace {

RefPtr<const css::CSSValue> itemValue(const ContentItem& it) {
  using K = ContentItem::Kind;
  switch (it.kind) {
    case K::Text: return css::CSSStringValue::create(it.text);
    case K::OpenQuote: return css::CSSKeywordValue::get(css::Keyword::OpenQuote);
    case K::CloseQuote: return css::CSSKeywordValue::get(css::Keyword::CloseQuote);
    case K::NoOpenQuote: return css::CSSKeywordValue::get(css::Keyword::NoOpenQuote);
    case K::NoCloseQuote: return css::CSSKeywordValue::get(css::Keyword::NoCloseQuote);
    case K::Image: return it.image ? it.image->computedValue() : it.imageValue;
    case K::Counter:
    case K::Counters: {
      css::CSSValueVector args{css::CSSCustomIdentValue::create(it.counterName)};
      if (it.kind == K::Counters) args.push_back(css::CSSStringValue::create(it.text));
      if (it.hasCounterStyle) args.push_back(listStyleTypeValue(it.counterStyle));
      return css::CSSFunctionValue::create(it.kind == K::Counters ? css::FunctionName::Counters : css::FunctionName::Counter,
                                           std::move(args));
    }
  }
  return css::CSSKeywordValue::get(css::Keyword::None);
}

RefPtr<const css::CSSValue> itemsValue(const std::vector<ContentItem>& items) {
  css::CSSValueVector out;
  for (const ContentItem& it : items)
    if (RefPtr<const css::CSSValue> v = itemValue(it)) out.push_back(v);
  if (out.size() == 1) return out[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(out));
}

}  // namespace

RefPtr<const css::CSSValue> contentValue(const ContentData& d) {
  if (d.mode == ContentData::Mode::Normal) return css::CSSKeywordValue::get(css::Keyword::Normal);
  if (d.mode == ContentData::Mode::None) return css::CSSKeywordValue::get(css::Keyword::None);
  RefPtr<const css::CSSValue> list = itemsValue(d.items);
  if (!d.hasAlt) return list;
  return css::CSSValueList::create(css::CSSValueList::Separator::Slash, {list, itemsValue(d.altItems)});
}

}  // namespace web::style
