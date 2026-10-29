#include "html/elements/embedded/image_source_set.h"

#include <algorithm>
#include <cmath>

#include "base/string_utils.h"
#include "dom/document.h"

namespace web::html {

namespace {

bool isWhitespace(char16_t c) { return isASCIIWhitespace(c); }

bool allDigits(StringView s) {
  if (s.empty()) return false;
  for (char16_t c : s)
    if (!isASCIIDigit(c)) return false;
  return true;
}

// HTML §2.3.4.? "valid floating-point number": optional '-', digits and/or '.' digits, optional exponent.
bool isValidFloatingPoint(StringView s) {
  size_t i = 0;
  if (i < s.size() && s[i] == u'-') ++i;
  size_t digits = 0;
  while (i < s.size() && isASCIIDigit(s[i])) ++i, ++digits;
  if (i < s.size() && s[i] == u'.') {
    ++i;
    size_t fraction = 0;
    while (i < s.size() && isASCIIDigit(s[i])) ++i, ++fraction;
    if (fraction == 0) return false;
    digits += fraction;
  }
  if (digits == 0) return false;
  if (i < s.size() && (s[i] == u'e' || s[i] == u'E')) {
    ++i;
    if (i < s.size() && (s[i] == u'+' || s[i] == u'-')) ++i;
    size_t exp = 0;
    while (i < s.size() && isASCIIDigit(s[i])) ++i, ++exp;
    if (exp == 0) return false;
  }
  return i == s.size();
}

}  // namespace

// HTML §4.8.4.3.? "Parsing a srcset attribute".
std::vector<ImageCandidate> parseSrcsetAttribute(StringView input) {
  std::vector<ImageCandidate> candidates;
  size_t pos = 0;
  const size_t n = input.size();
  // 4. Splitting loop.
  while (true) {
    // 5. Collect a sequence of code points that are ASCII whitespace or U+002C COMMA.
    while (pos < n && (isWhitespace(input[pos]) || input[pos] == u',')) ++pos;
    // 6. If position is past the end of input, return candidates.
    if (pos >= n) return candidates;
    // 7. Collect a sequence of code points that are not ASCII whitespace: the URL.
    size_t urlStart = pos;
    while (pos < n && !isWhitespace(input[pos])) ++pos;
    StringView url = input.substr(urlStart, pos - urlStart);
    std::vector<StringView> descriptors;
    size_t trailingCommas = 0;
    while (!url.empty() && url.back() == u',') {
      url.remove_suffix(1);
      ++trailingCommas;
    }
    if (trailingCommas == 0) {
      // 8.2 Tokenize descriptors. Collect whitespace first.
      while (pos < n && isWhitespace(input[pos])) ++pos;
      enum class State { InDescriptor, InParens, AfterDescriptor } state = State::InDescriptor;
      size_t tokenStart = pos;
      bool haveToken = false;
      auto flush = [&](size_t end) {
        if (haveToken && end > tokenStart) descriptors.push_back(input.substr(tokenStart, end - tokenStart));
        haveToken = false;
      };
      while (true) {
        if (pos >= n) {
          if (state != State::AfterDescriptor) flush(pos);
          break;
        }
        char16_t c = input[pos];
        if (state == State::InDescriptor) {
          if (!haveToken) {
            if (isWhitespace(c)) {
              ++pos;
              continue;
            }
            haveToken = true;
            tokenStart = pos;
          }
          if (isWhitespace(c)) {
            flush(pos);
            state = State::AfterDescriptor;
          } else if (c == u',') {
            flush(pos);
            ++pos;
            break;
          } else if (c == u'(') {
            state = State::InParens;
          }
          ++pos;
        } else if (state == State::InParens) {
          if (c == u')') state = State::InDescriptor;
          ++pos;
        } else {  // AfterDescriptor
          if (isWhitespace(c)) {
            ++pos;
          } else {
            state = State::InDescriptor;  // reconsume
          }
        }
      }
    }
    // 9. Descriptor parser.
    bool error = false;
    std::optional<uint32_t> width;
    std::optional<double> density;
    std::optional<uint32_t> futureHeight;
    for (StringView d : descriptors) {
      char16_t last = d.back();
      StringView value = d.substr(0, d.size() - 1);
      if (last == u'w' && allDigits(value)) {
        if (width || density) {
          error = true;
          continue;
        }
        double v = parseDouble(String(value).toUtf8()).value_or(0);
        if (v <= 0) {
          error = true;
          continue;
        }
        width = v > 4294967295.0 ? 4294967295u : static_cast<uint32_t>(v);
      } else if (last == u'x' && isValidFloatingPoint(value)) {
        if (width || density || futureHeight) {
          error = true;
          continue;
        }
        double v = parseDouble(String(value).toUtf8()).value_or(0);
        if (v < 0) {
          error = true;
          continue;
        }
        density = v;
      } else if (last == u'h' && allDigits(value)) {
        if (futureHeight || density) {
          error = true;
          continue;
        }
        double v = parseDouble(String(value).toUtf8()).value_or(0);
        if (v <= 0) {
          error = true;
          continue;
        }
        futureHeight = static_cast<uint32_t>(std::min(v, 4294967295.0));
      } else {
        error = true;
      }
    }
    if (futureHeight && !width) error = true;
    if (!error) candidates.push_back({String(url), density, width});
  }
}

// --- sizes ---------------------------------------------------------------------------------------------------

namespace {

struct Operand {
  double value = 0;
  bool isLength = false;
};

class LengthParser {
 public:
  LengthParser(StringView s, const css::MediaEnvironment& env) : s_(s), env_(env) {}
  std::optional<Operand> parse() {
    skipSpace();
    auto v = expression(0);
    skipSpace();
    if (!v || pos_ != s_.size()) return std::nullopt;
    return v;
  }

 private:
  void skipSpace() {
    while (pos_ < s_.size() && isWhitespace(s_[pos_])) ++pos_;
  }
  bool eat(char16_t c) {
    if (pos_ < s_.size() && s_[pos_] == c) {
      ++pos_;
      return true;
    }
    return false;
  }
  // additive := term (('+'|'-') term)*   (calc requires whitespace around the operator)
  std::optional<Operand> expression(int depth) {
    if (depth > 32) return std::nullopt;
    auto left = term(depth);
    if (!left) return std::nullopt;
    while (true) {
      size_t save = pos_;
      bool ws = pos_ < s_.size() && isWhitespace(s_[pos_]);
      skipSpace();
      if (pos_ < s_.size() && (s_[pos_] == u'+' || s_[pos_] == u'-') && ws) {
        char16_t op = s_[pos_++];
        if (pos_ >= s_.size() || !isWhitespace(s_[pos_])) return std::nullopt;
        skipSpace();
        auto right = term(depth);
        if (!right || right->isLength != left->isLength) return std::nullopt;
        left->value = op == u'+' ? left->value + right->value : left->value - right->value;
      } else {
        pos_ = save;
        return left;
      }
    }
  }
  std::optional<Operand> term(int depth) {
    auto left = factor(depth);
    if (!left) return std::nullopt;
    while (true) {
      size_t save = pos_;
      skipSpace();
      if (eat(u'*')) {
        skipSpace();
        auto right = factor(depth);
        if (!right || (left->isLength && right->isLength)) return std::nullopt;
        left->value *= right->value;
        left->isLength = left->isLength || right->isLength;
      } else if (eat(u'/')) {
        skipSpace();
        auto right = factor(depth);
        if (!right || right->isLength || right->value == 0) return std::nullopt;
        left->value /= right->value;
      } else {
        pos_ = save;
        return left;
      }
    }
  }
  std::optional<Operand> factor(int depth) {
    skipSpace();
    if (pos_ >= s_.size()) return std::nullopt;
    if (eat(u'(')) {
      auto inner = expression(depth + 1);
      skipSpace();
      if (!inner || !eat(u')')) return std::nullopt;
      return inner;
    }
    char16_t c = s_[pos_];
    if (isASCIIAlpha(c) || c == u'-') {
      size_t start = pos_;
      while (pos_ < s_.size() && (isASCIIAlphanumeric(s_[pos_]) || s_[pos_] == u'-')) ++pos_;
      if (pos_ >= s_.size() || s_[pos_] != u'(') return std::nullopt;
      String name = String(s_.substr(start, pos_ - start)).toLowerASCII();
      ++pos_;
      return function(name, depth);
    }
    return number();
  }
  std::optional<Operand> function(const String& name, int depth) {
    if (name == "calc" || name == "-webkit-calc") {
      auto inner = expression(depth + 1);
      skipSpace();
      if (!inner || !eat(u')')) return std::nullopt;
      return inner;
    }
    if (name != "min" && name != "max" && name != "clamp") return std::nullopt;
    std::vector<Operand> args;
    while (true) {
      auto a = expression(depth + 1);
      if (!a) return std::nullopt;
      args.push_back(*a);
      skipSpace();
      if (eat(u',')) continue;
      if (eat(u')')) break;
      return std::nullopt;
    }
    for (const Operand& a : args)
      if (a.isLength != args[0].isLength) return std::nullopt;
    Operand out{args[0].value, args[0].isLength};
    if (name == "clamp") {
      if (args.size() != 3) return std::nullopt;
      out.value = std::max(args[0].value, std::min(args[1].value, args[2].value));
      return out;
    }
    for (const Operand& a : args) out.value = name == "min" ? std::min(out.value, a.value) : std::max(out.value, a.value);
    return out;
  }
  // <number> | <dimension> (a percentage is not a <length>).
  std::optional<Operand> number() {
    size_t start = pos_;
    if (pos_ < s_.size() && (s_[pos_] == u'+' || s_[pos_] == u'-')) ++pos_;
    size_t digits = 0;
    while (pos_ < s_.size() && isASCIIDigit(s_[pos_])) ++pos_, ++digits;
    if (pos_ < s_.size() && s_[pos_] == u'.') {
      size_t save = pos_;
      ++pos_;
      size_t fraction = 0;
      while (pos_ < s_.size() && isASCIIDigit(s_[pos_])) ++pos_, ++fraction;
      if (fraction == 0) pos_ = save;
      digits += fraction;
    }
    if (digits == 0) return std::nullopt;
    if (pos_ < s_.size() && (s_[pos_] == u'e' || s_[pos_] == u'E') && pos_ + 1 < s_.size() &&
        (isASCIIDigit(s_[pos_ + 1]) || ((s_[pos_ + 1] == u'-' || s_[pos_ + 1] == u'+') && pos_ + 2 < s_.size() && isASCIIDigit(s_[pos_ + 2])))) {
      pos_ += 2;
      while (pos_ < s_.size() && isASCIIDigit(s_[pos_])) ++pos_;
    }
    auto v = parseDouble(String(s_.substr(start, pos_ - start)).toUtf8());
    if (!v) return std::nullopt;
    size_t unitStart = pos_;
    while (pos_ < s_.size() && isASCIIAlpha(s_[pos_])) ++pos_;
    if (pos_ < s_.size() && s_[pos_] == u'%') return std::nullopt;
    String unit = String(s_.substr(unitStart, pos_ - unitStart)).toLowerASCII();
    if (unit.isEmpty()) return Operand{*v, false};
    auto px = unitToPx(unit);
    if (!px) return std::nullopt;
    return Operand{*v * *px, true};
  }
  // CSS Values 4 §6 absolute and relative length units; font-relative against the initial 16px font.
  std::optional<double> unitToPx(const String& unit) const {
    const double font = env_.initialFontSizePx;
    if (unit == "px") return 1.0;
    if (unit == "cm") return 96.0 / 2.54;
    if (unit == "mm") return 96.0 / 25.4;
    if (unit == "q") return 96.0 / 101.6;
    if (unit == "in") return 96.0;
    if (unit == "pt") return 96.0 / 72.0;
    if (unit == "pc") return 16.0;
    if (unit == "em") return font;
    if (unit == "rem") return env_.rootFontSizePx;
    if (unit == "ex" || unit == "ch") return font * 0.5;
    if (unit == "vw" || unit == "svw" || unit == "lvw" || unit == "dvw") return env_.viewportWidth / 100.0;
    if (unit == "vh" || unit == "svh" || unit == "lvh" || unit == "dvh") return env_.viewportHeight / 100.0;
    if (unit == "vmin" || unit == "svmin" || unit == "lvmin" || unit == "dvmin")
      return std::min(env_.viewportWidth, env_.viewportHeight) / 100.0;
    if (unit == "vmax" || unit == "svmax" || unit == "lvmax" || unit == "dvmax")
      return std::max(env_.viewportWidth, env_.viewportHeight) / 100.0;
    return std::nullopt;
  }

  StringView s_;
  const css::MediaEnvironment& env_;
  size_t pos_ = 0;
};

}  // namespace

std::optional<double> resolveSourceSizeLength(StringView text, const css::MediaEnvironment& environment) {
  auto v = LengthParser(text, environment).parse();
  if (!v) return std::nullopt;
  // A unitless number is a <length> only when it is zero.
  if (!v->isLength && v->value != 0) return std::nullopt;
  return v->value;
}

// HTML §4.8.4.3.? "Parsing a sizes attribute" (comma-separated <source-size>s; each is [<media-condition>] <length>).
double parseSizesAttribute(StringView sizes, const css::MediaEnvironment& environment) {
  size_t start = 0;
  int depth = 0;
  auto handle = [&](StringView part) -> std::optional<double> {
    while (!part.empty() && isWhitespace(part.front())) part.remove_prefix(1);
    while (!part.empty() && isWhitespace(part.back())) part.remove_suffix(1);
    if (part.empty()) return std::nullopt;
    // The trailing <source-size-value>: a function call or the last whitespace-delimited run.
    size_t lengthStart;
    if (part.back() == u')') {
      int d = 0;
      size_t i = part.size();
      lengthStart = StringView::npos;
      while (i > 0) {
        --i;
        if (part[i] == u')') ++d;
        else if (part[i] == u'(' && --d == 0) {
          while (i > 0 && (isASCIIAlphanumeric(part[i - 1]) || part[i - 1] == u'-')) --i;
          lengthStart = i;
          break;
        }
      }
      if (lengthStart == StringView::npos) return std::nullopt;
    } else {
      size_t i = part.size();
      while (i > 0 && !isWhitespace(part[i - 1])) --i;
      lengthStart = i;
    }
    StringView lengthText = part.substr(lengthStart);
    StringView condition = part.substr(0, lengthStart);
    while (!condition.empty() && isWhitespace(condition.back())) condition.remove_suffix(1);
    auto length = resolveSourceSizeLength(lengthText, environment);
    if (!length || *length < 0) return std::nullopt;
    if (condition.empty()) return length;
    // <media-condition>: parenthesised, or "not (...)". Media types are not allowed here.
    bool isCondition = condition.front() == u'(' || (condition.size() > 4 && String(condition.substr(0, 4)).equalsIgnoringASCIICase(u"not ")) ;
    if (!isCondition) return std::nullopt;
    RefPtr<const css::MediaQuerySet> set = css::MediaQuerySet::parse(condition);
    if (set && set->evaluate(environment)) return length;
    return std::nullopt;
  };
  for (size_t i = 0; i <= sizes.size(); ++i) {
    if (i < sizes.size()) {
      if (sizes[i] == u'(') ++depth;
      else if (sizes[i] == u')' && depth > 0) --depth;
      if (!(sizes[i] == u',' && depth == 0)) continue;
    }
    if (auto v = handle(sizes.substr(start, i - start))) return *v;
    start = i + 1;
  }
  return environment.viewportWidth;  // 100vw
}

std::optional<SelectedImageSource> selectImageSource(std::vector<ImageCandidate> candidates, const String& defaultSource,
                                                     double sourceSize, double devicePixelRatio) {
  // HTML "update the source set" step: append the src as a 1x candidate unless the srcset already has one or uses
  // width descriptors.
  bool hasWidth = false, hasOneX = false;
  for (const ImageCandidate& c : candidates) {
    if (c.width) hasWidth = true;
    if (!c.width && (!c.density || *c.density == 1.0)) hasOneX = true;
  }
  if (!defaultSource.isEmpty() && !hasWidth && !hasOneX) candidates.push_back({defaultSource, 1.0, std::nullopt});
  struct Entry {
    String url;
    double density;
  };
  std::vector<Entry> entries;
  for (const ImageCandidate& c : candidates) {
    double density = 1.0;
    if (c.width) density = sourceSize > 0 ? static_cast<double>(*c.width) / sourceSize : 1.0;
    else if (c.density) density = *c.density;
    // Same density as an earlier entry: the later one is removed.
    bool duplicate = false;
    for (const Entry& e : entries)
      if (e.density == density) duplicate = true;
    if (!duplicate) entries.push_back({c.url, density});
  }
  if (entries.empty()) return std::nullopt;
  // Chrome (Blink html_srcset_parser.cc, probed in tests/probes/html-elements-embedded/images.chrome.json): data: URLs cost
  // no fetch, so when any candidate is a data: URL only the data: candidates are considered and the one with the HIGHEST
  // density wins, whatever the device pixel ratio is.
  auto isData = [](const String& url) { return url.startsWithIgnoringASCIICase(u"data:"); };
  if (std::any_of(entries.begin(), entries.end(), [&](const Entry& e) { return isData(e.url); })) {
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) { return !isData(e.url); }), entries.end());
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.density < b.density; });
    return SelectedImageSource{entries.back().url, entries.back().density};
  }
  std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.density < b.density; });
  size_t winner = entries.size() - 1;
  for (size_t i = 0; i < entries.size(); ++i)
    if (entries[i].density >= devicePixelRatio) {
      winner = i;
      break;
    }
  return SelectedImageSource{entries[winner].url, entries[winner].density};
}

bool supportedImageType(const String& type) {
  static const char* kSupported[] = {"image/jpeg", "image/pjpeg", "image/jpg", "image/png", "image/apng", "image/gif",
                                     "image/webp", "image/x-xbitmap", "image/x-icon", "image/vnd.microsoft.icon",
                                     "image/bmp", "image/x-windows-bmp", "image/svg+xml"};
  String lower = type.stripWhitespace().toLowerASCII();
  size_t semicolon = lower.find(u';');
  if (semicolon != StringView::npos) lower = lower.left(semicolon).stripWhitespace();
  for (const char* s : kSupported)
    if (lower == s) return true;
  return false;
}

css::MediaEnvironment mediaEnvironmentFor(const dom::Document& document) {
  css::MediaEnvironment env;
  if (dom::DocumentHost* host = document.host()) {
    gfx::IntSize viewport = host->viewportSize();
    env.viewportWidth = env.deviceWidth = viewport.width;
    env.viewportHeight = env.deviceHeight = viewport.height;
    env.devicePixelRatio = host->deviceScaleFactor();
  }
  return env;
}

}  // namespace web::html
