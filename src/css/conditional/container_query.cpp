// @container preludes (CSS Conditional 5 §6.1-§6.4): an optional <container-name> and a <container-condition>
// built from the shared <media-in-parens> grammar. Size features evaluate against ContainerInfo (a feature the
// container does not contain is unknown, §6.2), style() queries through ContainerInfo::styleQuery (custom
// properties only, as in Chrome 155) and scroll-state() queries against ContainerInfo::scrollState (§6.4 with the
// logical-to-physical mapping of the container's writing mode and direction).
#include "css/conditional/container_query.h"

#include "base/string_utils.h"
#include "css/parser/parser.h"
#include "css/parser/tokenizer.h"

namespace web::css {

using Node = MediaQuerySet::Node;
using Op = Node::Op;

namespace {

bool isIdent(const Token& t, std::string_view lower) { return t.type == TokenType::Ident && identEquals(t.value, lower); }

StringView stripMinMax(StringView f) {
  if (f.size() > 4 && (f.substr(0, 4) == u"min-" || f.substr(0, 4) == u"max-")) f = f.substr(4);
  return f;
}

void scan(const Node& n, uint32_t& axes, bool& style, bool& scroll) {
  if (n.kind == Node::Kind::Feature) {
    StringView f = stripMinMax(n.feature.view());
    if (f == u"width") axes |= ContainerQuery::kWidth;
    else if (f == u"height") axes |= ContainerQuery::kHeight;
    else if (f == u"inline-size") axes |= ContainerQuery::kInline;
    else if (f == u"block-size") axes |= ContainerQuery::kBlock;
    else if (f == u"aspect-ratio" || f == u"orientation") axes |= ContainerQuery::kWidth | ContainerQuery::kHeight;
  } else if (n.kind == Node::Kind::Function) {
    if (n.feature == "style") style = true;
    else scroll = true;
    return;   // the leaves of a function are not size features
  }
  for (const Node& k : n.children) scan(k, axes, style, scroll);
}

// A container size feature (Conditional 5 §6.2): width, height, inline-size, block-size, aspect-ratio, orientation.
// Anything else in `( )` is <general-enclosed> (unknown, serialized as written).
bool parseSizeFeature(TokenRange inside, Node& n) {
  if (!parseMediaFeature(inside, n)) return false;
  StringView f = stripMinMax(n.feature.view());
  if (f == u"width" || f == u"height" || f == u"inline-size" || f == u"block-size")
    return mediaFeatureFits(n, MediaFeatureKind::Length, true, true);
  if (f == u"aspect-ratio") return mediaFeatureFits(n, MediaFeatureKind::Ratio, true, true);
  if (f == u"orientation") return n.feature == "orientation" && mediaFeatureFits(n, MediaFeatureKind::Discrete, false, false);
  return false;
}

// --- style() (§6.3) -------------------------------------------------------------------------

// <style-feature> = <declaration> without the `!important` (the flag is discarded): a custom property name, ':' and
// its value, or just the name (a boolean test). Other properties parse but never match (Chrome 155).
bool parseStyleFeature(TokenRange inside, Node& n) {
  inside = inside.trimmed();
  const Token& name = inside.peek();
  if (name.type != TokenType::Ident) return false;
  n.kind = Node::Kind::Feature;
  bool custom = name.value.size() > 2 && name.value[0] == '-' && name.value[1] == '-';
  n.feature = AtomicString(custom ? String(name.value) : String(name.value).toLowerASCII());
  inside.consumeIncludingWhitespace();
  if (inside.atEnd()) return true;
  if (inside.peek().type != TokenType::Colon) return false;
  inside.consume();
  inside.consumeWhitespace();
  // Drop a trailing `!important`; the value must not contain a top-level ';'.
  const Token* begin = inside.begin();
  const Token* end = inside.end();
  const Token* last = end;
  while (last != begin && (last - 1)->type == TokenType::Whitespace) --last;
  if (last - begin >= 2 && (last - 1)->type == TokenType::Ident && identEquals((last - 1)->value, "important")) {
    const Token* bang = last - 1;
    while (bang != begin && (bang - 1)->type == TokenType::Whitespace) --bang;
    if (bang != begin && (bang - 1)->isDelim('!')) end = bang - 1;
  }
  TokenRange value(inside.base(), begin, end);
  for (TokenRange it = value; !it.atEnd();) {
    if (it.peek().type == TokenType::Semicolon) return false;
    it.consumeComponentValue();
  }
  value = value.trimmed();
  if (value.atEnd()) return false;
  n.op = Op::Colon;
  n.value = value.serialize();
  return true;
}

// --- scroll-state() (§6.4) -------------------------------------------------------------------

enum Feature : uint8_t { kStuck, kSnapped, kScrollable, kScrolled, kNone };

Feature scrollFeature(const AtomicString& name) {
  if (name == "stuck") return kStuck;
  if (name == "snapped") return kSnapped;
  if (name == "scrollable") return kScrollable;
  if (name == "scrolled") return kScrolled;
  return kNone;
}

bool validScrollValue(Feature f, const String& v) {
  static const char* const kEdges[] = {"top", "right", "bottom", "left", "block-start", "block-end", "inline-start", "inline-end"};
  auto in = [&](std::initializer_list<const char*> l) {
    for (const char* k : l)
      if (v == k) return true;
    return false;
  };
  switch (f) {
    case kStuck: case kScrolled:
      if (v == "none") return true;
      for (const char* e : kEdges)
        if (v == e) return true;
      return f == kScrolled ? in({"x", "y", "block", "inline"}) : false;
    case kSnapped: return in({"none", "x", "y", "block", "inline", "both"});
    case kScrollable: return in({"none", "top", "right", "bottom", "left", "x", "y", "block", "inline", "block-start", "block-end", "inline-start", "inline-end"});
    case kNone: break;
  }
  return false;
}

bool parseScrollFeature(TokenRange inside, Node& n) {
  inside = inside.trimmed();
  const Token& name = inside.peek();
  if (name.type != TokenType::Ident) return false;
  n.kind = Node::Kind::Feature;
  n.feature = AtomicString(String(name.value).toLowerASCII());
  Feature f = scrollFeature(n.feature);
  if (f == kNone) return false;
  inside.consumeIncludingWhitespace();
  if (inside.atEnd()) return true;   // boolean context: any value but none
  if (inside.peek().type != TokenType::Colon) return false;
  inside.consume();
  inside.consumeWhitespace();
  const Token& v = inside.consumeIncludingWhitespace();
  if (v.type != TokenType::Ident || !inside.atEnd()) return false;
  n.op = Op::Colon;
  n.value = String(v.value).toLowerASCII();
  return validScrollValue(f, n.value);
}

// style( <style-query> ) and scroll-state( <scroll-state-query> ): the inside is a feature or a condition.
bool parseFunction(TokenRange whole, Node& out) {
  const Token& fn = whole.peek();
  bool isStyle = identEquals(fn.value, "style");
  bool isScroll = identEquals(fn.value, "scroll-state");
  if (!isStyle && !isScroll) return false;
  TokenRange args = whole.consumeBlock().trimmed();
  ConditionLeaves leaves;
  leaves.feature = isStyle ? parseStyleFeature : parseScrollFeature;
  Node inner;
  const Token& first = args.peek();
  if (first.type == TokenType::LeftParen || first.type == TokenType::Function || isIdent(first, "not")) {
    if (!parseMediaCondition(args, inner, true, leaves)) return false;
  } else if (!leaves.feature(args, inner)) {
    return false;
  }
  out = Node();
  out.kind = Node::Kind::Function;
  out.feature = AtomicString(isStyle ? "style" : "scroll-state");
  out.children.push_back(std::move(inner));
  return true;
}

// Logical scroll-state values to physical edge bits (§6.4: block/inline follow writing-mode and direction).
uint8_t logicalEdge(const String& v, const ContainerInfo& info) {
  using E = ContainerInfo;
  bool rtl = info.direction == gfx::TextDirection::Rtl;
  gfx::WritingMode wm = info.writingMode;
  bool vertical = gfx::isVertical(wm);
  // The physical side of block-start and inline-start.
  uint8_t blockStart, blockEnd, inlineStart, inlineEnd;
  if (!vertical) {
    blockStart = E::kTop, blockEnd = E::kBottom;
    inlineStart = rtl ? E::kRight : E::kLeft, inlineEnd = rtl ? E::kLeft : E::kRight;
  } else {
    bool blockFromRight = wm == gfx::WritingMode::VerticalRl || wm == gfx::WritingMode::SidewaysRl;
    blockStart = blockFromRight ? E::kRight : E::kLeft, blockEnd = blockFromRight ? E::kLeft : E::kRight;
    bool sidewaysLr = wm == gfx::WritingMode::SidewaysLr;
    bool startTop = (!rtl) != sidewaysLr;
    inlineStart = startTop ? E::kTop : E::kBottom, inlineEnd = startTop ? E::kBottom : E::kTop;
  }
  if (v == "block-start") return blockStart;
  if (v == "block-end") return blockEnd;
  if (v == "inline-start") return inlineStart;
  if (v == "inline-end") return inlineEnd;
  if (v == "block") return blockStart | blockEnd;
  if (v == "inline") return inlineStart | inlineEnd;
  if (v == "top") return E::kTop;
  if (v == "right") return E::kRight;
  if (v == "bottom") return E::kBottom;
  if (v == "left") return E::kLeft;
  if (v == "x") return E::kLeft | E::kRight;
  if (v == "y") return E::kTop | E::kBottom;
  return 0;
}

Tri evalScrollFeature(const Node& n, const ContainerInfo& info) {
  using E = ContainerInfo;
  Feature f = scrollFeature(n.feature);
  const E::ScrollState& s = info.scrollState;
  if (f == kSnapped) {
    uint8_t axes = s.snappedAxes;
    if (n.op == Op::Boolean) return axes ? Tri::True : Tri::False;
    const String& v = n.value;
    if (v == "none") return axes == 0 ? Tri::True : Tri::False;
    if (v == "both") return axes == (E::kSnapX | E::kSnapY) ? Tri::True : Tri::False;
    bool vertical = gfx::isVertical(info.writingMode);
    uint8_t want = v == "x" ? E::kSnapX : v == "y" ? E::kSnapY : v == "block" ? (vertical ? E::kSnapX : E::kSnapY)
                                                                        : (vertical ? E::kSnapY : E::kSnapX);
    return (axes & want) ? Tri::True : Tri::False;
  }
  uint8_t mask = f == kStuck ? s.stuckEdges : f == kScrollable ? s.scrollableEdges : s.scrolledDirection;
  if (n.op == Op::Boolean) return mask ? Tri::True : Tri::False;
  if (n.value == "none") return mask == 0 ? Tri::True : Tri::False;
  // A pair value (x, y, block, inline) matches when the container has either of its two edges.
  return (mask & logicalEdge(n.value, info)) ? Tri::True : Tri::False;
}

}  // namespace

RefPtr<const ContainerQuery> ContainerQuery::parse(TokenRange prelude, const ParserContext&) {
  RefPtr<ContainerQuery> q = adoptRef(new ContainerQuery());
  TokenRange r = prelude.trimmed();
  const Token& first = r.peek();
  // <container-name> = <custom-ident> excluding none, and, not, or (CSS Conditional 5 §6.1).
  static const char* const kReserved[] = {"and", "or", "none", "initial", "inherit", "unset", "default", "revert", "revert-layer"};
  if (first.type == TokenType::Ident && !identEquals(first.value, "not")) {
    for (const char* k : kReserved)
      if (identEquals(first.value, k)) return nullptr;
    q->names_.push_back(AtomicString(r.consumeIncludingWhitespace().value));
    // Chrome 155 takes a comma-separated name list in front of the condition.
    while (r.peek().type == TokenType::Comma && r.peek(1).type != TokenType::EndOfFile) {
      r.consume();
      r.consumeWhitespace();
      const Token& more = r.peek();
      if (more.type != TokenType::Ident) return nullptr;
      for (const char* k : kReserved)
        if (identEquals(more.value, k)) return nullptr;
      q->names_.push_back(AtomicString(r.consumeIncludingWhitespace().value));
    }
    q->name_ = q->names_[0];
  }
  if (!r.atEnd()) {
    ConditionLeaves leaves;
    leaves.feature = parseSizeFeature;
    leaves.function = parseFunction;
    if (!parseMediaCondition(r, q->condition_, true, leaves)) return nullptr;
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
  env.rootFontSizePx = info.rootFontSizePx;
  env.viewportWidth = info.viewportWidth;
  env.viewportHeight = info.viewportHeight;
  // Conditional 5 §6.2: a size feature of an axis the container does not contain is unknown.
  auto size = [&](const Node& n) -> Tri {
    StringView f = stripMinMax(n.feature.view());
    std::optional<double> actual;
    UnitCategory cat = UnitCategory::Length;
    if (f == u"width") actual = info.width;
    else if (f == u"height") actual = info.height;
    else if (f == u"inline-size") actual = info.inlineSize;
    else if (f == u"block-size") actual = info.blockSize;
    else if (f == u"aspect-ratio") {
      if (info.width && info.height) actual = *info.height > 0 ? *info.width / *info.height : INFINITY;
      cat = UnitCategory::Number;
    } else if (f == u"orientation") {
      if (!info.width || !info.height) return Tri::Unknown;
      if (n.op == Op::Boolean) return Tri::True;
      if (n.op != Op::Colon || (n.value != "portrait" && n.value != "landscape")) return Tri::Unknown;
      return (n.value == (*info.height >= *info.width ? "portrait" : "landscape")) ? Tri::True : Tri::False;
    } else {
      return Tri::Unknown;
    }
    if (!actual) return Tri::Unknown;
    return matchRangeFeature(n, *actual, cat, env);
  };
  auto feature = [&](const Node& n) -> Tri {
    if (n.kind != Node::Kind::Function) return size(n);
    if (n.children.empty()) return Tri::Unknown;
    if (n.feature == "style") {
      return evaluateMediaCondition(n.children[0], [&](const Node& leaf) -> Tri {
        bool custom = leaf.feature.view().size() > 2 && leaf.feature.view()[0] == '-' && leaf.feature.view()[1] == '-';
        if (!custom || !info.styleQuery) return Tri::False;   // properties other than custom ones never match
        if (leaf.op == Op::Boolean) return info.styleQuery(leaf.feature, TokenRange()) ? Tri::True : Tri::False;
        RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(leaf.value.view());
        return info.styleQuery(leaf.feature, tokens->range()) ? Tri::True : Tri::False;
      });
    }
    return evaluateMediaCondition(n.children[0], [&](const Node& leaf) { return evalScrollFeature(leaf, info); });
  };
  return evaluateMediaCondition(condition_, feature) == Tri::True;
}

String ContainerQuery::serialize() const {
  StringBuilder b;
  for (size_t i = 0; i < names_.size(); ++i) {
    if (i) b.append(", ");
    b.append(names_[i].string());
  }
  if (hasCondition_) {
    if (!b.isEmpty()) b.append(u' ');
    b.append(serializeMediaCondition(condition_));
  }
  return b.releaseString();
}

}  // namespace web::css
