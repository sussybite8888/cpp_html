// Media Queries 5: MediaQuerySet parsing, serialization and evaluation
// against a MediaEnvironment (css.md §8). Owned later by css-cssom-conditional.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/calc.h"
#include "css/values/units.h"

namespace web::css {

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
  // Chrome 155 does not ship `scan`, `inverted-colors`, `prefers-reduced-data` and `video-dynamic-range`: in a page
  // they are unknown features (false, tests/probes/css-cssom-conditional/conditional.chrome.json). Embedders and tests
  // that want the Media Queries 5 semantics set this; the fields above then decide.
  bool unshippedFeatures = false;
  // rem / rlh: Media Queries 4 §2.6 resolves relative units in a media query against the INITIAL values, so a page-level
  // media environment must leave this at 16 (Chrome: `html { font-size: 100px }` does not change `(min-width: 50rem)`).
  // Only container queries set it, from the root font size (ContainerInfo::rootFontSizePx); em uses initialFontSizePx.
  double rootFontSizePx = 16;
  enum class Gamut : uint8_t { Srgb, P3, Rec2020 } gamut = Gamut::Srgb; bool highDynamicRange = false;
  enum class DisplayMode : uint8_t { Browser, Standalone, MinimalUi, Fullscreen, PictureInPicture } displayMode{};
};

// Which environment inputs an evaluation read (style uses it to know when a
// viewport or preference change invalidates a result).
struct MediaQueryResultFlags {
  bool viewport = false;       // width, height, aspect-ratio, orientation (and em-based values)
  bool device = false;         // device-*, resolution, color capabilities
  bool preferences = false;    // prefers-*, forced-colors, scripting, display-mode, ...
};

class MediaQuerySet final : public RefCounted<MediaQuerySet> {
 public:
  // One parsed <media-condition> node (Media Queries 4 §3).
  struct Node {
    // Function: a container-query function (`style()`, `scroll-state()`, CSS Conditional 5 §6.3-§6.4); `feature`
    // holds its name and children[0] the condition inside.
    enum class Kind : uint8_t { And, Or, Not, Feature, Unknown /* <general-enclosed>: unknown (false) */, Function };
    enum class Op : uint8_t { Boolean, Colon, Lt, Le, Gt, Ge, Eq };
    Kind kind = Kind::Unknown;
    std::vector<Node> children;
    AtomicString feature;            // lowercase, with any min-/max- prefix
    Op op = Op::Boolean, op2 = Op::Boolean;
    String value, value2;            // serialized operands ("100px", "16 / 9", "dark", "calc(15px)")
    RefPtr<const CSSCalcValue> calc, calc2;   // an operand written as a math function (evaluated against the environment)
    double number = 0, number2 = 0;  // numeric operands (a ratio is stored as its quotient)
    Unit unit = Unit::Number, unit2 = Unit::Number;
    bool valueFirst = false;         // "(400px < width)" and the two-sided range form
    bool parens = false;             // And/Or/Not written as `( <media-condition> )`: serialized with its parentheses
    String text;                     // Unknown: the original tokens
  };
  struct Query {
    bool negated = false, only = false;
    AtomicString mediaType;          // lowercase; null when the query is only a condition
    bool hasCondition = false;
    Node condition;
    bool invalid = false;            // "not all"
  };

  static RefPtr<const MediaQuerySet> parse(TokenRange, const ParserContext&);   // never null ("not all" on error)
  static RefPtr<const MediaQuerySet> parse(StringView);
  bool evaluate(const MediaEnvironment&, MediaQueryResultFlags* usedFeatures = nullptr) const;
  String serialize() const;
  bool empty() const { return queries_.empty(); }
  const std::vector<Query>& queries() const { return queries_; }
  static RefPtr<const MediaQuerySet> create(std::vector<Query> q);

 private:
  MediaQuerySet() = default;
  std::vector<Query> queries_;
};

// The <media-condition> grammar and evaluation, shared with container queries
// (CSS Conditional 5 §6.2 <container-condition> reuses <media-in-parens>).
// Media Queries 4 §3.1 three-valued logic: a <general-enclosed> or an unknown feature is Unknown, `not Unknown` is
// Unknown, and a query whose result is Unknown does not match.
enum class Tri : uint8_t { False, True, Unknown };
// How the leaves of a condition are read: `feature` parses the inside of `( ... )` that is not itself a
// condition, `function` an `ident(` leaf (null: it is <general-enclosed>). Media queries use the defaults.
struct ConditionLeaves {
  bool (*feature)(TokenRange inside, MediaQuerySet::Node& out) = nullptr;
  bool (*function)(TokenRange whole, MediaQuerySet::Node& out) = nullptr;   // false: <general-enclosed>
};
bool parseMediaCondition(TokenRange, MediaQuerySet::Node& out, bool allowOr, const ConditionLeaves& leaves = ConditionLeaves());
bool parseMediaFeature(TokenRange inside, MediaQuerySet::Node& out);   // <mf-plain> | <mf-boolean> | <mf-range>
// Whether a parsed feature has operands of `kind`, and a min-/max- or range form only where `allowMinMax` /
// `allowRange` say so (a feature that does not fit is <general-enclosed>, kept as written).
enum class MediaFeatureKind : uint8_t { Length, Number, Ratio, Resolution, Discrete };
bool mediaFeatureFits(const MediaQuerySet::Node&, MediaFeatureKind kind, bool allowMinMax, bool allowRange);
struct MediaValue { String text; double number = 0; Unit unit = Unit::Number; RefPtr<const CSSCalcValue> calc; };
bool parseMediaValue(TokenRange, MediaValue& out);   // <mf-value> (a math function stays a calc())
String serializeMediaCondition(const MediaQuerySet::Node&);
// And/Or/Not over the tree (Kleene logic); `feature` decides Feature nodes, Function nodes evaluate their child.
Tri evaluateMediaCondition(const MediaQuerySet::Node&, const std::function<Tri(const MediaQuerySet::Node&)>& feature);
// A plain (min-/max-) or range feature node against the current value (px, a plain number or dppx);
// font-relative and viewport units resolve through `env`.
Tri matchRangeFeature(const MediaQuerySet::Node&, double actual, UnitCategory, const MediaEnvironment& env);

}  // namespace web::css
