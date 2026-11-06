// Value definition syntax engine (CSS Values 4 §2): compiles the grammar text of the generated registry and
// matches token ranges against it with backtracking (continuation-passing, so `&&`, `||`, `|` and multipliers
// try every way a definition can match before giving up). Output shapes (css.md §5.4): one component yields
// its value; juxtaposition, `&&` and `||` yield a space-separated CSSValueList in grammar order; `#` a comma
// list; `,` and `/` literals split a juxtaposition into comma / slash lists; omitted optional components are
// absent. Commas follow §2.6 (omitted next to omitted components). Basic types (§2.1) and the composite types
// listed in css.md §5.4 are native consumers (values/consume.h, values/image_value.h); every other <name> is a
// named production from generated/css/value_productions.inc.
#include "css/values/value_grammar.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "base/string_utils.h"
#include "css/om/serialize.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_parser.h"
#include "css/values/consume.h"
#include "css/values/image_value.h"

namespace web::css {

#include "generated/css/value_productions.inc"

namespace {

constexpr int kMaxMatchSteps = 200000;   // hostile input: the search is abandoned (the value is invalid)
constexpr int kMaxReferenceDepth = 48;   // nested <production> / <'property'> references being matched
// The backtracking search recurses once per matched component (continuations), so the nesting of match() calls
// bounds the stack. Lists (`+`, `*`, `#`, `{m,n}`) are first matched iteratively (see Matcher::repeat), so only a
// list whose greedy reading fails falls back to the recursive search and meets this bound (about 800 items).
constexpr int kMaxMatchNesting = 2500;

enum class Native : int8_t {
  None = -1, Number, Integer, Percentage, Length, LengthPercentage, Angle, AnglePercentage, Time, TimePercentage,
  Frequency, FrequencyPercentage, Resolution, Flex, Dimension, Zero, Alpha, Ratio, String, Ident, CustomIdent,
  DashedIdent, Url, Image, Color, Position, BgPosition, PositionOneOrTwo, Easing, FamilyName, LineNames, CounterStyleName,
  DeclarationValue, Urange, NumberToken, IdentToken, StringToken, DimensionToken, Anchor, AnchorSize, CalcSize,
  CalcSum,
};

struct NativeName { const char* name; Native n; };
constexpr NativeName kNatives[] = {
    {"number", Native::Number}, {"integer", Native::Integer}, {"signed-integer", Native::Integer},
    {"signless-integer", Native::Integer}, {"percentage", Native::Percentage}, {"length", Native::Length},
    {"length-percentage", Native::LengthPercentage}, {"angle", Native::Angle},
    {"angle-percentage", Native::AnglePercentage}, {"time", Native::Time}, {"time-percentage", Native::TimePercentage},
    {"frequency", Native::Frequency}, {"frequency-percentage", Native::FrequencyPercentage},
    {"resolution", Native::Resolution}, {"flex", Native::Flex}, {"dimension", Native::Dimension},
    {"zero", Native::Zero}, {"alpha-value", Native::Alpha}, {"opacity-value", Native::Alpha}, {"ratio", Native::Ratio},
    {"string", Native::String}, {"ident", Native::Ident}, {"custom-ident", Native::CustomIdent},
    {"dashed-ident", Native::DashedIdent}, {"custom-property-name", Native::DashedIdent}, {"url", Native::Url},
    {"image", Native::Image}, {"color", Native::Color}, {"position", Native::Position},
    {"bg-position", Native::BgPosition}, {"position-one-or-two", Native::PositionOneOrTwo}, {"easing-function", Native::Easing}, {"family-name", Native::FamilyName},
    {"font-family-name", Native::FamilyName}, {"line-names", Native::LineNames}, {"counter-style-name", Native::CounterStyleName},
    {"declaration-value", Native::DeclarationValue}, {"any-value", Native::DeclarationValue},
    {"urange", Native::Urange}, {"number-token", Native::NumberToken}, {"ident-token", Native::IdentToken},
    {"string-token", Native::StringToken}, {"dimension-token", Native::DimensionToken}, {"anchor()", Native::Anchor},
    {"anchor-size()", Native::AnchorSize}, {"calc-size()", Native::CalcSize}, {"calc-sum", Native::CalcSum}};

Native nativeFor(std::string_view name) {
  for (const NativeName& n : kNatives)
    if (name == n.name) return n.n;
  return Native::None;
}

}  // namespace

struct GrammarNode {
  enum class Kind : uint8_t { Keyword, Literal, Type, Property, Function, Block, Seq, AllOf, AnyOf, OneOf, Repeat };
  Kind kind = Kind::Seq;
  std::string name;              // keyword (lowercase), type, property or function name (lowercase)
  std::string literal;           // Literal text (",", "/", "+", ...)
  Keyword keyword = Keyword::Invalid;
  bool hasRange = false;
  double rangeMin = -INFINITY, rangeMax = INFINITY;
  int min = 1, max = 1;          // Repeat
  bool hash = false;             // Repeat: comma-separated
  bool required = false;         // `!` on a group: at least one component
  bool nullable = false;
  Native native = Native::None;
  PropertyId property = PropertyId::Invalid;
  std::vector<std::unique_ptr<GrammarNode>> kids;
};

namespace {

// ---------------------------------------------------------------------------------------------------------------
// Compiler: the value definition syntax (Values 4 §2.1-§2.6) into a GrammarNode tree.

class Compiler {
 public:
  explicit Compiler(std::string_view s) : s_(s) {}
  std::unique_ptr<GrammarNode> run(std::string* error) {
    auto n = oneOf();
    skipWS();
    if (!n || pos_ != s_.size()) {
      if (error) *error = "cannot compile value definition at offset " + std::to_string(pos_) + ": " + std::string(s_);
      return nullptr;
    }
    computeNullable(*n);
    return n;
  }

 private:
  void skipWS() {
    while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
  }
  bool peekIs(std::string_view t) {
    skipWS();
    return s_.substr(pos_, t.size()) == t;
  }
  bool eat(std::string_view t) {
    if (!peekIs(t)) return false;
    pos_ += t.size();
    return true;
  }
  static std::unique_ptr<GrammarNode> group(GrammarNode::Kind k, std::vector<std::unique_ptr<GrammarNode>> kids) {
    if (kids.size() == 1 && k != GrammarNode::Kind::Seq) return std::move(kids[0]);
    auto n = std::make_unique<GrammarNode>();
    n->kind = k;
    n->kids = std::move(kids);
    return n;
  }
  std::unique_ptr<GrammarNode> oneOf() {
    std::vector<std::unique_ptr<GrammarNode>> alts;
    do {
      auto a = anyOf();
      if (!a) return nullptr;
      alts.push_back(std::move(a));
    } while (!peekIs("||") && eat("|"));
    return group(GrammarNode::Kind::OneOf, std::move(alts));
  }
  std::unique_ptr<GrammarNode> anyOf() {
    std::vector<std::unique_ptr<GrammarNode>> alts;
    do {
      auto a = allOf();
      if (!a) return nullptr;
      alts.push_back(std::move(a));
    } while (eat("||"));
    return group(GrammarNode::Kind::AnyOf, std::move(alts));
  }
  std::unique_ptr<GrammarNode> allOf() {
    std::vector<std::unique_ptr<GrammarNode>> alts;
    do {
      auto a = seq();
      if (!a) return nullptr;
      alts.push_back(std::move(a));
    } while (eat("&&"));
    return group(GrammarNode::Kind::AllOf, std::move(alts));
  }
  std::unique_ptr<GrammarNode> seq() {
    std::vector<std::unique_ptr<GrammarNode>> items;
    while (true) {
      skipWS();
      if (pos_ >= s_.size() || peekIs("|") || peekIs("&&") || peekIs("]") || peekIs(")")) break;
      auto t = term();
      if (!t) return nullptr;
      items.push_back(std::move(t));
    }
    if (items.empty()) return nullptr;
    if (items.size() == 1) return std::move(items[0]);
    return group(GrammarNode::Kind::Seq, std::move(items));
  }
  std::unique_ptr<GrammarNode> term() {
    auto a = atom();
    if (!a) return nullptr;
    while (pos_ < s_.size()) {
      char c = s_[pos_];   // multipliers bind without white space
      if (c == '?') { ++pos_; a = repeat(std::move(a), 0, 1, false); }
      else if (c == '*') { ++pos_; a = repeat(std::move(a), 0, 100000, false); }
      else if (c == '+') { ++pos_; a = repeat(std::move(a), 1, 100000, false); }
      else if (c == '#') {
        ++pos_;
        int lo = 1, hi = 100000;
        if (pos_ < s_.size() && s_[pos_] == '{' && !braces(lo, hi)) return nullptr;
        a = repeat(std::move(a), lo, hi, true);
      } else if (c == '{') {
        int lo, hi;
        if (!braces(lo, hi)) return nullptr;
        a = repeat(std::move(a), lo, hi, false);
      } else if (c == '!') {
        ++pos_;
        a->required = true;
      } else {
        break;
      }
    }
    return a;
  }
  bool braces(int& lo, int& hi) {
    size_t end = s_.find('}', pos_);
    if (end == std::string_view::npos) return false;
    std::string inner(s_.substr(pos_ + 1, end - pos_ - 1));
    pos_ = end + 1;
    size_t comma = inner.find(',');
    lo = std::atoi(inner.c_str());
    if (comma == std::string::npos) hi = lo;
    else hi = comma + 1 < inner.size() ? std::atoi(inner.c_str() + comma + 1) : 100000;
    return lo >= 0 && hi >= lo;
  }
  static std::unique_ptr<GrammarNode> repeat(std::unique_ptr<GrammarNode> kid, int lo, int hi, bool hash) {
    auto n = std::make_unique<GrammarNode>();
    n->kind = GrammarNode::Kind::Repeat;
    n->min = lo;
    n->max = hi;
    n->hash = hash;
    n->kids.push_back(std::move(kid));
    return n;
  }
  static double rangeValue(std::string v) {
    while (!v.empty() && v.front() == ' ') v.erase(v.begin());
    while (!v.empty() && v.back() == ' ') v.pop_back();
    bool neg = !v.empty() && v[0] == '-';
    std::string body = neg ? v.substr(1) : v;
    if (body == "\xE2\x88\x9E" || body == "inf") return neg ? -INFINITY : INFINITY;
    return std::strtod(v.c_str(), nullptr);
  }
  std::unique_ptr<GrammarNode> atom() {
    skipWS();
    if (pos_ >= s_.size()) return nullptr;
    char c = s_[pos_];
    auto n = std::make_unique<GrammarNode>();
    if (c == '[') {
      ++pos_;
      auto inner = oneOf();
      if (!inner || !eat("]")) return nullptr;
      if (inner->kind != GrammarNode::Kind::Seq) return inner;
      return inner;
    }
    if (c == '<') {
      int depth = 0;
      size_t i = pos_;
      for (; i < s_.size(); ++i) {
        if (s_[i] == '<') ++depth;
        else if (s_[i] == '>' && --depth == 0) break;
      }
      if (i >= s_.size()) return nullptr;
      std::string body(s_.substr(pos_ + 1, i - pos_ - 1));
      pos_ = i + 1;
      if (body.size() > 2 && body.front() == '\'' && body.back() == '\'') {
        n->kind = GrammarNode::Kind::Property;
        n->name = body.substr(1, body.size() - 2);
        n->property = propertyIdFromName(std::string_view(n->name));
        return n;
      }
      n->kind = GrammarNode::Kind::Type;
      size_t br = body.find('[');
      if (br != std::string::npos && body.back() == ']' && body.find('<') == std::string::npos) {
        std::string range = body.substr(br + 1, body.size() - br - 2);
        size_t comma = range.find(',');
        if (comma != std::string::npos) {
          n->hasRange = true;
          n->rangeMin = rangeValue(range.substr(0, comma));
          n->rangeMax = rangeValue(range.substr(comma + 1));
        }
        body = body.substr(0, br);
      }
      while (!body.empty() && body.back() == ' ') body.pop_back();
      n->name = body;
      n->native = nativeFor(body);
      return n;
    }
    if (c == '\'') {
      size_t end = s_.find('\'', pos_ + 1);
      if (end == std::string_view::npos) return nullptr;
      n->kind = GrammarNode::Kind::Literal;
      n->literal = std::string(s_.substr(pos_ + 1, end - pos_ - 1));
      pos_ = end + 1;
      return n;
    }
    if (c == '(') {
      ++pos_;
      n->kind = GrammarNode::Kind::Block;
      if (!peekIs(")")) {
        auto inner = oneOf();
        if (!inner) return nullptr;
        n->kids.push_back(std::move(inner));
      }
      if (!eat(")")) return nullptr;
      return n;
    }
    if (isASCIIAlpha(static_cast<unsigned char>(c)) || c == '-' || c == '_') {
      size_t start = pos_;
      while (pos_ < s_.size() && (isASCIIAlphanumeric(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '-' || s_[pos_] == '_'))
        ++pos_;
      std::string word = toASCIILowerString(s_.substr(start, pos_ - start));
      if (pos_ < s_.size() && s_[pos_] == '(') {
        ++pos_;
        n->kind = GrammarNode::Kind::Function;
        n->name = word;
        if (!peekIs(")")) {
          auto inner = oneOf();
          if (!inner) return nullptr;
          n->kids.push_back(std::move(inner));
        }
        if (!eat(")")) return nullptr;
        return n;
      }
      n->kind = GrammarNode::Kind::Keyword;
      n->name = word;
      n->keyword = keywordFromName(std::string_view(word));
      return n;
    }
    if (c == ']' || c == ')' || c == '|' || c == '&') return nullptr;
    // Any other character is a literal token (",", "/", ":", ";", "=", ...).
    n->kind = GrammarNode::Kind::Literal;
    n->literal = std::string(1, c);
    ++pos_;
    return n;
  }
  static void computeNullable(GrammarNode& n) {
    for (auto& k : n.kids) computeNullable(*k);
    switch (n.kind) {
      case GrammarNode::Kind::Literal: n.nullable = n.literal == ","; break;
      case GrammarNode::Kind::Seq: case GrammarNode::Kind::AllOf:
        n.nullable = !n.required;
        for (auto& k : n.kids) n.nullable = n.nullable && k->nullable;
        break;
      case GrammarNode::Kind::OneOf:
        for (auto& k : n.kids) n.nullable = n.nullable || k->nullable;
        break;
      case GrammarNode::Kind::Repeat: n.nullable = n.min == 0 || n.kids[0]->nullable; break;
      default: n.nullable = false; break;
    }
  }

  std::string_view s_;
  size_t pos_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// Matcher.

// Markers for consumed ',' and '/' literals inside a juxtaposition (never escape the matcher).
const CSSValue& commaMarker() {
  static const CSSValue* v = [] { auto* k = new CSSCustomIdentValue(AtomicString(",")); k->ref(); return k; }();
  return *v;
}
const CSSValue& slashMarker() {
  static const CSSValue* v = [] { auto* k = new CSSCustomIdentValue(AtomicString("/")); k->ref(); return k; }();
  return *v;
}

// A non-owning callable reference (continuations are always called while their frame is alive).
class Cont {
 public:
  template <class F>
  Cont(const F& f) : obj_(&f), call_([](const void* o, TokenRange r) { return (*static_cast<const F*>(o))(r); }) {}
  bool operator()(TokenRange r) const { return call_(obj_, r); }

 private:
  const void* obj_;
  bool (*call_)(const void*, TokenRange);
};

RefPtr<const CSSValue> makeList(CSSValueList::Separator sep, CSSValueVector items) {
  if (items.empty()) return nullptr;
  if (items.size() == 1) return items[0];
  return CSSValueList::create(sep, std::move(items));
}

// A sequence whose first output is a separator (the `[ / <bg-size> ]` of `<bg-position> [ / <bg-size> ]?`) yields a
// list of that separator whose first item is null; the enclosing sequence splices it back in.
bool isLeadingSeparatorList(const CSSValue* v) {
  return v && v->is<CSSValueList>() && v->to<CSSValueList>().separator() != CSSValueList::Separator::Space &&
         !v->to<CSSValueList>().items().empty() && !v->to<CSSValueList>().items()[0];
}
// ... and one whose last output is a separator (each item of `[ <cursor-image> , ]*`): the last item is null.
bool isTrailingSeparatorList(const CSSValue* v) {
  return v && v->is<CSSValueList>() && v->to<CSSValueList>().separator() != CSSValueList::Separator::Space &&
         v->to<CSSValueList>().size() > 1 && !v->to<CSSValueList>().items().back();
}

// Values 4 §2.6 juxtaposition output with ',' and '/' literals as list separators.
RefPtr<const CSSValue> buildSequence(const RefPtr<const CSSValue>* in, size_t n) {
  std::vector<RefPtr<const CSSValue>> items;
  for (size_t i = 0; i < n; ++i) {
    bool leading = isLeadingSeparatorList(in[i].get()), trailing = isTrailingSeparatorList(in[i].get());
    if (!leading && !trailing) {
      items.push_back(in[i]);
      continue;
    }
    const auto& l = in[i]->to<CSSValueList>();
    const CSSValue* marker = l.separator() == CSSValueList::Separator::Comma ? &commaMarker() : &slashMarker();
    for (size_t j = 0; j < l.size(); ++j) {
      if (!l.items()[j]) continue;
      if (j || leading) items.push_back(RefPtr<const CSSValue>(marker));
      items.push_back(l.items()[j]);
    }
    if (trailing) items.push_back(RefPtr<const CSSValue>(marker));
  }
  CSSValueVector commaGroups, slashGroups, spaces;
  bool leadingComma = false, leadingSlash = false, seenValue = false;
  auto flushSpaces = [&] {
    if (auto v = makeList(CSSValueList::Separator::Space, std::move(spaces))) slashGroups.push_back(v);
    spaces.clear();
  };
  auto flushSlashes = [&] {
    flushSpaces();
    if (slashGroups.size() > 1) commaGroups.push_back(CSSValueList::create(CSSValueList::Separator::Slash, slashGroups));
    else if (slashGroups.size() == 1) commaGroups.push_back(slashGroups[0]);
    slashGroups.clear();
  };
  bool anyComma = false;
  const CSSValue* trailingMarker = nullptr;
  for (const auto& item : items) {
    const CSSValue* v = item.get();
    if (v == &commaMarker()) {
      leadingComma = leadingComma || !seenValue;
      anyComma = true;
      trailingMarker = v;
      flushSlashes();
    } else if (v == &slashMarker()) {
      leadingSlash = leadingSlash || !seenValue;
      trailingMarker = v;
      flushSpaces();
    } else if (v) {
      seenValue = true;
      trailingMarker = nullptr;
      spaces.push_back(item);
    }
  }
  if (trailingMarker == &commaMarker() && seenValue && !leadingComma) {
    flushSlashes();
    CSSValueVector out = commaGroups;
    out.push_back(nullptr);
    return CSSValueList::create(CSSValueList::Separator::Comma, std::move(out));
  }
  if (leadingSlash && !anyComma) {
    flushSpaces();
    CSSValueVector out{nullptr};
    out.insert(out.end(), slashGroups.begin(), slashGroups.end());
    return CSSValueList::create(CSSValueList::Separator::Slash, std::move(out));
  }
  flushSlashes();
  if (leadingComma) {
    CSSValueVector out{nullptr};
    out.insert(out.end(), commaGroups.begin(), commaGroups.end());
    return CSSValueList::create(CSSValueList::Separator::Comma, std::move(out));
  }
  if (commaGroups.size() > 1) return CSSValueList::create(CSSValueList::Separator::Comma, commaGroups);
  return makeList(CSSValueList::Separator::Comma, commaGroups);
}

RefPtr<const CSSValue> functionValue(const std::string& name, const RefPtr<const CSSValue>& inner);

class Matcher {
 public:
  Matcher(const ParserContext& ctx, const GrammarParseOptions& opts, std::vector<GrammarCapture>* captures,
          const Token* listStart)
      : ctx_(ctx), opts_(opts), captures_(captures), listStart_(listStart) {}

  bool match(const GrammarNode& n, TokenRange r, const Cont& k) {
    if (aborted_ || ++steps_ > kMaxMatchSteps) {
      aborted_ = true;
      return false;
    }
    if (nesting_ >= kMaxMatchNesting) {
      aborted_ = true;
      return false;
    }
    size_t mark = stack_.size();
    size_t cmark = captures_ ? captures_->size() : 0;
    ++nesting_;
    bool ok = dispatch(n, r, k);
    --nesting_;
    if (!ok) {
      stack_.resize(mark);
      if (captures_) captures_->resize(cmark);
    }
    return ok;
  }
  std::vector<RefPtr<const CSSValue>>& stack() { return stack_; }
  bool aborted() const { return aborted_; }

 private:
  bool push(RefPtr<const CSSValue> v, TokenRange r, const Cont& k) {
    stack_.push_back(std::move(v));
    if (k(r)) return true;
    stack_.pop_back();
    return false;
  }

  bool dispatch(const GrammarNode& n, TokenRange r, const Cont& k) {
    switch (n.kind) {
      case GrammarNode::Kind::Keyword: {
        TokenRange c = r;
        c.consumeWhitespace();
        const Token& t = c.peek();
        if (t.type != TokenType::Ident || !identEquals(t.value, n.name)) return false;
        if (!ctx_.isUA() && n.name.rfind("-internal-", 0) == 0) return false;   // UA-only values
        c.consume();
        RefPtr<const CSSValue> v = n.keyword != Keyword::Invalid
                                       ? RefPtr<const CSSValue>(CSSKeywordValue::get(n.keyword))
                                       : CSSCustomIdentValue::create(AtomicString::fromUtf8(n.name));
        return push(std::move(v), c, k);
      }
      case GrammarNode::Kind::Literal: return literal(n, r, k);
      case GrammarNode::Kind::Type: return type(n, r, k);
      case GrammarNode::Kind::Property: return property(n, r, k);
      case GrammarNode::Kind::Function:
      case GrammarNode::Kind::Block: return block(n, r, k);
      case GrammarNode::Kind::Seq: return seq(n, 0, stack_.size(), r, k);
      case GrammarNode::Kind::AllOf:
      case GrammarNode::Kind::AnyOf: {
        std::vector<RefPtr<const CSSValue>> slots(n.kids.size());
        return unordered(n, 0, slots, r, k);
      }
      case GrammarNode::Kind::OneOf:
        for (const auto& alt : n.kids)
          if (match(*alt, r, k)) return true;
        return false;
      case GrammarNode::Kind::Repeat: return repeat(n, 0, stack_.size(), r, k);
    }
    return false;
  }

  // Values 4 §2.6: a grammar comma is omitted when everything before it (in this function's arguments or the
  // top-level list) or everything after it is omitted, or when it would be next to another comma.
  bool literal(const GrammarNode& n, TokenRange r, const Cont& k) {
    TokenRange c = r;
    c.consumeWhitespace();
    if (n.literal == ",") {
      const Token* prev = c.begin();
      while (prev > listStart_ && (prev - 1)->type == TokenType::Whitespace) --prev;
      bool nothingBefore = prev <= listStart_;
      bool afterComma = !nothingBefore && (prev - 1)->type == TokenType::Comma;
      if (nothingBefore || afterComma) return push(nullptr, r, k);
      if (c.peek().type == TokenType::Comma) {
        c.consume();
        TokenRange after = c;
        after.consumeWhitespace();
        if (after.atEnd()) return false;   // nothing follows: the comma must not be there
        return push(RefPtr<const CSSValue>(&commaMarker()), c, k);
      }
      return c.atEnd() ? push(nullptr, r, k) : false;
    }
    const Token& t = c.peek();
    bool ok = false;
    if (n.literal.size() == 1) {
      char ch = n.literal[0];
      ok = t.isDelim(static_cast<unsigned char>(ch)) || (ch == ':' && t.type == TokenType::Colon) ||
           (ch == ';' && t.type == TokenType::Semicolon) || (ch == ',' && t.type == TokenType::Comma);
    }
    if (!ok) return false;
    c.consume();
    return push(n.literal == "/" ? RefPtr<const CSSValue>(&slashMarker()) : nullptr, c, k);
  }

  bool property(const GrammarNode& n, TokenRange r, const Cont& k) {
    const ValueGrammar* g = n.property == PropertyId::Invalid ? nullptr : grammarForProperty(n.property);
    if (!g || !g->valid() || depth_ >= kMaxReferenceDepth) return false;
    ++depth_;
    auto after = [&](TokenRange c) {
      --depth_;
      bool ok;
      if (captures_) {
        size_t cm = captures_->size();
        TokenRange start = r;
        start.consumeWhitespace();
        captures_->push_back({n.property, stack_.back(), TokenRange(r.base(), start.begin(), c.begin()).trimmed()});
        ok = k(c);
        if (!ok) captures_->resize(cm);
      } else {
        ok = k(c);
      }
      ++depth_;
      return ok;
    };
    bool ok = match(*rootOf(*g), r, Cont(after));
    --depth_;
    return ok;
  }

  bool type(const GrammarNode& n, TokenRange r, const Cont& k) {
    if (n.native != Native::None) {
      TokenRange c = r;
      RefPtr<const CSSValue> v = native(n, c);
      return v && push(std::move(v), c, k);
    }
    const ValueGrammar* g = grammarForProduction("<" + n.name + ">");
    if (!g) g = grammarForProduction(n.name);
    if (!g || !g->valid() || depth_ >= kMaxReferenceDepth) return false;
    ++depth_;
    auto after = [&](TokenRange c) {
      --depth_;
      bool ok = k(c);
      ++depth_;
      return ok;
    };
    bool ok = match(*rootOf(*g), r, Cont(after));
    --depth_;
    return ok;
  }

  bool block(const GrammarNode& n, TokenRange r, const Cont& k) {
    TokenRange c = r;
    c.consumeWhitespace();
    const Token& t = c.peek();
    if (n.kind == GrammarNode::Kind::Function) {
      if (t.type != TokenType::Function || !identEquals(t.value, n.name)) return false;
    } else if (t.type != TokenType::LeftParen) {
      return false;
    }
    TokenRange inner = c.consumeBlock();
    const Token* outerStart = listStart_;
    bool outerTop = top_;
    listStart_ = inner.begin();
    top_ = false;
    auto finish = [&](TokenRange rest) {
      rest.consumeWhitespace();
      if (!rest.atEnd()) return false;
      RefPtr<const CSSValue> in = n.kids.empty() ? nullptr : stack_.back();
      RefPtr<const CSSValue> out = n.kind == GrammarNode::Kind::Function ? functionValue(n.name, in) : in;
      if (n.kind == GrammarNode::Kind::Function && !out) return false;
      if (n.kids.empty()) stack_.push_back(out);
      else stack_.back() = out;
      listStart_ = outerStart;
      top_ = outerTop;
      bool ok = k(c);
      listStart_ = inner.begin();
      top_ = false;
      if (!ok) {
        if (n.kids.empty()) stack_.pop_back();
        else stack_.back() = in;
      }
      return ok;
    };
    bool ok = n.kids.empty() ? finish(inner) : match(*n.kids[0], inner, Cont(finish));
    listStart_ = outerStart;
    top_ = outerTop;
    return ok;
  }

  // Collapses the `count` entries above `mark` into one value and continues.
  bool reduce(size_t mark, RefPtr<const CSSValue> v, TokenRange r, const Cont& k) {
    std::vector<RefPtr<const CSSValue>> saved(stack_.begin() + static_cast<std::ptrdiff_t>(mark), stack_.end());
    stack_.resize(mark);
    stack_.push_back(std::move(v));
    if (k(r)) return true;
    stack_.pop_back();
    stack_.insert(stack_.end(), saved.begin(), saved.end());
    return false;
  }

  bool seq(const GrammarNode& n, size_t i, size_t mark, TokenRange r, const Cont& k) {
    if (i == n.kids.size()) {
      RefPtr<const CSSValue> v = buildSequence(stack_.data() + mark, stack_.size() - mark);
      if (n.required && !v) return false;
      return reduce(mark, std::move(v), r, k);
    }
    auto next = [&](TokenRange c) { return seq(n, i + 1, mark, c, k); };
    return match(*n.kids[i], r, Cont(next));
  }

  static bool advanced(TokenRange from, TokenRange to) {
    from.consumeWhitespace();
    return to.begin() > from.begin();
  }

  bool unordered(const GrammarNode& n, uint32_t used, std::vector<RefPtr<const CSSValue>>& slots, TokenRange r,
                 const Cont& k) {
    for (size_t i = 0; i < n.kids.size() && i < 32; ++i) {
      if (used & (1u << i)) continue;
      auto next = [&](TokenRange c) {
        if (!advanced(r, c)) return false;
        slots[i] = stack_.back();
        stack_.pop_back();
        if (unordered(n, used | (1u << i), slots, c, k)) return true;
        stack_.push_back(slots[i]);
        slots[i] = nullptr;
        return false;
      };
      if (match(*n.kids[i], r, Cont(next))) return true;
      if (aborted_) return false;
    }
    if (used == 0 && n.kind == GrammarNode::Kind::AnyOf) return false;
    if (n.kind == GrammarNode::Kind::AllOf) {
      for (size_t i = 0; i < n.kids.size(); ++i)
        if (!(used & (1u << i)) && !n.kids[i]->nullable) return false;
    }
    CSSValueVector items;
    for (const auto& s : slots)
      if (s) items.push_back(s);
    if (n.required && items.empty()) return false;
    return push(makeList(CSSValueList::Separator::Space, std::move(items)), r, k);
  }

  // A list is first read greedily and iteratively: each item takes its first match (the search order of the
  // backtracking below) and the next item starts where it ended. That reading is the first path the backtracking
  // search would explore, so when the rest of the value accepts it the result is the same, with nesting that
  // grows with grammar depth instead of list length. Otherwise the full search runs.
  bool repeat(const GrammarNode& n, int count, size_t mark, TokenRange r, const Cont& k) {
    if (count == 0 && n.max > 1) {
      size_t cmark = captures_ ? captures_->size() : 0;
      TokenRange rest = r;
      if (greedyItems(n, rest) >= n.min && finishRepeat(n, mark, rest, k)) return true;
      stack_.resize(mark);
      if (captures_) captures_->resize(cmark);
      if (aborted_) return false;
    }
    if (count < n.max) {
      TokenRange c = r;
      bool separated = true;
      if (n.hash && count > 0) {
        c.consumeWhitespace();
        separated = c.peek().type == TokenType::Comma;
        if (separated) c.consume();
      }
      if (separated) {
        auto next = [&](TokenRange c2) { return advanced(c, c2) && repeat(n, count + 1, mark, c2, k); };
        if (match(*n.kids[0], c, Cont(next))) return true;
        if (aborted_) return false;
      }
    }
    if (count < n.min) return false;
    if (n.min == 0 && n.max == 1) {
      // `?`: the component itself, or nothing.
      return count ? k(r) : push(nullptr, r, k);
    }
    return finishRepeat(n, mark, r, k);
  }

  // Matches items of `n` one after another from `r` (advanced past them), leaving one value per item on the stack.
  int greedyItems(const GrammarNode& n, TokenRange& r) {
    int count = 0;
    while (count < n.max && !aborted_) {
      TokenRange c = r;
      if (n.hash && count > 0) {
        c.consumeWhitespace();
        if (c.peek().type != TokenType::Comma) break;
        c.consume();
      }
      TokenRange end = c;
      auto accept = [&](TokenRange c2) {
        if (!advanced(c, c2)) return false;
        end = c2;
        return true;
      };
      if (!match(*n.kids[0], c, Cont(accept))) break;
      r = end;
      ++count;
    }
    return count;
  }

  bool finishRepeat(const GrammarNode& n, size_t mark, TokenRange r, const Cont& k) {
    CSSValueVector items(stack_.begin() + static_cast<std::ptrdiff_t>(mark), stack_.end());
    items.erase(std::remove(items.begin(), items.end(), nullptr), items.end());
    bool separated = false;
    for (const auto& i : items) separated = separated || isLeadingSeparatorList(i.get()) || isTrailingSeparatorList(i.get());
    RefPtr<const CSSValue> v;
    if (separated && !n.hash) v = buildSequence(items.data(), items.size());   // [ <a> , ]*: one comma list
    else if (!items.empty())
      v = CSSValueList::create(n.hash ? CSSValueList::Separator::Comma : CSSValueList::Separator::Space, std::move(items));
    return reduce(mark, std::move(v), r, k);
  }

  RefPtr<const CSSValue> native(const GrammarNode& n, TokenRange& r);

  static const GrammarNode* rootOf(const ValueGrammar& g);

  const ParserContext& ctx_;
  const GrammarParseOptions& opts_;
  std::vector<GrammarCapture>* captures_;
  const Token* listStart_;
  std::vector<RefPtr<const CSSValue>> stack_;
  int steps_ = 0;
  int depth_ = 0;
  int nesting_ = 0;
  bool aborted_ = false;
  bool top_ = true;   // not inside a function (quirks apply only at the top level)
};

}  // namespace

namespace {

const GrammarNode* Matcher::rootOf(const ValueGrammar& g) { return g.root(); }

RefPtr<const CSSValue> Matcher::native(const GrammarNode& n, TokenRange& r) {
  using consume::categoryBit;
  consume::NumericOptions o;
  if (n.hasRange) o.range = ValueRange{n.rangeMin, n.rangeMax, false};
  o.anchor = opts_.allowAnchor;
  o.anchorSize = opts_.allowAnchorSize;
  o.calcSize = opts_.allowCalcSize;
  bool quirk = top_ && opts_.unitlessQuirk && ctx_.quirks();
  constexpr uint32_t L = categoryBit(UnitCategory::Length), P = categoryBit(UnitCategory::Percent),
                     N = categoryBit(UnitCategory::Number), A = categoryBit(UnitCategory::Angle),
                     T = categoryBit(UnitCategory::Time), F = categoryBit(UnitCategory::Frequency),
                     R = categoryBit(UnitCategory::Resolution), X = categoryBit(UnitCategory::Flex);
  switch (n.native) {
    case Native::Number: return consume::numeric(r, ctx_, N, o);
    case Native::Integer: o.integer = true; return consume::numeric(r, ctx_, N, o);
    case Native::Percentage: return consume::numeric(r, ctx_, P, o);
    case Native::Length: o.unitless = quirk; return consume::numeric(r, ctx_, L, o);
    case Native::LengthPercentage: o.unitless = quirk; return consume::numeric(r, ctx_, L | P, o);
    case Native::Angle: return consume::numeric(r, ctx_, A, o);
    case Native::AnglePercentage: return consume::numeric(r, ctx_, A | P, o);
    case Native::Time: return consume::numeric(r, ctx_, T, o);
    case Native::TimePercentage: return consume::numeric(r, ctx_, T | P, o);
    case Native::Frequency: return consume::numeric(r, ctx_, F, o);
    case Native::FrequencyPercentage: return consume::numeric(r, ctx_, F | P, o);
    case Native::Resolution: return consume::numeric(r, ctx_, R, o);
    case Native::Flex: return consume::numeric(r, ctx_, X, o);
    case Native::Dimension: return consume::numeric(r, ctx_, L | A | T | F | R | X, o);
    case Native::CalcSum: return consume::numeric(r, ctx_, N | L | P | A | T | F | R | X, o);
    case Native::Anchor: case Native::AnchorSize: case Native::CalcSize: {
      TokenRange c = r;
      c.consumeWhitespace();
      const char* fn = n.native == Native::Anchor ? "anchor" : n.native == Native::AnchorSize ? "anchor-size" : "calc-size";
      if (c.peek().type != TokenType::Function || !identEquals(c.peek().value, fn)) return nullptr;
      o.anchor = o.anchor || n.native == Native::Anchor;
      o.anchorSize = o.anchorSize || n.native == Native::AnchorSize;
      o.calcSize = o.calcSize || n.native == Native::CalcSize;
      return consume::numeric(r, ctx_, L | P, o);
    }
    case Native::Zero: {
      TokenRange c = r;
      c.consumeWhitespace();
      if (c.peek().type != TokenType::Number || c.peek().number != 0) return nullptr;
      c.consume();
      r = c;
      return CSSNumericValue::create(0, Unit::Deg);
    }
    case Native::Alpha: {
      // CSS Color 4 §4.2 <alpha-value>, Blink ConsumeAlphaValue: a literal percentage becomes a number.
      TokenRange c = r;
      auto v = consume::numeric(c, ctx_, N | P, o);
      if (!v) return nullptr;
      r = c;
      if (v->is<CSSNumericValue>() && v->to<CSSNumericValue>().unit() == Unit::Percentage)
        return CSSNumericValue::create(v->to<CSSNumericValue>().value() / 100, Unit::Number);
      return v;
    }
    case Native::Ratio: return consume::ratio(r, ctx_);
    case Native::String: case Native::StringToken: return consume::string(r);
    case Native::Ident: case Native::IdentToken: {
      TokenRange c = r;
      c.consumeWhitespace();
      if (c.peek().type != TokenType::Ident) return nullptr;
      auto v = CSSCustomIdentValue::create(AtomicString(c.peek().value));
      c.consume();
      r = c;
      return v;
    }
    case Native::CustomIdent: return consume::customIdent(r);
    case Native::DashedIdent: return consume::dashedIdent(r);
    case Native::Url: return consume::url(r, ctx_);
    case Native::Image: return parseImage(r, ctx_);
    case Native::Color: return parseColor(r, ctx_, top_ && opts_.hashlessQuirk && ctx_.quirks());
    case Native::Position:
      return consume::position(r, ctx_, consume::PositionSyntax::Position,
                               quirk ? consume::UnitlessQuirk::Allow : consume::UnitlessQuirk::Forbid);
    case Native::BgPosition:
      return consume::position(r, ctx_, consume::PositionSyntax::BgPosition,
                               quirk ? consume::UnitlessQuirk::Allow : consume::UnitlessQuirk::Forbid);
    case Native::PositionOneOrTwo:
      return consume::position(r, ctx_, consume::PositionSyntax::OneOrTwo,
                               quirk ? consume::UnitlessQuirk::Allow : consume::UnitlessQuirk::Forbid);
    case Native::Easing: return consume::easingFunction(r, ctx_);
    case Native::FamilyName: return consume::familyName(r);
    case Native::LineNames: return consume::lineNames(r);
    case Native::CounterStyleName: return consume::counterStyleName(r);
    case Native::Urange: return consume::unicodeRange(r);
    case Native::NumberToken: {
      TokenRange c = r;
      c.consumeWhitespace();
      if (c.peek().type != TokenType::Number) return nullptr;
      auto v = CSSNumericValue::create(c.peek().number, c.peek().numericKind == NumericKind::Integer ? Unit::Integer : Unit::Number);
      c.consume();
      r = c;
      return v;
    }
    case Native::DimensionToken: {
      TokenRange c = r;
      c.consumeWhitespace();
      if (c.peek().type != TokenType::Dimension) return nullptr;
      auto unit = unitFromName(c.peek().unit);
      if (!unit) return nullptr;
      auto v = CSSNumericValue::create(c.peek().number, *unit);
      c.consume();
      r = c;
      return v;
    }
    case Native::DeclarationValue: {
      TokenRange c = r.trimmed();
      if (c.atEnd()) return nullptr;
      for (TokenRange t = c; !t.atEnd();) {
        const Token& tok = t.peek();
        if (tok.type == TokenType::BadString || tok.type == TokenType::BadUrl || tok.type == TokenType::Semicolon ||
            tok.isDelim('!') || tok.type == TokenType::RightParen || tok.type == TokenType::RightBracket ||
            tok.type == TokenType::RightBrace)
          return nullptr;
        t.consumeComponentValue();
      }
      auto v = CSSUnparsedValue::create(TokenizedText::owning(c), c, false, ctx_.baseURL);
      r = TokenRange(r.base(), r.end(), r.end());
      return v;
    }
    case Native::None: break;
  }
  return nullptr;
}

// ---------------------------------------------------------------------------------------------------------------
// Function normal forms (Chrome's specified-value serialization of the function values the grammar builds).

bool isKw(const RefPtr<const CSSValue>& v, Keyword k) { return v && v->isKeyword(k); }

CSSValueVector flatSpace(const RefPtr<const CSSValue>& v) {
  CSSValueVector out;
  if (!v) return out;
  if (v->is<CSSValueList>() && v->to<CSSValueList>().separator() == CSSValueList::Separator::Space) {
    for (const auto& i : v->to<CSSValueList>().items()) {
      CSSValueVector inner = flatSpace(i);
      out.insert(out.end(), inner.begin(), inner.end());
    }
  } else {
    out.push_back(v);
  }
  return out;
}

// CSS Box 4 §? 1-4 value side shorthand compression (top right bottom left).
CSSValueVector compressSides(CSSValueVector v) {
  if (v.size() == 4 && valuesEqual(v[1].get(), v[3].get())) v.pop_back();
  if (v.size() == 3 && valuesEqual(v[0].get(), v[2].get())) v.pop_back();
  if (v.size() == 2 && valuesEqual(v[0].get(), v[1].get())) v.pop_back();
  return v;
}

CSSValueVector expandSides(const CSSValueVector& v) {
  if (v.empty()) return v;
  CSSValueVector out{v[0], v.size() > 1 ? v[1] : v[0], v.size() > 2 ? v[2] : v[0],
                     v.size() > 3 ? v[3] : (v.size() > 1 ? v[1] : v[0])};
  return out;
}

RefPtr<const CSSValue> listOf(CSSValueVector v) { return makeList(CSSValueList::Separator::Space, std::move(v)); }

// `round <'border-radius'>` inside inset()/rect()/xywh(): each axis compressed, the vertical one omitted when equal.
RefPtr<const CSSValue> compressRadius(const RefPtr<const CSSValue>& r) {
  CSSValueVector h, v;
  if (r->is<CSSValueList>() && r->to<CSSValueList>().separator() == CSSValueList::Separator::Slash) {
    h = flatSpace(r->to<CSSValueList>().items()[0]);
    v = flatSpace(r->to<CSSValueList>().items()[1]);
  } else {
    h = flatSpace(r);
  }
  h = expandSides(h);
  v = v.empty() ? h : expandSides(v);
  bool same = true;
  for (size_t i = 0; i < 4; ++i) same = same && valuesEqual(h[i].get(), v[i].get());
  auto hv = listOf(compressSides(h));
  if (same) return hv;
  return CSSValueList::create(CSSValueList::Separator::Slash, {hv, listOf(compressSides(v))});
}

// SVG 2 §9.3.9 path data, re-serialized as Blink does (command letter, then its numbers, all space-separated;
// implicit repeats written out, an implicit lineto after moveto). Empty optional when the data is invalid.
std::optional<std::string> normalizePathData(const std::string& d) {
  size_t i = 0;
  auto ws = [&] { while (i < d.size() && (d[i] == ' ' || d[i] == '\t' || d[i] == '\n' || d[i] == '\r' || d[i] == '\f')) ++i; };
  auto commaWs = [&] { ws(); if (i < d.size() && d[i] == ',') { ++i; ws(); } };
  auto number = [&](bool flag) -> std::optional<double> {
    if (flag) {
      if (i < d.size() && (d[i] == '0' || d[i] == '1')) return d[i++] - '0';
      return std::nullopt;
    }
    const char* start = d.c_str() + i;
    char* end = nullptr;
    if (i >= d.size() || !(isASCIIDigit(static_cast<unsigned char>(d[i])) || d[i] == '.' || d[i] == '-' || d[i] == '+'))
      return std::nullopt;
    double v = std::strtod(start, &end);
    if (end == start || !std::isfinite(v)) return std::nullopt;
    i += static_cast<size_t>(end - start);
    return v;
  };
  auto arity = [](char c) {
    switch (toASCIILower(c)) {
      case 'm': case 'l': case 't': return 2;
      case 'h': case 'v': return 1;
      case 'c': return 6;
      case 's': case 'q': return 4;
      case 'a': return 7;
      case 'z': return 0;
      default: return -1;
    }
  };
  std::string out;
  ws();
  if (i >= d.size()) return std::nullopt;
  char cmd = 0;
  while (true) {
    ws();
    if (i >= d.size()) break;
    char c = d[i];
    bool explicitCmd = arity(c) >= 0;
    if (explicitCmd) {
      if (!cmd && toASCIILower(c) != 'm') return std::nullopt;
      cmd = c;
      ++i;
    } else if (!cmd || arity(cmd) == 0) {
      return std::nullopt;
    } else if (cmd == 'M' || cmd == 'm') {
      cmd = cmd == 'M' ? 'L' : 'l';
    }
    if (!out.empty()) out += ' ';
    out += cmd == 'z' ? 'Z' : cmd;   // Blink writes closepath as Z
    for (int k = 0; k < arity(cmd); ++k) {
      if (k) commaWs();
      else ws();
      auto v = number(toASCIILower(cmd) == 'a' && (k == 3 || k == 4));
      if (!v) return std::nullopt;
      out += ' ';
      out += serializeNumber(*v).toUtf8();
    }
    if (arity(cmd) > 0) commaWs();
  }
  return out;
}

RefPtr<const CSSValue> normalizeFunction(const std::string& name, RefPtr<const CSSFunctionValue> f) {
  if (name == "path" && !f->items().empty() && f->items().back() && f->items().back()->is<CSSStringValue>()) {
    auto normal = normalizePathData(f->items().back()->to<CSSStringValue>().value().toUtf8());
    if (!normal) return nullptr;
    CSSValueVector items = f->items();
    items.back() = CSSStringValue::create(String::fromUtf8(*normal));
    f = CSSFunctionValue::create(f->name(), std::move(items), f->separator());
  }
  using Sep = CSSValueList::Separator;
  const CSSValueVector& items = f->items();
  if (name == "scale" || name == "scalex" || name == "scaley" || name == "scalez" || name == "scale3d") {
    // CSS Transforms 2 §?: percentages are numbers (Blink stores 50% as 0.5).
    CSSValueVector out;
    for (const auto& i : items) {
      if (i && i->is<CSSNumericValue>() && i->to<CSSNumericValue>().unit() == Unit::Percentage)
        out.push_back(CSSNumericValue::create(i->to<CSSNumericValue>().value() / 100, Unit::Number));
      else
        out.push_back(i);
    }
    return CSSFunctionValue::create(f->name(), std::move(out), f->separator());
  }
  if (name == "circle" || name == "ellipse") {
    // CSS Shapes 1 §3.1: circle( <shape-radius>? [at <position>]? ), ellipse( <shape-radius>{2}? [at <position>]? );
    // closest-side radii are the default and are dropped.
    CSSValueVector parts = flatSpace(listOf(items));
    CSSValueVector radii, rest;
    bool at = false;
    for (const auto& p : parts) {
      if (isKw(p, Keyword::At)) at = true;
      (at ? rest : radii).push_back(p);
    }
    size_t want = name == "circle" ? 1 : 2;
    if (!radii.empty() && radii.size() != want) return nullptr;
    bool allClosest = !radii.empty();
    for (const auto& r : radii) {
      if (!r->is<CSSKeywordValue>()) {
        allClosest = false;
        continue;
      }
      Keyword k = r->to<CSSKeywordValue>().keyword();
      if (k != Keyword::ClosestSide && k != Keyword::FarthestSide) return nullptr;
      allClosest = allClosest && k == Keyword::ClosestSide;
    }
    CSSValueVector out = allClosest ? CSSValueVector{} : radii;
    out.insert(out.end(), rest.begin(), rest.end());
    return CSSFunctionValue::create(f->name(), std::move(out), Sep::Space);
  }
  if (name == "inset") {
    // CSS Shapes 1 §3.1 inset( <length-percentage>{1,4} [ round <'border-radius'> ]? ): the grammar hands the sides over either
    // as one list or spread over the items, so flatten first; the written sides are kept (1-4 values, repeats compressed).
    CSSValueVector flat = flatSpace(listOf(items));
    CSSValueVector sides, radius;
    bool afterRound = false;
    for (const auto& p : flat) {
      if (isKw(p, Keyword::Round)) afterRound = true;
      else (afterRound ? radius : sides).push_back(p);
    }
    CSSValueVector out = compressSides(expandSides(sides));
    if (afterRound && !radius.empty()) {
      out.push_back(CSSKeywordValue::get(Keyword::Round));
      out.push_back(compressRadius(radius.size() == 1 ? radius[0] : listOf(radius)));
    }
    return CSSFunctionValue::create(f->name(), std::move(out), Sep::Space);
  }
  if (name == "polygon" || name == "path" || name == "shape") {
    // The default fill rule `nonzero` is dropped.
    if (items.empty()) return f;
    CSSValueVector out = items;
    CSSValueVector head = flatSpace(out[0]);
    if (!head.empty() && isKw(head[0], Keyword::Nonzero)) {
      head.erase(head.begin());
      if (head.empty() && f->separator() == Sep::Comma) out.erase(out.begin());
      else out[0] = listOf(head);
    }
    if (out.size() == 1 && out[0]->is<CSSValueList>() && out[0]->to<CSSValueList>().separator() == Sep::Comma && name != "shape")
      return CSSFunctionValue::create(f->name(), out[0]->to<CSSValueList>().items(), Sep::Comma);
    return CSSFunctionValue::create(f->name(), std::move(out), f->separator());
  }
  return f;
}

RefPtr<const CSSValue> functionValue(const std::string& name, const RefPtr<const CSSValue>& inner) {
  CSSValueVector items;
  CSSValueList::Separator sep = CSSValueList::Separator::Comma;
  if (inner && inner->is<CSSValueList>()) {
    items = inner->to<CSSValueList>().items();
    sep = inner->to<CSSValueList>().separator();
  } else if (inner) {
    items.push_back(inner);
  }
  auto fname = functionNameFromString(String::fromUtf8(name).view());
  RefPtr<const CSSFunctionValue> f = fname ? CSSFunctionValue::create(*fname, std::move(items), sep)
                                           : CSSFunctionValue::createNamed(String::fromUtf8(name), std::move(items), sep);
  return normalizeFunction(name, f);
}

// Transitive: the named productions a definition reaches are checked too (each once, via `seen`).
void collectUnresolved(const GrammarNode& n, std::vector<std::string>& out, std::vector<const ValueGrammar*>& seen,
                       int depth) {
  if (depth > 64) return;
  if (n.kind == GrammarNode::Kind::Type && n.native == Native::None) {
    const ValueGrammar* g = grammarForProduction("<" + n.name + ">");
    if (!g) g = grammarForProduction(n.name);
    if (!g || !g->valid()) {
      out.push_back("<" + n.name + ">");
    } else if (std::find(seen.begin(), seen.end(), g) == seen.end()) {
      seen.push_back(g);
      collectUnresolved(*g->root(), out, seen, 0);
    }
  }
  if (n.kind == GrammarNode::Kind::Property) {
    if (n.property == PropertyId::Invalid || !grammarForProperty(n.property)->valid()) out.push_back("<'" + n.name + "'>");
  }
  for (const auto& k : n.kids) collectUnresolved(*k, out, seen, depth + 1);
}

}  // namespace

ValueGrammar::~ValueGrammar() = default;

RefPtr<const ValueGrammar> ValueGrammar::compile(std::string_view syntax, std::string* error) {
  RefPtr<ValueGrammar> g = adoptRef(new ValueGrammar());
  g->syntax_ = std::string(syntax);
  if (!syntax.empty()) g->root_ = Compiler(g->syntax_).run(error);
  return g;
}

RefPtr<const CSSValue> ValueGrammar::parse(TokenRange r, const ParserContext& ctx) const {
  return parse(r, ctx, GrammarParseOptions{});
}

RefPtr<const CSSValue> ValueGrammar::parse(TokenRange r, const ParserContext& ctx, const GrammarParseOptions& o) const {
  return run(r, ctx, o, nullptr);
}

RefPtr<const CSSValue> ValueGrammar::parseCaptures(TokenRange r, const ParserContext& ctx, const GrammarParseOptions& o,
                                                   std::vector<GrammarCapture>& captures) const {
  return run(r, ctx, o, &captures);
}

RefPtr<const CSSValue> ValueGrammar::run(TokenRange range, const ParserContext& ctx, const GrammarParseOptions& o,
                                         std::vector<GrammarCapture>* captures) const {
  if (!root_) return nullptr;
  TokenRange r = range.trimmed();
  if (r.atEnd()) return nullptr;
  Matcher m(ctx, o, captures, r.begin());
  RefPtr<const CSSValue> result;
  auto done = [&](TokenRange rest) {
    rest.consumeWhitespace();
    if (!rest.atEnd() || m.stack().empty() || !m.stack().back()) return false;
    result = m.stack().back();
    return true;
  };
  if (!m.match(*root_, r, Cont(done))) return nullptr;
  return result;
}

std::vector<std::string> ValueGrammar::unresolvedReferences() const {
  std::vector<std::string> out;
  std::vector<const ValueGrammar*> seen;
  if (root_) collectUnresolved(*root_, out, seen, 0);
  return out;
}

namespace {
std::mutex& cacheMutex() {
  static std::mutex m;
  return m;
}
}  // namespace

const ValueGrammar* grammarForProperty(PropertyId id) {
  static std::vector<RefPtr<const ValueGrammar>>* cache = new std::vector<RefPtr<const ValueGrammar>>(kPropertyCount);
  size_t i = static_cast<size_t>(id);
  if (i >= kPropertyCount) i = 0;
  std::lock_guard<std::mutex> lock(cacheMutex());
  auto& slot = (*cache)[i];
  if (!slot) {
    const char* grammar = propertyMeta(static_cast<PropertyId>(i)).grammar;
    slot = ValueGrammar::compile(grammar ? grammar : "");
  }
  return slot.get();
}

const ValueGrammar* grammarForProduction(std::string_view name) {
  static auto* cache = new std::unordered_map<std::string, RefPtr<const ValueGrammar>>();
  std::lock_guard<std::mutex> lock(cacheMutex());
  auto it = cache->find(std::string(name));
  if (it != cache->end()) return it->second.get();
  const auto* begin = std::begin(kValueProductions);
  const auto* end = std::end(kValueProductions);
  const auto* p = std::lower_bound(begin, end, name, [](const auto& e, std::string_view n) { return std::string_view(e.name) < n; });
  if (p == end || std::string_view(p->name) != name) return nullptr;
  RefPtr<const ValueGrammar> g = ValueGrammar::compile(p->syntax);
  const ValueGrammar* raw = g.get();
  cache->emplace(std::string(name), std::move(g));
  return raw;
}

}  // namespace web::css
