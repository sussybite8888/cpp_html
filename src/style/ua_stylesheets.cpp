// UA style sheets (ARCHITECTURE.md §15). Created by w0-style; later owned by style-cascade.
#include "style/ua_stylesheets.h"

#include <cstring>

#include "dom/document.h"
#include "style/rule_set.h"

namespace web::style {

namespace {
#include "generated/style/ua_stylesheets.inc"

// Default UA order (Blink CSSDefaultStyleSheets): html.css first, then the additions; quirks.css last.
constexpr const char* kAlwaysSheets[] = {"html", "input_multiple_fields", "capability_element", "style_mac",
                                         "style_fullscreen", "svg_svg", "html_mathml"};

std::vector<RefPtr<css::CSSStyleSheet>> parseSheets(bool quirks) {
  // UA sheets have no owner element; a process-wide inert document owns them (contract-change request: a
  // css::CSSStyleSheet::createUserAgent(text) factory).
  static dom::Document* owner = [] {
    RefPtr<dom::Document> doc = dom::Document::createHTML();
    return doc.release();
  }();
  css::ParserContext ctx;
  ctx.mode = css::ParserMode::UserAgent;
  std::vector<RefPtr<css::CSSStyleSheet>> out;
  auto add = [&](const char* name) {
    std::string_view text = uaStyleSheetText(name);
    if (text.empty()) return;
    if (auto sheet = css::CSSStyleSheet::createInline(*owner, String::fromUtf8(text).view(), ctx)) out.push_back(sheet);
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

// @media in UA sheets is evaluated against the default screen environment (ARCHITECTURE.md §15 defaults).
const RuleSet& uaRuleSet(bool quirks) {
  static RuleSet* sets[2] = {nullptr, nullptr};
  RuleSet*& slot = sets[quirks ? 1 : 0];
  if (!slot) {
    slot = new RuleSet();
    CascadeLayerMap layers;
    css::MediaEnvironment env;
    for (const auto& sheet : uaStyleSheets(quirks)) slot->addSheet(*sheet, env, layers, 0);
  }
  return *slot;
}

}  // namespace web::style
