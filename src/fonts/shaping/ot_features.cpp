// Owner: shaping-ot. CSS font properties -> OpenType features (shapeOptionsFor).
//
// Sources: CSS Fonts 4 §6.5 (font-kerning), §6.6 (font-variant-ligatures through
// font-variant-emoji, tables of feature tags), §6.12 (font-feature-settings),
// and Blink's FontFeatures::Initialize for the details: text-rendering:
// optimizeSpeed turns the default-on ligatures (liga, clig, calt) off, and
// letter-spacing does too (ShapeOptions::letterSpacing, set by the caller).
// Order matters: variant features first, then font-feature-settings, so the
// author's explicit settings win (a later feature for the same tag overrides).
// Feature selection per script/language is in ot_layout.cpp / ot_shape.cpp.
#include "fonts/shaper.h"

namespace web::fonts {

namespace {

void add(std::vector<Feature>& out, const char (&tag)[5], uint32_t value) {
  out.push_back({makeTag(tag[0], tag[1], tag[2], tag[3]), value});
}

// ss01..ss20 / cv01..cv99 tags are two letters plus two decimal digits.
void addNumbered(std::vector<Feature>& out, char a, char b, uint32_t n) {
  if (n < 1 || n > 99) return;
  out.push_back({makeTag(a, b, static_cast<char>('0' + n / 10), static_cast<char>('0' + n % 10)), 1});
}

void addLigature(std::vector<Feature>& out, FontVariantLigatures::State state, const char (&tag)[5]) {
  if (state == FontVariantLigatures::State::Normal) return;
  add(out, tag, state == FontVariantLigatures::State::Enabled ? 1 : 0);
}

}  // namespace

ShapeOptions shapeOptionsFor(const FontDescription& d, unicode::Script script, gfx::TextDirection direction,
                             GlyphOrientation orientation) {
  ShapeOptions options;
  options.direction = direction;
  options.orientation = orientation;
  options.script = script;
  options.language = d.locale;
  std::vector<Feature>& f = options.features;

  // font-kerning (§6.5): auto kerns on macOS, so only explicit values add a feature.
  options.kerning = d.kerning != FontKerning::None;
  if (d.kerning == FontKerning::None) add(f, "kern", 0);
  else if (d.kerning == FontKerning::Normal) add(f, "kern", 1);

  // font-variant-ligatures: common = liga + clig, discretionary = dlig,
  // historical = hlig, contextual = calt.
  options.ligatures = d.variantLigatures.common != FontVariantLigatures::State::Disabled;
  addLigature(f, d.variantLigatures.common, "liga");
  addLigature(f, d.variantLigatures.common, "clig");
  addLigature(f, d.variantLigatures.discretionary, "dlig");
  addLigature(f, d.variantLigatures.historical, "hlig");
  addLigature(f, d.variantLigatures.contextual, "calt");
  // text-rendering: optimizeSpeed makes the default-on ligatures default to off (Blink: default_is_off).
  if (d.textRendering == TextRendering::OptimizeSpeed) {
    if (d.variantLigatures.common == FontVariantLigatures::State::Normal) {
      add(f, "liga", 0);
      add(f, "clig", 0);
    }
    if (d.variantLigatures.contextual == FontVariantLigatures::State::Normal) add(f, "calt", 0);
  }

  // font-variant-caps. all-small-caps and all-petite-caps also map capitals (c2sc, c2pc).
  switch (d.variantCaps) {
    case FontVariantCaps::Normal: break;
    case FontVariantCaps::SmallCaps: add(f, "smcp", 1); break;
    case FontVariantCaps::AllSmallCaps: add(f, "smcp", 1); add(f, "c2sc", 1); break;
    case FontVariantCaps::PetiteCaps: add(f, "pcap", 1); break;
    case FontVariantCaps::AllPetiteCaps: add(f, "pcap", 1); add(f, "c2pc", 1); break;
    case FontVariantCaps::Unicase: add(f, "unic", 1); break;
    case FontVariantCaps::TitlingCaps: add(f, "titl", 1); break;
  }
  // Synthesized small caps (the font lacks smcp, pcap or unic) are applied by the shaper, which strips the
  // variant caps features again when the font cannot use them (Blink OpenTypeCapsSupport).
  options.caps = d.variantCaps;
  options.smallCaps = d.synthesisSmallCaps && d.variantCaps != FontVariantCaps::Normal && d.variantCaps != FontVariantCaps::TitlingCaps;

  // font-variant-numeric.
  const FontVariantNumeric& n = d.variantNumeric;
  if (n.figure == FontVariantNumeric::Figure::Lining) add(f, "lnum", 1);
  if (n.figure == FontVariantNumeric::Figure::Oldstyle) add(f, "onum", 1);
  if (n.spacing == FontVariantNumeric::Spacing::Proportional) add(f, "pnum", 1);
  if (n.spacing == FontVariantNumeric::Spacing::Tabular) add(f, "tnum", 1);
  if (n.fraction == FontVariantNumeric::Fraction::Diagonal) add(f, "frac", 1);
  if (n.fraction == FontVariantNumeric::Fraction::Stacked) add(f, "afrc", 1);
  if (n.ordinal) add(f, "ordn", 1);
  if (n.slashedZero) add(f, "zero", 1);

  // font-variant-east-asian.
  const FontVariantEastAsian& e = d.variantEastAsian;
  switch (e.variant) {
    case FontVariantEastAsian::Variant::Normal: break;
    case FontVariantEastAsian::Variant::Jis78: add(f, "jp78", 1); break;
    case FontVariantEastAsian::Variant::Jis83: add(f, "jp83", 1); break;
    case FontVariantEastAsian::Variant::Jis90: add(f, "jp90", 1); break;
    case FontVariantEastAsian::Variant::Jis04: add(f, "jp04", 1); break;
    case FontVariantEastAsian::Variant::Simplified: add(f, "smpl", 1); break;
    case FontVariantEastAsian::Variant::Traditional: add(f, "trad", 1); break;
  }
  if (e.width == FontVariantEastAsian::Width::FullWidth) add(f, "fwid", 1);
  if (e.width == FontVariantEastAsian::Width::ProportionalWidth) add(f, "pwid", 1);
  if (e.ruby) add(f, "ruby", 1);

  // font-variant-alternates (names already resolved to numbers by style).
  const FontVariantAlternates& a = d.variantAlternates;
  if (a.historicalForms) add(f, "hist", 1);
  if (a.stylistic) add(f, "salt", *a.stylistic);
  if (a.swash) { add(f, "swsh", *a.swash); add(f, "cswh", *a.swash); }
  if (a.ornaments) add(f, "ornm", *a.ornaments);
  if (a.annotation) add(f, "nalt", *a.annotation);
  for (uint32_t v : a.styleset) addNumbered(f, 's', 's', v);
  for (uint32_t v : a.characterVariant) addNumbered(f, 'c', 'v', v);

  // font-variant-position.
  if (d.variantPosition == FontVariantPosition::Sub) add(f, "subs", 1);
  if (d.variantPosition == FontVariantPosition::Super) add(f, "sups", 1);

  // Vertical upright runs use the vertical substitutions (HarfBuzz adds vert for vertical text).
  if (orientation == GlyphOrientation::VerticalUpright) add(f, "vert", 1);

  // font-feature-settings last: explicit author values win.
  f.insert(f.end(), d.featureSettings.begin(), d.featureSettings.end());
  options.authorFeatureCount = static_cast<uint32_t>(d.featureSettings.size());
  return options;
}

}  // namespace web::fonts
