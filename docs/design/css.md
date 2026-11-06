# css module design

Namespace `web::css`, library `web_css`, depends on base, unicode, url, gfx, dom (dom only so CSSOM objects can name
their owner node/element). Implements CSS Syntax 3, Selectors 4/5 (parsing), CSS Values and Units 4/5, CSS Color 4/5
(parsing), CSS Cascade 5/6 at-rule syntax, CSS Nesting, CSSOM (style sheets, rules, declarations, serialization),
Media Queries 5, CSS Conditional 3/4/5 (`@supports`, `@container` conditions), CSS Fonts 4 descriptors, CSS Counter
Styles 3 descriptors, CSS Properties and Values API (`@property`), and the property registry plus per-property value
parsing. Matching, cascading and computing values are the style module's job.

All parsing runs on the main thread; every object is immutable after parsing except CSSOM objects mutated through
their API (which bump a version counter observed by style).

## 1. Files

```
src/css/
  parser/token.h              Token, TokenType, HashType, NumericKind
  parser/tokenizer.h/.cpp     preprocessInput, TokenizedText (owns source + tokens + escape arena)   [REAL in wave 0]
  parser/token_range.h/.cpp   TokenRange cursor over tokens; serialization of token sequences
  parser/parser.h/.cpp        CSS Syntax 3 §5 algorithms driving a ParserHandler                       [REAL in wave 0]
  parser/parser_context.h     ParserMode, ParserContext, NamespaceMap
  parser/an_plus_b.h/.cpp     An+B microsyntax
  selectors/pseudo.h/.cpp     PseudoClass, PseudoElement enums + name tables
  selectors/selector.h/.cpp   SimpleSelector, SelectorList, specificity, serialization
  selectors/selector_parser.h/.cpp
  values/units.h/.cpp         Unit, UnitCategory, conversions
  values/css_value.h/.cpp     CSSValue hierarchy (except color/image values)
  values/calc.h/.cpp          CalcNode tree: parse, simplify, serialize, evaluate
  values/value_grammar.h/.cpp Value definition syntax engine (generic property parsing)
  values/consume.h/.cpp       reusable basic-type consumers for hand-written parsers
  values/image_value.h/.cpp   gradients, image-set, cross-fade, url images
  values/functions.h          FunctionName enum (transform, filter, shape, easing, counter, ... functions)
  values/color_value.h/.cpp   CSSColor (unresolved color forms), CSSColorValue                        [css-color package]
  values/color_parser.h/.cpp  every CSS color syntax                                                   [css-color package]
  properties/property_registry.h/.cpp  wraps generated property/keyword tables                        [REAL in wave 0]
  properties/property_parser.h/.cpp    parse dispatch, CSS-wide keywords, var() capture, shorthand expansion
  properties/generic_shorthands.cpp    pattern-based shorthand expansion and serialization
  properties/<group>_parsers.cpp       one file per property group package (box, backgrounds, fonts_text,
                                       layout, effects, svg), each defining register<Group>Parsers()
  properties/chrome_properties.json    Chrome 155 property list from tools/chrome/probe_properties.mjs (data,
                                       generator input for PropertyMeta::enabled; written by css-values)
  om/property_value_set.h/.cpp  CSSPropertyValue, CSSPropertyValueSet
  om/css_style_declaration.h/.cpp CSSStyleDeclaration (abstract) + PropertySetCSSStyleDeclaration
  om/css_rule.h/.cpp          CSSRule and every rule subclass, CSSRuleList
  om/css_style_sheet.h/.cpp   CSSStyleSheet, StyleSheetList, AdoptedStyleSheets
  om/media_list.h/.cpp        MediaList (CSSOM wrapper over MediaQuerySet)
  om/sheet_builder.cpp        ParserHandler that builds rules (all at-rules, nesting)
  om/serialize.cpp            CSSOM serialization helpers (identifiers, strings, urls, numbers)
  conditional/media_query.h/.cpp     MediaQuerySet, MediaEnvironment, evaluation
  conditional/supports.h/.cpp        @supports / CSS.supports
  conditional/container_query.h/.cpp ContainerQuery parse + evaluation against ContainerInfo
  manifests/*.json            bindings manifests (CSSOM, CSS namespace object)
  test/*.cpp
```

## 2. Tokens and tokenizer (CSS Syntax 3 §3-§4)

```cpp
enum class TokenType : uint8_t {
  Ident, Function, AtKeyword, Hash, String, BadString, Url, BadUrl, Delim, Number, Percentage, Dimension,
  UnicodeRange, Whitespace, CDO, CDC, Colon, Semicolon, Comma, LeftBracket, RightBracket, LeftParen, RightParen,
  LeftBrace, RightBrace, EndOfFile };
enum class HashType : uint8_t { Unrestricted, Id };
enum class NumericKind : uint8_t { Integer, Number };

struct Token {
  TokenType type = TokenType::EndOfFile;
  HashType hashType = HashType::Unrestricted;
  NumericKind numericKind = NumericKind::Integer;
  bool hasSign = false;          // explicit leading + or - (An+B and urange need it)
  char32_t delim = 0;            // Delim code point
  double number = 0;             // Number / Percentage / Dimension value
  uint32_t urangeStart = 0, urangeEnd = 0;
  StringView value;              // Ident, Function name (without "("), AtKeyword name, Hash, String, Url (escapes resolved)
  StringView unit;               // Dimension unit (escapes resolved, original case)
  uint32_t offset = 0, length = 0;  // code-unit range in TokenizedText::source()
  uint32_t blockEnd = 0;         // for Function/LeftParen/LeftBracket/LeftBrace: index of matching close (or EOF index)
};

String preprocessInput(StringView raw);   // §3.3: CRLF/CR/FF -> LF, U+0000 and surrogates -> U+FFFD

class TokenizedText final : public RefCounted<TokenizedText> {
 public:
  static RefPtr<const TokenizedText> tokenize(StringView raw);   // preprocess + tokenize all + match blocks
  const String& source() const;
  const std::vector<Token>& tokens() const;                       // always ends with one EndOfFile token
  TokenRange range() const;                                       // all tokens except the final EOF
  StringView sourceText(const Token& first, const Token& last) const;  // original text spanning tokens
};
```

`value`/`unit` views point into the source when no escapes were present, else into an arena owned by the
TokenizedText; anything that keeps tokens (custom property values, unparsed values) keeps the TokenizedText alive.
`TokenRange` (half-open `[begin, end)` over `const Token*`) provides `peek(n)`, `consume()`,
`consumeIncludingWhitespace()`, `consumeWhitespace()`, `consumeBlock()` (at an opening token: returns the inside and
advances past the close), `consumeComponentValue()`, `atEnd()`, `size()`, and `serialize()` (CSS Syntax §9, inserting
comments between tokens that would otherwise merge). Comments never produce tokens.

## 3. Parser (CSS Syntax 3 §5, with nested rules per the 2024 editor's draft)

```cpp
enum class AtRuleBlock : uint8_t { Ignore, Statement, RuleList, DeclarationList, StyleBlock /* decls + nested rules */,
                                   KeyframeList };
class ParserHandler {
 public:
  virtual ~ParserHandler() = default;
  virtual AtRuleBlock startAtRule(StringView name, TokenRange prelude, bool hasBlock, bool nested) = 0;
  virtual void endAtRule() = 0;
  virtual bool startQualifiedRule(TokenRange prelude, bool nested) = 0;  // false: skip its block
  virtual void endQualifiedRule() = 0;
  virtual void declaration(StringView name, TokenRange value, bool important, uint32_t sourceOffset) = 0;
  virtual void parseError(uint32_t sourceOffset, const char* what) {}
};
void parseStylesheet(const TokenizedText&, ParserHandler&);           // §5.3.3
void parseRuleList(TokenRange, ParserHandler&, bool nested);           // @media blocks etc.
void parseBlockContents(TokenRange, ParserHandler&);                   // §5.4.4: declarations + nested rules
bool parseSingleRule(TokenRange, ParserHandler&);                      // §5.3.5 (insertRule)
bool parseSingleDeclaration(TokenRange, ParserHandler&);               // §5.3.6 (CSS.supports(decl), setProperty)
void parseDeclarationList(TokenRange, ParserHandler&);                 // style="" attribute
```

`!important` detection, trailing whitespace trimming of values, the "nested declarations rule" behaviour (declarations
after nested rules become `CSSNestedDeclarations`) and `<!--`/`-->` handling at top level follow the spec. The
css-parsing-tests runner implements its own ParserHandler that builds the JSON shapes the suite expects; the CSSOM
builder (`om/sheet_builder.cpp`) is the production handler.

```cpp
enum class ParserMode : uint8_t { Standards, Quirks, UserAgent, PresentationAttribute, SVGAttribute };
struct ParserContext {
  ParserMode mode = ParserMode::Standards;
  url::URL baseURL;                       // url() resolution (sheet URL or document base URL)
  const class NamespaceMap* namespaces = nullptr;  // @namespace prefixes of the sheet (null = none declared)
  bool nested = false;                    // inside a style rule (relative selectors, '&')
  bool isUA() const;                      // UserAgent mode: -internal-* properties, pseudo-classes, values allowed,
                                          // @supports blink-feature(X), the 0__qem unit, -internal-auto-base()
  bool quirks() const;                    // Quirks: unitless lengths / hashless colors for the quirky properties
};
```

## 4. Selectors (Selectors 4/5, CSS Nesting, CSS Scoping, CSS Pseudo 4)

```cpp
enum class PseudoClass : uint16_t;   // full list in pseudo.h: tree-structural, logical (is, where, not, has),
  // linguistic (dir, lang), location (any-link, link, visited, local-link, target, target-within, scope),
  // user action (hover, active, focus, focus-visible, focus-within), input (enabled, disabled, read-only,
  // read-write, placeholder-shown, autofill, default, checked, indeterminate, valid, invalid, in-range,
  // out-of-range, required, optional, user-valid, user-invalid, blank), display state (open, closed, modal,
  // fullscreen, picture-in-picture, popover-open), media (playing, paused, seeking, buffering, stalled, muted,
  // volume-locked), defined, state(), host, host(), host-context(), heading(), active-view-transition(-type),
  // -webkit-any(), -webkit-autofill, -webkit-full-screen..., scrollbar state pseudo-classes, and UA-only -internal-*
enum class PseudoElement : uint8_t;  // before, after, marker, first-line, first-letter, selection, placeholder,
  // backdrop, file-selector-button, highlight(), target-text, spelling-error, grammar-error, part(), slotted(),
  // cue, details-content, view-transition*, scroll-marker(-group), scroll-button(), column, picker(), picker-icon,
  // checkmark, -webkit-scrollbar*, and UA shadow pseudo-elements by name (-webkit-inner-spin-button, ...)
std::optional<PseudoClass> pseudoClassFromName(StringView lowercase, bool function, ParserMode);
std::optional<PseudoElement> pseudoElementFromName(StringView lowercase, bool function, ParserMode);

enum class SelectorMatch : uint8_t { Universal, Tag, Id, Class, AttributeExists, AttributeEquals,
  AttributeIncludes, AttributeDashMatch, AttributePrefix, AttributeSuffix, AttributeSubstring, PseudoClass,
  PseudoElement, Nesting /* & */ };
enum class Combinator : uint8_t { SubSelector /* same compound */, Descendant, Child, NextSibling,
  SubsequentSibling, ShadowPseudo /* into a shadow tree: ::part, ::slotted, UA shadow pseudo */,
  RelativeDescendant, RelativeChild, RelativeNextSibling, RelativeSubsequentSibling /* :has() arguments */ };
enum class AttributeCase : uint8_t { Default, Insensitive, Sensitive };

struct NthData { int a = 0, b = 0; RefPtr<const class SelectorList> of; bool matchesIndex(int oneBasedIndex) const; };

struct SimpleSelector {                // stored right-to-left (subject compound first), as Blink does
  SelectorMatch match = SelectorMatch::Universal;
  Combinator relation = Combinator::SubSelector;  // relation to the NEXT entry (the one further left)
  bool isLastInComplex = false;
  AttributeCase attributeCase = AttributeCase::Default;
  PseudoClass pseudoClass{};
  PseudoElement pseudoElement{};
  AtomicString namespaceURI;           // Tag/Attribute: null = any namespace, empty = no namespace
  AtomicString name;                   // tag or attribute local name as written
  AtomicString lowerName;              // ASCII-lowercased (HTML elements in HTML documents match this)
  AtomicString value;                  // id, class, attribute value, ident argument (:dir, :state, ::highlight)
  std::vector<AtomicString> identList; // :lang() ranges, ::part() names, :active-view-transition-type() types
  std::shared_ptr<const NthData> nth;  // :nth-child/... (with optional "of S")
  RefPtr<const SelectorList> argument; // :is/:where/:not/:has/:host()/:host-context()/::slotted()/::cue()
};
struct ComplexSelectorView { const SimpleSelector* rightmost; uint32_t length; uint32_t specificity; };
class SelectorList final : public RefCounted<SelectorList> {
 public:
  size_t size() const;                       // number of complex selectors
  ComplexSelectorView at(size_t) const;
  uint32_t maximumSpecificity() const;       // for :is()/:not()/:has() and nesting
  bool empty() const;                        // valid but empty forgiving list (":is()")
  bool hasNesting() const;
  String serialize() const;                  // CSSOM §6.7.1
  static RefPtr<const SelectorList> create(std::vector<SimpleSelector> simples, std::vector<uint32_t> starts);
};
inline constexpr uint32_t packSpecificity(uint32_t a, uint32_t b, uint32_t c);  // saturating 10 bits each
struct SelectorParserContext { ParserMode mode; const NamespaceMap* namespaces; bool nested; bool relative;
                               bool forgiving; bool allowPseudoElements = true; };
RefPtr<const SelectorList> parseSelectorList(TokenRange, const SelectorParserContext&);  // null when invalid
RefPtr<const SelectorList> parsePageSelectors(TokenRange);     // @page :first/:left/:right/:blank and names
std::optional<NthData> parseAnPlusB(TokenRange&);
```

Rules: type selectors and attribute names are matched case-insensitively for HTML elements in HTML documents
(`lowerName`) and case-sensitively otherwise; `:is()`/`:where()` take forgiving lists; `:has()` takes relative
selectors and may not nest `:has()` or contain pseudo-elements; pseudo-elements must be last (with the allowed
trailing user-action pseudo-classes); nested rules prepend an implicit `& ` (descendant) unless the selector starts
with a combinator or contains `&`. `&` is kept as `SelectorMatch::Nesting`; style replaces it with `:is(<parent list>)`
when indexing rules (specificity = parent's max specificity).

## 5. Values

### 5.1 CSSValue

```cpp
class CSSValue : public RefCounted<CSSValue> {
 public:
  enum class Kind : uint8_t { CSSWide, Keyword, Numeric, Calc, Color, String, CustomIdent, URL, Image, Gradient,
    ImageSet, CrossFade, List, Function, Pair, Ratio, Unparsed, PendingSubstitution, GridTemplateAreas,
    GridLineNames, GridRepeat, UnicodeRange, Other };
  Kind kind() const;
  virtual String cssText() const = 0;                 // specified-value serialization (CSSOM §6.7.2)
  virtual bool equals(const CSSValue& other) const = 0;
  bool isKeyword(Keyword k) const;
  template <class T> const T& to() const;             // DCHECKed downcast by kind
};
enum class CSSWideKeyword : uint8_t { Initial, Inherit, Unset, Revert, RevertLayer };
class CSSWideKeywordValue;   // static const CSSWideKeywordValue& get(CSSWideKeyword)
class CSSKeywordValue;       // Keyword keyword(); static RefPtr<const CSSKeywordValue> get(Keyword) (interned)
class CSSNumericValue;       // double value(); Unit unit(); bool isInteger(); static create(double, Unit)
class CSSCalcValue;          // const CalcNode& root(); CalcType type(); ValueRange range()
class CSSStringValue;        // String
class CSSCustomIdentValue;   // AtomicString (also <dashed-ident>)
class CSSURLValue;           // String specified; url::URL resolved; bool isFragmentOnly()
class CSSImageValue;         // url image: CSSURLValue + crossorigin/referrerpolicy modifiers
class CSSGradientValue;      // Linear | Radial | Conic, repeating, legacy -webkit- forms, geometry values,
                             // std::vector<GradientStop{RefPtr<const CSSValue> color, position1, position2; bool hint}>,
                             // ColorInterpolationMethod{gfx::ColorSpace, gfx::HueMethod}
class CSSImageSetValue;      // std::vector<{RefPtr image, double resolutionDppx, String type}>
class CSSCrossFadeValue;
class CSSValueList;          // enum class Separator { Space, Comma, Slash }; items()
class CSSFunctionValue;      // FunctionName name(); items() (transform, filter, basic shapes, easing, counter(s),
                             // attr(), env() (only when unresolved in UA), image(), symbols(), ...)
class CSSPairValue;          // first, second (border-radius corners, background-size, positions)
class CSSRatioValue;         // numerator / denominator
class CSSUnparsedValue;      // custom property values and values containing var()/env()/attr():
                             // RefPtr<const TokenizedText>, token span, bool hasReferences, url::URL baseURL
class CSSPendingSubstitutionValue; // longhand of a shorthand whose value contains var(): shorthand id + its
                             // CSSUnparsedValue; resolved during the cascade
class CSSGridTemplateAreasValue;   // rows x columns names + named area rectangles
class CSSGridLineNamesValue;       // [a b]
class CSSGridRepeatValue;          // repeat(<n> | auto-fill | auto-fit, ...)
class CSSUnicodeRangeValue;        // U+xxxx-yyyy (font descriptors)
```

`Keyword` and `PropertyId` come from the generated `generated/css/keyword_ids.h` and `property_ids.h`.

### 5.2 Units (`values/units.h`)

```cpp
enum class Unit : uint8_t { Number, Integer, Percentage,
  Px, Cm, Mm, Q, In, Pt, Pc,                                   // absolute
  Em, Rem, Ex, Rex, Cap, Rcap, Ch, Rch, Ic, Ric, Lh, Rlh,      // font-relative
  Vw, Vh, Vi, Vb, Vmin, Vmax, Svw, Svh, Svi, Svb, Svmin, Svmax, Lvw, Lvh, Lvi, Lvb, Lvmin, Lvmax,
  Dvw, Dvh, Dvi, Dvb, Dvmin, Dvmax,                           // viewport (small = large = dynamic in this engine)
  Cqw, Cqh, Cqi, Cqb, Cqmin, Cqmax,                           // container
  Deg, Grad, Rad, Turn, S, Ms, Hz, KHz, Dpi, Dpcm, Dppx, X, Fr,
  QuirkyEm,   // "__qem" (UA sheets only, `0__qem` margins): computes like em; style::Length::isQuirky() is set and
              // MarginStrut::append(margin, isQuirky) treats it as a quirky margin (quirks mode collapsing rules)
  Unknown };
enum class UnitCategory : uint8_t { Number, Percent, Length, Angle, Time, Frequency, Resolution, Flex, Other };
std::optional<Unit> unitFromName(StringView);   // ASCII case-insensitive
std::string_view unitName(Unit);
UnitCategory categoryOf(Unit);
bool isAbsolute(Unit); double toCanonical(double v, Unit u);   // px, deg, s, Hz, dppx
struct ValueRange { double min = -INFINITY, max = INFINITY; bool integer = false; };
```

### 5.3 Math functions (`values/calc.h`, Values 4 §10, Values 5 additions)

```cpp
enum class CalcOp : uint8_t { Leaf, Sum, Product, Negate, Invert, Min, Max, Clamp, Round, Mod, Rem, Sin, Cos, Tan,
  Asin, Acos, Atan, Atan2, Pow, Sqrt, Hypot, Log, Exp, Abs, Sign, Progress, Anchor, AnchorSize, SiblingIndex,
  SiblingCount, CalcSize, Constant /* e, pi, infinity, -infinity, NaN */, SizeKeyword /* calc-size() "size" */ };
enum class RoundingStrategy : uint8_t { Nearest, Up, Down, ToZero };
struct CalcType;   // Values 4 §10.9.1 type: exponents per base type + percent hint
class CalcNode final : public RefCounted<CalcNode> {
 public:
  CalcOp op() const; double value() const; Unit unit() const; RoundingStrategy rounding() const;
  const std::vector<RefPtr<const CalcNode>>& children() const;
  const CalcType& type() const;
  RefPtr<const CSSValue> extra() const;      // anchor()/anchor-size() name, side, fallback
};
struct CalcParseOptions { uint32_t acceptedCategories; ValueRange range; bool allowPercent = true;
                          bool allowAnchor = false; bool allowCalcSize = false; };
RefPtr<const CSSCalcValue> parseMathFunction(TokenRange&, const CalcParseOptions&, const ParserContext&);
RefPtr<const CalcNode> simplify(const CalcNode&);              // §10.10 with context-free conversions only
String serializeCalc(const CalcNode&);                         // §10.13
class CalcResolver {                                            // implemented by style and layout
 public:
  virtual ~CalcResolver() = default;
  virtual double lengthToPx(double value, Unit unit) const = 0;       // relative units
  virtual std::optional<double> percentageBase() const = 0;          // null = percentages unresolvable
  virtual std::optional<double> anchor(const CalcNode&) const { return std::nullopt; }
  virtual double siblingIndex() const { return 1; }
  virtual double siblingCount() const { return 1; }
};
double evaluateCalc(const CalcNode&, const CalcResolver&);     // canonical unit result, clamped by the caller
```

A math function always stays a `CSSCalcValue` in specified values (serializes as `calc(...)` or the function), even
when it simplifies to one leaf, matching CSSOM.

### 5.4 Value definition syntax engine (`values/value_grammar.h`)

```cpp
class ValueGrammar final : public RefCounted<ValueGrammar> {
 public:
  // Compiles a value definition (Values 4 §2): keywords, <type>, <type [min,max]>, <'property'>,
  // named productions, juxtaposition, &&, ||, |, [ ], ?, *, +, #, {A}, {A,B}, {A,}, !, #?, function(...), "," "/".
  static RefPtr<const ValueGrammar> compile(std::string_view syntax, std::string* error = nullptr);
  // Matches the whole range (leading/trailing whitespace ignored). Null if no match.
  RefPtr<const CSSValue> parse(TokenRange, const ParserContext&) const;
};
const ValueGrammar* grammarForProperty(PropertyId);          // from propertyMeta(id).grammar, cached
const ValueGrammar* grammarForProduction(std::string_view);   // from generated/css/value_productions.inc
```

Basic types understood natively: `<length>`, `<percentage>`, `<length-percentage>`, `<number>`, `<integer>`,
`<angle>`, `<time>`, `<frequency>`, `<resolution>`, `<flex>`, `<ratio>`, `<color>`, `<image>`, `<url>`, `<string>`,
`<ident>`, `<custom-ident>`, `<dashed-ident>`, `<position>`, `<bg-position>`, `<transform-list>`,
`<easing-function>`, `<basic-shape>` (incl. `shape()` with its command list, Chrome 135+), `<counter-style-name>`,
`<family-name>`, `<line-names>`, plus math functions
wherever a numeric type is accepted. Output shapes: a single component yields that value; juxtaposition, `&&` and
`||` yield a space-separated `CSSValueList` in canonical (grammar) order; `#` yields a comma list; `/` yields a slash
list; omitted optional components are absent (callers apply initial values). This makes every one of the ~837
properties parse correctly by default; hand-written parsers exist only where the computed value needs structure the
generic shape lacks or where Chrome deviates (quirks, legacy aliases, `-webkit-` forms).

`values/consume.h` exposes the same basic-type consumers for hand-written parsers, e.g.
`consume::lengthPercentage(TokenRange&, const ParserContext&, ValueRange, UnitlessQuirk, AnchorPolicy)`,
`consume::number`, `consume::integer`, `consume::angle`, `consume::time`, `consume::ident(range, {Keyword...})`,
`consume::customIdent(range, excluded)`, `consume::string`, `consume::url`, `consume::color` (css-color),
`consume::image`, `consume::position`, `consume::commaList(range, fn)`.

### 5.5 Colors (css-color package)

`values/color_value.h` defines `CSSColor`: an absolute color (`gfx::ColorSpace` + 3 components + alpha, with "none"
components tracked and the legacy-syntax flag that selects `rgb()` serialization), or an unresolved form kept until
computed-value time: `currentcolor`, a system color keyword, `light-dark(a, b)`, `color-mix()`, relative color syntax
(`rgb(from var ...)`), `contrast-color()`. `parseColor(TokenRange&, const ParserContext&, bool quirkyHashless)`
handles named colors, `#rgb[a]`/`#rrggbb[aa]`, `rgb[a]()`, `hsl[a]()`, `hwb()`, `lab()`, `lch()`, `oklab()`,
`oklch()`, `color()` with every predefined space, `transparent`, system colors, and the relative/mixing forms.
Serialization follows CSS Color 4 §15. Resolution to `gfx::Color` (sRGB, gamut-mapped by `gfx::gamutMapToSrgb`) is
`resolveColor(const CSSColor&, const ColorResolveContext&)` where the context supplies currentcolor, the used color
scheme and system colors (implemented here, called by style).

## 6. Property registry and parsing

`properties/property_registry.h` includes the generated headers and adds: `propertyMeta(id)`, `propertyName(id)`,
`propertyIdFromName(StringView)` (aliases included, `Variable` for `--*`), `isShorthand`, `longhandsOf(id)`
(`std::span<const PropertyId>`), `shorthandsContaining(id)`, `isInherited`, `logicalGroupOf(id)`,
`isInternal(id)` (`-internal-*`, UA only), `isEnabled(id)` (the generated `PropertyMeta::enabled`: true iff Chrome 155
ships the property, from `src/css/properties/chrome_properties.json` captured by `tools/chrome/probe_properties.mjs`;
without that file, false only for names under `"disabled"` in `tools/gen/css_property_overrides.json`; so
`@supports`, `CSS.supports`, `element.style` attributes and the `getComputedStyle` enumeration answer like Chrome),
`keywordName(k)`, `keywordFromName(StringView)`. Names with webref `legacyAliasOf` are alias-table entries only
(`propertyIdFromName("-webkit-flex-basis") == FlexBasis`), never PropertyIds. Blink-only properties that Chrome
exposes but webref lacks (`-webkit-box-reflect`, `-webkit-box-align/pack/flex/ordinal-group/direction/lines`,
`-webkit-mask-box-image*`, `-webkit-text-decorations-in-effect`, ...) are `add` entries in the overrides file with
their Blink grammar.

```cpp
using LonghandParser = RefPtr<const CSSValue> (*)(TokenRange& range, const ParserContext& ctx);
using ShorthandParser = bool (*)(TokenRange& range, const ParserContext& ctx, bool important,
                                 std::vector<CSSPropertyValue>& out);
using ShorthandSerializer = String (*)(PropertyId shorthand, const CSSPropertyValueSet& set);
class PropertyParserRegistry {
 public:
  static PropertyParserRegistry& instance();   // first call runs every register*Parsers() below
  void setLonghand(PropertyId, LonghandParser);
  void setShorthand(PropertyId, ShorthandParser, ShorthandSerializer serializer = nullptr);
  LonghandParser longhand(PropertyId) const;
  ShorthandParser shorthand(PropertyId) const;
  ShorthandSerializer serializer(PropertyId) const;
};
void registerBoxParsers(PropertyParserRegistry&);              // properties/box_parsers.cpp
void registerBackgroundBorderParsers(PropertyParserRegistry&); // properties/backgrounds_parsers.cpp
void registerFontTextParsers(PropertyParserRegistry&);         // properties/fonts_text_parsers.cpp
void registerLayoutParsers(PropertyParserRegistry&);           // properties/layout_parsers.cpp
void registerEffectsParsers(PropertyParserRegistry&);          // properties/effects_parsers.cpp
void registerSVGPropertyParsers(PropertyParserRegistry&);      // properties/svg_parsers.cpp

RefPtr<const CSSValue> parseLonghandValue(PropertyId, TokenRange value, const ParserContext&);
bool parseDeclarationValue(PropertyId, const AtomicString& customName, TokenRange value, bool important,
                           const ParserContext&, std::vector<CSSPropertyValue>& out);
RefPtr<const CSSUnparsedValue> parseCustomPropertyValue(TokenRange, const ParserContext&);
bool supportsDeclaration(StringView property, StringView value);   // CSS.supports(property, value)
String serializeShorthandValue(PropertyId shorthand, const CSSPropertyValueSet&);
```

`parseLonghandValue` order: CSS-wide keyword alone -> `CSSWideKeywordValue`; any `var()`, `env()`, `attr()`, `if()`
or dashed-function call (`--name(...)`, a custom function from `@function`) in the range -> `CSSUnparsedValue`
(substituted and validated at computed-value time, style.md §4); registered hand-written parser; generic grammar.
The whole range must be consumed. `parseDeclarationValue` expands shorthands: CSS-wide keyword sets every longhand;
`var()` sets every longhand to `CSSPendingSubstitutionValue`; a custom ShorthandParser if registered; otherwise
`generic_shorthands.cpp` handles the patterns used by the spec grammars (1-4 value box sides, 2-value axis pairs,
`||`/`&&` combinations of `<'longhand'>` references, `/`-separated pairs, comma lists of layers that map item-wise
to longhand lists) and resets omitted longhands to `initial` (implicit). Custom properties (`--*`) are always
unparsed values (any token sequence; registered `@property` syntax is checked by style at computed-value time).

## 7. Declarations and CSSOM

```cpp
struct CSSPropertyValue { PropertyId id = PropertyId::Invalid; AtomicString customName;
                          RefPtr<const CSSValue> value; bool important = false; bool implicit = false; };
class CSSPropertyValueSet final : public RefCounted<CSSPropertyValueSet> {
 public:
  static RefPtr<CSSPropertyValueSet> create(ParserMode);
  static RefPtr<CSSPropertyValueSet> parseDeclarations(StringView text, const ParserContext&);
  size_t size() const; const CSSPropertyValue& at(size_t) const;
  const CSSPropertyValue* find(PropertyId) const; const CSSPropertyValue* findCustom(const AtomicString&) const;
  bool setFromString(PropertyId, const AtomicString& customName, StringView value, bool important,
                     const ParserContext&);                      // returns false and leaves the set unchanged if invalid
  void setValue(CSSPropertyValue); bool remove(PropertyId); bool removeCustom(const AtomicString&); void clear();
  String getPropertyValue(PropertyId) const;                   // shorthands serialize from longhands
  bool isImportant(PropertyId) const;
  String cssText() const;                                      // CSSOM "serialize a CSS declaration block"
  uint64_t version() const;
};
```

The CSSOM objects are the engine's internal representation too (no parallel "StyleRule" tree). Every class is
`RefCounted` + `ScriptWrappable`; children are owned by parents (RefPtr), parent pointers are raw; `wrapperOwner()` is
the parent style sheet (or owner element for inline styles).

```cpp
class CSSRule : public RefCounted<CSSRule>, public ScriptWrappable {
 public:
  enum class Type : uint8_t { Style = 1, Import = 3, Media = 4, FontFace = 5, Page = 6, Keyframes = 7,
    Keyframe = 8, Margin = 9, Namespace = 10, CounterStyle = 11, Supports = 12, FontFeatureValues = 14,
    Container = 100, LayerBlock, LayerStatement, Scope, StartingStyle, Property, FontPaletteValues, PositionTry,
    ViewTransition, NestedDeclarations, Function, FunctionDeclarations };
  Type type() const; uint16_t legacyType() const;     // CSSRule.type (0 for types without a legacy code)
  virtual String cssText() const = 0;
  CSSRule* parentRule() const; class CSSStyleSheet* parentStyleSheet() const;
};
class CSSGroupingRule : public CSSRule {   // rules with child rules
 public:
  const std::vector<RefPtr<CSSRule>>& childRules() const;
  class CSSRuleList* cssRules();
  unsigned insertRule(const String& rule, unsigned index, ExceptionState&);
  void deleteRule(unsigned index, ExceptionState&);
};
class CSSStyleRule final : public CSSGroupingRule {      // selectorText, style, nested rules (Nesting)
 public:
  const SelectorList& selectors() const; String selectorText() const; void setSelectorText(const String&);
  CSSPropertyValueSet& properties() const; class CSSStyleDeclaration* style();
};
// CSSImportRule (href, media, layerName, supportsText, styleSheet()), CSSMediaRule (media(), conditionText),
// CSSSupportsRule (conditionText, matches()), CSSContainerRule (containerName, containerQuery, ContainerQuery&),
// CSSLayerBlockRule (name), CSSLayerStatementRule (nameList), CSSScopeRule (start, end selector lists),
// CSSStartingStyleRule, CSSFontFaceRule (descriptors set), CSSKeyframesRule (name, keyframes, findRule,
// appendRule, deleteRule), CSSKeyframeRule (keyText, offsets with timeline ranges, style), CSSPageRule (selectorText,
// style, margin rules), CSSMarginRule, CSSNamespaceRule (prefix, namespaceURI), CSSCounterStyleRule (descriptors),
// CSSPropertyRule (name, syntax, inherits, initialValue), CSSFontFeatureValuesRule, CSSFontPaletteValuesRule,
// CSSPositionTryRule (name, style), CSSViewTransitionRule (navigation, types), CSSNestedDeclarations (style),
// CSSFunctionRule (@function, CSS Mixins 1 as shipped in Chrome 139: name (dashed-ident); parameters, each
// {name, syntax (css type or *), default value}; return type; body = CSSFunctionDeclarations (local --vars and the
// `result` descriptor) plus nested conditional group rules (@media/@supports/@container inside the body)),
// CSSFunctionDeclarations (style).
class CSSStyleSheet final : public RefCounted<CSSStyleSheet>, public ScriptWrappable {
 public:
  static RefPtr<CSSStyleSheet> createInline(dom::Node& owner, StringView text, const ParserContext&);
  static RefPtr<CSSStyleSheet> createLinked(dom::Node& owner, const url::URL& url, StringView text,
                                            const ParserContext&, bool originClean);
  static RefPtr<CSSStyleSheet> createConstructed(dom::Document&, const String& baseURL, const String& media,
                                                 bool disabled);           // new CSSStyleSheet()
  static RefPtr<CSSStyleSheet> createImported(CSSImportRule& owner, const url::URL&, StringView text, bool originClean);
  dom::Node* ownerNode() const; CSSRule* ownerRule() const; CSSStyleSheet* parentStyleSheet() const;
  String href() const; String title() const; class MediaList* media(); bool disabled() const; void setDisabled(bool);
  const std::vector<RefPtr<CSSRule>>& rules() const; class CSSRuleList* cssRules(ExceptionState&);  // SecurityError if !originClean
  unsigned insertRule(const String&, unsigned index, ExceptionState&); void deleteRule(unsigned, ExceptionState&);
  RefPtr<Promise> replace(const String& text); void replaceSync(const String& text, ExceptionState&);
  const NamespaceMap& namespaces() const; const url::URL& baseURL() const; ParserMode mode() const;
  bool isConstructed() const; uint64_t version() const;        // bumped by any mutation of the sheet or its rules
  void setOwnerNode(dom::Node*);                                 // cleared when the owner element is removed
  std::vector<CSSImportRule*> pendingImports() const;           // for the loader (html metadata package)
};
class StyleSheetList;        // document.styleSheets / shadowRoot.styleSheets: built by style from tree order
class AdoptedStyleSheets;    // RefCountedBase stored in dom::TreeScope::adoptedStyleSheetsData()
class CSSStyleDeclaration : public RefCounted<CSSStyleDeclaration>, public ScriptWrappable {
 public:   // CSSOM §6.6 (camelCase/dashed attributes are generated bindings that call get/setPropertyValue)
  virtual unsigned length() const = 0; virtual String item(unsigned) const = 0;
  virtual String getPropertyValue(const String& name) const = 0;
  virtual String getPropertyPriority(const String& name) const = 0;
  virtual void setProperty(const String& name, const String& value, const String& priority, ExceptionState&) = 0;
  virtual String removeProperty(const String& name, ExceptionState&) = 0;
  virtual String cssText() const = 0; virtual void setCssText(const String&, ExceptionState&) = 0;
  virtual CSSRule* parentRule() const = 0;
  String cssFloat() const; void setCssFloat(const String&, ExceptionState&);
};
class PropertySetCSSStyleDeclaration;  // over a CSSPropertyValueSet; owner is a rule or an element (inline style:
                                       // writes update the style attribute without re-parsing, and invalidate)
class InlineStyle;                     // RefCountedBase stored in dom::Element::inlineStyleData()
```

`style::ComputedStyleDeclaration` (getComputedStyle) is the other CSSStyleDeclaration implementation and lives in
style. CSSOM serialization follows CSSOM §6.7 with Chrome's number formatting: every number in a specified, computed
or resolved CSS value is serialized by `String css::serializeNumber(double)` (om/serialize.cpp), which matches Blink's
`FormatNumber` / `WTF::String::Number(double)`: 6 significant digits, fixed or exponential notation as
`NumberToFixedPrecisionString`, trailing zeros and a trailing point removed. `ecmaScriptNumberToString` is used only
for JS Number values (DOMRect and friends) and layout-JSON geometry. Test vectors (verified against Chrome with a
probe page): `33.333333 -> "33.3333"`, `85.328125 -> "85.3281"`, `0.707106781 -> "0.707107"`, `1e-7 -> "1e-07"`,
`123456789 -> "1.23457e+08"`, `100 -> "100"`, `-0 -> "0"`, `0.5 -> "0.5"`. Identifier and string escaping,
`url("...")` and shorthand folding rules follow CSSOM.

## 8. Conditional rules

```cpp
struct MediaEnvironment {     // filled by style from browser settings (ARCHITECTURE.md §15 defaults)
  double viewportWidth = 1280, viewportHeight = 720, deviceWidth = 1280, deviceHeight = 720;
  double devicePixelRatio = 1; double initialFontSizePx = 16;   // em in media queries
  // small, large and dynamic viewport sizes are all viewportWidth/Height (no browser UI in this engine)
  bool print = false; enum class ColorScheme : uint8_t { Light, Dark } colorScheme = ColorScheme::Light;
  bool reducedMotion = false, reducedTransparency = false, invertedColors = false, reducedData = false;
  enum class Scan : uint8_t { Progressive, Interlace } scan = Scan::Progressive;
  enum class Contrast : uint8_t { NoPreference, More, Less, Custom } contrast = Contrast::NoPreference;
  enum class Hover : uint8_t { None, Hover } hover = Hover::Hover, anyHover = Hover::Hover;
  enum class Pointer : uint8_t { None, Coarse, Fine } pointer = Pointer::Fine, anyPointer = Pointer::Fine;
  bool scripting = true; bool forcedColors = false; int colorBits = 8, monochromeBits = 0;
  enum class Gamut : uint8_t { Srgb, P3, Rec2020 } gamut = Gamut::Srgb; bool highDynamicRange = false;
  enum class DisplayMode : uint8_t { Browser, Standalone, MinimalUi, Fullscreen, PictureInPicture } displayMode{};
};
class MediaQuerySet final : public RefCounted<MediaQuerySet> {
 public:
  static RefPtr<const MediaQuerySet> parse(TokenRange, const ParserContext&);   // never null ("not all" on error)
  static RefPtr<const MediaQuerySet> parse(StringView);
  bool evaluate(const MediaEnvironment&, MediaQueryResultFlags* usedFeatures = nullptr) const;
  String serialize() const; bool empty() const;
};
bool evaluateSupports(TokenRange condition, const ParserContext&);   // property: value, selector(), font-tech(),
                                                                     // font-format(), not/and/or, general enclosed;
                                                                     // blink-feature(X) only when ctx.isUA()
bool blinkFeatureEnabled(StringView name);   // generated css/blink_features.inc (Chrome 155 branch, status stable)
struct ContainerInfo {        // filled by style/layout for the query container
  std::optional<double> width, height, inlineSize, blockSize; bool horizontalWritingMode = true;
  gfx::WritingMode writingMode{}; gfx::TextDirection direction{};   // maps logical scroll-state values to physical
  std::function<bool(const AtomicString& property, TokenRange value)> styleQuery;   // style(--x: y)
  enum PhysicalEdge : uint8_t { kTop = 1, kRight = 2, kBottom = 4, kLeft = 8 };
  enum SnapAxis : uint8_t { kSnapX = 1, kSnapY = 2 };
  struct ScrollState {         // CSS Conditional 5 scroll-state(): physical bitmasks, mapped from logical query values
    uint8_t stuckEdges = 0;        // stuck: top | right | bottom | left | block-start | ... | none
    uint8_t snappedAxes = 0;       // snapped: x | y | block | inline | both | none
    uint8_t scrollableEdges = 0;   // scrollable: top | ... | x | y | block | inline | none
    uint8_t scrolledDirection = 0; // scrolled: the edges toward which the last scroll moved
  } scrollState{};
};
class ContainerQuery final : public RefCounted<ContainerQuery> {
 public:
  static RefPtr<const ContainerQuery> parse(TokenRange prelude, const ParserContext&);
  const AtomicString& name() const;            // optional container name
  uint32_t requiredAxes() const;               // inline/block/width/height bits (selects eligible containers)
  bool needsStyle() const; bool needsScrollState() const;
  bool evaluate(const ContainerInfo&) const;
  String serialize() const;
};
```

Media features supported: `width`/`height` (plain, min-, max-, range syntax), `aspect-ratio`, `orientation`,
`resolution` (and `-webkit-device-pixel-ratio` with min-/max-), `device-width/height/aspect-ratio`, `color`,
`color-index`, `monochrome`, `color-gamut`, `dynamic-range`, `video-dynamic-range`, `display-mode`,
`forced-colors`, `hover`, `any-hover`, `pointer`, `any-pointer`, `prefers-color-scheme`, `prefers-contrast`,
`prefers-reduced-motion`, `prefers-reduced-transparency`, `inverted-colors`, `scripting`, `update`,
`overflow-block`, `overflow-inline`, `grid`, `-webkit-transform-3d`. Unknown features make the query false (not
invalid), per Media Queries 4 "general enclosed".

## 9. Interfaces to neighbouring modules

- **html** creates sheets for `<style>` (`createInline`) and `<link rel=stylesheet>` (`createLinked` after the loader
  fetched the text), loads `pendingImports()`, sets `ownerNode` to null on removal and calls
  `Document::setStyleSheetsDirty(true)`; `style=""` attributes parse into `InlineStyle` stored in
  `Element::inlineStyleData()`.
- **style** reads sheets, rules, selectors and values; implements matching, cascade, computed values, getComputedStyle,
  `StyleSheetList`; evaluates media/container queries with environments it fills.
- **svg** parses presentation attributes with `ParserMode::SVGAttribute` and `parseLonghandValue`.
- **canvas2d** parses `font`, colors (`parseColor`) and `filter` strings with this module.
- **bindings**: CSSOM manifests in `src/css/manifests/`; the generator emits one attribute per enabled property on
  `CSSStyleProperties` (camelCase, `-webkit-` cased `webkitFoo` and dashed names) calling
  `getPropertyValue`/`setProperty`.

## As built (w3-followups)

`css::TokenizedText` is the tokenizer type. `ColorResolveContext` takes a system-colour lookup. `CSSNumericValue::cssText()`
prints `<integer>` values in full and `CSSRatioValue` keeps a math function operand as `calc(<n>)` (Chrome 156).
`inset()` keeps the written 1-4 sides. A top-level `@scope` body takes declarations (as `CSSNestedDeclarations` styling
the scoping root) and `@scope (> .x)` inside it is relative to the outer root. `tools/gen/css_property_overrides.json`
lists `font-language-override` in the `font` shorthand, `text-align-all` alone for `text-align`, and neither
`white-space-trim` nor `font-synthesis-position` (Chrome 156 ships neither); `-webkit-column-break-*` are aliases of
`break-*`. Deliberate deviations from Chrome 155: selector arguments nested deeper than 64 drop the rule, conditions
nested deeper than 256 are general-enclosed.
