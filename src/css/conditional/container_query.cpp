// @container preludes (CSS Conditional 5 §6.1-§6.2): an optional
// <container-name> and a <container-condition> built from the shared
// <media-in-parens> grammar; size features evaluate against ContainerInfo,
// style() through ContainerInfo::styleQuery. scroll-state() queries are
// recognised (needsScrollState) and evaluate false until
// css-cssom-conditional maps them onto ContainerInfo::scrollState.
#include "css/conditional/container_query.h"

#include "base/string_utils.h"
#include "css/parser/parser.h"
#include "css/parser/tokenizer.h"

namespace web::css {

using Node = MediaQuerySet::Node;

namespace {

void scan(const Node& n, uint32_t& axes, bool& style, bool& scroll) {
  if (n.kind == Node::Kind::Feature) {
    StringView f = n.feature.view();
    if (f.size() > 4 && (f.substr(0, 4) == u"min-" || f.substr(0, 4) == u"max-")) f = f.substr(4);
    if (f == u"width") axes |= ContainerQuery::kWidth;
    else if (f == u"height") axes |= ContainerQuery::kHeight;
    else if (f == u"inline-size") axes |= ContainerQuery::kInline;
    else if (f == u"block-size") axes |= ContainerQuery::kBlock;
    else if (f == u"aspect-ratio" || f == u"orientation") axes |= ContainerQuery::kWidth | ContainerQuery::kHeight;
  } else if (n.kind == Node::Kind::Unknown) {
    style |= n.text.startsWithIgnoringASCIICase(u"style(");
    scroll |= n.text.startsWithIgnoringASCIICase(u"scroll-state(");
  }
  for (const Node& k : n.children) scan(k, axes, style, scroll);
}

// style(--name: value) / style(--name) through the container's callback.
class StyleFeatureProbe final : public ParserHandler {
 public:
  AtRuleBlock startAtRule(StringView, TokenRange, bool, bool) override { return AtRuleBlock::Ignore; }
  void endAtRule() override {}
  bool startQualifiedRule(TokenRange, bool) override { return false; }
  void endQualifiedRule() override {}
  void declaration(StringView name, TokenRange value, bool, uint32_t) override {
    result = info->styleQuery && info->styleQuery(AtomicString(name), value);
  }
  const ContainerInfo* info = nullptr;
  bool result = false;
};

bool evaluateUnknown(const Node& n, const ContainerInfo& info) {
  if (!n.text.startsWithIgnoringASCIICase(u"style(") || !info.styleQuery) return false;
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(n.text.view());
  TokenRange r = tokens->range();
  TokenRange args = r.consumeBlock().trimmed();
  if (args.size() == 1 && args.peek().type == TokenType::Ident) return info.styleQuery(AtomicString(args.peek().value), TokenRange());
  StyleFeatureProbe probe;
  probe.info = &info;
  return parseSingleDeclaration(args, probe) && probe.result;
}

}  // namespace

RefPtr<const ContainerQuery> ContainerQuery::parse(TokenRange prelude, const ParserContext&) {
  RefPtr<ContainerQuery> q = adoptRef(new ContainerQuery());
  TokenRange r = prelude.trimmed();
  const Token& first = r.peek();
  // <container-name> = <custom-ident> excluding none, and, not, or (CSS Conditional 5 §6.1).
  if (first.type == TokenType::Ident && !identEquals(first.value, "not")) {
    static const char* const kReserved[] = {"and", "or", "none", "initial", "inherit", "unset", "default"};
    for (const char* k : kReserved)
      if (identEquals(first.value, k)) return nullptr;
    q->name_ = AtomicString(r.consumeIncludingWhitespace().value);
  }
  if (!r.atEnd()) {
    if (!parseMediaCondition(r, q->condition_, true)) return nullptr;
    q->hasCondition_ = true;
    scan(q->condition_, q->axes_, q->needsStyle_, q->needsScrollState_);
  } else if (q->name_.isNull()) {
    return nullptr;
  }
  return q;
}

bool ContainerQuery::evaluate(const ContainerInfo& info) const {
  if (!hasCondition_) return true;
  MediaEnvironment env;
  env.initialFontSizePx = info.fontSizePx;
  auto feature = [&](const Node& n) -> bool {
    StringView f = n.feature.view();
    if (f.size() > 4 && (f.substr(0, 4) == u"min-" || f.substr(0, 4) == u"max-")) f = f.substr(4);
    std::optional<double> actual;
    UnitCategory cat = UnitCategory::Length;
    if (f == u"width") actual = info.width;
    else if (f == u"height") actual = info.height;
    else if (f == u"inline-size") actual = info.inlineSize;
    else if (f == u"block-size") actual = info.blockSize;
    else if (f == u"aspect-ratio" && info.width && info.height && *info.height > 0) actual = *info.width / *info.height, cat = UnitCategory::Number;
    else if (f == u"orientation" && info.width && info.height && n.op == Node::Op::Colon)
      return n.value == (*info.height >= *info.width ? "portrait" : "landscape");
    return actual && matchRangeFeature(n, *actual, cat, env);
  };
  std::function<bool(const Node&)> eval = [&](const Node& n) -> bool {
    switch (n.kind) {
      case Node::Kind::Feature: return feature(n);
      case Node::Kind::Unknown: return evaluateUnknown(n, info);
      case Node::Kind::Not: return !n.children.empty() && !eval(n.children[0]);
      case Node::Kind::And:
        for (const Node& k : n.children)
          if (!eval(k)) return false;
        return true;
      case Node::Kind::Or:
        for (const Node& k : n.children)
          if (eval(k)) return true;
        return false;
    }
    return false;
  };
  return eval(condition_);
}

String ContainerQuery::serialize() const {
  StringBuilder b;
  if (!name_.isNull()) b.append(name_.string());
  if (hasCondition_) {
    if (!b.isEmpty()) b.append(u' ');
    b.append(serializeMediaCondition(condition_));
  }
  return b.releaseString();
}

}  // namespace web::css
