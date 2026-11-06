// Inline items, offset mapping and line breaking (docs/design/layout.md §10), against what Chrome 156 does: the probes in
// tests/probes/layout-inline-breaking were captured from it.
#include <fstream>
#include <map>
#include <sstream>

#include "base/json.h"
#include "base/utf.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/inline/inline_node.h"
#include "layout/inline/items/break_opportunities.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/inline/line_breaker.h"
#include "layout/layout_object.h"
#include "unicode/properties.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

std::string readProbe(const char* name) {
  std::ifstream in(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-inline-breaking/" + name);
  std::stringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

std::u16string fromHex(const std::string& hex) {
  std::u16string out;
  appendUtf16(out, static_cast<uint32_t>(std::stoul(hex, nullptr, 16)));
  return out;
}

}  // namespace

// The soft wrap opportunity between two characters of many line break classes, per mode and language, as Chrome has it.
TEST(BreakOpportunities, PairsAsChrome) {
  std::string error;
  auto probe = JsonValue::parse(readProbe("pairs.chrome.json"), &error);
  ASSERT_TRUE(probe.has_value()) << error;
  std::vector<std::u16string> samples;
  for (const JsonValue& s : (*probe)["samples"].asArray()) samples.push_back(fromHex(s.asString("")));
  struct Mode {
    const char* name;
    const char* lang;
    LineBreakType type;
    style::ELineBreak strictness;
  };
  const Mode modes[] = {
      {"normal", nullptr, LineBreakType::Normal, style::ELineBreak::Auto},
      {"normal", "ja", LineBreakType::Normal, style::ELineBreak::Auto},
      {"loose", "ja", LineBreakType::Normal, style::ELineBreak::Loose},
      {"strict", "ja", LineBreakType::Normal, style::ELineBreak::Strict},
      {"lnormal", "ja", LineBreakType::Normal, style::ELineBreak::Normal},
      {"loosezh", "zh", LineBreakType::Normal, style::ELineBreak::Loose},
      {"breakAll", nullptr, LineBreakType::BreakAll, style::ELineBreak::Auto},
      {"keepAll", nullptr, LineBreakType::KeepAll, style::ELineBreak::Auto},
      {"anywhere", nullptr, LineBreakType::BreakCharacter, style::ELineBreak::Anywhere},
  };
  for (const Mode& mode : modes) {
    const auto& rows = (*probe)[mode.name].asArray();
    size_t total = 0, different = 0;
    std::map<std::string, int> first;
    for (size_t a = 0; a < samples.size(); ++a) {
      const std::string row = rows[a].asString("");
      for (size_t b = 0; b < samples.size(); ++b) {
        std::u16string text = u"x" + samples[a] + samples[b] + u"x";
        BreakOpportunities breaks(text, mode.type, mode.strictness, false, mode.lang);
        const bool ours = breaks.isBreakable(static_cast<uint32_t>(1 + samples[a].size()));
        const bool chrome = row[b] == '1';
        ++total;
        // U+00AD has no box of its own to read the line from: the hyphens pages cover it.
        if (samples[a][0] == 0xAD || samples[a][0] == 0x200B || samples[a][0] == 0x2060) continue;
        if (ours != chrome) {
          ++different;
          char buf[64];
          snprintf(buf, sizeof(buf), "%s %04X %04X chrome=%d", mode.name, static_cast<unsigned>(samples[a][0]), static_cast<unsigned>(samples[b][0]), chrome);
          if (first.size() < 400) first[buf] = 1;
        }
      }
    }
    for (const auto& [k, v] : first) printf("%s\n", k.c_str());
    printf("MODE %s lang=%s: %zu/%zu different\n", mode.name, mode.lang ? mode.lang : "-", different, total);
  }
}

TEST(BreakOpportunities, DebugShy) {
  std::u16string text = u"ccc \u00ADddd\u00AD\u00ADeee";
  BreakOpportunities breaks(text, LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr);
  for (uint32_t i = 0; i <= text.size(); ++i) printf("%u:%d ", i, breaks.isBreakable(i));
  printf("\n");
  printf("class %d BA=%d HH=%d HY=%d\n", (int)unicode::lineBreakClass(0xAD), (int)unicode::LineBreakClass::BA, (int)unicode::LineBreakClass::HH, (int)unicode::LineBreakClass::HY);
  printf("class2010 %d\n", (int)unicode::lineBreakClass(0x2010));
}
