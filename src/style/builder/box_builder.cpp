// Custom appliers of the box group: display (CSS Display 3 §2), the size properties (Sizing 3 §2, `-webkit-*-content`
// spellings, length clamping), overflow (`overlay`), zoom (Viewport), z-index and reading-order (clamped integers),
// writing-mode / unicode-bidi / text-orientation (legacy keywords), margin-trim, overflow-clip-margin and
// contain-intrinsic-width/height. Created by w0-style with the seed display field; owned by props-box-display, which
// defines here every "converter": "custom" field of src/style/fields/box.json.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "css/values/calc.h"
#include "style/builder/converters.h"
#include "style/style_resolver.h"
#include "style/types/box.h"

namespace web::style::builder {

namespace {

// The lowercase identifier a keyword or <custom-ident> value stands for ("" for any other value).
std::string identText(const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Keyword) return std::string(css::keywordName(v.to<css::CSSKeywordValue>().keyword()));
  if (v.kind() == css::CSSValue::Kind::CustomIdent) return v.to<css::CSSCustomIdentValue>().value().toUtf8();
  return std::string();
}

const css::CSSValueVector* listItems(const css::CSSValue& v) {
  return v.kind() == css::CSSValue::Kind::List ? &v.to<css::CSSValueList>().items() : nullptr;
}

}  // namespace

// --- display (CSS Display 3 §2) ------------------------------------------------------------------------------------

namespace {

struct DisplayChoice {
  EDisplay display = EDisplay::Inline;
  EDisplayForm form = EDisplayForm::Canonical;
  bool valid = false;
};

// The parser (css/properties/box_parsers.cpp) folds every accepted syntax to one legacy keyword or to a list of the
// combinations that have none; this maps them onto EDisplay plus the form Chrome serializes with.
DisplayChoice displayChoice(const css::CSSValue& v) {
  DisplayChoice c;
  using K = css::Keyword;
  if (const css::CSSValueVector* items = listItems(v)) {
    std::vector<K> ks;
    for (const auto& item : *items) ks.push_back(item ? keywordOf(*item) : K::Invalid);
    auto is = [&](std::initializer_list<K> want) { return ks == std::vector<K>(want); };
    c.valid = true;
    if (is({K::Block, K::Ruby})) { c.display = EDisplay::Block; c.form = EDisplayForm::BlockRuby; }
    else if (is({K::Block, K::Math})) { c.display = EDisplay::Block; c.form = EDisplayForm::BlockMath; }
    else if (is({K::Inline, K::ListItem})) { c.display = EDisplay::Inline; c.form = EDisplayForm::InlineListItem; }
    else if (is({K::FlowRoot, K::ListItem})) { c.display = EDisplay::ListItem; c.form = EDisplayForm::FlowRootListItem; }
    else if (is({K::Inline, K::FlowRoot, K::ListItem})) { c.display = EDisplay::InlineBlock; c.form = EDisplayForm::InlineFlowRootListItem; }
    else c.valid = false;
    return c;
  }
  switch (keywordOf(v)) {
    case K::WebkitFlex: c.display = EDisplay::Flex; c.valid = true; return c;
    case K::WebkitInlineFlex: c.display = EDisplay::InlineFlex; c.valid = true; return c;
    case K::Flow: c.display = EDisplay::Block; c.valid = true; return c;
    // `ruby` is an inline ruby box; the StyleAdjuster blockifies it to Block, which Chrome reports as `block ruby`.
    case K::Ruby: c.display = EDisplay::Ruby; c.form = EDisplayForm::BlockRuby; c.valid = true; return c;
    default: break;
  }
  if (auto single = enumFromKeyword<EDisplay>(keywordOf(v))) {
    c.display = *single;
    c.valid = true;
  }
  return c;
}

void setDisplay(StyleResolverState& s, EDisplay d, EDisplayForm f) {
  s.style().setDisplay(d);
  s.style().setDisplayForm(f);
}

}  // namespace

void applyInitialDisplay(StyleResolverState& s) { setDisplay(s, EDisplay::Inline, EDisplayForm::Canonical); }

void applyInheritDisplay(StyleResolverState& s) {
  if (!s.parentStyle()) return applyInitialDisplay(s);
  s.markExplicitInheritance();
  setDisplay(s, s.parentStyle()->display(), s.parentStyle()->displayForm());
}

void applyValueDisplay(StyleResolverState& s, const css::CSSValue& v) {
  DisplayChoice c = displayChoice(v);
  if (!c.valid) return applyInitialDisplay(s);  // unset
  setDisplay(s, c.display, c.form);
}

// --- sizes -----------------------------------------------------------------------------------------------------------

namespace {

// Sizing 3 §2.1 plus Chrome's `-webkit-min-content` / `-webkit-max-content` / `-webkit-fit-content` aliases; every
// length is clamped to what a LayoutUnit holds (Blink clamps at conversion; getComputedStyle reports the clamp).
bool convertSize(StyleResolverState& s, const css::CSSValue& v, Length& out) {
  if (v.kind() == css::CSSValue::Kind::CustomIdent) {
    const std::string name = identText(v);
    if (name == "-webkit-min-content") out = Length::keyword(Length::Type::MinContent);
    else if (name == "-webkit-max-content") out = Length::keyword(Length::Type::MaxContent);
    else if (name == "-webkit-fit-content") out = Length::keyword(Length::Type::FitContent);
    else return false;
    return true;
  }
  out = convertLength(s, v);
  if (s.takeComputedValueInvalid()) return false;
  if (out.isFixed()) out = Length::fixed(static_cast<float>(clampLengthPx(out.value())));
  return true;
}

}  // namespace

#define BOX_SIZE_APPLIER(Prop, Setter, Initial)                                         \
  void applyValue##Prop(StyleResolverState& s, const css::CSSValue& v) {                \
    Length l;                                                                           \
    if (!convertSize(s, v, l)) l = Initial;                                             \
    s.style().Setter(std::move(l));                                                     \
  }
BOX_SIZE_APPLIER(Width, setWidth, Length::autoLength())
BOX_SIZE_APPLIER(Height, setHeight, Length::autoLength())
BOX_SIZE_APPLIER(MinWidth, setMinWidth, Length::autoLength())
BOX_SIZE_APPLIER(MinHeight, setMinHeight, Length::autoLength())
BOX_SIZE_APPLIER(MaxWidth, setMaxWidth, Length::keyword(Length::Type::None))
BOX_SIZE_APPLIER(MaxHeight, setMaxHeight, Length::keyword(Length::Type::None))
#undef BOX_SIZE_APPLIER

// --- overflow (CSS Overflow 3 §3.1) ------------------------------------------------------------------------------------

namespace {

EOverflow convertOverflow(const css::CSSValue& v) {
  if (identText(v) == "overlay") return EOverflow::Auto;  // a legacy alias of auto
  return enumFromKeyword<EOverflow>(keywordOf(v)).value_or(EOverflow::Visible);
}

}  // namespace

void applyValueOverflowX(StyleResolverState& s, const css::CSSValue& v) { s.style().setOverflowX(convertOverflow(v)); }
void applyValueOverflowY(StyleResolverState& s, const css::CSSValue& v) { s.style().setOverflowY(convertOverflow(v)); }

// --- z-index, reading-order ----------------------------------------------------------------------------------------------

void applyValueZIndex(StyleResolverState& s, const css::CSSValue& v) {
  if (keywordOf(v) == css::Keyword::Auto) return s.style().setZIndex(std::nullopt);
  if (auto n = integerValueOf(v)) return s.style().setZIndex(static_cast<int>(std::clamp<int64_t>(*n, INT32_MIN, INT32_MAX)));
  s.style().setZIndex(std::nullopt);  // invalid: unset
}

void applyValueReadingOrder(StyleResolverState& s, const css::CSSValue& v) {
  auto n = integerValueOf(v);
  s.style().setReadingOrder(n ? static_cast<int>(std::clamp<int64_t>(*n, INT32_MIN, INT32_MAX)) : 0);
}

// --- zoom (CSS Viewport 1 §3, Chrome) -------------------------------------------------------------------------------------

namespace {

// `normal` is 1; numbers and percentages are the factor; 0 (and anything unusable) is `normal`.
float convertZoomFactor(StyleResolverState& s, const css::CSSValue& v) {
  if (keywordOf(v) != css::Keyword::Invalid) return 1;
  float f = convertNumber(s, v);
  if (s.takeComputedValueInvalid() || !(f > 0) || !std::isfinite(f)) return 1;
  return f;
}

}  // namespace

void applyInitialZoom(StyleResolverState& s) {
  s.style().setZoom(1);
  s.style().setZoomFactor(1);
}

// Blink applyInheritZoom: the child takes the parent's effective zoom as its own value; the effective zoom itself
// stays the parent's (the factor on top of it is 1).
void applyInheritZoom(StyleResolverState& s) {
  if (!s.parentStyle()) return applyInitialZoom(s);
  s.markExplicitInheritance();
  s.style().setZoom(s.parentStyle()->effectiveZoom());
  s.style().setZoomFactor(1);
}

void applyValueZoom(StyleResolverState& s, const css::CSSValue& v) {
  const float f = convertZoomFactor(s, v);
  s.style().setZoom(f);
  s.style().setZoomFactor(f);
}

// --- writing modes (CSS Writing Modes 4) ------------------------------------------------------------------------------------

void applyValueWritingMode(StyleResolverState& s, const css::CSSValue& v) {
  const std::string name = identText(v);
  using M = gfx::WritingMode;
  M m = M::HorizontalTb;
  if (name == "vertical-rl" || name == "tb" || name == "tb-rl") m = M::VerticalRl;  // SVG 1.1 `tb` is vertical-rl
  else if (name == "vertical-lr") m = M::VerticalLr;
  else if (name == "sideways-rl") m = M::SidewaysRl;
  else if (name == "sideways-lr") m = M::SidewaysLr;
  s.style().setWritingMode(m);  // horizontal-tb, lr, lr-tb, rl, rl-tb
}

void applyValueUnicodeBidi(StyleResolverState& s, const css::CSSValue& v) {
  const std::string name = identText(v);
  EUnicodeBidi b = EUnicodeBidi::Normal;
  if (name == "embed") b = EUnicodeBidi::Embed;
  else if (name == "bidi-override") b = EUnicodeBidi::BidiOverride;
  else if (name == "isolate" || name == "-webkit-isolate") b = EUnicodeBidi::Isolate;
  else if (name == "isolate-override" || name == "-webkit-isolate-override") b = EUnicodeBidi::IsolateOverride;
  else if (name == "plaintext" || name == "-webkit-plaintext") b = EUnicodeBidi::Plaintext;
  s.style().setUnicodeBidi(b);
}

void applyValueTextOrientation(StyleResolverState& s, const css::CSSValue& v) {
  const std::string name = identText(v);
  ETextOrientation o = ETextOrientation::Mixed;
  if (name == "upright") o = ETextOrientation::Upright;
  else if (name == "sideways" || name == "sideways-right") o = ETextOrientation::Sideways;
  s.style().setTextOrientation(o);
}

// --- margin-trim (CSS Box 4 §3.2) ---------------------------------------------------------------------------------------------

void applyValueMarginTrim(StyleResolverState& s, const css::CSSValue& v) {
  const std::string name = identText(v);
  uint8_t bits = 0;
  if (name == "block") bits = MarginTrim::kBlockStart | MarginTrim::kBlockEnd;
  else if (name == "inline") bits = MarginTrim::kInlineStart | MarginTrim::kInlineEnd;
  else if (name == "block-start") bits = MarginTrim::kBlockStart;
  else if (name == "block-end") bits = MarginTrim::kBlockEnd;
  else if (name == "inline-start") bits = MarginTrim::kInlineStart;
  else if (name == "inline-end") bits = MarginTrim::kInlineEnd;
  s.style().setMarginTrim(bits);
}

// --- overflow-clip-margin (CSS Overflow 4 §3.4) -------------------------------------------------------------------------------

void applyValueOverflowClipMargin(StyleResolverState& s, const css::CSSValue& v) {
  OverflowClipMargin m;
  css::CSSValueVector single;
  const css::CSSValueVector* items = listItems(v);
  if (!items) {
    single.push_back(RefPtr<const css::CSSValue>(&v));
    items = &single;
  }
  for (const auto& item : *items) {
    if (!item) continue;
    const std::string name = identText(*item);
    if (name == "content-box") m.box = EVisualBox::ContentBox;
    else if (name == "border-box") m.box = EVisualBox::BorderBox;
    else if (name == "padding-box") m.box = EVisualBox::PaddingBox;
    else if (auto px = lengthToPx(s, *item)) m.length = static_cast<float>(clampLengthPx(*px));
  }
  s.style().setOverflowClipMargin(m);
}

// --- contain-intrinsic-width / -height (CSS Sizing 4 §5.2) ----------------------------------------------------------------------

namespace {

ContainIntrinsicSize convertContainIntrinsicSize(StyleResolverState& s, const css::CSSValue& v) {
  ContainIntrinsicSize size;
  css::CSSValueVector single;
  const css::CSSValueVector* items = listItems(v);
  if (!items) {
    single.push_back(RefPtr<const css::CSSValue>(&v));
    items = &single;
  }
  for (const auto& item : *items) {
    if (!item) continue;
    if (item->isKeyword(css::Keyword::Auto)) size.hasAuto = true;
    else if (item->isKeyword(css::Keyword::None)) size.length = Length::keyword(Length::Type::None);
    else if (auto px = lengthToPx(s, *item)) size.length = Length::fixed(static_cast<float>(clampLengthPx(std::max(0.0, *px))));
  }
  return size;
}

}  // namespace

void applyValueContainIntrinsicWidth(StyleResolverState& s, const css::CSSValue& v) {
  s.style().setContainIntrinsicWidth(convertContainIntrinsicSize(s, v));
}
void applyValueContainIntrinsicHeight(StyleResolverState& s, const css::CSSValue& v) {
  s.style().setContainIntrinsicHeight(convertContainIntrinsicSize(s, v));
}

}  // namespace web::style::builder
