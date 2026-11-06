#include "style/fonts/font_palette.h"

#include "css/om/css_rule.h"
#include "css/values/color_parser.h"
#include "css/values/color_value.h"
#include "dom/document.h"
#include "style/fonts/font_face_descriptors.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

// CSS Fonts 4 §9.3: the palette-values rule named by font-palette whose font-family list names the font's family; the
// last such rule in the cascade wins.
const css::CSSFontPaletteValuesRule* findRule(const dom::Document& document, const String& name, const String& family) {
  if (!document.renderingHost()) return nullptr;
  const css::CSSFontPaletteValuesRule* found = nullptr;
  String wanted = fonts::FontDatabase::foldName(family);
  for (const css::CSSFontPaletteValuesRule* rule : StyleEngine::from(const_cast<dom::Document&>(document)).authorRules().fontPaletteValuesRules()) {
    if (rule->name().string() != name) continue;
    for (const String& f : splitTopLevelList(rule->fontFamily()))
      if (fonts::FontDatabase::foldName(familyNameFromDescriptor(f)) == wanted) found = rule;
  }
  return found;
}

}  // namespace

fonts::opentype::ColorPaintOptions resolveFontPalette(const dom::Document& document, const fonts::FontDescription& desc, const String& family,
                                                      const fonts::FontData& data) {
  fonts::opentype::ColorPaintOptions options;
  const fonts::opentype::ColorGlyphs* colors = data.colorGlyphs();
  if (!colors || !colors->palettes() || desc.paletteName.isEmpty() || desc.paletteName == "normal") return options;
  const fonts::opentype::Cpal& cpal = *colors->palettes();
  auto byType = [&](const String& keyword) -> std::optional<int> {
    if (keyword == "light") return cpal.firstPaletteWithType(1);  // CPAL USABLE_WITH_LIGHT_BACKGROUND
    if (keyword == "dark") return cpal.firstPaletteWithType(2);   // CPAL USABLE_WITH_DARK_BACKGROUND
    return std::nullopt;
  };
  if (auto p = byType(desc.paletteName)) options.palette = *p;
  if (desc.paletteName == "light" || desc.paletteName == "dark") return options;
  const css::CSSFontPaletteValuesRule* rule = findRule(document, desc.paletteName, family);
  if (!rule) return options;
  // base-palette: light | dark | <integer>; an index past the font's palettes is ignored.
  String base = rule->basePalette().stripWhitespace();
  if (auto p = byType(base)) options.palette = *p;
  else if (auto n = base.toInt(); n && *n >= 0 && *n < cpal.paletteCount()) options.palette = *n;
  // override-colors: "<index> <color>, ..." (the normalized form); entries past the palette are ignored at paint time.
  for (const String& item : splitTopLevelList(rule->overrideColors())) {
    size_t space = item.find(u' ');
    if (space == StringView::npos) continue;
    auto index = item.substring(0, space).toInt();
    if (!index || *index < 0) continue;
    css::ParserContext ctx;
    RefPtr<const css::CSSColorValue> color = css::parseColorText(item.substring(space + 1).view(), ctx);
    if (!color) continue;
    options.overrides.emplace_back(*index, css::resolveColor(color->color(), css::ColorResolveContext{}));
  }
  return options;
}

}  // namespace web::style
