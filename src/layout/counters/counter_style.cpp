// CSS Counter Styles 3 §2 (the algorithms), §3 (@counter-style descriptors), §4 (symbols()), §6-§7 (predefined styles).
// The tables and the CJK and Hebrew details are Chrome 156's, read back through the DOMSnapshot probe in
// tests/probes/layout-tree: where Chrome extends the spec's ranges (armenian to 99999999 with U+0302, hebrew to 999999,
// korean-* for every int) Chrome wins. Owned by layout-tree.
#include "layout/counters/counter_style.h"

#include <algorithm>
#include <limits>

#include "css/om/css_rule.h"
#include "css/parser/tokenizer.h"
#include "style/style_engine.h"
#include "unicode/segmentation.h"

namespace web::layout {

namespace {

constexpr size_t kCounterLengthLimit = 120;  // §2: at least 60 code points; Blink's limit in UTF-16 code units.
constexpr int kMaxFallbackDepth = 8;

// "a b c" -> {a, b, c}; every symbol of the predefined tables is written space-separated.
std::vector<String> splitSymbols(const char16_t* text) {
  std::vector<String> out;
  StringView v(text);
  size_t start = 0;
  for (size_t i = 0; i <= v.size(); ++i) {
    if (i < v.size() && v[i] != u' ') continue;
    if (i > start) out.push_back(String(v.substr(start, i - start)));
    start = i + 1;
  }
  return out;
}

// "1000 m 900 cm" -> tuples.
std::vector<CounterStyle::AdditiveTuple> parseAdditive(const char16_t* text) {
  std::vector<String> parts = splitSymbols(text);
  std::vector<CounterStyle::AdditiveTuple> out;
  for (size_t i = 0; i + 1 < parts.size(); i += 2) {
    int weight = 0;
    for (char16_t c : parts[i].view()) weight = weight * 10 + (c - u'0');
    out.push_back({weight, parts[i + 1]});
  }
  return out;
}

// §6.1 numeric styles over one Unicode decimal block.
std::vector<String> digitsFrom(char16_t zero) {
  std::vector<String> out;
  for (char16_t i = 0; i < 10; ++i) {
    const char16_t digit = static_cast<char16_t>(zero + i);
    out.push_back(String(StringView(&digit, 1)));
  }
  return out;
}

const char16_t kUpperArmenian[] = u"9000 Ք 8000 Փ 7000 Ւ 6000 Ց 5000 Ր 4000 Տ 3000 Վ 2000 Ս 1000 Ռ 900 Ջ 800 Պ 700 Չ "
    u"600 Ո 500 Շ 400 Ն 300 Յ 200 Մ 100 Ճ 90 Ղ 80 Ձ 70 Հ 60 Կ 50 Ծ 40 Խ 30 Լ 20 Ի 10 Ժ 9 Թ 8 Ը 7 Է 6 Զ 5 Ե 4 Դ 3 Գ 2 Բ 1 Ա";
const char16_t kLowerArmenian[] = u"9000 ք 8000 փ 7000 ւ 6000 ց 5000 ր 4000 տ 3000 վ 2000 ս 1000 ռ 900 ջ 800 պ 700 չ "
    u"600 ո 500 շ 400 ն 300 յ 200 մ 100 ճ 90 ղ 80 ձ 70 հ 60 կ 50 ծ 40 խ 30 լ 20 ի 10 ժ 9 թ 8 ը 7 է 6 զ 5 ե 4 դ 3 գ 2 բ 1 ա";
const char16_t kGeorgian[] = u"10000 ჵ 9000 ჰ 8000 ჯ 7000 ჴ 6000 ხ 5000 ჭ 4000 წ 3000 ძ 2000 ც 1000 ჩ 900 შ 800 ყ 700 ღ "
    u"600 ქ 500 ფ 400 ჳ 300 ტ 200 ს 100 რ 90 ჟ 80 პ 70 ო 60 ჲ 50 ნ 40 მ 30 ლ 20 კ 10 ი 9 თ 8 ჱ 7 ზ 6 ვ 5 ე 4 დ 3 გ 2 ბ 1 ა";
const char16_t kHebrewUnits[] = u"400 ת 300 ש 200 ר 100 ק 90 צ 80 פ 70 ע 60 ס 50 נ 40 מ 30 ל 20 כ 19 יט 18 יח 17 יז 16 טז "
    u"15 טו 10 י 9 ט 8 ח 7 ז 6 ו 5 ה 4 ד 3 ג 2 ב 1 א";

// Additive tables for armenian: each letter weight also exists times 10^4 with a combining circumflex (Chrome).
std::vector<CounterStyle::AdditiveTuple> armenianTable(const char16_t* table) {
  std::vector<CounterStyle::AdditiveTuple> small = parseAdditive(table), out;
  for (const auto& t : small) {
    StringBuilder sb;
    sb.append(t.symbol.view());
    sb.append(u'̂');
    out.push_back({t.weight * 10000, sb.toString()});
  }
  out.insert(out.end(), small.begin(), small.end());
  return out;
}

// hebrew: thousands are the number under 1000 followed by U+05F3 (Chrome: 12345 is "יב׳שמה"), which an additive table
// with one entry per thousand expresses directly.
std::vector<CounterStyle::AdditiveTuple> hebrewTable() {
  std::vector<CounterStyle::AdditiveTuple> units = parseAdditive(kHebrewUnits), out;
  for (int k = 999; k >= 1; --k) {
    StringBuilder sb;
    int rest = k;
    for (const auto& t : units) {
      while (rest >= t.weight) {
        sb.append(t.symbol.view());
        rest -= t.weight;
      }
    }
    sb.append(u'׳');
    out.push_back({k * 1000, sb.toString()});
  }
  out.insert(out.end(), units.begin(), units.end());
  out.push_back({0, String(u"אפס")});
  return out;
}

const CjkLonghandTable kJapaneseInformal{u"〇一二三四五六七八九", u"十百千", u"", true};
const CjkLonghandTable kJapaneseFormal{u"零壱弐参四伍六七八九", u"拾百阡", u"", false};
const CjkLonghandTable kKoreanHangul{u"영일이삼사오육칠팔구", u"십백천", u"만억", false};
const CjkLonghandTable kKoreanHanjaInformal{u"零一二三四五六七八九", u"十百千", u"萬億", true};
const CjkLonghandTable kKoreanHanjaFormal{u"零壹貳參四五六七八九", u"拾百仟", u"萬億", false};
const CjkLonghandTable kSimpChineseInformal{u"零一二三四五六七八九", u"十百千", u"万亿", true};
const CjkLonghandTable kSimpChineseFormal{u"零壹贰叁肆伍陆柒捌玖", u"拾佰仟", u"万亿", false};
const CjkLonghandTable kTradChineseInformal{u"零一二三四五六七八九", u"十百千", u"萬億", true};
const CjkLonghandTable kTradChineseFormal{u"零壹貳參肆伍陸柒捌玖", u"拾佰仟", u"萬億", false};

// §7.1 Chinese longhand, with Chrome's zero rules: one 零 for any run of zeros between non-zero digits, also across
// groups (10010 is 一万零十, 101000 is 十万一千), none before a group marker; informal drops the tens digit 1 of a group
// under 20. The caller adds the negative sign.
String chineseLonghand(uint32_t value, const CjkLonghandTable& t) {
  if (!value) return String(StringView(t.digits, 1));
  uint32_t groups[3] = {value % 10000, value / 10000 % 10000, value / 100000000};
  StringBuilder sb;
  bool seen = false, pendingZero = false;
  for (int g = 2; g >= 0; --g) {
    const uint32_t v = groups[g];
    if (!v) {
      pendingZero |= seen;
      continue;
    }
    if (seen && v < 1000) pendingZero = true;
    if (pendingZero) sb.append(t.digits[0]);
    pendingZero = false;
    const uint32_t digits[4] = {v / 1000, v / 100 % 10, v / 10 % 10, v % 10};
    bool innerSeen = false, innerZero = false;
    for (int i = 0; i < 4; ++i) {
      const int position = 3 - i;  // 3: thousands ... 0: ones
      if (!digits[i]) {
        innerZero |= innerSeen;
        continue;
      }
      if (innerZero) sb.append(t.digits[0]);
      innerZero = false;
      innerSeen = true;
      if (!(t.informal && v < 20 && position == 1 && digits[i] == 1)) sb.append(t.digits[digits[i]]);
      if (position) sb.append(t.digitMarkers[position - 1]);
    }
    if (g) sb.append(t.groupMarkers[g - 1]);
    seen = true;
  }
  return sb.toString();
}

// Japanese and Korean (§7.1.2, §7.1.3) have no zero digits; Korean separates groups with a space. In the informal
// styles the digit 1 before any marker is dropped (Chrome: 10001 in korean-hanja-informal is "萬 一").
String koreanLonghand(uint32_t value, const CjkLonghandTable& t) {
  if (!value) return String(StringView(t.digits, 1));
  uint32_t groups[3] = {value % 10000, value / 10000 % 10000, value / 100000000};
  StringBuilder sb;
  for (int g = 2; g >= 0; --g) {
    const uint32_t v = groups[g];
    if (!v) continue;
    if (!sb.isEmpty()) sb.append(u' ');
    const uint32_t digits[4] = {v / 1000, v / 100 % 10, v / 10 % 10, v % 10};
    for (int i = 0; i < 4; ++i) {
      const int position = 3 - i;
      if (!digits[i]) continue;
      if (!(t.informal && digits[i] == 1 && (position || g))) sb.append(t.digits[digits[i]]);
      if (position) sb.append(t.digitMarkers[position - 1]);
    }
    if (g) sb.append(t.groupMarkers[g - 1]);
  }
  return sb.toString();
}

// §7.2 Ethiopic numeric counter style, steps 1 to 8.
String ethiopicNumeric(uint32_t value) {
  static constexpr char16_t kOnes[] = u"፩፪፫፬፭፮፯፰፱";
  static constexpr char16_t kTens[] = u"፲፳፴፵፶፷፸፹፺";
  if (value == 1) return String(u"፩");
  std::vector<uint32_t> groups;  // least significant first
  for (uint32_t v = value; v; v /= 100) groups.push_back(v % 100);
  StringBuilder sb;
  for (size_t i = groups.size(); i-- > 0;) {
    const uint32_t g = groups[i];
    const bool odd = i % 2 == 1;
    if (!(g == 0 || (g == 1 && (i + 1 == groups.size() || odd)))) {
      if (g / 10) sb.append(kTens[g / 10 - 1]);
      if (g % 10) sb.append(kOnes[g % 10 - 1]);
    }
    if (odd && g) sb.append(u'፻');
    if (!odd && i) sb.append(u'፼');
  }
  return sb.toString();
}

struct Predefined {
  const char* name;
  CounterSystem system;
  const char16_t* symbols;  // space-separated symbols; additive: "weight symbol" pairs
  const char16_t* suffix;
};

constexpr const char16_t* kDot = u". ";
constexpr const char16_t* kIdeo = u"、";

const Predefined kAlphabetic[] = {
    {"lower-alpha", CounterSystem::Alphabetic,
     u"a b c d e f g h i j k l m n o p q r s t u v w x y z", kDot},
    {"lower-latin", CounterSystem::Alphabetic,
     u"a b c d e f g h i j k l m n o p q r s t u v w x y z", kDot},
    {"upper-alpha", CounterSystem::Alphabetic,
     u"A B C D E F G H I J K L M N O P Q R S T U V W X Y Z", kDot},
    {"upper-latin", CounterSystem::Alphabetic,
     u"A B C D E F G H I J K L M N O P Q R S T U V W X Y Z", kDot},
    {"lower-greek", CounterSystem::Alphabetic, u"α β γ δ ε ζ η θ ι κ λ μ ν ξ ο π ρ σ τ υ φ χ ψ ω", kDot},
    {"hiragana", CounterSystem::Alphabetic,
     u"あ い う え お か き く け こ さ し す せ そ た ち つ て と な に ぬ ね の は ひ ふ へ ほ ま み む め も や ゆ よ ら り る れ ろ わ ゐ ゑ を ん", kIdeo},
    {"hiragana-iroha", CounterSystem::Alphabetic,
     u"い ろ は に ほ へ と ち り ぬ る を わ か よ た れ そ つ ね な ら む う ゐ の お く や ま け ふ こ え て あ さ き ゆ め み し ゑ ひ も せ す", kIdeo},
    {"katakana", CounterSystem::Alphabetic,
     u"ア イ ウ エ オ カ キ ク ケ コ サ シ ス セ ソ タ チ ツ テ ト ナ ニ ヌ ネ ノ ハ ヒ フ ヘ ホ マ ミ ム メ モ ヤ ユ ヨ ラ リ ル レ ロ ワ ヰ ヱ ヲ ン", kIdeo},
    {"katakana-iroha", CounterSystem::Alphabetic,
     u"イ ロ ハ ニ ホ ヘ ト チ リ ヌ ル ヲ ワ カ ヨ タ レ ソ ツ ネ ナ ラ ム ウ ヰ ノ オ ク ヤ マ ケ フ コ エ テ ア サ キ ユ メ ミ シ ヱ ヒ モ セ ス", kIdeo},
    {"hangul", CounterSystem::Alphabetic, u"가 나 다 라 마 바 사 아 자 차 카 타 파 하", kDot},
    {"hangul-consonant", CounterSystem::Alphabetic, u"ㄱ ㄴ ㄷ ㄹ ㅁ ㅂ ㅅ ㅇ ㅈ ㅊ ㅋ ㅌ ㅍ ㅎ", kDot},
    {"ethiopic-halehame", CounterSystem::Alphabetic,
     u"ሀ ለ ሐ መ ሠ ረ ሰ ቀ በ ተ ኀ ነ አ ከ ወ ዐ ዘ የ ደ ገ ጠ ጰ ጸ ፀ ፈ ፐ", u"፦"},
    {"ethiopic-halehame-am", CounterSystem::Alphabetic,
     u"ሀ ለ ሐ መ ሠ ረ ሰ ሸ ቀ በ ተ ቸ ኀ ነ ኘ አ ከ ኸ ወ ዐ ዘ ዠ የ ደ ጀ ገ ጠ ጨ ጰ ጸ ፀ ፈ ፐ", u"፦"},
    {"ethiopic-halehame-ti-er", CounterSystem::Alphabetic,
     u"ሀ ለ ሐ መ ረ ሰ ሸ ቀ ቐ በ ተ ቸ ነ ኘ አ ከ ኸ ወ ዐ ዘ ዠ የ ደ ጀ ገ ጠ ጨ ጰ ጸ ፈ ፐ", u"፦"},
    {"ethiopic-halehame-ti-et", CounterSystem::Alphabetic,
     u"ሀ ለ ሐ መ ሠ ረ ሰ ሸ ቀ ቐ በ ተ ቸ ኀ ነ ኘ አ ከ ኸ ወ ዐ ዘ ዠ የ ደ ጀ ገ ጠ ጨ ጰ ጸ ፀ ፈ ፐ", u"፦"},
    {"disc", CounterSystem::Cyclic, u"•", u" "},
    {"circle", CounterSystem::Cyclic, u"◦", u" "},
    {"square", CounterSystem::Cyclic, u"■", u" "},
    {"disclosure-open", CounterSystem::Cyclic, u"▾", u" "},
    {"disclosure-closed", CounterSystem::Cyclic, u"▸", u" "},
    {"cjk-earthly-branch", CounterSystem::Fixed, u"子 丑 寅 卯 辰 巳 午 未 申 酉 戌 亥", kIdeo},
    {"cjk-heavenly-stem", CounterSystem::Fixed, u"甲 乙 丙 丁 戊 己 庚 辛 壬 癸", kIdeo},
};

struct DigitBlock {
  const char* name;
  char16_t zero;
};
constexpr DigitBlock kDigitBlocks[] = {
    {"decimal", u'0'}, {"arabic-indic", 0x660}, {"bengali", 0x9E6}, {"cambodian", 0x17E0}, {"khmer", 0x17E0},
    {"devanagari", 0x966}, {"gujarati", 0xAE6}, {"gurmukhi", 0xA66}, {"kannada", 0xCE6}, {"lao", 0xED0},
    {"malayalam", 0xD66}, {"mongolian", 0x1810}, {"myanmar", 0x1040}, {"oriya", 0xB66}, {"persian", 0x6F0},
    {"tamil", 0xBE6}, {"telugu", 0xC66}, {"thai", 0xE50}, {"tibetan", 0xF20}};

struct AdditiveDef {
  const char* name;
  const char16_t* table;  // null: built by code
  int64_t lower, upper;
};
const AdditiveDef kAdditive[] = {
    {"lower-roman", u"1000 m 900 cm 500 d 400 cd 100 c 90 xc 50 l 40 xl 10 x 9 ix 5 v 4 iv 1 i", 1, 3999},
    {"upper-roman", u"1000 M 900 CM 500 D 400 CD 100 C 90 XC 50 L 40 XL 10 X 9 IX 5 V 4 IV 1 I", 1, 3999},
    {"georgian", kGeorgian, 1, 19999},
};

struct LonghandDef {
  const char* name;
  CounterSystem system;
  const CjkLonghandTable* table;
  const char16_t* negative;
  const char16_t* suffix;
  bool limited;  // -9999 to 9999
};
const LonghandDef kLonghand[] = {
    {"japanese-informal", CounterSystem::KoreanLonghand, &kJapaneseInformal, u"マイナス", kIdeo, true},
    {"japanese-formal", CounterSystem::KoreanLonghand, &kJapaneseFormal, u"マイナス", kIdeo, true},
    {"korean-hangul-formal", CounterSystem::KoreanLonghand, &kKoreanHangul, u"마이너스 ", u", ", false},
    {"korean-hanja-informal", CounterSystem::KoreanLonghand, &kKoreanHanjaInformal, u"마이너스 ", u", ", false},
    {"korean-hanja-formal", CounterSystem::KoreanLonghand, &kKoreanHanjaFormal, u"마이너스 ", u", ", false},
    {"simp-chinese-informal", CounterSystem::ChineseLonghand, &kSimpChineseInformal, u"负", kIdeo, false},
    {"simp-chinese-formal", CounterSystem::ChineseLonghand, &kSimpChineseFormal, u"负", kIdeo, false},
    {"trad-chinese-informal", CounterSystem::ChineseLonghand, &kTradChineseInformal, u"負", kIdeo, false},
    {"trad-chinese-formal", CounterSystem::ChineseLonghand, &kTradChineseFormal, u"負", kIdeo, false},
    {"cjk-ideographic", CounterSystem::ChineseLonghand, &kTradChineseInformal, u"負", kIdeo, false},
};

std::unique_ptr<CounterStyle> makePredefined(const AtomicString& name) {
  auto s = std::make_unique<CounterStyle>();
  const StringView n = name.view();
  for (const DigitBlock& d : kDigitBlocks) {
    if (n != StringView(String(d.name).view())) continue;
    s->system = CounterSystem::Numeric;
    s->symbols = digitsFrom(d.zero);
    return s;
  }
  for (const Predefined& p : kAlphabetic) {
    if (n != StringView(String(p.name).view())) continue;
    s->system = p.system;
    s->symbols = splitSymbols(p.symbols);
    s->suffix = String(p.suffix);
    if (p.system == CounterSystem::Fixed) s->fallback = AtomicString("cjk-decimal");
    return s;
  }
  for (const AdditiveDef& a : kAdditive) {
    if (n != StringView(String(a.name).view())) continue;
    s->system = CounterSystem::Additive;
    s->additive = parseAdditive(a.table);
    s->ranges.push_back({a.lower, a.upper});
    return s;
  }
  for (const LonghandDef& l : kLonghand) {
    if (n != StringView(String(l.name).view())) continue;
    s->system = l.system;
    s->cjk = l.table;
    s->negativePrefix = String(l.negative);
    s->suffix = String(l.suffix);
    s->fallback = AtomicString("cjk-decimal");
    if (l.limited) s->ranges.push_back({-9999, 9999});
    return s;
  }
  if (name == "decimal-leading-zero") {
    s->system = CounterSystem::Numeric;
    s->symbols = digitsFrom(u'0');
    s->padLength = 2;
    s->padSymbol = String(u"0");
    return s;
  }
  if (name == "cjk-decimal") {
    s->system = CounterSystem::Numeric;
    s->symbols = splitSymbols(u"〇 一 二 三 四 五 六 七 八 九");
    s->suffix = String(kIdeo);
    s->ranges.push_back({0, std::numeric_limits<int64_t>::max()});
    return s;
  }
  if (name == "armenian" || name == "upper-armenian" || name == "lower-armenian") {
    s->system = CounterSystem::Additive;
    s->additive = armenianTable(name == "lower-armenian" ? kLowerArmenian : kUpperArmenian);
    s->ranges.push_back({1, 99999999});
    return s;
  }
  if (name == "hebrew") {
    s->system = CounterSystem::Additive;
    s->additive = hebrewTable();
    s->ranges.push_back({0, 999999});
    return s;
  }
  if (name == "ethiopic-numeric") {
    s->system = CounterSystem::EthiopicNumeric;
    s->suffix = String(u"/ ");
    s->ranges.push_back({1, std::numeric_limits<int64_t>::max()});
    return s;
  }
  return nullptr;
}

// §2.2-§2.6: the algorithms; nullopt when the system cannot represent the value.
std::optional<String> repeated(const String& symbol, uint32_t count) {
  // The count on its own too: an empty symbol would otherwise loop `count` times for nothing.
  if (count > kCounterLengthLimit || symbol.length() * uint64_t(count) > kCounterLengthLimit) return std::nullopt;
  StringBuilder sb;
  for (uint32_t i = 0; i < count; ++i) sb.append(symbol.view());
  return sb.toString();
}

std::optional<String> additiveRepresentation(uint32_t value, const std::vector<CounterStyle::AdditiveTuple>& tuples) {
  if (!value) {
    for (const auto& t : tuples)
      if (t.weight == 0) return t.symbol;
    return std::nullopt;
  }
  StringBuilder sb;
  for (const auto& t : tuples) {
    if (!t.weight || value < uint32_t(t.weight)) continue;
    std::optional<String> part = repeated(t.symbol, value / uint32_t(t.weight));
    if (!part) return std::nullopt;
    sb.append(part->view());
    value %= uint32_t(t.weight);
    if (sb.length() > kCounterLengthLimit) return std::nullopt;
    if (!value) return sb.toString();
  }
  return std::nullopt;
}

// §3.3 positional and bijective digits, most significant first.
String positional(uint32_t value, const std::vector<String>& symbols, bool bijective) {
  std::vector<const String*> digits;
  const uint32_t base = static_cast<uint32_t>(symbols.size());
  if (bijective) {
    for (uint32_t v = value; v;) {
      --v;
      digits.push_back(&symbols[v % base]);
      v /= base;
    }
  } else {
    if (!value) digits.push_back(&symbols[0]);
    for (uint32_t v = value; v; v /= base) digits.push_back(&symbols[v % base]);
  }
  StringBuilder sb;
  for (auto it = digits.rbegin(); it != digits.rend(); ++it) sb.append((*it)->view());
  return sb.toString();
}

size_t graphemeCount(StringView s) {
  size_t n = 0;
  for (size_t i = 0; i < s.size(); i = unicode::nextGraphemeBoundary(s, i)) ++n;
  return n;
}

}  // namespace

// §2: "If the value is outside the style's range, use the fallback".
bool CounterStyle::inRange(int value) const {
  if (ranges.empty()) {  // §3.5 `auto`
    switch (system) {
      case CounterSystem::Alphabetic: case CounterSystem::Symbolic: return value >= 1;
      case CounterSystem::Additive: return value >= 0;
      default: return true;
    }
  }
  for (const Range& r : ranges)
    if (value >= r.lower && value <= r.upper) return true;
  return false;
}

std::optional<String> CounterStyle::initialRepresentation(int value) const {
  const uint32_t abs = value < 0 ? 0u - static_cast<uint32_t>(value) : static_cast<uint32_t>(value);
  switch (system) {
    case CounterSystem::Cyclic: {  // §3.1.1
      if (symbols.empty()) return std::nullopt;
      const int64_t n = static_cast<int64_t>(symbols.size());
      return symbols[static_cast<size_t>(((int64_t(value) - 1) % n + n) % n)];
    }
    case CounterSystem::Fixed: {  // §3.1.2
      const int64_t i = int64_t(value) - firstSymbolValue;
      if (i < 0 || i >= static_cast<int64_t>(symbols.size())) return std::nullopt;
      return symbols[static_cast<size_t>(i)];
    }
    case CounterSystem::Symbolic: {  // §3.1.3
      if (symbols.empty() || !abs) return std::nullopt;
      const uint32_t n = static_cast<uint32_t>(symbols.size());
      return repeated(symbols[(abs - 1) % n], (abs - 1) / n + 1);
    }
    case CounterSystem::Alphabetic:  // §3.1.4
      if (symbols.size() < 2 || !abs) return std::nullopt;
      return positional(abs, symbols, true);
    case CounterSystem::Numeric:  // §3.1.5
      if (symbols.size() < 2) return std::nullopt;
      return positional(abs, symbols, false);
    case CounterSystem::Additive: return additiveRepresentation(abs, additive);  // §3.1.6
    case CounterSystem::ChineseLonghand: return chineseLonghand(abs, *cjk);
    case CounterSystem::KoreanLonghand: return koreanLonghand(abs, *cjk);
    case CounterSystem::EthiopicNumeric: return abs ? std::optional<String>(ethiopicNumeric(abs)) : std::nullopt;
  }
  return std::nullopt;
}

String CounterStyle::representation(int value, CounterStyleRegistry& registry, int depth) const {
  std::optional<String> initial;
  if (inRange(value) && padLength <= kCounterLengthLimit) initial = initialRepresentation(value);
  if (!initial || initial->length() > kCounterLengthLimit) {
    // §3.7: fallback loops end in decimal.
    if (depth >= kMaxFallbackDepth) return CounterStyleRegistry::decimal().representation(value, registry, -1000);
    return registry.find(fallback.isNull() || fallback.isEmpty() ? AtomicString("decimal") : fallback)
        .representation(value, registry, depth + 1);
  }
  // §3.4 negative applies to the systems that can represent negative numbers, §3.6 pad counts it.
  const bool negative = value < 0 && system != CounterSystem::Cyclic && system != CounterSystem::Fixed;
  size_t length = graphemeCount(initial->view());
  if (negative) length += graphemeCount(negativePrefix.view()) + graphemeCount(negativeSuffix.view());
  StringBuilder sb;
  if (negative) sb.append(negativePrefix.view());
  for (size_t i = length; i < padLength; ++i) sb.append(padSymbol.view());
  sb.append(initial->view());
  if (negative) sb.append(negativeSuffix.view());
  return sb.toString();
}

String CounterStyle::markerText(int value, CounterStyleRegistry& registry) const {
  StringBuilder sb;
  sb.append(prefix.view());
  sb.append(representation(value, registry).view());
  sb.append(suffix.view());
  return sb.toString();
}

const CounterStyle& CounterStyleRegistry::decimal() {
  return *predefinedCounterStyle(AtomicString("decimal"));
}

const CounterStyle* predefinedCounterStyle(const AtomicString& name) {
  static std::unordered_map<AtomicString, std::unique_ptr<CounterStyle>> cache;
  auto it = cache.find(name);
  if (it == cache.end()) it = cache.emplace(name, makePredefined(name)).first;
  return it->second.get();
}

namespace {

// One <symbol> of a descriptor (§3.2): a string or a custom ident; images are not supported as symbols (Chrome too).
std::optional<String> consumeSymbol(css::TokenRange& r) {
  r.consumeWhitespace();
  const css::Token& t = r.peek();
  if (t.type != css::TokenType::String && t.type != css::TokenType::Ident) return std::nullopt;
  String s(t.value);
  r.consumeIncludingWhitespace();
  return s;
}

std::vector<String> parseSymbolList(StringView text, bool& ok) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text);
  css::TokenRange r = tokens->range();
  std::vector<String> out;
  r.consumeWhitespace();
  while (!r.atEnd()) {
    std::optional<String> s = consumeSymbol(r);
    if (!s) {
      ok = false;
      return out;
    }
    out.push_back(*s);
  }
  return out;
}

// §3.1.6: `[ <integer [0,inf]> && <symbol> ]#`, weights strictly descending.
bool parseAdditiveDescriptor(StringView text, std::vector<CounterStyle::AdditiveTuple>& out) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text);
  css::TokenRange r = tokens->range();
  r.consumeWhitespace();
  while (!r.atEnd()) {
    std::optional<int> weight;
    std::optional<String> symbol;
    for (int i = 0; i < 2 && !r.atEnd() && !r.peek().is(css::TokenType::Comma); ++i) {
      if (r.peek().is(css::TokenType::Number) && !weight) {
        const css::Token& t = r.peek();
        if (t.numericKind != css::NumericKind::Integer || t.number < 0 || t.number > 2147483647.0) return false;
        weight = static_cast<int>(t.number);
        r.consumeIncludingWhitespace();
      } else if (!symbol) {
        symbol = consumeSymbol(r);
        if (!symbol) return false;
      } else {
        return false;
      }
    }
    if (!weight || !symbol) return false;
    if (!out.empty() && out.back().weight <= *weight) return false;
    out.push_back({*weight, *symbol});
    if (r.peek().is(css::TokenType::Comma)) r.consumeIncludingWhitespace();
    else if (!r.atEnd()) return false;
  }
  return !out.empty();
}

// §3.5 `auto | [ [ <integer> | infinite ]{2} ]#`.
bool parseRangeDescriptor(StringView text, std::vector<CounterStyle::Range>& out) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text);
  css::TokenRange r = tokens->range();
  r.consumeWhitespace();
  if (r.peek().is(css::TokenType::Ident) && css::identEquals(r.peek().value, "auto")) return true;
  while (!r.atEnd()) {
    int64_t bounds[2];
    for (int i = 0; i < 2; ++i) {
      const css::Token& t = r.peek();
      if (t.is(css::TokenType::Ident) && css::identEquals(t.value, "infinite")) {
        bounds[i] = i == 0 ? std::numeric_limits<int64_t>::min() : std::numeric_limits<int64_t>::max();
      } else if (t.is(css::TokenType::Number) && t.numericKind == css::NumericKind::Integer) {
        bounds[i] = static_cast<int64_t>(std::clamp(t.number, -2147483648.0, 2147483647.0));
      } else {
        return false;
      }
      r.consumeIncludingWhitespace();
    }
    if (bounds[0] > bounds[1]) return false;
    out.push_back({bounds[0], bounds[1]});
    if (r.peek().is(css::TokenType::Comma)) r.consumeIncludingWhitespace();
    else if (!r.atEnd()) return false;
  }
  return !out.empty();
}

// The symbol-count requirements of §3.1.
bool hasRequiredSymbols(const CounterStyle& s) {
  switch (s.system) {
    case CounterSystem::Cyclic: case CounterSystem::Fixed: case CounterSystem::Symbolic: return !s.symbols.empty();
    case CounterSystem::Alphabetic: case CounterSystem::Numeric: return s.symbols.size() >= 2;
    case CounterSystem::Additive: return !s.additive.empty();
    default: return true;
  }
}

std::optional<CounterSystem> simpleSystem(StringView name) {
  if (css::identEquals(name, "cyclic")) return CounterSystem::Cyclic;
  if (css::identEquals(name, "fixed")) return CounterSystem::Fixed;
  if (css::identEquals(name, "symbolic")) return CounterSystem::Symbolic;
  if (css::identEquals(name, "alphabetic")) return CounterSystem::Alphabetic;
  if (css::identEquals(name, "numeric")) return CounterSystem::Numeric;
  if (css::identEquals(name, "additive")) return CounterSystem::Additive;
  return std::nullopt;
}

}  // namespace

// §3: an invalid rule does not define the style (null). A rule's descriptors were normalized by css/om/descriptors.
const CounterStyle* CounterStyleRegistry::buildFromRule(const css::CSSCounterStyleRule& rule) {
  auto s = std::make_unique<CounterStyle>();
  String systemText = rule.system();
  RefPtr<const css::TokenizedText> systemTokens = css::TokenizedText::tokenize(systemText.view());
  css::TokenRange r = systemTokens->range();
  r.consumeWhitespace();
  bool extends = false;
  if (!r.atEnd()) {
    const css::Token& t = r.peek();
    if (!t.is(css::TokenType::Ident)) return nullptr;
    if (css::identEquals(t.value, "extends")) {
      extends = true;
      r.consumeIncludingWhitespace();
      if (!r.peek().is(css::TokenType::Ident)) return nullptr;
      // §3.1.7: every member of an extends cycle (and an unknown base) extends decimal.
      AtomicString base(r.peek().value);
      *s = building_.count(base) ? decimal() : find(base);
    } else {
      std::optional<CounterSystem> system = simpleSystem(t.value);
      if (!system) return nullptr;
      s->system = *system;
      r.consumeIncludingWhitespace();
      if (*system == CounterSystem::Fixed && r.peek().is(css::TokenType::Number))
        s->firstSymbolValue = static_cast<int>(std::clamp(r.peek().number, -2147483648.0, 2147483647.0));
    }
  }
  const String symbolsText = rule.symbols(), additiveText = rule.additiveSymbols();
  if (extends) {
    if (!symbolsText.isEmpty() || !additiveText.isEmpty()) return nullptr;
  } else {
    bool ok = true;
    if (!symbolsText.isEmpty()) s->symbols = parseSymbolList(symbolsText.view(), ok);
    if (!ok) return nullptr;
    if (!additiveText.isEmpty() && !parseAdditiveDescriptor(additiveText.view(), s->additive)) return nullptr;
    if (!hasRequiredSymbols(*s)) return nullptr;
  }
  bool ok = true;
  if (String negative = rule.negative(); !negative.isEmpty()) {
    std::vector<String> parts = parseSymbolList(negative.view(), ok);
    if (ok && !parts.empty() && parts.size() <= 2) {
      s->negativePrefix = parts[0];
      s->negativeSuffix = parts.size() > 1 ? parts[1] : String();
    }
  }
  ok = true;
  if (String prefix = rule.prefix(); !prefix.isEmpty()) {
    std::vector<String> parts = parseSymbolList(prefix.view(), ok);
    if (ok && parts.size() == 1) s->prefix = parts[0];
  }
  ok = true;
  if (String suffix = rule.suffix(); !suffix.isEmpty()) {
    std::vector<String> parts = parseSymbolList(suffix.view(), ok);
    if (ok && parts.size() == 1) s->suffix = parts[0];
  }
  if (String range = rule.range(); !range.isEmpty()) {
    std::vector<CounterStyle::Range> ranges;
    if (parseRangeDescriptor(range.view(), ranges)) s->ranges = std::move(ranges);
  }
  if (String pad = rule.pad(); !pad.isEmpty()) {  // §3.6 `<integer [0,inf]> && <symbol>`
    RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(pad.view());
    css::TokenRange p = tokens->range();
    for (int i = 0; i < 2; ++i) {
      p.consumeWhitespace();
      if (p.peek().is(css::TokenType::Number)) {
        s->padLength = static_cast<uint32_t>(std::clamp(p.peek().number, 0.0, 1e6));
        p.consumeIncludingWhitespace();
      } else if (std::optional<String> symbol = consumeSymbol(p)) {
        s->padSymbol = *symbol;
      }
    }
  }
  if (String fallbackName = rule.fallback(); !fallbackName.isEmpty()) {
    bool fallbackOk = true;
    std::vector<String> parts = parseSymbolList(fallbackName.view(), fallbackOk);
    if (fallbackOk && parts.size() == 1) s->fallback = AtomicString(parts[0].view());
  }
  auto& slot = styles_[rule.name()];
  slot = std::move(s);
  return slot.get();
}

const CounterStyle& CounterStyleRegistry::find(const AtomicString& name) {
  if (engine_) {
    auto it = styles_.find(name);
    if (it != styles_.end()) {
      if (it->second) return *it->second;
    } else if (!building_.count(name)) {
      if (const css::CSSCounterStyleRule* rule = engine_->counterStyleRule(name)) {
        building_.insert(name);
        const CounterStyle* built = buildFromRule(*rule);
        building_.erase(name);
        if (built) return *built;
        styles_[name] = nullptr;
      }
    }
  }
  if (const CounterStyle* predefined = predefinedCounterStyle(name)) return *predefined;
  return decimal();
}

// §4 symbols(): `symbols( <symbols-type>? [ <string> | <image> ]+ )`, default symbolic, suffix " ", no prefix.
const CounterStyle& CounterStyleRegistry::find(const style::ListStyleType& type) {
  if (type.kind == style::ListStyleType::Kind::CounterStyle) return find(type.name);
  if (type.kind != style::ListStyleType::Kind::Symbols) return decimal();
  std::u16string key(type.string.view().data(), type.string.view().size());
  auto it = symbolsStyles_.find(key);
  if (it != symbolsStyles_.end()) return it->second ? *it->second : decimal();
  auto s = std::make_unique<CounterStyle>();
  s->suffix = String(u" ");
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(type.string.view());
  css::TokenRange r = tokens->range();
  r.consumeWhitespace();
  bool valid = r.peek().is(css::TokenType::Function) && css::identEquals(r.peek().value, "symbols");
  if (valid) {
    css::TokenRange args = r.consumeBlock();
    args.consumeWhitespace();
    if (args.peek().is(css::TokenType::Ident)) {
      std::optional<CounterSystem> system = simpleSystem(args.peek().value);
      valid = system.has_value();
      if (system) s->system = *system;
      args.consumeIncludingWhitespace();
    }
    while (valid && !args.atEnd()) {
      if (!args.peek().is(css::TokenType::String)) {
        valid = false;
        break;
      }
      s->symbols.push_back(String(args.peek().value));
      args.consumeIncludingWhitespace();
    }
    valid = valid && hasRequiredSymbols(*s);
  }
  auto& slot = symbolsStyles_[std::move(key)];
  if (valid) slot = std::move(s);
  return slot ? *slot : decimal();
}

String markerTextForListStyle(const style::ListStyleType& type, int ordinal, CounterStyleRegistry& registry) {
  switch (type.kind) {
    case style::ListStyleType::Kind::None: return String();
    case style::ListStyleType::Kind::String: return type.string;
    default: return registry.find(type).markerText(ordinal, registry);
  }
}

bool isSymbolListStyle(const style::ListStyleType& type) {
  if (type.kind != style::ListStyleType::Kind::CounterStyle) return false;
  const AtomicString& n = type.name;
  return n == "disc" || n == "circle" || n == "square" || n == "disclosure-open" || n == "disclosure-closed";
}

}  // namespace web::layout
