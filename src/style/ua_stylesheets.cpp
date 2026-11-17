// UA style sheets (ARCHITECTURE.md §15, docs/design/style.md §3): Blink's html.css verbatim plus the sheets Blink adds
// for the macOS theme and features, parsed once per process in UserAgent mode. Created by w0-style; owned by
// style-cascade.
#include "style/ua_stylesheets.h"

#include "style/rule_set.h"

namespace web::style {

namespace {
#include "generated/style/ua_stylesheets.inc"

// Blink CSSDefaultStyleSheets order: html.css, then the per-feature and per-theme additions (input_multiple_fields,
// capability_element, the macOS theme sheet, fullscreen, svg, mathml); quirks.css last, in quirks mode only.
constexpr const char* kAlwaysSheets[] = {"html", "input_multiple_fields", "capability_element", "style_mac",
                                         "style_fullscreen", "svg_svg", "html_mathml"};

std::vector<RefPtr<css::CSSStyleSheet>> parseSheets(bool quirks) {
  css::ParserContext ctx;
  ctx.mode = css::ParserMode::UserAgent;
  std::vector<RefPtr<css::CSSStyleSheet>> out;
  auto add = [&](const char* name) {
    std::string_view text = uaStyleSheetText(name);
    if (text.empty()) return;  // a sheet whose owning package has not added it yet (svg, mathml)
    if (auto sheet = css::CSSStyleSheet::createDetached(String::fromUtf8(text).view(), ctx)) out.push_back(sheet);
  };
  for (const char* name : kAlwaysSheets) add(name);
  if (quirks) add("quirks");
  return out;
}

}  // namespace

std::string_view uaStyleSheetText(std::string_view name) {
  for (size_t i = 0; i < kUAStyleSheetCount; ++i) {
    if (name == kUAStyleSheets[i].name) return kUAStyleSheets[i].text;
  }
  return {};
}

const std::vector<RefPtr<css::CSSStyleSheet>>& uaStyleSheets(bool quirks) {
  static std::vector<RefPtr<css::CSSStyleSheet>>* sheets[2] = {nullptr, nullptr};
  auto*& slot = sheets[quirks ? 1 : 0];
  if (!slot) slot = new std::vector<RefPtr<css::CSSStyleSheet>>(parseSheets(quirks));
  return *slot;
}

// @media in UA sheets is evaluated against the default screen environment (ARCHITECTURE.md §15 defaults); the UA
// origin has its own layer order.
const RuleSet& uaRuleSet(bool quirks) {
  static RuleSet* sets[2] = {nullptr, nullptr};
  RuleSet*& slot = sets[quirks ? 1 : 0];
  if (!slot) {
    slot = new RuleSet();
    slot->setExactIdsAndClasses(!quirks);
    CascadeLayerMap layers;
    css::MediaEnvironment env;
    uint16_t order = 0;
    for (const auto& sheet : uaStyleSheets(quirks)) slot->addSheet(*sheet, env, layers, order++);
    slot->finalize(layers);
  }
  return *slot;
}

}  // namespace web::style
