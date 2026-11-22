// shaping-complex tests: dispatch per script, the character data and syllable machines, system fonts against
// HarfBuzz's hb-shape glyph by glyph (when it exists; HarfBuzz is Chrome's shaper), canvas measureText widths
// captured from Chrome with chrome_ref.mjs --probe into tests/probes/shaping-complex/, and hostile input.
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

#include <unistd.h>

#include "base/file.h"
#include "base/json.h"
#include "base/utf.h"
#include "fonts/font.h"
#include "fonts/font_data.h"
#include "fonts/opentype/sfnt.h"
#include "fonts/shaper.h"
#include "fonts/shaping/complex/complex_internal.h"
#include "fonts/shaping/complex/complex_shaper.h"
#include "fonts/shaping/ot_shape.h"
#include "framework/test.h"
#include "unicode/properties.h"

using namespace web;
using namespace web::fonts;

namespace {

unicode::Script scriptOf(StringView v) {
  for (size_t i = 0; i < v.size();) {
    unicode::Script s = unicode::script(decodeUtf16(v, i));
    if (s != unicode::Script::Common && s != unicode::Script::Inherited && s != unicode::Script::Unknown) return s;
  }
  return unicode::Script::Common;
}

// hb-shape's guess: the first strong character, else the horizontal direction of the script (Arabic digits).
bool isRtl(StringView v) {
  for (size_t i = 0; i < v.size();) {
    uint32_t c = decodeUtf16(v, i);
    auto b = unicode::bidiClass(c);
    if (b == unicode::BidiClass::R || b == unicode::BidiClass::AL) return true;
    if (b == unicode::BidiClass::L) return false;
  }
  uint32_t iso = ot::isoScriptTag(scriptOf(v));  // hb_script_get_horizontal_direction for the scripts tested
  for (const char* t : {"Arab", "Hebr", "Syrc", "Thaa", "Nkoo", "Adlm", "Rohg", "Mand", "Mani", "Phlp", "Khar"})
    if (iso == makeTag(t[0], t[1], t[2], t[3])) return true;
  return false;
}

}  // namespace

TEST(ShapingComplex, DispatchFollowsHarfBuzzCategories) {
  struct Case {
    const char* text;
    const char* name;
  };
  // Without a font the GSUB script is unknown: the router names its specific shaper.
  for (const Case& c : std::vector<Case>{{"ا", "arabic"}, {"ܐ", "arabic"}, {"א", "hebrew"},
                                         {"ก", "thai"}, {"ກ", "thai"}, {"가", "hangul"},
                                         {"क", "indic"}, {"க", "indic"}, {"ക", "indic"},
                                         {"ក", "khmer"}, {"က", "myanmar"}, {"ཀ", "use"},
                                         {"ᠠ", "use"}, {"ߊ", "use"}, {"ᬅ", "use"}, {"අ", "use"}}) {
    String s = String::fromUtf8(c.text);
    const ComplexShaper* shaper = complexShaperFor(scriptOf(s.view()));
    ASSERT_OR_RETURN(shaper != nullptr);
    EXPECT_EQ(std::string(shaper->name()), std::string(c.name));
    std::vector<Feature> features;
    shaper->collectFeatures(features);
    if (std::string(c.name) != "thai" && std::string(c.name) != "hebrew") {
      EXPECT_TRUE(!features.empty());
    }
  }
  EXPECT_TRUE(complexShaperFor(unicode::Script::Latin) == nullptr);
  EXPECT_TRUE(complexShaperFor(unicode::Script::Han) == nullptr);
  EXPECT_TRUE(complexShaperFor(unicode::Script::Common) == nullptr);
}

TEST(ShapingComplex, CharacterData) {
  using namespace web::fonts::complex;
  auto indic = [](uint32_t u) { return indicCategories(u); };
  EXPECT_EQ(indic(0x0915), kCatC | kPosBaseC << 8);       // KA
  EXPECT_EQ(indic(0x0930), kCatRa | kPosBaseC << 8);      // RA
  EXPECT_EQ(indic(0x093F), kCatM | kPosPreM << 8);        // I: left matra
  EXPECT_EQ(indic(0x094D), kCatH | kPosBelowC << 8);      // virama
  EXPECT_EQ(indic(0x0D4E), kCatRepha | kPosEnd << 8);     // MALAYALAM DOT REPH
  EXPECT_EQ(indic(0x0B57), kCatM | kPosAfterPost << 8);   // ORIYA AU LENGTH MARK
  EXPECT_EQ(indic(0x0A40), kCatMPst | kPosAfterPost << 8);  // GURMUKHI II (override)
  EXPECT_EQ(indic(0x17C1) & 0xFF, kCatVPre);              // KHMER E
  EXPECT_EQ(indic(0x17D2) & 0xFF, kCatH);                 // KHMER COENG
  EXPECT_EQ(indic(0x103C) & 0xFF, kCatMR);                // MYANMAR MEDIAL RA
  EXPECT_EQ(indic(0x25CC) & 0xFF, kCatDottedCircle);
  EXPECT_EQ(indic(0x200D) & 0xFF, kCatZWJ);
  EXPECT_EQ(indic(0x0041), kCatX | kPosEnd << 8);
  EXPECT_EQ(useCategory(0x1B13), kUseB);    // BALINESE KA
  EXPECT_EQ(useCategory(0x1B44), kUseH);    // BALINESE ADEG ADEG
  EXPECT_EQ(useCategory(0x1B3E), kUseVPre);  // BALINESE TALING
  EXPECT_EQ(useCategory(0x0F71), kUseCMBlw);  // TIBETAN AA (ms-use: Nukta, below)
  EXPECT_EQ(useCategory(0x034F), kUseCGJ);
  EXPECT_EQ(useCategory(0x0628), kUseO);    // Arabic is not a USE script
  EXPECT_EQ(useCategory(0x13000), kUseG);   // EGYPTIAN HIEROGLYPH A001
  uint8_t lo = static_cast<uint8_t>(unicode::GeneralCategory::Lo), mn = static_cast<uint8_t>(unicode::GeneralCategory::Mn);
  EXPECT_EQ(joiningType(0x0628, lo), kJtD);
  EXPECT_EQ(joiningType(0x0627, lo), kJtR);
  EXPECT_EQ(joiningType(0x0710, lo), kJgAlaph);
  EXPECT_EQ(joiningType(0x0715, lo), kJgDalathRish);
  EXPECT_EQ(joiningType(0x064E, mn), kJtT);
  EXPECT_EQ(joiningType(0x200D, 0), kJtD);  // ZWJ is join-causing
  EXPECT_EQ(joiningType(0x0041, lo), kJtU);
  EXPECT_TRUE(hasArabicJoining(unicode::Script::Mongolian));
  EXPECT_TRUE(hasArabicJoining(unicode::Script::Nko));
  EXPECT_TRUE(hasArabicJoining(unicode::Script::Syriac));
  EXPECT_TRUE(!hasArabicJoining(unicode::Script::Latin));
  EXPECT_TRUE(!hasArabicJoining(unicode::Script::Devanagari));
}

namespace {

// Syllables of `text` per the shaper's machine, as "type:length" items (the shaper's setupMasks categories).
std::string syllablesOf(const char* text, uint8_t (*category)(uint32_t), const complex::SyllableMachine& m) {
  using namespace web::fonts::ot;
  String s = String::fromUtf8(text);
  Buffer b;
  StringView v = s.view();
  for (size_t i = 0; i < v.size();) {
    GlyphInfo g;
    g.codepoint = decodeUtf16(v, i);
    g.shaperCategory = category(g.codepoint);
    g.generalCategory = static_cast<uint8_t>(unicode::generalCategory(g.codepoint));
    b.info.push_back(g);
  }
  complex::findSyllables(m, b, 0xFF);
  std::string out;
  complex::forEachSyllable(b, [&](unsigned st, unsigned e) {
    out += (out.empty() ? "" : " ") + std::to_string(b.info[st].syllable & 0x0F) + ":" + std::to_string(e - st);
  });
  return out;
}

uint8_t indicCat(uint32_t u) { return static_cast<uint8_t>(complex::indicCategories(u) & 0xFF); }

}  // namespace

TEST(ShapingComplex, SyllableMachineIsLongestMatchFirstListed) {
  using M = complex::SyllableMachine;
  // A toy scanner: "ab" (type 1), "a" then any number of "b" (type 2), any (type 3).
  M m;
  m.token(m.seq({m.sym({1}), m.sym({2})}), 1);
  m.token(m.seq({m.sym({1}), m.star(m.sym({2}))}), 2);
  m.token(m.any(), 3);
  uint8_t cats[] = {1, 2, 1, 2, 2, 3, 1};
  uint8_t type = 0;
  EXPECT_EQ(m.match(cats, 7, 0, type), 2u);  // tie between tokens 1 and 2: the first listed wins
  EXPECT_EQ(type, 1);
  EXPECT_EQ(m.match(cats, 7, 2, type), 3u);  // the longest match wins
  EXPECT_EQ(type, 2);
  EXPECT_EQ(m.match(cats, 7, 5, type), 1u);
  EXPECT_EQ(type, 3);
  EXPECT_EQ(m.match(cats, 7, 6, type), 1u);  // "a" alone: token 2 (length 1) before `any`
  EXPECT_EQ(type, 2);
}

TEST(ShapingComplex, IndicSyllables) {
  // Build the shaper's machine through a plan-free path: the Indic categories drive the same scanner the shaper
  // uses (types: 0 consonant, 1 vowel, 2 standalone, 3 symbol, 4 broken, 5 non-Indic).
  const auto* shaper = complexShaperFor(unicode::Script::Devanagari);
  ASSERT_OR_RETURN(shaper != nullptr);
  // The machine is internal to indic.cpp; reproduce its verdicts through shaping instead (see the hb-shape
  // comparisons). Here: the generic scanner on Khmer-like category strings.
  complex::SyllableMachine m;
  auto c = m.sym({complex::kCatC, complex::kCatRa});
  auto h = m.sym({complex::kCatH});
  m.token(m.seq({c, m.star(m.seq({h, c})), m.opt(m.sym({complex::kCatM}))}), 0);
  m.token(m.sym({complex::kCatM}), 4);
  m.token(m.any(), 5);
  EXPECT_EQ(syllablesOf("क्षि", indicCat, m), "0:4");
  EXPECT_EQ(syllablesOf("िक", indicCat, m), "4:1 0:1");
  EXPECT_EQ(syllablesOf("aक्", indicCat, m), "5:1 0:1 5:1");
}

// --- hb-shape comparisons --------------------------------------------------------------------------------------

namespace {

std::string hbShapePath() {
  for (const char* p : {"/opt/homebrew/bin/hb-shape", "/usr/local/bin/hb-shape", "/usr/bin/hb-shape"})
    if (access(p, X_OK) == 0) return p;
  return {};
}

std::vector<std::string> hbShape(const std::string& hb, const std::string& path, int index, int upem,
                                 const std::vector<std::string>& lines) {
  std::vector<std::string> out;
  char dir[] = "/tmp/shaping_complex_hbXXXXXX";
  if (hb.empty() || !mkdtemp(dir)) return out;
  std::string textFile = std::string(dir) + "/lines.txt";
  if (FILE* tf = std::fopen(textFile.c_str(), "w")) {
    for (const std::string& w : lines) std::fprintf(tf, "%s\n", w.c_str());
    std::fclose(tf);
    std::string cmd = hb + " --font-file='" + path + "' --face-index=" + std::to_string(index) + " --font-size=" +
                      std::to_string(upem) + " --font-ptem=" + std::to_string(upem) +
                      " --language=en-US --output-format=json --no-glyph-names --show-flags --text-file='" + textFile +
                      "' 2>/dev/null";
    if (FILE* pipe = popen(cmd.c_str(), "r")) {
      std::string line;
      for (int c; (c = std::fgetc(pipe)) != EOF;) {
        if (c == '\n') out.push_back(std::move(line)), line.clear();
        else line.push_back(static_cast<char>(c));
      }
      pclose(pipe);
    }
    std::remove(textFile.c_str());
  }
  rmdir(dir);
  return out;
}

// Our shaping of `utf8` at size = upem against one hb-shape JSON line: glyphs, clusters (code point indices),
// advances and offsets within 1 unit, and the unsafe-to-break flag per cluster.
bool sameAsHb(const RefPtr<FontData>& data, const std::string& utf8, const std::string& json, std::string* detail) {
  auto expected = JsonValue::parse(json);
  if (!expected || !expected->isArray()) return false;
  String text = String::fromUtf8(utf8);
  ShapeOptions o;
  o.script = scriptOf(text.view());
  o.direction = isRtl(text.view()) ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
  o.textSpacingTrim = false;
  RefPtr<Font> font = FontCache::instance().font(data, static_cast<float>(data->unitsPerEm()), FontSynthesis());
  ShapeResult r = shape(*font, text.view(), 0, text.length(), o);
  std::vector<uint32_t> cp(text.length() + 1, 0);
  StringView v = text.view();
  for (size_t i = 0, n = 0; i < v.size(); ++n) {
    size_t at = i;
    decodeUtf16(v, i);
    for (size_t u = at; u < i; ++u) cp[u] = static_cast<uint32_t>(n);
  }
  bool same = expected->size() == r.glyphs.size();
  for (size_t g = 0; same && g < r.glyphs.size(); ++g) {
    const JsonValue& e = (*expected)[g];
    const ShapedGlyph& s = r.glyphs[g];
    same = e["g"].asInt() == s.glyph && static_cast<uint32_t>(e["cl"].asInt()) == cp[s.cluster] &&
           std::fabs(e["ax"].asNumber() - s.advance) <= 1.01 && std::fabs(e["dx"].asNumber() - s.offset.x) <= 1.01 &&
           std::fabs(e["dy"].asNumber() + s.offset.y) <= 1.01;
  }
  // Break safety per cluster: hb-shape propagates the flag over the cluster; ours sits on its first glyph.
  for (size_t g = 0; same && g < r.glyphs.size();) {
    size_t e = g;
    bool safe = false;
    while (e < r.glyphs.size() && r.glyphs[e].cluster == r.glyphs[g].cluster) safe |= r.glyphs[e++].safeToBreakBefore;
    same = ((*expected)[g]["fl"].asInt() & 1) == (safe ? 0 : 1);
    g = e;
  }
  if (!same && detail) {
    char buf[112];
    for (const ShapedGlyph& s : r.glyphs) {
      std::snprintf(buf, sizeof buf, " [g%u cl%u ax%.0f dx%.0f dy%.0f %s]", s.glyph, cp[s.cluster], s.advance, s.offset.x,
                    -s.offset.y, s.safeToBreakBefore ? "safe" : "unsafe");
      *detail += buf;
    }
  }
  return same;
}

struct HbCase {
  const char* path;
  int index;
  std::vector<std::string> texts;
};

const std::vector<std::string> kDevanagari = {
    "हिन्दी", "क्षत्रिय", "र्क", "कि", "र्कि", "र्कं", "द्ध", "श्र", "क्‍ष", "क्‌ष", "ॐ नमः", "प्रेम", "ट्रक", "अर्थ",
    "स्त्री", "ि", "क्ष्म्य", "हिंदी", "नमस्ते", "ड़", "क़ि", "र्‍क", "ऋषि", "ज्ञान", "त्र्य", "ऑफ़िस", "र्", "्क",
    "कॆ", "अॆ", "रु", "रू", "हृ", "द्व", "द्य", "ङ्क", "ष्ट्र", "स्र्व", "पं.", "१२३", "क॑", "क्‍", "र्य", "र्ध्व"};
const std::vector<std::string> kBengali = {"বাংলা", "কোন", "কৌ", "ক্ষ", "র্ক", "শ্র", "স্ত্রী", "য়", "ক্য", "র্য", "ক্র",
                                           "ক্‍ষ", "জ্ঞ", "ি", "ৎ", "হৃদয়", "ব্দ", "র‍্য", "ন্ত্র", "সংস্কৃত"};
const std::vector<std::string> kGurmukhi = {"ਪੰਜਾਬੀ", "ਕ੍ਰ", "ਸ੍ਵ", "ਕਿ", "ਖ਼", "ਗੁਰਮੁਖੀ", "ਪ੍ਰੀਤ", "ਕੈ", "ਿ", "ਸ੍ਹ"};
const std::vector<std::string> kGujarati = {"ગુજરાતી", "ર્ક", "ક્ષ", "કિ", "શ્ર", "દ્ધ", "ત્ર", "ક્‍ષ", "ર્કિ", "ૅ"};
const std::vector<std::string> kOriya = {"ଓଡ଼ିଆ", "କ୍ଷ", "ର୍କ", "କୋ", "କି", "କୌ", "ସ୍ତ୍ର", "ଜ୍ଞ", "ୟ", "କ୍ୟ", "ି"};
const std::vector<std::string> kTamil = {"தமிழ்", "கொ", "கோ", "கௌ", "க்ஷ", "ஸ்ரீ", "கி", "டு", "ொ", "ஷ்", "க்‌ஷ"};
const std::vector<std::string> kTelugu = {"తెలుగు", "క్ష", "ర్క", "కొ", "క్రి", "ర్‍క", "స్త్రీ", "కై", "ి", "ద్ద", "శ్రీ"};
const std::vector<std::string> kKannada = {"ಕನ್ನಡ", "ರ್ಕ", "ಕ್ಷ", "ಕೊ", "ಕ್ರಿ", "ರ್‍ಕ", "ಸ್ತ್ರೀ", "ಕೈ", "ಿ", "ರ್ಕೋ", "ಕ್ಕೆ"};
const std::vector<std::string> kMalayalam = {"മലയാളം", "ക്ഷ", "ൎക", "കൊ", "ന്റെ", "ക്ക", "ര്‍", "കൗ", "സ്ത്രീ", "ി", "ൻ", "ക്ര"};
const std::vector<std::string> kMyanmar = {"မြန်မာ", "ကြ", "င်္ဂ", "မြို့", "ကို", "ေ", "သွား", "ကျွန်", "ပြည်", "ဿ",
                                           "ကြေး", "ရှိ", "ါ", "င်္က", "ဗုဒ္ဓ"};
const std::vector<std::string> kKhmer = {"ភាសាខ្មែរ", "ស្រី", "ក្រុម", "កៅ", "ើ", "ព្រះ", "ស្ត្រី", "កើ", "កោះ", "ខ្ញុំ",
                                         "ង៉ៃ", "ក៏", "ស្ក្រ"};
const std::vector<std::string> kThai = {"ภาษาไทย", "น้ำ", "กำ", "ปั้น", "ญู", "ฐุ", "ป่ำ", "ฟ้", "ฝั่ง", "ทั้งนี้", "ำ", "ีำ"};
const std::vector<std::string> kLao = {"ພາສາລາວ", "ນ້ຳ", "ກຳ", "ຫຼ", "ໍ່"};
const std::vector<std::string> kHangul = {"한국어", "ᄒᆞᆫ", "ᄀᆞᆫ", "ᄒᆡᆫ", "한〮", "〮", "각", "ᄀ", "가", "각", "각", "ᅡ"};
const std::vector<std::string> kHebrew = {"שָׁלוֹם", "בְּרֵאשִׁית", "שׁ", "וֹ", "עִבְרִית", "יִ", "אַ", "בּ", "שּׁ", "כֿ",
                                          "בְָ", "מַ֫ה", "ײַ"};
const std::vector<std::string> kArabic = {"العربية", "مرحبا", "لا", "الله", "بِسْمِ", "ـبـ", "ﻻ", "سلام", "فارسی",
                                          "ریاضی", "هٔ", "ك‍", "ب‌ب", "لِلّٰهِ", "ئ", "١٢٣", "مُحَمَّد", "ءَا", "آ", "ٕا",
                                          "ب‍", "‍ب", "ڪڪ", "لاَ", "ﷲ"};
const std::vector<std::string> kSyriac = {"ܫܠܡܐ", "ܐܕܐ", "ܡܐ", "ܕܐ", "ܐܐܐ", "ܪܐ", "ܒܝܬܐ", "ܐܿ"};
const std::vector<std::string> kNko = {"ߒߞߏ", "ߊߞߊ", "ߞߎ߲", "ߓߊ߫"};
const std::vector<std::string> kMongolian = {"ᠮᠣᠩᠭᠣᠯ", "ᠠ᠋", "ᠨᠠ", "ᠪᠢᠴᠢᠭ", "ᠠ᠋ᠠ"};

}  // namespace

TEST(ShapingComplex, SystemFontsMatchHbShapeGlyphs) {
  std::string hb = hbShapePath();
  if (hb.empty()) return;  // hb-shape is optional on the machine
  const std::string sys = "/System/Library/Fonts/", sup = "/System/Library/Fonts/Supplemental/";
  std::vector<HbCase> cases = {
      {"Kohinoor.ttc", 0, kDevanagari},          {"Kohinoor.ttc", 3, kDevanagari},
      {"ITFDevanagari.ttc", 0, kDevanagari},     {"Shree714.ttc", 0, kDevanagari},
      {"ZitherIndia.otf", 0, kDevanagari},       {"KohinoorBangla.ttc", 0, kBengali},
      {"ZitherIndia.otf", 0, kBengali},          {"MuktaMahee.ttc", 0, kGurmukhi},
      {"KohinoorGujarati.ttc", 0, kGujarati},    {"NotoSansOriya.ttc", 0, kOriya},
      {"ZitherTamil.otf", 0, kTamil},            {"Tamil Sangam MN.ttc", 0, kTamil},
      {"KohinoorTelugu.ttc", 0, kTelugu},        {"NotoSansKannada.ttc", 0, kKannada},
      {"ZitherMalayalam.otf", 0, kMalayalam},    {"NotoSansMyanmar.ttc", 0, kMyanmar},
      {"NotoSerifMyanmar.ttc", 0, kMyanmar},     {"Arial Unicode.ttf", 0, kKhmer},
      {"Arial Unicode.ttf", 0, kHangul},         {"Arial Unicode.ttf", 0, kThai},
      {"Arial Unicode.ttf", 0, kLao},            {"Tahoma.ttf", 0, kThai},
      {"Microsoft Sans Serif.ttf", 0, kThai},    {"ThonburiUI.ttc", 0, kThai},
      {"SukhumvitSet.ttc", 0, kThai},            {"SFHebrew.ttf", 0, kHebrew},
      {"Arial.ttf", 0, kHebrew},                 {"Times New Roman.ttf", 0, kHebrew},
      {"Arial.ttf", 0, kArabic},                 {"SFArabic.ttf", 0, kArabic},
      {"Times New Roman.ttf", 0, kArabic},       {"Tahoma.ttf", 0, kArabic},
      {"NotoNastaliq.ttc", 0, kArabic},          {"DecoTypeNastaleeqUrdu.ttc", 0, kArabic},
      {"GeezaPro.ttc", 5, kArabic},              {"NotoSansSyriac-Regular.ttf", 0, kSyriac},
      {"NotoSansNKo-Regular.ttf", 0, kNko},      {"NotoSansMongolian-Regular.ttf", 0, kMongolian},
      {"NotoSerifBalinese-Regular.ttf", 0, {"ᬩᬲᬩᬮᬶ", "ᬓ᭄ᬱ", "ᬓᬾ", "ᬓᭀ", "ᬃᬓ", "ᬶ", "ᬓ᭄ᬭᬶ", "ᬳᬸᬃ"}},
      {"NotoSansJavanese-Regular.otf", 0, {"ꦗꦮ", "ꦏ꧀ꦱ", "ꦏꦺ", "ꦏꦼ", "ꦂꦏ", "ꦏꦿꦶ", "ꦺ", "ꦲꦤꦕꦫꦏ"}},
      {"NotoSansSundanese-Regular.ttf", 0, {"ᮞᮥᮔ᮪ᮓ", "ᮊᮦ", "ᮊᮢ", "ᮦ", "ᮊ᮪ᮊ"}},
      {"NotoSansCham-Regular.ttf", 0, {"ꨌꩌ", "ꨆꨯ", "ꨆꨴ", "ꨯ"}},
      {"NotoSansSharada-Regular.ttf", 0, {"𑆯𑆳𑆫𑆢", "𑆑𑇀𑆰", "𑆑𑆴", "𑆴"}},
      {"NotoSansTakri-Regular.ttf", 0, {"𑚔𑚭𑚊𑚤𑚯", "𑚊𑚶𑚤", "𑚊𑚮"}},
      {"NotoSansTirhuta-Regular.ttf", 0, {"𑒞𑒱𑒩𑒯𑒳𑒞𑒰", "𑒏𑓂𑒭", "𑒏𑒱", "𑒱"}},
      {"NotoSansNewa-Regular.ttf", 0, {"𑐣𑐾𑐰𑐵", "𑐎𑑂𑐳", "𑐎𑐶", "𑐶"}},
      {"NotoSansChakma-Regular.ttf", 0, {"𑄌𑄋𑄴𑄟", "𑄇𑄳𑄢", "𑄇𑄨", "𑄨"}},
      {"NotoSansBrahmi-Regular.ttf", 0, {"𑀩𑁆𑀭𑀸𑀳𑁆𑀫𑀻", "𑀓𑁆𑀱", "𑀓𑀺"}},
      {"NotoSansKharoshthi-Regular.ttf", 0, {"𐨑𐨪𐨆", "𐨐𐨿𐨯", "𐨐𐨁"}},
      {"NotoSansLimbu-Regular.ttf", 0, {"ᤕᤠᤰᤌᤢᤱ", "ᤁᤠ", "ᤠ"}},
      {"NotoSansLepcha-Regular.ttf", 0, {"ᰛᰩᰵ", "ᰀᰦ", "ᰦ"}},
      {"NotoSansMeeteiMayek-Regular.ttf", 0, {"ꯃꯤꯇꯩ", "ꯀ꯭ꯂ", "ꯤ"}},
      {"NotoSansBuginese-Regular.ttf", 0, {"ᨅᨔ ᨕᨘᨁᨗ", "ᨀᨙ", "ᨙ"}},
      {"NotoSansBatak-Regular.ttf", 0, {"ᯅᯖᯂ᯲", "ᯀᯩ", "ᯩ"}},
      {"NotoSansTaiLe-Regular.ttf", 0, {"ᥖᥭᥰ ᥘᥫᥴ"}},
      {"NotoSansTaiViet-Regular.ttf", 0, {"ꪼꪕꪒꪾ", "ꪹꪀ", "ꪀꪱ"}},
      {"NotoSansAdlam-Regular.ttf", 0, {"𞤀𞤣𞤤𞤢𞤥", "𞤀𞤣", "𞤢𞥄"}},
      {"NotoSansHanifiRohingya-Regular.ttf", 0, {"𐴌𐴟𐴇𐴥𐴝", "𐴀𐴁"}},
      {"NotoSansManichaean-Regular.ttf", 0, {"𐫀𐫁𐫂", "𐫃𐫄"}},
      {"NotoSansPsalterPahlavi-Regular.ttf", 0, {"𐮀𐮁𐮂", "𐮃𐮄"}},
      {"NotoSansMandaic-Regular.ttf", 0, {"ࡀࡁࡂ", "ࡃࡄࡅ"}},
      {"NotoSansPhagsPa-Regular.ttf", 0, {"ꡀꡁꡂ", "ꡃꡄ"}},
      {"NotoSansTifinagh-Regular.otf", 0, {"ⵜⴰⵎⴰⵣⵉⵖⵜ", "ⵜ⵿ⵜ"}},
      {"NotoSansMasaramGondi-Regular.otf", 0, {"𑴌𑴱𑴟", "𑴌𑵅𑴟"}},
      {"NotoSansGunjalaGondi-Regular.otf", 0, {"𑵱𑶊𑵺", "𑵱𑶗𑵺"}},
      {"Arial Unicode.ttf", 0, {"བོད་ཡིག", "སྐད", "ཀྲུ", "ཨོཾ", "ཱ", "ཀཱི"}},
      // A face without GSUB or morx: the GSUB pauses (syllables, reordering, dotted circles) still run.
      {"AppleMyungjo.ttf", 0, kHangul},          {"AppleMyungjo.ttf", 0, kDevanagari},
      {"AppleMyungjo.ttf", 0, kKhmer},           {"AppleMyungjo.ttf", 0, kMyanmar},
      {"AppleMyungjo.ttf", 0, kMalayalam},       {"AppleMyungjo.ttf", 0, kThai},
      {"AppleMyungjo.ttf", 0, {"ᬓᬾ", "ᬶ", "ꦏꦺ", "ꦺ", "ཱ"}},
  };
  int compared = 0, failures = 0;
  std::map<std::string, std::pair<int, int>> perFont;
  for (const HbCase& c : cases) {
    std::string path = std::string(c.path).find('-') != std::string::npos || access((sup + c.path).c_str(), R_OK) == 0
                           ? sup + c.path
                           : sys + c.path;
    if (access(path.c_str(), R_OK) != 0) path = sys + c.path;
    RefPtr<FontData> data = FontData::loadFromFile(path, c.index);
    if (!data) continue;
    auto expected = hbShape(hb, path, c.index, data->unitsPerEm(), c.texts);
    if (expected.size() != c.texts.size()) continue;
    for (size_t i = 0; i < c.texts.size(); ++i) {
      ++compared;
      auto& fam = perFont[std::string(c.path) + "#" + std::to_string(c.index)];
      ++fam.first;
      std::string detail;
      if (!sameAsHb(data, c.texts[i], expected[i], &detail)) {
        ++fam.second;
        if (++failures <= 30)
          std::printf("  %s#%d '%s'\n    hb   %s\n    ours%s\n", c.path, c.index, c.texts[i].c_str(), expected[i].c_str(),
                      detail.c_str());
      }
    }
  }
  for (const auto& [font, counts] : perFont)
    if (counts.second) std::printf("  %-36s %d of %d runs differ\n", font.c_str(), counts.second, counts.first);
  std::printf("  hb-shape: %d of %d complex-script runs identical\n", compared - failures, compared);
  EXPECT_GE(compared, 900);
  EXPECT_LE(failures, 0);
}

// Random syllable soup per script (fixed seed): letters, signs, joiners and dotted circles of the block, against
// hb-shape. This reaches the machines' and reorderings' corners that real words rarely do.
TEST(ShapingComplex, RandomSyllablesMatchHbShape) {
  std::string hb = hbShapePath();
  if (hb.empty()) return;
  struct Case {
    const char* path;
    int index;
    uint32_t first, last;
  };
  const std::vector<Case> cases = {
      {"/System/Library/Fonts/Kohinoor.ttc", 0, 0x0900, 0x097F},
      {"/System/Library/Fonts/Supplemental/Shree714.ttc", 0, 0x0900, 0x097F},
      {"/System/Library/Fonts/Supplemental/Arial Unicode.ttf", 0, 0x0900, 0x097F},
      {"/System/Library/Fonts/KohinoorBangla.ttc", 0, 0x0980, 0x09FF},
      {"/System/Library/Fonts/MuktaMahee.ttc", 0, 0x0A00, 0x0A7F},
      {"/System/Library/Fonts/KohinoorGujarati.ttc", 0, 0x0A80, 0x0AFF},
      {"/System/Library/Fonts/NotoSansOriya.ttc", 0, 0x0B00, 0x0B7F},
      {"/System/Library/Fonts/ZitherTamil.otf", 0, 0x0B80, 0x0BFF},
      {"/System/Library/Fonts/KohinoorTelugu.ttc", 0, 0x0C00, 0x0C7F},
      {"/System/Library/Fonts/NotoSansKannada.ttc", 0, 0x0C80, 0x0CFF},
      {"/System/Library/Fonts/Supplemental/Arial Unicode.ttf", 0, 0x0C80, 0x0CFF},
      {"/System/Library/Fonts/ZitherMalayalam.otf", 0, 0x0D00, 0x0D7F},
      {"/System/Library/Fonts/NotoSansMyanmar.ttc", 0, 0x1000, 0x109F},
      {"/System/Library/Fonts/Supplemental/Arial Unicode.ttf", 0, 0x1780, 0x17FF},
      {"/System/Library/Fonts/Supplemental/Arial Unicode.ttf", 0, 0x0F00, 0x0FFF},
      {"/System/Library/Fonts/Supplemental/Arial Unicode.ttf", 0, 0x0E00, 0x0E7F},
      {"/System/Library/Fonts/Supplemental/Tahoma.ttf", 0, 0x0E00, 0x0E7F},
      {"/System/Library/Fonts/Supplemental/NotoSerifBalinese-Regular.ttf", 0, 0x1B00, 0x1B7F},
      {"/System/Library/Fonts/Supplemental/NotoSansJavanese-Regular.otf", 0, 0xA980, 0xA9DF},
      {"/System/Library/Fonts/SFArabic.ttf", 0, 0x0620, 0x06FF},
      {"/System/Library/Fonts/Supplemental/NotoSansSyriac-Regular.ttf", 0, 0x0710, 0x074F},
      {"/System/Library/Fonts/Supplemental/NotoSansMongolian-Regular.ttf", 0, 0x1800, 0x18AF},
      {"/System/Library/Fonts/SFHebrew.ttf", 0, 0x0591, 0x05F4},
      {"/System/Library/Fonts/Supplemental/AppleMyungjo.ttf", 0, 0x1100, 0x11FF},
  };
  std::mt19937 rng(2026);
  int compared = 0, failures = 0;
  for (const Case& c : cases) {
    RefPtr<FontData> data = FontData::loadFromFile(c.path, c.index);
    if (!data) continue;
    std::vector<std::string> texts;
    for (int k = 0; k < 120; ++k) {
      std::u16string t;
      int n = 1 + static_cast<int>(rng() % 10);
      for (int i = 0; i < n; ++i) {
        unsigned pick = rng() % 20;
        uint32_t u = pick == 0 ? 0x200D : pick == 1 ? 0x200C : pick == 2 ? 0x25CC : c.first + rng() % (c.last - c.first + 1);
        if (unicode::generalCategory(u) == unicode::GeneralCategory::Cn) u = c.first + 0x15;
        t.push_back(static_cast<char16_t>(u));
      }
      texts.push_back(String(t).toUtf8());
    }
    auto expected = hbShape(hb, c.path, c.index, data->unitsPerEm(), texts);
    if (expected.size() != texts.size()) continue;
    for (size_t i = 0; i < texts.size(); ++i) {
      ++compared;
      std::string detail;
      if (!sameAsHb(data, texts[i], expected[i], &detail) && ++failures <= 25)
        std::printf("  %s#%d '%s'\n    hb   %s\n    ours%s\n", c.path, c.index, texts[i].c_str(), expected[i].c_str(),
                    detail.c_str());
    }
  }
  std::printf("  hb-shape random syllables: %d of %d runs identical\n", compared - failures, compared);
  EXPECT_GE(compared, 2800);
  EXPECT_LE(failures, 0);
}

// A copy of a font whose GSUB table tag is renamed (GSUB -> GSUA keeps the directory sorted): the face has no
// GSUB, so the shapers' GSUB pauses run without lookups (syllables, reordering, dotted circles) and Arabic falls
// back to presentation forms synthesized from the cmap. hb-shape gets the same file.
TEST(ShapingComplex, FacesWithoutGsubMatchHbShape) {
  std::string hb = hbShapePath();
  if (hb.empty()) return;
  struct Case {
    const char* path;
    std::vector<std::string> texts;
  };
  std::vector<Case> cases = {{"/System/Library/Fonts/Kohinoor.ttc", kDevanagari},
                             {"/System/Library/Fonts/KohinoorBangla.ttc", kBengali},
                             {"/System/Library/Fonts/NotoSansMyanmar.ttc", kMyanmar},
                             {"/System/Library/Fonts/ZitherMalayalam.otf", kMalayalam},
                             {"/System/Library/Fonts/Supplemental/NotoSerifBalinese-Regular.ttf", {"ᬩᬲᬩᬮᬶ", "ᬓ᭄ᬱ", "ᬓᬾ", "ᬶ"}},
                             {"/System/Library/Fonts/Supplemental/Arial.ttf", kArabic},
                             {"/System/Library/Fonts/Supplemental/Times New Roman.ttf", kArabic},
                             {"/System/Library/Fonts/Supplemental/Tahoma.ttf", kThai},
                             {"/System/Library/Fonts/Supplemental/Arial.ttf", kHebrew}};
  char dir[] = "/tmp/shaping_complex_fontXXXXXX";
  if (!mkdtemp(dir)) return;
  int compared = 0, failures = 0;
  for (const Case& c : cases) {
    auto bytes = readFile(c.path);
    if (!bytes || bytes->size() < 12) continue;
    Bytes copy(bytes->begin(), bytes->end());
    auto u32 = [&](size_t o) { return o + 4 <= copy.size() ? (uint32_t(copy[o]) << 24 | copy[o + 1] << 16 | copy[o + 2] << 8 | copy[o + 3]) : 0u; };
    size_t face = u32(0) == makeTag('t', 't', 'c', 'f') ? u32(12) : 0;
    unsigned tables = face + 6 <= copy.size() ? (copy[face + 4] << 8 | copy[face + 5]) : 0;
    bool renamed = false;
    for (unsigned i = 0; i < tables; ++i) {
      size_t e = face + 12 + 16 * static_cast<size_t>(i);
      if (u32(e) == makeTag('G', 'S', 'U', 'B')) copy[e + 3] = 'A', renamed = true;
    }
    if (!renamed) continue;
    std::string path = std::string(dir) + "/font.bin";
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
      std::fwrite(copy.data(), 1, copy.size(), f);
      std::fclose(f);
    }
    RefPtr<FontData> data = FontData::loadFromMemory(SharedBuffer::create(std::move(copy)));
    if (data && data->gsub().empty()) {
      auto expected = hbShape(hb, path, 0, data->unitsPerEm(), c.texts);
      if (expected.size() == c.texts.size())
        for (size_t i = 0; i < c.texts.size(); ++i) {
          ++compared;
          std::string detail;
          if (!sameAsHb(data, c.texts[i], expected[i], &detail) && ++failures <= 20)
            std::printf("  %s (no GSUB) '%s'\n    hb   %s\n    ours%s\n", c.path, c.texts[i].c_str(), expected[i].c_str(),
                        detail.c_str());
        }
    }
    std::remove(path.c_str());
  }
  rmdir(dir);
  std::printf("  hb-shape without GSUB: %d of %d runs identical\n", compared - failures, compared);
  EXPECT_GE(compared, 170);
  EXPECT_LE(failures, 0);
}

// --- Chrome measureText probe ------------------------------------------------------------------------------------

namespace {

std::vector<std::vector<std::string>> probeRows(const char* file) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/shaping-complex/" + file);
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
  if (!json || !json->isString()) return rows;
  std::vector<std::string> cells(1);
  for (char c : json->asString()) {
    if (c == '\n') {
      rows.push_back(std::move(cells));
      cells.assign(1, std::string());
    } else if (c == '\t') {
      cells.emplace_back();
    } else {
      cells.back() += c;
    }
  }
  if (cells.size() > 1) rows.push_back(std::move(cells));
  return rows;
}

// The canvas measureText path: Blink's word shaping ranges, itemized runs, shapeOptionsFor.
float canvasWidth(const FontDescription& desc, const String& text) {
  RefPtr<FontList> list = FontCache::instance().fontList(desc, nullptr);
  float w = 0;
  for (const auto& [s, e] : wordShapingRanges(text.view())) {
    String word = text.substring(s, e - s);
    std::vector<uint8_t> levels(word.length(), isRtl(word.view()) ? 1 : 0);
    for (const Run& run : itemize(word.view(), levels, *list, ItemizeOptions())) {
      const Font& font = run.font ? *run.font : list->primaryFont();
      ShapeOptions o = shapeOptionsFor(desc, run.script, run.direction, run.orientation);
      w += shape(font, word.view(), run.start, run.end, o).width;
    }
  }
  return w;
}

}  // namespace

TEST(ShapingComplex, ChromeMeasureTextWidths) {
  auto rows = probeRows("widths.chrome.json");
  ASSERT_OR_RETURN(!rows.empty());
  int compared = 0, failures = 0, gaps = 0;
  std::map<std::string, std::pair<int, int>> perFamily;
  for (const auto& row : rows) {
    if (row.size() != 4 || row[0] == "chrome") continue;
    FontDescription d;
    d.families = {String::fromUtf8(row[0])};
    d.specifiedSize = d.computedSize = std::stof(row[1]);
    float ours = canvasWidth(d, String::fromUtf8(row[2]));
    double chrome = std::stod(row[3]);
    // Known gaps outside the shapers: Blink falls back per grapheme cluster (a Hangul syllable with a tone mark
    // or old jamo the primary font lacks is shaped whole in the fallback font), and Blink shapes a word-final
    // ZWJ without joining (Chrome: Arial U+0643 U+200D is the isolated form; HarfBuzz alone gives the initial
    // form, as we do). Both are run segmentation in itemize.cpp (owner: fidelity-text-inline).
    bool knownGap = row[2] == "\u0643\u200D" || row[2] == "\uD55C\u302E" || row[2] == "\u1112\u11A1\u11AB" ||
                    row[2] == "\u1100\u119E\u11AB";
    ++compared;
    auto& fam = perFamily[row[0]];
    ++fam.first;
    if (std::fabs(ours - chrome) > 0.05 && knownGap) {
      ++gaps;
    } else if (std::fabs(ours - chrome) > 0.05) {
      ++failures;
      ++fam.second;
      if (failures <= 40)
        std::printf("  %s %spx '%s': ours %.4f, Chrome %.4f\n", row[0].c_str(), row[1].c_str(), row[2].c_str(), ours, chrome);
    }
  }
  for (const auto& [family, counts] : perFamily)
    if (counts.second) std::printf("  %-24s %d of %d rows differ\n", family.c_str(), counts.second, counts.first);
  std::printf("  measureText: %d of %d probe rows equal Chrome within 0.05 px (%d known segmentation gaps)\n",
              compared - failures - gaps, compared, gaps);
  EXPECT_GE(compared, 870);
  EXPECT_LE(gaps, 18);
  EXPECT_LE(failures, 0);
}

// --- Hostile input -------------------------------------------------------------------------------------------

TEST(ShapingComplex, HostileInputNeverCrashes) {
  // Random code point soup from the complex scripts' blocks (with joiners, marks, dotted circles and
  // variation selectors), shaped with fonts of each shaper, and corrupted GSUB/GPOS/GDEF tables.
  static const uint32_t kRanges[][2] = {{0x0600, 0x06FF}, {0x0700, 0x074F}, {0x0900, 0x0D7F}, {0x0E00, 0x0EFF},
                                        {0x0F00, 0x0FFF}, {0x1000, 0x109F}, {0x1100, 0x11FF}, {0x1780, 0x17FF},
                                        {0x1800, 0x18AF}, {0x1B00, 0x1B7F}, {0xA980, 0xA9DF}, {0x200C, 0x200D},
                                        {0x25CC, 0x25CC}, {0xFE00, 0xFE0F}, {0x034F, 0x034F}, {0x05B0, 0x05EA}};
  std::mt19937 rng(7);
  const char* fonts[] = {"/System/Library/Fonts/Kohinoor.ttc", "/System/Library/Fonts/NotoSansMyanmar.ttc",
                         "/System/Library/Fonts/Supplemental/NotoSerifBalinese-Regular.ttf",
                         "/System/Library/Fonts/Supplemental/Arial Unicode.ttf", "/System/Library/Fonts/SFArabic.ttf",
                         "/System/Library/Fonts/Supplemental/AppleMyungjo.ttf"};
  int shaped = 0;
  for (const char* path : fonts) {
    RefPtr<FontData> data = FontData::loadFromFile(path, 0);
    if (!data) continue;
    RefPtr<Font> font = FontCache::instance().font(data, 16, FontSynthesis());
    for (int round = 0; round < 60; ++round) {
      std::u16string text;
      int n = 1 + static_cast<int>(rng() % 40);
      const auto& range = kRanges[rng() % (sizeof kRanges / sizeof kRanges[0])];
      for (int k = 0; k < n; ++k) {
        const auto& r = rng() % 3 ? range : kRanges[rng() % (sizeof kRanges / sizeof kRanges[0])];
        uint32_t c = r[0] + rng() % (r[1] - r[0] + 1);
        text.push_back(static_cast<char16_t>(c));
      }
      String s(text);
      ShapeOptions o;
      o.script = scriptOf(s.view());
      o.direction = isRtl(s.view()) ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
      ShapeResult r = shape(*font, s.view(), 0, s.length(), o);
      EXPECT_TRUE(std::isfinite(r.width));
      for (const ShapedGlyph& g : r.glyphs) EXPECT_TRUE(g.cluster < s.length());
      ++shaped;
    }
    // Long runs that keep the syllable scanners' alive states busy (joiners, marks, halant chains).
    for (const char16_t* unit : {u"\u200D", u"\u094D\u0915", u"\u17D2\u1780", u"\u1B44\u1B13", u"\u0E33"}) {
      std::u16string text;
      while (text.size() < 6000) text += unit;
      String s(text);
      ShapeOptions o;
      o.script = scriptOf(s.view());
      ShapeResult r = shape(*font, s.view(), 0, s.length(), o);
      EXPECT_TRUE(std::isfinite(r.width));
      ++shaped;
    }
  }
  // Corrupted layout tables of a complex-script font.
  for (const char* path : {"/System/Library/Fonts/Kohinoor.ttc", "/System/Library/Fonts/Supplemental/NotoSansJavanese-Regular.otf"}) {
    auto bytes = readFile(path);
    if (!bytes) continue;
    auto dir = opentype::SfntDirectory::parse(ByteSpan(bytes->data(), bytes->size()), 0);
    if (!dir) continue;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    for (const char* t : {"GSUB", "GPOS", "GDEF"})
      for (const auto& e : dir->entries())
        if (e.tag == makeTag(t[0], t[1], t[2], t[3]) && e.length) ranges.push_back({e.offset, e.length});
    if (ranges.empty()) continue;
    for (int round = 0; round < 30; ++round) {
      Bytes copy(bytes->begin(), bytes->end());
      for (int k = 0; k < 24; ++k) {
        auto [off, len] = ranges[rng() % ranges.size()];
        copy[off + rng() % len] = static_cast<uint8_t>(rng());
      }
      RefPtr<FontData> data = FontData::loadFromMemory(SharedBuffer::create(std::move(copy)));
      if (!data) continue;
      RefPtr<Font> font = FontCache::instance().font(data, 16, FontSynthesis());
      for (const std::string& t : {kDevanagari[1], kDevanagari[4], std::string("ꦏ꧀ꦱꦺ ꦂꦏ")}) {
        String s = String::fromUtf8(t);
        ShapeOptions o;
        o.script = scriptOf(s.view());
        ShapeResult r = shape(*font, s.view(), 0, s.length(), o);
        EXPECT_TRUE(std::isfinite(r.width));
        ++shaped;
      }
    }
  }
  std::printf("  hostile input: %d shaping runs\n", shaped);
  EXPECT_GE(shaped, 570);
}
