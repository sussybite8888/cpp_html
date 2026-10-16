// The UA style sheets (ARCHITECTURE.md §15, docs/design/style.md §3): Blink's html.css and friends embedded from
// generated/style/ua_stylesheets.inc, parsed once per process in UserAgent mode. Created by w0-style; later owned by
// style-cascade.
#pragma once

#include <string_view>
#include <vector>

#include "base/ref_counted.h"
#include "css/om/css_style_sheet.h"

namespace web::style {

class RuleSet;

// Text of an embedded sheet by generator name ("html", "quirks", "style_fullscreen", "svg_svg", ...); empty if absent.
std::string_view uaStyleSheetText(std::string_view name);
// html.css, input_multiple_fields.css, capability_element.css, mac.css, fullscreen.css, svg.css, mathml.css, plus
// quirks.css when `quirks`; sheets not embedded in this build are skipped.
const std::vector<RefPtr<css::CSSStyleSheet>>& uaStyleSheets(bool quirks);
const RuleSet& uaRuleSet(bool quirks);

}  // namespace web::style
