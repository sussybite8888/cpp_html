#include "canvas2d/canvas_text.h"

#include <cctype>
#include <string>

namespace web::canvas2d {

bool isValidCanvasFont(const String& font) {
  std::string s = font.stripWhitespace().toUtf8();
  size_t i = 0;
  auto isSizeToken = [](const std::string& t) {
    size_t k = 0;
    while (k < t.size() && (std::isdigit(static_cast<unsigned char>(t[k])) || t[k] == '.')) ++k;
    if (k == 0 || k == t.size()) return false;
    std::string unit = t.substr(k);
    size_t slash = unit.find('/');  // size/line-height
    if (slash != std::string::npos) unit = unit.substr(0, slash);
    for (const char* u : {"px", "pt", "em", "rem", "%", "pc", "cm", "mm", "in", "ex", "ch", "vw", "vh"})
      if (unit == u) return true;
    return false;
  };
  while (i < s.size()) {
    size_t end = s.find(' ', i);
    std::string token = s.substr(i, end == std::string::npos ? std::string::npos : end - i);
    if (isSizeToken(token)) {
      while (end != std::string::npos && s[end] == ' ') ++end;
      return end != std::string::npos && end < s.size();  // a family must follow
    }
    if (end == std::string::npos) return false;
    i = end + 1;
  }
  return false;
}

RefPtr<TextMetrics> measureCanvasText(const CanvasState::Entry&, const String&) { return TextMetrics::create({}); }

void drawCanvasText(gfx::ExtCanvas&, const CanvasState::Entry&, const String&, double, double, std::optional<double>, bool, const gfx::Paint&) {}

}  // namespace web::canvas2d
