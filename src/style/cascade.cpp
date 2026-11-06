// The cascade (CSS Cascade 5 §6-§7, Cascade 6 §2.4, CSS Logical 1 §4, docs/design/style.md §4): winner selection
// with revert / revert-layer / revert-rule, the apply order (custom properties lazily, high-priority longhands,
// fonts, line-height, logical-to-physical mapping, the rest), and one substitution pass for var() (CSS Variables 1
// §3), env() (CSS Environment Variables 1), attr() (CSS Values 5 §7.7), if() (CSS Values 5 §8), custom functions
// (CSS Mixins 1 §2) and the UA-only -internal-auto-base(), with cycle detection across all of them, registered
// custom properties (CSS Properties and Values API 1 §2.4-§2.5) and pending-substitution shorthands.
// Created by w0-style; owned by style-cascade.
#include "style/cascade.h"

#include <pthread.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <string>
#include <unordered_map>

#include "css/conditional/media_query.h"
#include "css/conditional/supports.h"
#include "css/om/css_rule.h"
#include "css/om/descriptors.h"
#include "css/om/serialize.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "dom/document.h"
#include "style/builder/converters.h"
#include "style/builder/style_builder.h"
#include "style/computed/computed_value.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"

namespace web::style {

// --- CascadePriority (encoding table of style.md §4) ---------------------------------------------------------

namespace {

constexpr int kOriginShift = 51, kContextShift = 35, kInlineShift = 34, kTryShift = 33, kTacticsShift = 32,
              kLayerShift = 16;

// Cascade 5 §6.2: normal UA < User < Author < Animation < important Author < User < UA < Transition.
uint64_t originImportance(CascadeOrigin origin, bool important) {
  switch (origin) {
    case CascadeOrigin::UserAgent: return important ? 7 : 1;
    case CascadeOrigin::User: return important ? 6 : 2;
    case CascadeOrigin::PresentationalHint:
    case CascadeOrigin::Author: return important ? 5 : 3;
    case CascadeOrigin::Animation: return 4;   // animations ignore !important (CSS Animations 1 §3)
    case CascadeOrigin::Transition: return 8;  // transitions always win
  }
  return 3;
}

// Cascade 5 §7.3.3 revert: rolling back from an origin ignores it and every origin above it (both importances).
int originRank(CascadeOrigin o) {
  switch (o) {
    case CascadeOrigin::UserAgent: return 0;
    case CascadeOrigin::User: return 1;
    case CascadeOrigin::PresentationalHint:
    case CascadeOrigin::Author: return 2;
    case CascadeOrigin::Animation: return 3;
    case CascadeOrigin::Transition: return 4;
  }
  return 2;
}

}  // namespace

CascadePriority CascadePriority::make(CascadeOrigin origin, bool important, uint16_t treeContextOrder,
                                      bool isInlineStyle, bool isTryStyle, bool isTryTacticsStyle,
                                      uint16_t layerOrder, uint16_t scopeDistance, uint32_t position) {
  // Cascade 5 §6.1 Context and §6.4 Layers: the order reverses for important declarations.
  const uint16_t context = important ? static_cast<uint16_t>(~treeContextOrder) : treeContextOrder;
  const uint16_t layer = important ? static_cast<uint16_t>(~layerOrder) : layerOrder;
  const uint16_t proximity = static_cast<uint16_t>(0xFFFF - scopeDistance);  // Cascade 6 §2.4: nearer wins
  CascadePriority p;
  p.high = originImportance(origin, important) << kOriginShift | uint64_t(context) << kContextShift |
           uint64_t(isInlineStyle) << kInlineShift | uint64_t(isTryStyle) << kTryShift |
           uint64_t(isTryTacticsStyle) << kTacticsShift | uint64_t(layer) << kLayerShift | proximity;
  p.position = position;
  return p;
}

CascadeOrigin CascadePriority::origin() const {
  switch (high >> kOriginShift) {
    case 1: case 7: return CascadeOrigin::UserAgent;
    case 2: case 6: return CascadeOrigin::User;
    case 4: return CascadeOrigin::Animation;
    case 8: return CascadeOrigin::Transition;
    default: return CascadeOrigin::Author;
  }
}

bool CascadePriority::isImportant() const {
  uint64_t v = high >> kOriginShift;
  return v >= 5 && v <= 7;
}
uint16_t CascadePriority::layerOrder() const { return static_cast<uint16_t>(high >> kLayerShift); }
uint16_t CascadePriority::treeContextOrder() const { return static_cast<uint16_t>(high >> kContextShift); }
bool CascadePriority::isInlineStyle() const { return (high >> kInlineShift) & 1; }
uint64_t CascadePriority::layerKey() const { return high >> kLayerShift; }

// --- MatchResult ----------------------------------------------------------------------------------------------

void MatchResult::addMatched(const css::CSSPropertyValueSet& properties, CascadeOrigin origin,
                             uint16_t treeContextOrder, bool isInline, uint16_t layerOrder, uint16_t scopeDistance,
                             uint8_t linkMatchType, bool isTryStyle, bool isTryTacticsStyle,
                             const dom::TreeScope* scope) {
  const uint32_t position = static_cast<uint32_t>(declarations.size());
  MatchedDeclarations m;
  m.properties = &properties;
  m.priority = CascadePriority::make(origin, false, treeContextOrder, isInline, isTryStyle, isTryTacticsStyle,
                                     layerOrder, scopeDistance, position);
  m.importantPriority = CascadePriority::make(origin, true, treeContextOrder, isInline, isTryStyle,
                                              isTryTacticsStyle, layerOrder, scopeDistance, position);
  m.linkMatchType = linkMatchType;
  m.isInline = isInline;
  m.treeScope = scope;
  declarations.push_back(m);
}

// --- token sequences --------------------------------------------------------------------------------------------

namespace {

using css::Token;
using css::TokenRange;
using css::TokenType;

constexpr size_t kMaxSubstitutedTokens = 100000;   // Blink caps substitution output as well (kMaxSubstitutionBytes)
constexpr size_t kMaxSubstitutedChars = 2 << 20;
// Chrome 156 has no fixed depth for var() chains (6000 resolve), nested fallbacks (300), nested if() (200) or
// @function call chains (500): only its stack bounds them. Substitution recursion here is bounded the same way, by
// the calling thread's remaining stack (a margin is kept for the parsers and builders below the deepest level), with
// these caps when the thread's stack cannot be queried and as an upper bound otherwise.
constexpr int kMaxSubstitutionDepth = 20000;
constexpr int kMaxSubstitutionDepthWithoutStackInfo = 64;
constexpr int kMaxFunctionDepth = 4000;

// The lowest stack address substitution may recurse to on this thread, 0 when unknown.
uintptr_t substitutionStackFloor() {
  uintptr_t top = 0;
  size_t size = 0;
#if defined(__APPLE__)
  top = reinterpret_cast<uintptr_t>(pthread_get_stackaddr_np(pthread_self()));  // the highest address
  size = pthread_get_stacksize_np(pthread_self());
#elif defined(__linux__)
  pthread_attr_t attr;
  if (pthread_getattr_np(pthread_self(), &attr) == 0) {
    void* low = nullptr;
    if (pthread_attr_getstack(&attr, &low, &size) == 0) top = reinterpret_cast<uintptr_t>(low) + size;
    pthread_attr_destroy(&attr);
  }
#endif
  if (!top || size < (256u << 10) || size > top) return 0;
  const size_t margin = std::min<size_t>(1u << 20, size / 2);
  return top - size + margin;
}

// True when one more level of var()/if()/@function substitution would recurse too deep.
bool substitutionTooDeep(size_t depth) {
  static thread_local const uintptr_t floor = substitutionStackFloor();
  if (!floor) return depth > static_cast<size_t>(kMaxSubstitutionDepthWithoutStackInfo);
  return depth > static_cast<size_t>(kMaxSubstitutionDepth) ||
         reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) < floor;
}

// CSS Syntax 3 §9: adjacent tokens that would tokenize differently when concatenated get a comment between them.
bool needsComment(const Token& a, const Token& b) {
  auto bIs = [&](std::initializer_list<TokenType> types) {
    for (TokenType t : types) {
      if (b.type == t) return true;
    }
    return false;
  };
  const bool bIdentLike = bIs({TokenType::Ident, TokenType::Function, TokenType::Url, TokenType::BadUrl});
  const bool bNumeric = bIs({TokenType::Number, TokenType::Percentage, TokenType::Dimension});
  switch (a.type) {
    case TokenType::Ident:
      return bIdentLike || bNumeric || b.isDelim('-') || b.type == TokenType::CDC || b.type == TokenType::LeftParen;
    case TokenType::AtKeyword: case TokenType::Hash: case TokenType::Dimension:
      return bIdentLike || bNumeric || b.isDelim('-') || b.type == TokenType::CDC;
    case TokenType::Number:
      return bIdentLike || bNumeric || b.isDelim('%') || b.isDelim('-');
    case TokenType::Delim:
      switch (a.delim) {
        case '#': case '-': return bIdentLike || bNumeric || b.isDelim('-');
        case '@': return bIdentLike || b.isDelim('-');
        case '.': case '+': return bNumeric;
        case '/': return b.isDelim('*');
        default: return false;
      }
    default: return false;
  }
}

// A substituted value: runs of tokens of live TokenizedTexts. Serialization keeps each run's original source text
// (comments included, as Blink's CSSVariableData does) and inserts a comment where two runs meet only when needed.
class TokenSeq {
 public:
  struct Run {
    RefPtr<const css::TokenizedText> text;
    const Token* begin;
    const Token* end;
    bool tainted = false;  // built from attribute text (Values 5 §7.7.2)
  };
  void append(const css::TokenizedText* text, const Token* b, const Token* e, bool tainted = false) {
    if (!text || b >= e) return;
    count_ += static_cast<size_t>(e - b);
    if (!runs_.empty() && runs_.back().text.get() == text && runs_.back().end == b &&
        runs_.back().tainted == tainted) {
      runs_.back().end = e;
      return;
    }
    runs_.push_back({RefPtr<const css::TokenizedText>(text), b, e, tainted});
  }
  void append(const TokenSeq& other) {
    for (const Run& r : other.runs_) append(r.text.get(), r.begin, r.end, r.tainted);
  }
  void appendText(const String& text, bool tainted = false) {
    RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(text.view());
    TokenRange r = t->range();
    append(t.get(), r.begin(), r.end(), tainted);
  }
  // Values 5 §7.7.2: a URL built from attr() tokens is invalid at computed-value time. True when a tainted run holds
  // a url token or sits inside url()/src()/image-set(); url tokens that came from the author's own text pass.
  bool urlTainted() const {
    std::vector<bool> stack;  // per open block: is it a url-like function
    size_t urlDepth = 0;
    for (const Run& r : runs_) {
      for (const Token* t = r.begin; t < r.end; ++t) {
        if (r.tainted && (t->type == TokenType::Url || t->type == TokenType::BadUrl || urlDepth > 0)) return true;
        switch (t->type) {
          case TokenType::Function: {
            const bool urlLike = css::identEquals(t->value, "url") || css::identEquals(t->value, "src") ||
                                 css::identEquals(t->value, "image-set") ||
                                 css::identEquals(t->value, "-webkit-image-set");
            stack.push_back(urlLike);
            if (urlLike) ++urlDepth;
            break;
          }
          case TokenType::LeftParen: case TokenType::LeftBracket: case TokenType::LeftBrace: stack.push_back(false); break;
          case TokenType::RightParen: case TokenType::RightBracket: case TokenType::RightBrace:
            if (!stack.empty()) {
              if (stack.back()) --urlDepth;
              stack.pop_back();
            }
            break;
          default: break;
        }
      }
    }
    return false;
  }
  bool overflowed() const { return count_ > kMaxSubstitutedTokens; }
  bool empty() const { return runs_.empty(); }
  void trimWhitespace() {
    while (!runs_.empty()) {
      Run& f = runs_.front();
      while (f.begin < f.end && f.begin->type == TokenType::Whitespace) ++f.begin;
      if (f.begin < f.end) break;
      runs_.erase(runs_.begin());
    }
    while (!runs_.empty()) {
      Run& l = runs_.back();
      while (l.end > l.begin && (l.end - 1)->type == TokenType::Whitespace) --l.end;
      if (l.end > l.begin) break;
      runs_.pop_back();
    }
  }
  // One original run (nothing substituted): the caller can reuse the specified value.
  bool isSingleRun(const css::TokenizedText* text, const Token* b, const Token* e) const {
    return runs_.size() == 1 && runs_[0].text.get() == text && runs_[0].begin == b && runs_[0].end == e;
  }
  String serialize() const {
    StringBuilder out;
    const Token* prev = nullptr;
    for (const Run& r : runs_) {
      if (prev && needsComment(*prev, *r.begin)) out.append("/**/");
      out.append(r.text->sourceText(*r.begin, *(r.end - 1)));
      prev = r.end - 1;
      if (out.length() > kMaxSubstitutedChars) break;
    }
    return out.releaseString();
  }
  bool usesAttr = false;

 private:
  std::vector<Run> runs_;
  size_t count_ = 0;
};

bool isDashedIdent(StringView s) { return s.size() > 2 && s[0] == '-' && s[1] == '-'; }

std::optional<css::CSSWideKeyword> wideKeywordOf(const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::CSSWide) return v.to<css::CSSWideKeywordValue>().keyword();
  // Custom properties keep their tokens; a lone CSS-wide keyword still means the keyword (CSS Variables 1 §2.3).
  if (v.kind() == css::CSSValue::Kind::Unparsed) {
    TokenRange r = v.to<css::CSSUnparsedValue>().tokens().trimmed();
    if (r.size() == 1 && r.peek().type == TokenType::Ident) return css::cssWideKeywordFromName(r.peek().value);
  }
  return std::nullopt;
}

// Splits `r` at top-level tokens of `type` (commas, semicolons).
std::vector<TokenRange> splitTopLevel(TokenRange r, TokenType type) {
  std::vector<TokenRange> parts;
  const Token* start = r.begin();
  while (!r.atEnd()) {
    if (r.peek().type == type) {
      parts.push_back(TokenRange(r.base(), start, r.begin()));
      r.consume();
      start = r.begin();
      continue;
    }
    r.consumeComponentValue();
  }
  parts.push_back(TokenRange(r.base(), start, r.end()));
  return parts;
}

// CSS Environment Variables 1 §2: the env() names Chrome 156 defines without a window-controls overlay or viewport
// segments (names are case-sensitive): the safe areas and the virtual keyboard are empty, the text scale is 1.
// nullptr for any other name (the fallback applies).
const char* environmentVariableValue(StringView name) {
  static const char* const kZeroLengths[] = {
      "safe-area-inset-top", "safe-area-inset-right", "safe-area-inset-bottom", "safe-area-inset-left",
      "safe-area-max-inset-top", "safe-area-max-inset-right", "safe-area-max-inset-bottom",
      "safe-area-max-inset-left", "keyboard-inset-top", "keyboard-inset-right", "keyboard-inset-bottom",
      "keyboard-inset-left", "keyboard-inset-width", "keyboard-inset-height"};
  auto is = [&name](std::string_view n) {
    if (name.size() != n.size()) return false;
    for (size_t i = 0; i < n.size(); ++i) {
      if (name[i] != static_cast<unsigned char>(n[i])) return false;
    }
    return true;
  };
  for (const char* n : kZeroLengths) {
    if (is(n)) return "0px";
  }
  if (is("preferred-text-scale")) return "1";
  return nullptr;
}

bool isFontProperty(css::PropertyId id) {
  if (id == css::PropertyId::TextRendering || id == css::PropertyId::WebkitFontSmoothing) return true;
  std::string_view n = css::propertyName(id);
  return n.starts_with("font-");
}

// The longhands applied before every other one (style.md §4 step 2), in this order.
const std::vector<css::PropertyId>& highPriorityProperties() {
  static const std::vector<css::PropertyId> list = [] {
    std::vector<css::PropertyId> v;
    for (const char* name : {"color-scheme", "forced-color-adjust", "zoom", "writing-mode", "text-orientation",
                             "direction", "-webkit-locale", "appearance", "math-depth", "math-style"}) {
      css::PropertyId id = css::propertyIdFromName(std::string_view(name));
      if (id != css::PropertyId::Invalid && id != css::PropertyId::Variable) v.push_back(id);
    }
    return v;
  }();
  return list;
}

bool isHighPriority(css::PropertyId id) {
  const auto& h = highPriorityProperties();
  return std::find(h.begin(), h.end(), id) != h.end();
}

// --- CSS Logical 1 §4 ------------------------------------------------------------------------------------------

// The physical side of a flow-relative one (CSS Writing Modes 4 §6.4 abstract-to-physical mapping).
const char* physicalSide(bool block, bool start, const WritingDirectionMode& wm) {
  using gfx::WritingMode;
  const bool ltr = wm.isLtr();
  if (block) {
    switch (wm.writingMode) {
      case WritingMode::HorizontalTb: return start ? "top" : "bottom";
      case WritingMode::VerticalRl: case WritingMode::SidewaysRl: return start ? "right" : "left";
      case WritingMode::VerticalLr: case WritingMode::SidewaysLr: return start ? "left" : "right";
    }
  }
  if (wm.writingMode == WritingMode::HorizontalTb) return start == ltr ? "left" : "right";
  if (wm.writingMode == WritingMode::SidewaysLr) return start == ltr ? "bottom" : "top";
  return start == ltr ? "top" : "bottom";
}

bool replaceOnce(std::string& s, std::string_view from, std::string_view to) {
  size_t i = s.find(from);
  if (i == std::string::npos) return false;
  s.replace(i, from.size(), to);
  return true;
}

}  // namespace

// CSS Logical 1 §4 (and Backgrounds 4 §6.2 logical corners): the physical longhand a flow-relative longhand maps to
// for a writing mode and direction; `id` itself when it is not flow-relative.
css::PropertyId logicalToPhysical(css::PropertyId id, const WritingDirectionMode& wm) {
  if (!css::propertyMeta(id).logical) return id;
  std::string name(css::propertyName(id));
  const bool horizontal = wm.isHorizontal();
  bool mapped = false;
  // Logical corners (CSS Backgrounds 4 §6.2, CSS Borders 4 corner-*-shape): <block>-<inline> names a physical
  // corner, written vertical side first.
  for (const char* b : {"start", "end"}) {
    for (const char* i : {"start", "end"}) {
      std::string corner = std::string("-") + b + "-" + i + "-";
      size_t at = name.find(corner);
      if (at == std::string::npos) continue;
      const char* bs = physicalSide(true, b[0] == 's', wm);
      const char* is = physicalSide(false, i[0] == 's', wm);
      name.replace(at, corner.size(), std::string("-") + (horizontal ? bs : is) + "-" + (horizontal ? is : bs) + "-");
      mapped = true;
      break;
    }
    if (mapped) break;
  }
  if (!mapped) {
    const struct { const char* from; bool block, start; } kSides[] = {
        {"block-start", true, true}, {"block-end", true, false}, {"inline-start", false, true},
        {"inline-end", false, false}};
    for (const auto& side : kSides) {
      if (replaceOnce(name, side.from, physicalSide(side.block, side.start, wm))) {
        mapped = true;
        break;
      }
    }
    if (mapped && name.starts_with("inset-")) name = name.substr(6);  // inset-block-start -> top
  }
  if (!mapped) {
    // Axis-relative longhands: *-inline / *-block (overflow, overscroll-behavior, scroll-*-type?) and sizes.
    if (name.ends_with("-block")) {
      name = name.substr(0, name.size() - 6) + (horizontal ? "-y" : "-x");
      mapped = true;
    } else if (name.ends_with("-inline")) {
      name = name.substr(0, name.size() - 7) + (horizontal ? "-x" : "-y");
      mapped = true;
    } else if (replaceOnce(name, "inline-size", horizontal ? "width" : "height")) {
      mapped = true;
    } else if (replaceOnce(name, "block-size", horizontal ? "height" : "width")) {
      mapped = true;
    }
  }
  if (!mapped) return id;
  css::PropertyId physical = css::propertyIdFromName(std::string_view(name));
  return physical == css::PropertyId::Invalid || physical == css::PropertyId::Variable ? id : physical;
}

// --- registered property syntax (CSS Properties and Values API 1 §5) -------------------------------------------

bool compileRegistrationSyntax(const String& syntax, RefPtr<const css::ValueGrammar>& grammar) {
  grammar = nullptr;
  if (!css::validPropertySyntax(syntax.view())) return false;
  String trimmed = syntax.stripWhitespace();
  if (trimmed == "*") return true;
  // The syntax string is a value definition (<length>+, a | <color>, ...): the generic grammar engine runs it.
  std::string error;
  grammar = css::ValueGrammar::compile(trimmed.toUtf8(), &error);
  return true;
}

RefPtr<const css::CSSValue> computeRegisteredValue(StyleResolverState* state, const css::CSSValue& parsed) {
  if (state) return builder::computeGenericValue(*state, parsed);
  return RefPtr<const css::CSSValue>(&parsed);
}

// --- StyleCascade::Impl -----------------------------------------------------------------------------------------

class StyleCascade::Impl {
 public:
  explicit Impl(StyleResolverState& state) : state_(state), engine_(state.engine()) {}

  struct Candidate {
    css::PropertyId id;
    AtomicString customName;
    const css::CSSValue* value;
    CascadePriority priority;
    uint32_t sequence;
    const dom::TreeScope* scope;
  };

  void add(const css::CSSPropertyValueSet& set, const CascadePriority& normal, const CascadePriority& important,
           const dom::TreeScope* scope) {
    for (size_t i = 0; i < set.size(); ++i) {
      const css::CSSPropertyValue& d = set.at(i);
      if (!d.value || d.id == css::PropertyId::Invalid) continue;
      Candidate c{d.id, d.customName, d.value.get(), d.important ? important : normal,
                  static_cast<uint32_t>(sequence_++), scope};
      if (d.id == css::PropertyId::Variable) {
        if (d.customName.isNull()) continue;
        customCandidates_.push_back(c);
      } else {
        candidates_.push_back(c);
      }
    }
  }

  void addSampled(css::PropertyId id, const AtomicString& custom, RefPtr<const css::CSSValue> v,
                  CascadeOrigin origin) {
    CascadePriority p = CascadePriority::make(origin, false, 0xFFFF, false, false, false, CascadePriority::kUnlayered,
                                              CascadePriority::kUnscoped, UINT32_MAX);
    Candidate c{id, custom, v.get(), p, static_cast<uint32_t>(sequence_++), nullptr};
    keep_.push_back(std::move(v));
    if (id == css::PropertyId::Variable) customCandidates_.push_back(c);
    else candidates_.push_back(c);
  }

  void addInterpolations(const ActiveInterpolations& list, CascadeOrigin origin) {
    for (const ActiveInterpolation& a : list) {
      if (!a.sample) continue;
      if (RefPtr<const css::CSSValue> v = a.sample(state_)) addSampled(a.id, a.customName, std::move(v), origin);
    }
  }
  void apply();
  bool usedAttr() const { return usedAttr_; }

  // Substitution entry for values outside the cascade (keyframes, try styles).
  RefPtr<const css::CSSValue> substituteLonghand(css::PropertyId, const css::CSSUnparsedValue&, bool uaOrigin,
                                                 const dom::TreeScope* scope);

 private:
  enum class State : uint8_t { Pending, InProgress, Done };
  struct CustomEntry {
    size_t begin = 0, end = 0;  // candidate range in customCandidates_
    State state = State::Pending;
    bool cyclic = false;
    RefPtr<const css::CSSValue> value;  // null: guaranteed-invalid
  };
  // One @function invocation (CSS Mixins 1 §2.4): bound parameters and the body's local custom properties.
  struct LocalEntry {
    const css::CSSValue* specified = nullptr;
    State state = State::Pending;
    RefPtr<const css::CSSValue> value;
  };
  struct FunctionFrame {
    const css::CSSFunctionRule* rule = nullptr;
    const FunctionFrame* caller = nullptr;
    const dom::TreeScope* scope = nullptr;
    std::unordered_map<AtomicString, RefPtr<const css::CSSValue>> params;
    std::unordered_map<AtomicString, LocalEntry> locals;
    const css::CSSValue* result = nullptr;
  };
  struct SubstContext {
    const css::TokenizedText* text = nullptr;
    const dom::TreeScope* scope = nullptr;
    FunctionFrame* frame = nullptr;
    bool uaOrigin = false;
    int depth = 0;
  };
  enum class Tri : uint8_t { False, True, Unknown };

  const Candidate* selectWinner(const Candidate* first, const Candidate* last, const css::CSSValue*& value,
                                bool custom);
  const css::CSSValue* resolveAutoBase(const css::CSSValue&);
  bool appearanceIsBase();
  void applyLonghand(css::PropertyId);
  void applyGroup(const Candidate* first, const Candidate* last, css::PropertyId target);
  RefPtr<const css::CSSValue> resolveValue(css::PropertyId, const css::CSSValue&, const Candidate&);
  RefPtr<const css::CSSValue> resolvePending(css::PropertyId, const css::CSSPendingSubstitutionValue&,
                                             const Candidate&);
  css::ParserContext parserContextFor(bool uaOrigin, const url::URL& base) const;

  // Custom properties.
  const css::CSSValue* resolveCustom(const AtomicString& name);
  const css::CSSValue* inheritedOrInitial(const AtomicString& name, bool forceInitial);
  const css::CSSValue* lookupVariable(const AtomicString& name, const SubstContext&);
  RefPtr<const css::CSSValue> computeCustom(const AtomicString& name, const css::CSSValue& specified,
                                            const PropertyRegistration*, const SubstContext&, bool& invalid);
  RefPtr<const css::CSSValue> finishCustomValue(const TokenSeq&, const css::CSSValue& specified,
                                                const css::CSSUnparsedValue&, const PropertyRegistration*,
                                                bool& invalid);
  void markCycle(const AtomicString& name);

  // Substitution.
  bool substitute(TokenRange, const SubstContext&, TokenSeq& out);
  bool isSubstitutionFunction(StringView name, const SubstContext&) const;
  bool rangeNeedsSubstitution(TokenRange, const SubstContext&) const;
  bool substituteFunction(const Token& fn, TokenRange args, const SubstContext&, TokenSeq& out);
  bool substituteVar(TokenRange args, const SubstContext&, TokenSeq& out);
  bool substituteEnv(TokenRange args, const SubstContext&, TokenSeq& out);
  bool substituteAttr(TokenRange args, const SubstContext&, TokenSeq& out);
  bool substituteIf(TokenRange args, const SubstContext&, TokenSeq& out);
  bool substituteAutoBase(TokenRange args, const SubstContext&, TokenSeq& out);
  bool callFunction(const AtomicString& name, TokenRange args, const SubstContext&, TokenSeq& out);
  bool appendValueTokens(const css::CSSValue&, TokenSeq& out);
  Tri evaluateCondition(TokenRange, const SubstContext&);
  Tri evaluateTest(TokenRange, const SubstContext&);
  Tri evaluateStyleQuery(TokenRange, const SubstContext&);
  const css::CSSValue* frameLookup(FunctionFrame&, const AtomicString& name, const SubstContext&, bool& found);
  void collectFunctionBody(const std::vector<RefPtr<css::CSSRule>>&, FunctionFrame&, int depth);
  RefPtr<const css::CSSValue> parseTyped(const String& syntax, const TokenSeq&, bool& ok);

  StyleResolverState& state_;
  StyleEngine& engine_;
  std::vector<Candidate> candidates_;
  std::vector<Candidate> customCandidates_;
  std::unordered_map<AtomicString, CustomEntry> customs_;
  std::vector<AtomicString> customStack_;
  std::vector<const css::CSSFunctionRule*> functionStack_;
  std::vector<RefPtr<const css::CSSValue>> keep_;
  std::unordered_map<const css::CSSValue*, std::vector<css::CSSPropertyValue>> pendingCache_;
  std::vector<bool> applied_;
  size_t sequence_ = 0;
  // CSS Properties and Values 1 §2.5: font-size / line-height being applied (registered custom properties with
  // font-relative units referenced from them form a cycle).
  std::optional<size_t> fontSizeStackBase_, lineHeightStackBase_;
  bool fontSizeCycle_ = false, lineHeightCycle_ = false;
  std::optional<bool> appearanceBase_;
  bool usedAttr_ = false;
};

// Cascade 5 §6 and §7.3: the winner of one property is the candidate with the highest priority (the later declaration
// on ties); revert continues below the candidate's origin, revert-layer below its layer, revert-rule with the next
// candidate (CSS Cascade 6). The UA's -internal-auto-base(a, b) picks its branch by `appearance` first (it may name a
// CSS-wide keyword). Returns null (unset) when everything was rolled back.
const StyleCascade::Impl::Candidate* StyleCascade::Impl::selectWinner(const Candidate* first, const Candidate* last,
                                                                       const css::CSSValue*& value, bool custom) {
  int maxRank = INT_MAX;
  std::vector<uint64_t> skippedLayers;
  for (const Candidate* it = last; it != first;) {
    --it;
    if (originRank(it->priority.origin()) >= maxRank) continue;
    if (std::find(skippedLayers.begin(), skippedLayers.end(), it->priority.layerKey()) != skippedLayers.end()) continue;
    const css::CSSValue* v = it->value;
    if (!custom && v->kind() == css::CSSValue::Kind::Function &&
        v->to<css::CSSFunctionValue>().name() == css::FunctionName::InternalAutoBase) {
      v = resolveAutoBase(*v);
      if (!v) continue;
    }
    std::optional<css::CSSWideKeyword> wide = custom ? wideKeywordOf(*v)
                                              : v->kind() == css::CSSValue::Kind::CSSWide
                                                    ? std::optional(v->to<css::CSSWideKeywordValue>().keyword())
                                                    : std::nullopt;
    if (wide == css::CSSWideKeyword::Revert) {
      maxRank = originRank(it->priority.origin());
      continue;
    }
    if (wide == css::CSSWideKeyword::RevertLayer) {
      skippedLayers.push_back(it->priority.layerKey());
      continue;
    }
    if (wide == css::CSSWideKeyword::RevertRule) continue;
    value = v;
    return it;
  }
  value = nullptr;
  return nullptr;
}

// ARCHITECTURE.md §15: -internal-auto-base(a, b) is `a` while appearance computes to auto or none (or any compat
// value), `b` for base / base-select.
bool StyleCascade::Impl::appearanceIsBase() {
  if (!appearanceBase_) {
    RefPtr<const css::CSSValue> v = computedValueForProperty(css::PropertyId::Appearance, state_.style().style(), {});
    appearanceBase_ = v && (v->isKeyword(css::Keyword::Base) || v->isKeyword(css::Keyword::BaseSelect));
  }
  return *appearanceBase_;
}

const css::CSSValue* StyleCascade::Impl::resolveAutoBase(const css::CSSValue& v) {
  const auto& items = v.to<css::CSSFunctionValue>().items();
  if (items.size() != 2) return nullptr;
  const css::CSSValue* chosen = items[appearanceIsBase() ? 1 : 0].get();
  return chosen;
}

css::ParserContext StyleCascade::Impl::parserContextFor(bool uaOrigin, const url::URL& base) const {
  css::ParserContext ctx;
  ctx.mode = uaOrigin ? css::ParserMode::UserAgent
             : state_.document().inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards;
  ctx.baseURL = base;
  return ctx;
}

RefPtr<const css::CSSValue> StyleCascade::Impl::substituteLonghand(css::PropertyId id, const css::CSSUnparsedValue& u,
                                                                   bool uaOrigin, const dom::TreeScope* scope) {
  SubstContext c;
  c.text = &u.text();
  c.scope = scope;
  c.uaOrigin = uaOrigin;
  TokenSeq seq;
  if (!substitute(u.tokens(), c, seq) || seq.overflowed()) return nullptr;
  if (seq.usesAttr) usedAttr_ = true;
  if (seq.urlTainted()) return nullptr;
  String text = seq.serialize();
  if (text.length() > kMaxSubstitutedChars) return nullptr;
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  css::ParserContext ctx = parserContextFor(uaOrigin, u.baseURL());
  RefPtr<const css::CSSValue> v = css::parseLonghandValue(id, tokens->range(), ctx);
  // A substituted value cannot contain further references (they were all replaced), so an unparsed result is a
  // value outside the grammar.
  if (!v || v->kind() == css::CSSValue::Kind::Unparsed || v->kind() == css::CSSValue::Kind::PendingSubstitution) {
    return nullptr;
  }
  return v;
}

// CSS Variables 1 §3 / css.md §6: a longhand of a shorthand whose value had references re-parses the substituted
// shorthand once (cached per value) and takes its own component.
RefPtr<const css::CSSValue> StyleCascade::Impl::resolvePending(css::PropertyId id,
                                                               const css::CSSPendingSubstitutionValue& pending,
                                                               const Candidate& c) {
  auto it = pendingCache_.find(&pending);
  if (it == pendingCache_.end()) {
    std::vector<css::CSSPropertyValue> out;
    const css::CSSUnparsedValue& u = pending.shorthandValue();
    const bool ua = c.priority.origin() == CascadeOrigin::UserAgent;
    SubstContext ctx;
    ctx.text = &u.text();
    ctx.scope = c.scope;
    ctx.uaOrigin = ua;
    TokenSeq seq;
    if (substitute(u.tokens(), ctx, seq) && !seq.overflowed() && !seq.urlTainted()) {
      if (seq.usesAttr) usedAttr_ = true;
      String text = seq.serialize();
      if (text.length() > kMaxSubstitutedChars) text = String();
      RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
      keep_.push_back(css::CSSUnparsedValue::create(tokens, tokens->range(), false, u.baseURL()));  // keeps tokens
      css::parseDeclarationValue(pending.shorthand(), AtomicString(), tokens->range(), false,
                                 parserContextFor(ua, u.baseURL()), out);
    }
    it = pendingCache_.emplace(&pending, std::move(out)).first;
  }
  // A flow-relative shorthand (`border-block: var(--x, red)`) re-parses into logical longhands while the candidate was
  // already mapped to its physical id, so compare in physical terms (CSS Logical 1 §4).
  const WritingDirectionMode wm = state_.style().style().writingDirection();
  for (const css::CSSPropertyValue& v : it->second) {
    if ((v.id == id || logicalToPhysical(v.id, wm) == id) && v.value) {
      if (v.value->kind() == css::CSSValue::Kind::PendingSubstitution) return nullptr;
      return v.value;
    }
  }
  return nullptr;
}

RefPtr<const css::CSSValue> StyleCascade::Impl::resolveValue(css::PropertyId id, const css::CSSValue& v,
                                                             const Candidate& c) {
  switch (v.kind()) {
    case css::CSSValue::Kind::Unparsed:
      return substituteLonghand(id, v.to<css::CSSUnparsedValue>(), c.priority.origin() == CascadeOrigin::UserAgent,
                                c.scope);
    case css::CSSValue::Kind::PendingSubstitution: {
      RefPtr<const css::CSSValue> r = resolvePending(id, v.to<css::CSSPendingSubstitutionValue>(), c);
      if (r && r->kind() == css::CSSValue::Kind::Function &&
          r->to<css::CSSFunctionValue>().name() == css::FunctionName::InternalAutoBase) {
        const css::CSSValue* chosen = resolveAutoBase(*r);
        return chosen ? RefPtr<const css::CSSValue>(chosen) : nullptr;
      }
      return r;
    }
    default:
      return RefPtr<const css::CSSValue>(&v);
  }
}

void StyleCascade::Impl::applyGroup(const Candidate* first, const Candidate* last, css::PropertyId target) {
  const css::CSSValue* winner = nullptr;
  const Candidate* c = first == last ? nullptr : selectWinner(first, last, winner, false);
  RefPtr<const css::CSSValue> value;
  if (c && winner) value = resolveValue(target, *winner, *c);
  // A value invalid at computed-value time (or fully reverted) behaves as unset (CSS Variables 1 §3.1).
  if (target == css::PropertyId::FontSize && fontSizeCycle_) value = nullptr;
  if (target == css::PropertyId::LineHeight && lineHeightCycle_) value = nullptr;
  const css::CSSValue& applied = value ? *value : css::CSSWideKeywordValue::get(css::CSSWideKeyword::Unset);
  if (value) keep_.push_back(value);
  builder::applyProperty(target, state_, applied);
}

void StyleCascade::Impl::applyLonghand(css::PropertyId id) {
  auto range = std::equal_range(candidates_.begin(), candidates_.end(), id, [](const auto& a, const auto& b) {
    auto key = [](const auto& x) {
      if constexpr (std::is_same_v<std::decay_t<decltype(x)>, css::PropertyId>) return static_cast<uint16_t>(x);
      else return static_cast<uint16_t>(x.id);
    };
    return key(a) < key(b);
  });
  if (range.first == range.second) return;
  const size_t index = static_cast<size_t>(id);
  if (index < applied_.size() && applied_[index]) return;
  if (index < applied_.size()) applied_[index] = true;
  if (id == css::PropertyId::FontSize) fontSizeStackBase_ = customStack_.size();
  if (id == css::PropertyId::LineHeight) lineHeightStackBase_ = customStack_.size();
  applyGroup(&*range.first, &*range.first + (range.second - range.first), id);
  fontSizeStackBase_.reset();
  lineHeightStackBase_.reset();
}

// style.md §4 apply order.
void StyleCascade::Impl::apply() {
  auto byPropertyThenPriority = [](const Candidate& a, const Candidate& b) {
    if (a.id != b.id) return static_cast<uint16_t>(a.id) < static_cast<uint16_t>(b.id);
    if (!(a.priority == b.priority)) return a.priority < b.priority;
    return a.sequence < b.sequence;
  };
  std::sort(candidates_.begin(), candidates_.end(), byPropertyThenPriority);
  std::sort(customCandidates_.begin(), customCandidates_.end(), [](const Candidate& a, const Candidate& b) {
    if (!(a.customName == b.customName)) return a.customName < b.customName;
    if (!(a.priority == b.priority)) return a.priority < b.priority;
    return a.sequence < b.sequence;
  });
  for (size_t i = 0; i < customCandidates_.size();) {
    size_t j = i;
    while (j < customCandidates_.size() && customCandidates_[j].customName == customCandidates_[i].customName) ++j;
    CustomEntry& e = customs_[customCandidates_[i].customName];
    e.begin = i;
    e.end = j;
    i = j;
  }
  applied_.assign(css::kPropertyCount, false);

  // (2) High-priority longhands; zoom changes every later length conversion.
  for (css::PropertyId id : highPriorityProperties()) {
    applyLonghand(id);
    if (id == css::PropertyId::Zoom) state_.applyZoom();
  }
  // Fonts: font-size first (em in it is the parent's), then the other font longhands, then the font itself.
  applyLonghand(css::PropertyId::FontSize);
  for (const Candidate& c : candidates_) {
    if (isFontProperty(c.id)) applyLonghand(c.id);
  }
  state_.applyFont();
  applyLonghand(css::PropertyId::LineHeight);
  state_.updateLineHeightUnits();

  // (3) CSS Logical 1 §4: flow-relative longhands map to physical ones with the now-known writing mode and
  // direction; the cascade then resolves each physical property over both spellings (last declared wins).
  const WritingDirectionMode wm = state_.style().style().writingDirection();
  std::vector<Candidate> rest;
  rest.reserve(candidates_.size());
  for (const Candidate& c : candidates_) {
    if (applied_[static_cast<size_t>(c.id)] || isHighPriority(c.id) || isFontProperty(c.id) ||
        c.id == css::PropertyId::LineHeight) {
      continue;
    }
    Candidate m = c;
    m.id = logicalToPhysical(c.id, wm);
    rest.push_back(m);
  }
  std::sort(rest.begin(), rest.end(), byPropertyThenPriority);
  // (4) Every other longhand.
  for (size_t i = 0; i < rest.size();) {
    size_t j = i;
    while (j < rest.size() && rest[j].id == rest[i].id) ++j;
    applyGroup(&rest[i], &rest[i] + (j - i), rest[i].id);
    i = j;
  }
  // (1, completed) Custom properties not referenced by anything still get their computed values.
  std::vector<AtomicString> names;
  names.reserve(customs_.size());
  for (const auto& [name, entry] : customs_) names.push_back(name);
  for (const AtomicString& name : names) resolveCustom(name);
  if (usedAttr_) state_.style().setDependsOnAttributes(true);
}

// --- custom properties ------------------------------------------------------------------------------------------

// The value a custom property has without a declaration on this element: the parent's for inherited properties,
// else the registered initial value (CSS Variables 1 §2, Properties and Values 1 §2.4). Null: guaranteed-invalid.
const css::CSSValue* StyleCascade::Impl::inheritedOrInitial(const AtomicString& name, bool forceInitial) {
  const PropertyRegistration* reg = engine_.registeredProperty(name);
  const ComputedStyle* parent = state_.parentStyle();
  if (forceInitial) return reg ? reg->initialValue.get() : nullptr;
  if (!reg || reg->inherits) {
    if (parent) {
      if (const css::CSSValue* v = parent->customProperties().get(name)) return v;
    }
    return reg ? reg->initialValue.get() : nullptr;
  }
  return reg->initialValue.get();
}

void StyleCascade::Impl::markCycle(const AtomicString& name) {
  auto it = std::find(customStack_.begin(), customStack_.end(), name);
  for (; it != customStack_.end(); ++it) customs_[*it].cyclic = true;
}

const css::CSSValue* StyleCascade::Impl::resolveCustom(const AtomicString& name) {
  auto found = customs_.find(name);
  if (found == customs_.end()) return inheritedOrInitial(name, false);
  CustomEntry& entry = found->second;
  if (entry.state == State::Done) return entry.value.get();
  if (entry.state == State::InProgress) {  // CSS Variables 1 §2.3: a dependency cycle
    markCycle(name);
    return nullptr;
  }
  if (substitutionTooDeep(customStack_.size())) return nullptr;
  entry.state = State::InProgress;
  customStack_.push_back(name);
  const PropertyRegistration* reg = engine_.registeredProperty(name);
  const css::CSSValue* winner = nullptr;
  const Candidate* c = selectWinner(customCandidates_.data() + entry.begin, customCandidates_.data() + entry.end,
                                    winner, true);
  RefPtr<const css::CSSValue> value;
  bool invalid = false;
  if (!c || !winner) {
    value = inheritedOrInitial(name, false);  // everything reverted: unset (custom properties inherit)
  } else if (auto wide = wideKeywordOf(*winner)) {
    switch (*wide) {
      case css::CSSWideKeyword::Initial: value = inheritedOrInitial(name, true); break;
      case css::CSSWideKeyword::Inherit: {
        const css::CSSValue* p = state_.parentStyle() ? state_.parentStyle()->customProperties().get(name) : nullptr;
        value = p ? p : inheritedOrInitial(name, true);
        break;
      }
      default: value = inheritedOrInitial(name, false); break;  // unset
    }
  } else {
    SubstContext ctx;
    ctx.scope = c->scope;
    ctx.uaOrigin = c->priority.origin() == CascadeOrigin::UserAgent;
    value = computeCustom(name, *winner, reg, ctx, invalid);
  }
  customStack_.pop_back();
  // Properties and Values 1 §2.4: an invalid registered value computes as unset; an unregistered one is the
  // guaranteed-invalid value.
  if (entry.cyclic || invalid) value = reg ? inheritedOrInitial(name, false) : nullptr;
  entry.value = value;
  entry.state = State::Done;
  state_.style().setCustomProperty(name, value, !reg || reg->inherits);
  return entry.value.get();
}

RefPtr<const css::CSSValue> StyleCascade::Impl::computeCustom(const AtomicString& name, const css::CSSValue& specified,
                                                              const PropertyRegistration* reg,
                                                              const SubstContext& base, bool& invalid) {
  if (specified.kind() != css::CSSValue::Kind::Unparsed) {
    // An animated or otherwise pre-parsed value (interpolations sample computed values).
    return RefPtr<const css::CSSValue>(&specified);
  }
  const auto& u = specified.to<css::CSSUnparsedValue>();
  SubstContext ctx = base;
  ctx.text = &u.text();
  TokenSeq seq;
  if (!substitute(u.tokens(), ctx, seq) || seq.overflowed()) {
    invalid = true;
    return nullptr;
  }
  (void)name;
  if (seq.usesAttr) usedAttr_ = true;
  return finishCustomValue(seq, specified, u, reg, invalid);
}

RefPtr<const css::CSSValue> StyleCascade::Impl::finishCustomValue(const TokenSeq& seqIn, const css::CSSValue& specified,
                                                                  const css::CSSUnparsedValue& u,
                                                                  const PropertyRegistration* reg, bool& invalid) {
  TokenSeq seq = seqIn;
  seq.trimWhitespace();
  const bool unchanged = seq.isSingleRun(&u.text(), u.tokens().begin(), u.tokens().end());
  if (!reg || !reg->grammar) {
    if (unchanged) return RefPtr<const css::CSSValue>(&specified);
    String text = seq.serialize();
    if (text.length() > kMaxSubstitutedChars) {
      invalid = true;
      return nullptr;
    }
    RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
    return css::CSSUnparsedValue::create(tokens, tokens->range(), false, u.baseURL());
  }
  // Properties and Values 1 §2.4: the substituted tokens must match the registered syntax; the computed value is
  // the property-independent computed form of the parsed value.
  String text = seq.serialize();
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  css::ParserContext ctx = parserContextFor(false, u.baseURL());
  RefPtr<const css::CSSValue> parsed = reg->grammar->parse(tokens->range(), ctx);
  if (!parsed) {
    invalid = true;
    return nullptr;
  }
  // §2.5 dependency cycles via relative units: a font-relative length referenced while font-size (or lh while
  // line-height) is being computed is a cycle; both sides are invalid at computed-value time.
  auto usesUnits = [&](std::initializer_list<const char*> units) {
    for (const Token& t : tokens->tokens()) {
      if (t.type != TokenType::Dimension) continue;
      for (const char* unit : units) {
        if (css::identEquals(t.unit, unit)) return true;
      }
    }
    return false;
  };
  const bool root = state_.isRootElement();
  if (fontSizeStackBase_ && (usesUnits({"em", "ex", "cap", "ch", "ic", "lh"}) ||
                             (root && usesUnits({"rem", "rex", "rcap", "rch", "ric", "rlh"})))) {
    for (size_t i = *fontSizeStackBase_; i < customStack_.size(); ++i) customs_[customStack_[i]].cyclic = true;
    fontSizeCycle_ = true;
    invalid = true;
    return nullptr;
  }
  if (lineHeightStackBase_ && (usesUnits({"lh"}) || (root && usesUnits({"rlh"})))) {
    for (size_t i = *lineHeightStackBase_; i < customStack_.size(); ++i) customs_[customStack_[i]].cyclic = true;
    lineHeightCycle_ = true;
    invalid = true;
    return nullptr;
  }
  RefPtr<const css::CSSValue> computed = computeRegisteredValue(&state_, *parsed);
  if (state_.takeComputedValueInvalid() || !computed) {
    invalid = true;
    return nullptr;
  }
  keep_.push_back(css::CSSUnparsedValue::create(tokens, tokens->range(), false, u.baseURL()));
  return computed;
}

// --- substitution (CSS Values 5 §7-§8 "substitute arbitrary substitution functions") -----------------------------

bool StyleCascade::Impl::isSubstitutionFunction(StringView name, const SubstContext& c) const {
  if (css::identEquals(name, "var") || css::identEquals(name, "env") || css::identEquals(name, "attr") ||
      css::identEquals(name, "if")) {
    return true;
  }
  if (c.uaOrigin && css::identEquals(name, "-internal-auto-base")) return true;
  return isDashedIdent(name);
}

bool StyleCascade::Impl::rangeNeedsSubstitution(TokenRange r, const SubstContext& c) const {
  for (const Token* t = r.begin(); t < r.end(); ++t) {
    if (t->type == TokenType::Function && isSubstitutionFunction(t->value, c)) return true;
  }
  return false;
}

bool StyleCascade::Impl::substitute(TokenRange r, const SubstContext& c, TokenSeq& out) {
  if (substitutionTooDeep(static_cast<size_t>(c.depth)) || out.overflowed()) return false;
  const Token* runStart = r.begin();
  const Token* const end = r.end();
  while (!r.atEnd()) {
    const Token& t = r.peek();
    if (t.type == TokenType::Function && isSubstitutionFunction(t.value, c)) {
      out.append(c.text, runStart, &t);
      const Token* fn = &t;
      TokenRange args = r.consumeBlock();
      SubstContext inner = c;
      ++inner.depth;
      if (!substituteFunction(*fn, args, inner, out)) return false;
      runStart = r.begin();
      continue;
    }
    if (t.opensBlock()) {
      TokenRange probe = r;
      TokenRange whole = probe.consumeComponentValue();
      if (!rangeNeedsSubstitution(whole, c)) {
        r = probe;
        continue;
      }
      const Token* opener = r.begin();
      TokenRange contents = r.consumeBlock();
      out.append(c.text, runStart, opener + 1);
      SubstContext inner = c;
      ++inner.depth;
      if (!substitute(contents, inner, out)) return false;
      runStart = contents.end();
      continue;
    }
    r.consume();
  }
  out.append(c.text, runStart, end);
  return !out.overflowed();
}

bool StyleCascade::Impl::substituteFunction(const Token& fn, TokenRange args, const SubstContext& c, TokenSeq& out) {
  StringView name = fn.value;
  if (css::identEquals(name, "var")) return substituteVar(args, c, out);
  if (css::identEquals(name, "env")) return substituteEnv(args, c, out);
  if (css::identEquals(name, "attr")) return substituteAttr(args, c, out);
  if (css::identEquals(name, "if")) return substituteIf(args, c, out);
  if (css::identEquals(name, "-internal-auto-base")) return substituteAutoBase(args, c, out);
  return callFunction(AtomicString(name), args, c, out);
}

bool StyleCascade::Impl::appendValueTokens(const css::CSSValue& v, TokenSeq& out) {
  if (v.kind() == css::CSSValue::Kind::Unparsed) {
    const auto& u = v.to<css::CSSUnparsedValue>();
    TokenRange r = u.tokens();
    out.append(&u.text(), r.begin(), r.end());
    return true;
  }
  out.appendText(v.cssText());  // a registered property substitutes its computed value, serialized
  return true;
}

// CSS Variables 1 §3: var( <custom-property-name> , <declaration-value>? ).
bool StyleCascade::Impl::substituteVar(TokenRange args, const SubstContext& c, TokenSeq& out) {
  args.consumeWhitespace();
  if (args.peek().type != TokenType::Ident || !isDashedIdent(args.peek().value)) return false;
  AtomicString name(args.consume().value);
  args.consumeWhitespace();
  bool hasFallback = false;
  if (!args.atEnd()) {
    if (args.peek().type != TokenType::Comma) return false;
    args.consume();
    hasFallback = true;
  }
  const css::CSSValue* value = lookupVariable(name, c);
  if (value) return appendValueTokens(*value, out);
  if (!hasFallback) return false;
  TokenSeq fallback;
  if (!substitute(args, c, fallback)) return false;
  fallback.trimWhitespace();
  out.append(fallback);
  out.usesAttr |= fallback.usesAttr;
  return true;
}

// CSS Environment Variables 1 §3: env( <custom-ident> <integer>* , <declaration-value>? ): a defined name's value,
// else the fallback (environmentVariableValue lists the names).
bool StyleCascade::Impl::substituteEnv(TokenRange args, const SubstContext& c, TokenSeq& out) {
  args.consumeWhitespace();
  if (args.peek().type != TokenType::Ident) return false;
  StringView name = args.consume().value;
  args.consumeWhitespace();
  while (args.peek().type == TokenType::Number && args.peek().numericKind == css::NumericKind::Integer) {
    args.consumeIncludingWhitespace();
  }
  bool hasFallback = false;
  if (!args.atEnd()) {
    if (args.peek().type != TokenType::Comma) return false;
    args.consume();
    hasFallback = true;
  }
  if (const char* value = environmentVariableValue(name)) {
    out.appendText(String(value));
    return true;
  }
  if (!hasFallback) return false;
  TokenSeq fallback;
  if (!substitute(args, c, fallback)) return false;
  fallback.trimWhitespace();
  out.append(fallback);
  return true;
}

// CSS Values 5 §7.7 attr( <attr-name> <attr-type>? , <declaration-value>? ) as Chrome 133 ships it: no type is a
// <string>; raw-string is the same; type(<syntax>) parses the attribute against the syntax; a dimension unit or %
// appends that unit to a number. Any other type keyword (including the legacy `string`) is invalid and uses the
// fallback, else the value is invalid at computed-value time. A missing attribute uses the fallback, else the empty
// string for no type (invalid for raw-string and the other types).
bool StyleCascade::Impl::substituteAttr(TokenRange args, const SubstContext& c, TokenSeq& out) {
  args.consumeWhitespace();
  if (args.peek().type != TokenType::Ident) return false;
  AtomicString attrName(args.consume().value);
  // Chrome 156 does not accept the namespace syntax `attr(ns|name)`: the declaration is invalid.
  if (args.peek().isDelim('|')) return false;
  args.consumeWhitespace();
  enum class Kind { String, RawString, Typed, Unit, Invalid } kind = Kind::String;
  String syntax, unit;
  if (args.peek().type == TokenType::Function && css::identEquals(args.peek().value, "type")) {
    TokenRange inner = args.consumeBlock().trimmed();
    syntax = inner.serialize();
    kind = Kind::Typed;
    args.consumeWhitespace();
  } else if (args.peek().type == TokenType::Ident && css::identEquals(args.peek().value, "raw-string")) {
    args.consumeIncludingWhitespace();
    kind = Kind::RawString;
  } else if (args.peek().type == TokenType::Ident && css::unitFromName(args.peek().value) &&
             css::categoryOf(*css::unitFromName(args.peek().value)) != css::UnitCategory::Number) {
    unit = String(args.consumeIncludingWhitespace().value).toLowerASCII();
    kind = Kind::Unit;
  } else if (args.peek().isDelim('%')) {
    args.consumeIncludingWhitespace();
    unit = String("%");
    kind = Kind::Unit;
  } else if (args.peek().type == TokenType::Ident) {
    args.consumeIncludingWhitespace();  // an unknown <attr-type>: invalid, so the fallback or nothing
    kind = Kind::Invalid;
  }
  bool hasFallback = false;
  if (!args.atEnd()) {
    if (args.peek().type != TokenType::Comma) return false;
    args.consume();
    hasFallback = true;
  }
  out.usesAttr = true;
  const dom::Element& element = state_.element();
  const AtomicString& stored = element.getAttribute(attrName);  // DOM semantics: lowercased for HTML elements
  auto useFallback = [&]() {
    if (!hasFallback) {
      if (kind == Kind::String && stored.isNull()) {
        out.appendText(String("''"));
        return true;
      }
      return false;
    }
    TokenSeq fallback;
    if (!substitute(args, c, fallback)) return false;
    fallback.trimWhitespace();
    out.append(fallback);
    return true;
  };
  if (stored.isNull() || kind == Kind::Invalid) return useFallback();
  switch (kind) {
    case Kind::Invalid: return useFallback();
    case Kind::String:
    case Kind::RawString:
      out.appendText(css::serializeString(stored.view()), true);
      return true;
    case Kind::Unit: {
      RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(stored.view());
      TokenRange r = t->range().trimmed();
      if (r.size() != 1 || r.peek().type != TokenType::Number) return useFallback();
      out.appendText(css::serializeNumber(r.peek().number) + unit, true);
      return true;
    }
    case Kind::Typed: {
      RefPtr<const css::ValueGrammar> grammar;
      if (!compileRegistrationSyntax(syntax, grammar)) return useFallback();
      RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(stored.view());
      TokenRange r = t->range().trimmed();
      if (grammar) {
        css::ParserContext ctx = parserContextFor(false, state_.document().baseURL());
        // Values 5 §7.7.1: the attribute must not itself contain substitution functions.
        if (css::containsSubstitutionFunction(r) || !grammar->parse(r, ctx)) return useFallback();
      }
      out.append(t.get(), r.begin(), r.end(), true);
      return true;
    }
  }
  return false;
}

// UA sheets: -internal-auto-base(a, b) inside a larger value (a pending shorthand): the branch for `appearance`.
bool StyleCascade::Impl::substituteAutoBase(TokenRange args, const SubstContext& c, TokenSeq& out) {
  std::vector<TokenRange> parts = splitTopLevel(args, TokenType::Comma);
  if (parts.size() != 2) return false;
  TokenSeq chosen;
  if (!substitute(parts[appearanceIsBase() ? 1 : 0].trimmed(), c, chosen)) return false;
  out.append(chosen);
  return true;
}

// CSS Values 5 §8.1 if( [ <if-condition> : <declaration-value>? ; ]* ...): the first branch whose condition is true;
// no true branch is invalid at computed-value time (Chrome 156). Conditions use three-valued logic.
bool StyleCascade::Impl::substituteIf(TokenRange args, const SubstContext& c, TokenSeq& out) {
  for (TokenRange branch : splitTopLevel(args, TokenType::Semicolon)) {
    TokenRange b = branch.trimmed();
    if (b.atEnd()) continue;
    const Token* colon = nullptr;
    for (TokenRange scan = b; !scan.atEnd();) {
      if (scan.peek().type == TokenType::Colon) {
        colon = scan.begin();
        break;
      }
      scan.consumeComponentValue();
    }
    if (!colon) return false;
    TokenRange condition = TokenRange(b.base(), b.begin(), colon).trimmed();
    TokenRange value = TokenRange(b.base(), colon + 1, b.end()).trimmed();
    Tri result = Tri::False;
    if (condition.size() == 1 && condition.peek().type == TokenType::Ident &&
        css::identEquals(condition.peek().value, "else")) {
      result = Tri::True;
    } else {
      result = evaluateCondition(condition, c);
    }
    if (result != Tri::True) continue;
    TokenSeq v;
    if (!substitute(value, c, v)) return false;
    v.trimWhitespace();
    out.append(v);
    out.usesAttr |= v.usesAttr;
    return true;
  }
  return false;
}

// <boolean-expr[ <if-test> ]> (CSS Values 5 §8.1, Media Queries 4 §3.1 three-valued logic).
StyleCascade::Impl::Tri StyleCascade::Impl::evaluateCondition(TokenRange r, const SubstContext& c) {
  r = r.trimmed();
  if (substitutionTooDeep(static_cast<size_t>(c.depth))) return Tri::Unknown;
  auto group = [&](TokenRange& cur) -> Tri {
    cur.consumeWhitespace();
    const Token& t = cur.peek();
    if (t.type == TokenType::LeftParen) {
      TokenRange inside = cur.consumeBlock();
      SubstContext inner = c;
      ++inner.depth;
      return evaluateCondition(inside, inner);
    }
    if (t.type == TokenType::Function) {
      const Token* start = cur.begin();
      cur.consumeComponentValue();
      return evaluateTest(TokenRange(cur.base(), start, cur.begin()), c);
    }
    cur.consumeComponentValue();
    return Tri::Unknown;  // <general-enclosed>
  };
  if (r.peek().type == TokenType::Ident && css::identEquals(r.peek().value, "not")) {
    r.consumeIncludingWhitespace();
    Tri v = group(r);
    r.consumeWhitespace();
    if (!r.atEnd()) return Tri::Unknown;
    return v == Tri::True ? Tri::False : v == Tri::False ? Tri::True : Tri::Unknown;
  }
  Tri acc = group(r);
  int op = 0;  // 1 = and, 2 = or
  while (true) {
    r.consumeWhitespace();
    if (r.atEnd()) break;
    if (r.peek().type != TokenType::Ident) return Tri::Unknown;
    int thisOp = css::identEquals(r.peek().value, "and") ? 1 : css::identEquals(r.peek().value, "or") ? 2 : 0;
    if (!thisOp || (op && thisOp != op)) return Tri::Unknown;  // mixing and/or needs parentheses
    op = thisOp;
    r.consumeIncludingWhitespace();
    Tri next = group(r);
    if (op == 1) {
      acc = acc == Tri::False || next == Tri::False ? Tri::False
            : acc == Tri::True && next == Tri::True ? Tri::True : Tri::Unknown;
    } else {
      acc = acc == Tri::True || next == Tri::True ? Tri::True
            : acc == Tri::False && next == Tri::False ? Tri::False : Tri::Unknown;
    }
  }
  return acc;
}

StyleCascade::Impl::Tri StyleCascade::Impl::evaluateTest(TokenRange whole, const SubstContext& c) {
  const Token& fn = whole.peek();
  TokenRange inside = whole.consumeBlock().trimmed();
  if (css::identEquals(fn.value, "style")) return evaluateStyleQuery(inside, c);
  if (css::identEquals(fn.value, "supports")) {
    // supports( <ident> : <declaration-value> | <supports-condition> ).
    TokenSeq seq;
    if (!substitute(inside, c, seq)) return Tri::False;
    return css::supportsConditionText(seq.serialize().view()) ? Tri::True : Tri::False;
  }
  if (css::identEquals(fn.value, "media")) {
    // media( <media-feature> | <media-condition> ): evaluated as one media-in-parens; a test that is neither true
    // nor false (an unknown feature, a media type) is unknown.
    TokenSeq seq;
    if (!substitute(inside, c, seq)) return Tri::Unknown;
    String text = seq.serialize();
    const css::MediaEnvironment& env = engine_.mediaEnvironment();
    String wrapped = String("(") + text + String(")");
    if (css::MediaQuerySet::parse(wrapped.view())->evaluate(env)) return Tri::True;
    String negated = String("not (") + text + String(")");
    return css::MediaQuerySet::parse(negated.view())->evaluate(env) ? Tri::False : Tri::Unknown;
  }
  return Tri::Unknown;
}

// style( <style-query> ) in if() (CSS Values 5 §8.1, Conditional 5 §6.3 semantics): tests the element's own computed
// custom property values. `style(--x)` is true when --x is not the guaranteed-invalid or its initial value.
StyleCascade::Impl::Tri StyleCascade::Impl::evaluateStyleQuery(TokenRange r, const SubstContext& c) {
  r = r.trimmed();
  if (r.peek().type == TokenType::LeftParen || (r.peek().type == TokenType::Ident &&
                                                 css::identEquals(r.peek().value, "not"))) {
    return evaluateCondition(r, c);  // a <style-condition> of parenthesized features
  }
  if (r.peek().type != TokenType::Ident || !isDashedIdent(r.peek().value)) return Tri::Unknown;
  AtomicString name(r.consume().value);
  r.consumeWhitespace();
  const css::CSSValue* actual = lookupVariable(name, c);
  if (r.atEnd()) {
    const PropertyRegistration* reg = engine_.registeredProperty(name);
    if (!actual) return Tri::False;
    if (reg && reg->initialValue && actual->equals(*reg->initialValue)) return Tri::False;
    return Tri::True;
  }
  if (r.peek().type != TokenType::Colon) return Tri::Unknown;
  r.consume();
  TokenSeq expected;
  if (!substitute(r.trimmed(), c, expected)) return Tri::False;
  expected.trimWhitespace();
  if (!actual) return Tri::False;
  String expectedText = expected.serialize();
  if (const PropertyRegistration* reg = engine_.registeredProperty(name); reg && reg->grammar) {
    bool ok = true;
    RefPtr<const css::CSSValue> v = parseTyped(reg->syntax, expected, ok);
    if (!ok || !v) return Tri::False;
    return v->equals(*actual) || v->cssText() == actual->cssText() ? Tri::True : Tri::False;
  }
  String actualText = actual->cssText().stripWhitespace();
  return actualText == expectedText.stripWhitespace() ? Tri::True : Tri::False;
}

RefPtr<const css::CSSValue> StyleCascade::Impl::parseTyped(const String& syntax, const TokenSeq& seq, bool& ok) {
  RefPtr<const css::ValueGrammar> grammar;
  ok = compileRegistrationSyntax(syntax, grammar);
  String text = seq.serialize();
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  if (!ok) return nullptr;
  if (!grammar) return css::CSSUnparsedValue::create(tokens, tokens->range().trimmed(), false, url::URL());
  css::ParserContext ctx = parserContextFor(false, state_.document().baseURL());
  RefPtr<const css::CSSValue> parsed = grammar->parse(tokens->range(), ctx);
  if (!parsed) {
    ok = false;
    return nullptr;
  }
  RefPtr<const css::CSSValue> computed = computeRegisteredValue(&state_, *parsed);
  if (state_.takeComputedValueInvalid() || !computed) {
    ok = false;
    return nullptr;
  }
  return computed;
}

const css::CSSValue* StyleCascade::Impl::lookupVariable(const AtomicString& name, const SubstContext& c) {
  for (FunctionFrame* f = c.frame; f; f = const_cast<FunctionFrame*>(f->caller)) {
    bool found = false;
    const css::CSSValue* v = frameLookup(*f, name, c, found);
    if (found) return v;
  }
  return resolveCustom(name);
}

// CSS Mixins 1 §2.4: parameters and the body's locals shadow the caller's custom properties; locals resolve lazily
// with the same cycle rule as custom properties.
const css::CSSValue* StyleCascade::Impl::frameLookup(FunctionFrame& f, const AtomicString& name,
                                                     const SubstContext& c, bool& found) {
  auto local = f.locals.find(name);
  if (local != f.locals.end()) {
    found = true;
    LocalEntry& e = local->second;
    if (e.state == State::Done) return e.value.get();
    if (e.state == State::InProgress) return nullptr;
    e.state = State::InProgress;
    RefPtr<const css::CSSValue> value;
    if (e.specified && e.specified->kind() == css::CSSValue::Kind::Unparsed) {
      const auto& u = e.specified->to<css::CSSUnparsedValue>();
      SubstContext inner = c;
      inner.text = &u.text();
      inner.frame = &f;
      inner.scope = f.scope;
      ++inner.depth;
      TokenSeq seq;
      if (auto wide = wideKeywordOf(*e.specified); wide && *wide == css::CSSWideKeyword::Inherit) {
        // `inherit` in a function body takes the caller's value (Mixins 1 §2.3).
        SubstContext outer = c;
        outer.frame = const_cast<FunctionFrame*>(f.caller);
        value = lookupVariable(name, outer);
      } else if (substitute(u.tokens(), inner, seq) && !seq.overflowed()) {
        bool invalid = false;
        value = finishCustomValue(seq, *e.specified, u, nullptr, invalid);
        if (invalid) value = nullptr;
      }
    }
    e.value = value;
    e.state = State::Done;
    return e.value.get();
  }
  auto param = f.params.find(name);
  if (param != f.params.end()) {
    found = true;
    return param->second.get();
  }
  return nullptr;
}

// The body of a custom function in order (Mixins 1 §2.3): locals and `result` in CSSFunctionDeclarations, which
// conditional group rules may contain; a later declaration replaces an earlier one.
void StyleCascade::Impl::collectFunctionBody(const std::vector<RefPtr<css::CSSRule>>& rules, FunctionFrame& f,
                                             int depth) {
  if (depth > 16) return;
  const css::MediaEnvironment& env = engine_.mediaEnvironment();
  for (const auto& r : rules) {
    if (!r) continue;
    switch (r->type()) {
      case css::CSSRule::Type::FunctionDeclarations: {
        const auto& decls = static_cast<const css::CSSFunctionDeclarations&>(*r);
        const css::CSSPropertyValueSet& props = decls.properties();
        for (size_t i = 0; i < props.size(); ++i) {
          const css::CSSPropertyValue& p = props.at(i);
          if (p.id == css::PropertyId::Variable && p.value) f.locals[p.customName] = LocalEntry{p.value.get()};
        }
        if (const css::CSSValue* result = decls.descriptors().find("result")) f.result = result;
        break;
      }
      case css::CSSRule::Type::Media:
        if (static_cast<const css::CSSMediaRule&>(*r).mediaQueries().evaluate(env)) {
          collectFunctionBody(static_cast<const css::CSSGroupingRule&>(*r).childRules(), f, depth + 1);
        }
        break;
      case css::CSSRule::Type::Supports:
        if (static_cast<const css::CSSSupportsRule&>(*r).matches()) {
          collectFunctionBody(static_cast<const css::CSSGroupingRule&>(*r).childRules(), f, depth + 1);
        }
        break;
      default:
        break;  // @container in function bodies needs layout (container query interleaving)
    }
  }
}

// CSS Mixins 1 §2.4 "evaluate a custom function": arguments are substituted in the caller's context; a typed
// parameter whose argument does not match its type takes the default (Chrome 156: `--dbl(red)` uses the default);
// the result is substituted in the function's context and parsed against the return type. Recursion is a cycle.
bool StyleCascade::Impl::callFunction(const AtomicString& name, TokenRange args, const SubstContext& c, TokenSeq& out) {
  const css::CSSFunctionRule* rule = engine_.functionRule(name, c.scope);
  if (!rule) return false;
  if (std::find(functionStack_.begin(), functionStack_.end(), rule) != functionStack_.end()) return false;
  if (functionStack_.size() >= static_cast<size_t>(kMaxFunctionDepth) || substitutionTooDeep(functionStack_.size()))
    return false;
  std::vector<TokenRange> argRanges;
  if (!args.trimmed().atEnd()) argRanges = splitTopLevel(args, TokenType::Comma);
  const auto& params = rule->parameters();
  if (argRanges.size() > params.size()) return false;
  FunctionFrame frame;
  frame.rule = rule;
  frame.caller = c.frame;
  frame.scope = c.scope;
  functionStack_.push_back(rule);
  struct Pop {
    std::vector<const css::CSSFunctionRule*>& s;
    ~Pop() { s.pop_back(); }
  } pop{functionStack_};
  for (size_t i = 0; i < params.size(); ++i) {
    const auto& p = params[i];
    RefPtr<const css::CSSValue> bound;
    bool have = false;
    if (i < argRanges.size()) {
      TokenRange a = argRanges[i].trimmed();
      if (a.size() >= 1 && a.peek().type == TokenType::LeftBrace) {  // {a, b}: an argument containing commas
        TokenRange block = a;
        TokenRange inner = block.consumeBlock();
        block.consumeWhitespace();
        if (block.atEnd()) a = inner.trimmed();
      }
      TokenSeq seq;
      if (!a.atEnd() && substitute(a, c, seq) && !seq.overflowed()) {
        seq.trimWhitespace();
        bool ok = true;
        bound = parseTyped(p.syntax.isNull() ? String("*") : p.syntax, seq, ok);
        have = ok && bound;
      }
    }
    if (!have && !p.defaultValue.isNull() && !p.defaultValue.isEmpty()) {
      // Defaults are evaluated in the function's context (earlier parameters are visible).
      RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(p.defaultValue.view());
      keep_.push_back(css::CSSUnparsedValue::create(t, t->range(), false, url::URL()));
      SubstContext dc = c;
      dc.text = t.get();
      dc.frame = &frame;
      TokenSeq seq;
      if (substitute(t->range().trimmed(), dc, seq) && !seq.overflowed()) {
        bool ok = true;
        bound = parseTyped(p.syntax.isNull() ? String("*") : p.syntax, seq, ok);
        if (!ok) bound = nullptr;
      }
    }
    if (bound) keep_.push_back(bound);
    frame.params[p.name] = bound;
  }
  collectFunctionBody(rule->childRules(), frame, 0);
  if (!frame.result || frame.result->kind() != css::CSSValue::Kind::Unparsed) return false;
  const auto& result = frame.result->to<css::CSSUnparsedValue>();
  SubstContext rc = c;
  rc.text = &result.text();
  rc.frame = &frame;
  rc.scope = c.scope;
  TokenSeq seq;
  if (!substitute(result.tokens(), rc, seq) || seq.overflowed()) return false;
  seq.trimWhitespace();
  const String& returns = rule->returnType();
  if (!returns.isNull() && !(returns.stripWhitespace() == "*")) {
    bool ok = true;
    RefPtr<const css::CSSValue> typed = parseTyped(returns, seq, ok);
    if (!ok || !typed) return false;
    keep_.push_back(typed);
    appendValueTokens(*typed, out);
    return true;
  }
  out.append(seq);
  out.usesAttr |= seq.usesAttr;
  return true;
}

// --- StyleCascade -------------------------------------------------------------------------------------------

StyleCascade::StyleCascade(StyleResolverState& state) : impl_(std::make_unique<Impl>(state)) {}
StyleCascade::~StyleCascade() = default;

void StyleCascade::addMatchResult(const MatchResult& result) {
  for (const MatchedDeclarations& m : result.declarations) {
    if (m.properties) impl_->add(*m.properties, m.priority, m.importantPriority, m.treeScope);
  }
}

void StyleCascade::addDeclarations(const css::CSSPropertyValueSet& set, const CascadePriority& normal,
                                   const CascadePriority& important, const dom::TreeScope* scope) {
  impl_->add(set, normal, important, scope);
}

// Animated values enter the cascade as the Animation or Transition origin (style.md §10); each sample is taken for
// this element now.
void StyleCascade::addInterpolations(const ActiveInterpolations& list, CascadeOrigin origin) {
  impl_->addInterpolations(list, origin);
}

void StyleCascade::apply() {
  impl_->apply();
}

bool StyleCascade::usedAttr() const { return impl_->usedAttr(); }

RefPtr<const css::CSSValue> substituteAndParse(StyleResolverState& state, css::PropertyId property,
                                               const css::CSSUnparsedValue& value) {
  StyleCascade::Impl impl(state);
  return impl.substituteLonghand(property, value, false, nullptr);
}

}  // namespace web::style
