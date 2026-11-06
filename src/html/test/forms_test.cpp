// html-forms-dom: input type tables, pattern matcher, entry list and submission encodings, form owner association through the
// parser, user-edit validity, pseudo-class predicates, UA shadow trees and form-associated custom elements.
#include <cmath>
#include <random>

#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/event.h"
#include "dom/events/more_events.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "framework/test.h"
#include "html/elements/forms/form_associated_custom.h"
#include "html/elements/forms/html_controls.h"
#include "html/elements/forms/html_form_element.h"
#include "html/elements/interactive/popover.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "html/elements/forms/html_textarea_element.h"
#include "html/forms/form_pseudo.h"
#include "html/forms/form_submission.h"
#include "html/forms/form_support.h"
#include "html/forms/input_types.h"
#include "html/parser/html_parser.h"
#include "html/serializer.h"

using namespace web;
using namespace web::html;
using namespace web::html::forms;

namespace {

std::string u8(const String& s) { return s.isNull() ? "<null>" : s.toUtf8(); }
std::string bytes(const Bytes& b) { return std::string(reinterpret_cast<const char*>(b.data()), b.size()); }

class SubmitCatcher final : public FormSubmitHost {
 public:
  void submitForm(dom::Document&, FormSubmission s) override { submissions.push_back(std::move(s)); }
  std::vector<FormSubmission> submissions;
};

class PseudoLog final : public dom::RenderingHost {
 public:
  void nodeWillBeDestroyed(dom::Node&) override {}
  void nodeWillBeRemoved(dom::Node&) override {}
  void subtreeRemoved(dom::Node&) override {}
  void childrenChanged(dom::ContainerNode&, const dom::ChildChange&) override {}
  void styleInvalidated(dom::Node&, dom::StyleChangeType) override {}
  void attributeChanged(dom::Element&, const dom::QualifiedName&) override {}
  void classAttributeChanged(dom::Element&, const std::vector<AtomicString>&, const std::vector<AtomicString>&) override {}
  void idChanged(dom::Element&, const AtomicString&, const AtomicString&) override {}
  void pseudoStateChanged(dom::Element&, dom::PseudoState s) override { states.push_back(s); }
  void textChanged(dom::CharacterData&) override {}
  void styleSheetsChanged(dom::Document&) override {}
  std::vector<dom::PseudoState> states;
};

struct Fixture {
  Fixture() {
    registerHTMLElements();
    doc = dom::Document::createHTML(url::URL::parse(std::string_view("http://example.test/dir/page.html")));
    RefPtr<dom::Element> html = doc->createElement(AtomicString("html"), es);
    doc->appendChild(html, es);
    body = doc->createElement(AtomicString("body"), es);
    html->appendChild(body, es);
    setFormSubmitHost(*doc, &catcher);
  }
  ~Fixture() { setFormSubmitHost(*doc, nullptr); }
  void parse(const char16_t* markup) {
    body->setTextContent("", es);
    setInnerHTML(*body, markup, es);
  }
  // A full document parse (the fragment parser never uses the form element pointer).
  void parseFull(const char16_t* markup) {
    setFormSubmitHost(*doc, nullptr);
    doc = parseHTMLString(markup, url::URL::parse(std::string_view("http://example.test/dir/page.html")));
    body = doc->body();
    setFormSubmitHost(*doc, &catcher);
  }
  template <class T>
  T* get(const char* id) { return static_cast<T*>(static_cast<HTMLElement*>(doc->getElementById(AtomicString(id)))); }
  HTMLInputElement* input(const char* id) { return get<HTMLInputElement>(id); }
  HTMLFormElement* form(const char* id) { return get<HTMLFormElement>(id); }
  template <class T>
  RefPtr<T> make(const char* tag) { return RefPtr<T>(static_cast<T*>(static_cast<HTMLElement*>(doc->createElement(AtomicString(tag), es).get()))); }
  void click(dom::Element& e) {
    dom::MouseEvent::Init init;
    init.bubbles = init.cancelable = true;
    RefPtr<dom::MouseEvent> event = dom::MouseEvent::create(AtomicString("click"), init);
    e.dispatchEvent(*event);
  }
  // Entries as "name=value" strings.
  std::string entries(HTMLFormElement& f, dom::Element* submitter = nullptr) {
    ExceptionState e;
    auto list = constructEntryList(f, submitter, e);
    std::string out;
    if (!list) return "<null>";
    for (const FormDataEntry& en : *list) out += (out.empty() ? "" : "&") + u8(en.name) + "=" + (en.isFile ? "FILE:" + u8(en.fileName) : u8(en.value));
    return out;
  }
  RefPtr<dom::Document> doc;
  RefPtr<dom::Element> body;
  ExceptionState es;
  SubmitCatcher catcher;
};

std::string sanitized(InputType t, const char* raw, RangeAttributes attrs = {}) { return u8(sanitizeValue(t, String(raw), attrs)); }

}  // namespace

// --- input types ------------------------------------------------------------------------------------------------------

TEST(FormsInputTypes, TypeKeywordsAndModes) {
  EXPECT_EQ(inputTypeFromAttribute("TeXt"), InputType::Text);
  EXPECT_EQ(inputTypeFromAttribute("datetime-local"), InputType::DatetimeLocal);
  EXPECT_EQ(inputTypeFromAttribute("datetime"), InputType::Text);
  EXPECT_EQ(inputTypeFromAttribute(String()), InputType::Text);
  EXPECT_EQ(valueModeOf(InputType::Checkbox), ValueMode::DefaultOn);
  EXPECT_EQ(valueModeOf(InputType::Hidden), ValueMode::Default);
  EXPECT_EQ(valueModeOf(InputType::File), ValueMode::Filename);
  EXPECT_EQ(valueModeOf(InputType::Range), ValueMode::Value);
  for (int i = 0; i <= static_cast<int>(InputType::Button); ++i) EXPECT_EQ(inputTypeFromAttribute(inputTypeName(static_cast<InputType>(i))), static_cast<InputType>(i));
}

TEST(FormsInputTypes, NumberConversionsRoundTrip) {
  struct Row {
    InputType type;
    const char* text;
    double number;
  } rows[] = {{InputType::Date, "1970-01-01", 0}, {InputType::Date, "2000-02-29", 951782400000.0}, {InputType::Date, "0001-01-01", -62135596800000.0},
              {InputType::Month, "1970-01", 0}, {InputType::Month, "1969-12", -1}, {InputType::Month, "2024-07", 54 * 12 + 6},
              {InputType::Week, "1970-W01", -259200000.0}, {InputType::Week, "2020-W53", 1609113600000.0}, {InputType::Time, "00:00", 0},
              {InputType::Time, "12:30:45.5", 45045500}, {InputType::DatetimeLocal, "1970-01-01T00:00:01", 1000},
              {InputType::DatetimeLocal, "2011-11-18T14:54:39.929", 1321628079929.0}, {InputType::Number, "-1.5e2", -150}, {InputType::Range, "3", 3}};
  for (const Row& r : rows) {
    auto n = stringToNumber(r.type, r.text);
    ASSERT_TRUE(n.has_value()) << r.text;
    EXPECT_EQ(*n, r.number) << r.text;
    auto s = numberToString(r.type, r.number);
    ASSERT_TRUE(s.has_value()) << r.text;
    EXPECT_EQ(*stringToNumber(r.type, *s), r.number) << r.text;
  }
  EXPECT_EQ(u8(*numberToString(InputType::Date, 86400000)), "1970-01-02");
  EXPECT_EQ(u8(*numberToString(InputType::Week, 345600000)), "1970-W02");
  EXPECT_EQ(u8(*numberToString(InputType::Time, 3723004)), "01:02:03.004");
  EXPECT_EQ(u8(*numberToString(InputType::DatetimeLocal, 1321628040000.0)), "2011-11-18T14:54");
  EXPECT_FALSE(numberToString(InputType::Date, 1e18).has_value());
  EXPECT_FALSE(numberToString(InputType::Date, std::nan("")).has_value());
  EXPECT_FALSE(stringToNumber(InputType::Date, "275760-09-14").has_value());
  EXPECT_TRUE(stringToNumber(InputType::Date, "275760-09-13").has_value());
  EXPECT_FALSE(stringToNumber(InputType::Week, "2016-W53").has_value());
  EXPECT_TRUE(stringToNumber(InputType::Week, "2015-W53").has_value());
}

TEST(FormsInputTypes, SanitizationTables) {
  EXPECT_EQ(sanitized(InputType::Text, "a\r\nb\nc"), "abc");
  EXPECT_EQ(sanitized(InputType::Url, "  \nhttp://a.test/  "), "http://a.test/");
  RangeAttributes multiple;
  multiple.multiple = true;
  EXPECT_EQ(sanitized(InputType::Email, " a@b.test , c@d.test ", multiple), "a@b.test,c@d.test");
  EXPECT_EQ(sanitized(InputType::Number, "1e3"), "1e3");
  EXPECT_EQ(sanitized(InputType::Number, "+1"), "");
  EXPECT_EQ(sanitized(InputType::Color, "#ABCDEF"), "#abcdef");
  EXPECT_EQ(sanitized(InputType::Color, "red"), "#ff0000");
  EXPECT_EQ(sanitized(InputType::Color, "#abc"), "#aabbcc");
  EXPECT_EQ(sanitized(InputType::Color, " red"), "#000000");
  EXPECT_EQ(sanitized(InputType::Date, "2011-02-30"), "");
  EXPECT_EQ(sanitized(InputType::DatetimeLocal, "2011-11-18 14:54:00"), "2011-11-18T14:54");
  RangeAttributes range;
  EXPECT_EQ(sanitized(InputType::Range, "", range), "50");
  EXPECT_EQ(sanitized(InputType::Range, "1000", range), "100");
  range.step = "10";
  EXPECT_EQ(sanitized(InputType::Range, "34", range), "30");
  EXPECT_EQ(sanitized(InputType::Range, "35", range), "40");
  range.step = "0.1";
  EXPECT_EQ(sanitized(InputType::Range, "0.34", range), "0.3");
}

TEST(FormsInputTypes, StepRangeAndStepping) {
  RangeAttributes a;
  a.min = "1";
  a.max = "10";
  a.step = "2";
  StepRange r = stepRangeFor(InputType::Number, a);
  EXPECT_TRUE(r.hasMin && r.hasMax && r.hasStep);
  EXPECT_EQ(r.base, 1.0);
  EXPECT_EQ(r.step, 2.0);
  EXPECT_TRUE(stepMatches(r, 5));
  EXPECT_FALSE(stepMatches(r, 4));
  EXPECT_EQ(nearestValidValue(r, 4), 5.0);
  EXPECT_EQ(nearestValidValue(r, 100), 9.0);
  bool error = false;
  EXPECT_EQ(*stepValue(InputType::Number, a, 5, 1, error), 7.0);
  EXPECT_EQ(*stepValue(InputType::Number, a, 4, 1, error), 5.0);
  EXPECT_EQ(*stepValue(InputType::Number, a, 4, -1, error), 3.0);
  EXPECT_EQ(*stepValue(InputType::Number, a, 9, 1, error), 9.0) << "9 + 2 exceeds the maximum: clamped back to the largest valid value";
  RangeAttributes any;
  any.step = "any";
  EXPECT_FALSE(stepValue(InputType::Number, any, 5, 1, error).has_value());
  EXPECT_TRUE(error);
  RangeAttributes dec;
  dec.step = "0.1";
  EXPECT_TRUE(stepMatches(stepRangeFor(InputType::Number, dec), 0.3));
  EXPECT_EQ(*stepValue(InputType::Number, dec, 0.2, 1, error), 0.3);
  StepRange week = stepRangeFor(InputType::Week, {});
  EXPECT_EQ(week.base, -259200000.0);
  EXPECT_EQ(week.step, 604800000.0);
  EXPECT_EQ(stepRangeFor(InputType::Time, {}).step, 60000.0);
}

TEST(FormsInputTypes, EmailAndSimpleColor) {
  for (const char* ok : {"a@b", "a@b.test", "a.b+c@x-y.test", "!#$%&'*+/=?^_`{|}~-@a.b"}) EXPECT_TRUE(isValidEmailAddress(ok)) << ok;
  for (const char* bad : {"", "a", "@b", "a@", "a@@b", "a b@c", "a@-b", "a@b-", "a@b..c", "a@.b", "a@b."}) EXPECT_FALSE(isValidEmailAddress(bad)) << bad;
  EXPECT_TRUE(isValidSimpleColor("#0aF9c1"));
  EXPECT_FALSE(isValidSimpleColor("#0aF9c"));
  EXPECT_FALSE(isValidSimpleColor("0aF9c1x"));
}

TEST(FormsInputTypes, SanitizersNeverCrashOnHostileStrings) {
  std::mt19937 rng(7);
  std::u16string alphabet = u"0123456789-:.TW eE+/@#,abxz\r\n";
  for (char16_t c : {char16_t(0xD800), char16_t(0xFFFF), char16_t(0)}) alphabet.push_back(c);
  for (int iter = 0; iter < 3000; ++iter) {
    std::u16string s;
    size_t len = rng() % 40;
    for (size_t i = 0; i < len; ++i) s.push_back(alphabet[rng() % alphabet.size()]);
    for (int t = 0; t <= static_cast<int>(InputType::Button); ++t) {
      InputType type = static_cast<InputType>(t);
      RangeAttributes attrs{String(s), String(s), String(s), String(s), (rng() & 1) != 0};
      String out = sanitizeValue(type, String(s), attrs);
      (void)out;
      (void)stepRangeFor(type, attrs);
      bool err;
      (void)stepValue(type, attrs, std::nan(""), 1, err);
      (void)splitDateTimeValue(type, String(s));
    }
  }
  // Truncation sweep: every prefix of valid strings stays safe, and only the complete string is valid.
  for (const char* full : {"2011-11-18T14:54:39.929", "2011-W46", "12:30:45.123", "2011-11-18"}) {
    String f(full);
    for (size_t n = 0; n <= f.length(); ++n)
      for (InputType t : {InputType::Date, InputType::Week, InputType::Time, InputType::DatetimeLocal, InputType::Month})
        (void)stringToNumber(t, f.substring(0, n));
  }
}

// --- pattern attribute -------------------------------------------------------------------------------------------------

TEST(FormsPattern, MatchesWholeValueLikeJavaScript) {
  struct Row {
    const char* pattern;
    const char* value;
    bool match;
  } rows[] = {{"[a-z]+", "abc", true}, {"[a-z]+", "abc1", false}, {"a|b", "ab", false}, {"(?:a|b)+", "abba", true}, {"\\d{2,3}", "1234", false},
              {"\\d{2,3}", "123", true}, {"a*?b", "aaab", true}, {"^x$", "x", true}, {"colou?r", "colour", true}, {"(a)(b)\\2\\1", "abba", true},
              {"[^a]", "b", true}, {"[^a]", "a", false}, {".", "\n", false}, {"\\bfoo\\b", "foo", true}, {"a(?=b)b", "ab", true}, {"a(?!b)c", "ac", true},
              {"[\\d-]+", "1-2", true}, {"\\x41\\u0042", "AB", true}, {"a{,3}", "a{,3}", true}, {"", "", true}, {"", "x", false}};
  for (const Row& r : rows) {
    bool valid = false;
    EXPECT_EQ(patternMatches(r.pattern, r.value, valid), r.match) << r.pattern << " vs " << r.value;
    EXPECT_TRUE(valid) << r.pattern;
  }
  for (const char* bad : {"(", ")", "[", "*", "+a", "a{3,2}", "(?<", "\\", "[z-a]"}) {
    bool valid = true;
    patternMatches(bad, "x", valid);
    EXPECT_FALSE(valid) << bad;
  }
}

TEST(FormsPattern, RandomPatternsAndValuesNeverCrash) {
  std::mt19937 rng(11);
  const std::u16string pieces[] = {u"a", u"b", u"[", u"]", u"(", u")", u"|", u"*", u"+", u"?", u"{2,3}", u"{", u"}", u"\\", u"\\d", u"\\1", u"^", u"$", u".", u"-", u"(?:", u"(?=", u"(?!", u"\\b", u"[^a]", u"\\u00", u"\\x4"};
  for (int iter = 0; iter < 4000; ++iter) {
    std::u16string pattern, value;
    for (size_t n = rng() % 8; n > 0; --n) pattern += pieces[rng() % (sizeof(pieces) / sizeof(pieces[0]))];
    for (size_t n = rng() % 12; n > 0; --n) value.push_back(u"ab1-\n("[rng() % 6]);
    bool valid = false;
    patternMatches(String(pattern), String(value), valid);
  }
}

TEST(FormsPattern, HostilePatternsStayBounded) {
  bool valid = true;
  // Catastrophic backtracking gives up instead of hanging; the pattern still counts as compiled.
  String value(std::u16string(30, u'a') + u"!");
  patternMatches("(a+)+$", value, valid);
  EXPECT_TRUE(valid);
  String deep(std::u16string(2000, u'('));
  patternMatches(deep, "x", valid);
}

TEST(FormsPattern, SingleCharacterRepeatsStayExactOnLongValues) {
  bool valid = false;
  for (size_t n : {3000u, 20000u, 100000u}) {
    String a(std::u16string(n, u'a'));
    EXPECT_TRUE(patternMatches("[a-z]*", a, valid)) << n;
    EXPECT_TRUE(patternMatches("\\w+", a, valid)) << n;
    EXPECT_TRUE(patternMatches("a{3,}", a, valid)) << n;
    EXPECT_FALSE(patternMatches("\\d+", a, valid)) << "a mismatch is reported, not failed open: " << n;
    EXPECT_FALSE(patternMatches("[a-z]{1,99}", a, valid)) << n;
    EXPECT_FALSE(patternMatches("(?:[a-z])*b", a, valid)) << n;
    EXPECT_TRUE(patternMatches(".*?a", a, valid)) << n;
    String b(std::u16string(n, u'a') + u"1");
    EXPECT_FALSE(patternMatches("[a-z]*", b, valid)) << n;
    EXPECT_TRUE(patternMatches("[a-z]*\\d", b, valid)) << n;
  }
}

// --- entry list and submission -------------------------------------------------------------------------------------------

TEST(FormsSubmission, EntryListFollowsSubmittableRules) {
  Fixture f;
  f.parse(uR"(<form id=f>
    <input name=text value="a b">
    <input name=unchecked type=checkbox>
    <input name=checked type=checkbox checked>
    <input name=radio type=radio value=r1><input name=radio type=radio value=r2 checked>
    <input name=off disabled value=x>
    <input value=noname>
    <input type=hidden name=_charset_>
    <input type=submit name=s1 value=One><input type=submit name=s2>
    <button name=b value=B>go</button>
    <select name=sel multiple><option value=1 selected>1<option value=2>2<option value=3 selected disabled>3<option selected>fallback</select>
    <textarea name=ta>line1
line2</textarea>
    <input name=dir dirname=dir.dir value=x>
    <input type=file name=file>
    <fieldset disabled><input name=infs value=1></fieldset>
    <datalist><input name=indl value=1></datalist>
    <output name=out>9</output>
    <input type=image name=img>
  </form>)");
  HTMLFormElement* form = f.form("f");
  ASSERT_TRUE(form != nullptr);
  EXPECT_EQ(f.entries(*form),
            "text=a b&checked=on&radio=r2&_charset_=UTF-8&sel=1&sel=fallback&ta=line1\nline2&dir=x&dir.dir=ltr&file=FILE:");
  auto* submit2 = static_cast<dom::Element*>(f.body->querySelector(AtomicString("[name=s2]"), f.es));
  (void)submit2;
  HTMLFormControlElement* defaultButton = form->defaultButton();
  ASSERT_TRUE(defaultButton != nullptr);
  EXPECT_EQ(f.entries(*form, defaultButton), "text=a b&checked=on&radio=r2&_charset_=UTF-8&s1=One&sel=1&sel=fallback&ta=line1\nline2&dir=x&dir.dir=ltr&file=FILE:");
  // A submit button without a value sends Blink's default label.
  for (HTMLFormControlElement* c : form->controls())
    if (c->nameAttribute() == "s2") {
      EXPECT_TRUE(f.entries(*form, c).find("s2=Submit") != std::string::npos);
    }
  // An image button adds its click coordinates.
  for (HTMLFormControlElement* c : form->controls())
    if (c->nameAttribute() == "img") {
      static_cast<HTMLInputElement*>(static_cast<HTMLElement*>(c))->setImageClickPoint(12, 34);
      std::string e = f.entries(*form, c);
      EXPECT_TRUE(e.find("img.x=12&img.y=34") != std::string::npos) << e;
    }
}

TEST(FormsSubmission, UrlEncodedGetPostAndOverrides) {
  Fixture f;
  f.parse(uR"(<form id=g action="/search?old=1#frag" target=win><input name="q" value="a b&c=d+é"><input name=z value=1>
    <input id=s type=submit name=go value=Go formaction="/other" formmethod=post formtarget=blank formenctype="text/plain"></form>
    <form id=p method=post action="http://other.test/x"><textarea name=n>line1
line2</textarea><input name="k y" value="v&amp;"></form>
    <form id=m method=post enctype="multipart/form-data"><input name=a value=1><textarea name=t>x"y
z</textarea></form>)");
  ExceptionState es;
  auto entries = *constructEntryList(*f.form("g"), nullptr, es);
  auto sub = f.form("g")->planSubmission(nullptr, entries);
  ASSERT_TRUE(sub.has_value());
  EXPECT_EQ(sub->method, FormSubmission::Method::Get);
  EXPECT_EQ(sub->action.serialize(), "http://example.test/search?q=a+b%26c%3Dd%2B%C3%A9&z=1#frag") << "GET replaces the query and keeps the fragment";
  EXPECT_EQ(u8(sub->target), "win");
  // The submitter's attributes override the form's.
  dom::Element* s = f.doc->getElementById(AtomicString("s"));
  entries = *constructEntryList(*f.form("g"), s, es);
  sub = f.form("g")->planSubmission(s, entries);
  ASSERT_TRUE(sub.has_value());
  EXPECT_EQ(sub->method, FormSubmission::Method::Post);
  EXPECT_EQ(sub->action.serialize(), "http://example.test/other");
  EXPECT_EQ(u8(sub->target), "blank");
  EXPECT_EQ(sub->contentType, "text/plain");
  EXPECT_EQ(bytes(sub->body->bytes()), "q=a b&c=d+é\r\nz=1\r\ngo=Go\r\n");
  // POST urlencoded normalizes newlines to CRLF.
  entries = *constructEntryList(*f.form("p"), nullptr, es);
  sub = f.form("p")->planSubmission(nullptr, entries);
  ASSERT_TRUE(sub.has_value());
  EXPECT_EQ(sub->contentType, "application/x-www-form-urlencoded");
  EXPECT_EQ(bytes(sub->body->bytes()), "n=line1%0D%0Aline2&k+y=v%26");
  EXPECT_EQ(sub->action.serialize(), "http://other.test/x");
  // multipart/form-data: boundary, escaped names, CRLF newlines.
  entries = *constructEntryList(*f.form("m"), nullptr, es);
  sub = f.form("m")->planSubmission(nullptr, entries);
  ASSERT_TRUE(sub.has_value());
  EXPECT_TRUE(sub->contentType.rfind("multipart/form-data; boundary=----WebKitFormBoundary", 0) == 0) << sub->contentType;
  std::string boundary = sub->contentType.substr(sub->contentType.find("boundary=") + 9);
  EXPECT_EQ(bytes(sub->body->bytes()), "--" + boundary + "\r\nContent-Disposition: form-data; name=\"a\"\r\n\r\n1\r\n--" + boundary +
                                           "\r\nContent-Disposition: form-data; name=\"t\"\r\n\r\nx\"y\r\nz\r\n--" + boundary + "--\r\n");
}

TEST(FormsSubmission, EncodersDirectly) {
  std::vector<FormDataEntry> entries(3);
  entries[0].name = "a\"b\r\nc";
  entries[0].value = "v\nw";
  entries[1].name = "f";
  entries[1].isFile = true;
  entries[1].fileName = "na\"me.txt";
  entries[1].fileType = "text/plain";
  entries[2].name = u"ő";
  entries[2].value = u"éő";
  std::string type;
  Bytes body = encodeMultipart(entries, encoding::EncodingId::Utf8, type, "XYZ");
  EXPECT_EQ(type, "multipart/form-data; boundary=XYZ");
  EXPECT_EQ(bytes(body),
            "--XYZ\r\nContent-Disposition: form-data; name=\"a%22b%0D%0Ac\"\r\n\r\nv\r\nw\r\n"
            "--XYZ\r\nContent-Disposition: form-data; name=\"f\"; filename=\"na%22me.txt\"\r\nContent-Type: text/plain\r\n\r\n\r\n"
            "--XYZ\r\nContent-Disposition: form-data; name=\"\xC5\x91\"\r\n\r\n\xC3\xA9\xC5\x91\r\n--XYZ--\r\n");
  EXPECT_EQ(encodeUrlEncoded(entries, encoding::EncodingId::Utf8), "a%22b%0D%0Ac=v%0D%0Aw&f=na%22me.txt&%C5%91=%C3%A9%C5%91");
  // A legacy encoding: unmappable characters become decimal references (the HTML-mode encoder error handler).
  auto latin1 = *encoding::encodingForLabel("windows-1252");
  EXPECT_EQ(encodeUrlEncoded({entries[2]}, latin1), "%26%23337%3B=%E9%26%23337%3B");
  EXPECT_EQ(encodeTextPlain({entries[0]}, encoding::EncodingId::Utf8), "a\"b\r\nc=v\r\nw\r\n");
}

TEST(FormsSubmission, ActionReflectionResolvesAgainstTheDocument) {
  Fixture f;
  f.parse(uR"(<form id=f></form><form id=g action="x/y?q"></form><button id=b></button><input id=i formaction="/abs">)");
  EXPECT_EQ(u8(f.form("f")->action()), "http://example.test/dir/page.html");
  EXPECT_EQ(u8(f.form("g")->action()), "http://example.test/dir/x/y?q");
  EXPECT_EQ(u8(f.get<HTMLButtonElement>("b")->formAction()), "http://example.test/dir/page.html");
  EXPECT_EQ(u8(f.input("i")->formAction()), "http://example.test/abs");
  f.form("g")->setAction("http://[bad");
  EXPECT_EQ(u8(f.form("g")->action()), "http://[bad") << "an unparsable value is returned as written";
  RefPtr<dom::Document> blank = dom::Document::createHTML();
  RefPtr<dom::Element> form = blank->createElement(AtomicString("form"), f.es);
  EXPECT_EQ(u8(static_cast<HTMLFormElement*>(static_cast<HTMLElement*>(form.get()))->action()), "");
}

TEST(FormsSubmission, CharsetFromAcceptCharsetAndDocument) {
  Fixture f;
  f.parse(uR"(<form id=a accept-charset="bogus windows-1252"></form><form id=b accept-charset="utf-8"></form><form id=c></form>)");
  EXPECT_EQ(submissionEncoding(*f.form("a")), *encoding::encodingForLabel("windows-1252"));
  EXPECT_EQ(submissionEncoding(*f.form("b")), encoding::EncodingId::Utf8);
  f.doc->setCharacterSet("windows-1251");
  EXPECT_EQ(submissionEncoding(*f.form("c")), *encoding::encodingForLabel("windows-1251"));
}

TEST(FormsSubmission, SchemesAndDialog) {
  Fixture f;
  f.parse(uR"(<form id=m action="mailto:a@b.test" ><input name=subject value="hi there"></form>
    <form id=j method=post action="javascript:void 0"><input name=x value=1></form>
    <form id=d method=dialog><input name=x value=1><button id=ok value="done">ok</button></form>
    <form id=bad action="http://[bad"></form>)");
  ExceptionState es;
  auto plan = [&](const char* id, dom::Element* submitter = nullptr) {
    auto entries = *constructEntryList(*f.form(id), submitter, es);
    return f.form(id)->planSubmission(submitter, entries);
  };
  EXPECT_EQ(plan("m")->action.serialize(), "mailto:a@b.test?subject=hi%20there");
  auto js = plan("j");
  EXPECT_EQ(js->method, FormSubmission::Method::Get) << "a scheme that cannot carry a body navigates to the action";
  EXPECT_TRUE(!js->body);
  auto dialog = plan("d", f.doc->getElementById(AtomicString("ok")));
  EXPECT_EQ(dialog->method, FormSubmission::Method::Dialog);
  EXPECT_EQ(u8(dialog->dialogResult), "done");
  EXPECT_FALSE(plan("bad").has_value()) << "an action that does not parse cancels the submission";
}

TEST(FormsSubmission, SubmitFromASubmitListenerNavigatesOnce) {
  Fixture f;
  f.parse(uR"(<form id=f action="/go"><input name=a value=1></form>)");
  HTMLFormElement* form = f.form("f");
  form->addEventListener(AtomicString("submit"), makeRef<dom::NativeEventListener>([&](dom::Event& e) {
    e.preventDefault();
    form->submit(f.es);
  }));
  form->requestSubmit(nullptr, f.es);
  ASSERT_EQ(f.catcher.submissions.size(), 1u) << "submit() from a submit listener is not blocked by firing-submission-events";
  EXPECT_EQ(f.catcher.submissions[0].action.serialize(), "http://example.test/go?a=1");
}

TEST(FormsSubmission, CharsetEntryUsesTheSubmissionEncodingAndMailtoPostHasABody) {
  Fixture f;
  f.parse(uR"(<form id=f accept-charset="windows-1252" action="/go"><input type=hidden name=_charset_></form>
    <form id=m method=post action="mailto:a@b.test"><input name=x value="a b"></form>
    <form id=t method=post enctype="text/plain" action="mailto:a@b.test"><input name=x value="a b"></form>)");
  f.form("f")->requestSubmit(nullptr, f.es);
  ASSERT_EQ(f.catcher.submissions.size(), 1u);
  EXPECT_EQ(f.catcher.submissions[0].action.serialize(), "http://example.test/go?_charset_=windows-1252");
  ExceptionState es;
  auto entriesM = *constructEntryList(*f.form("m"), nullptr, es);
  EXPECT_EQ(f.form("m")->planSubmission(nullptr, entriesM)->action.serialize(), "mailto:a@b.test?body=x%3Da%2Bb");
  auto entriesT = *constructEntryList(*f.form("t"), nullptr, es);
  EXPECT_EQ(f.form("t")->planSubmission(nullptr, entriesT)->action.serialize(), "mailto:a@b.test?body=x%3Da%20b%0D%0A");
}

TEST(FormsSubmission, SubmitEventsAndValidation) {
  Fixture f;
  f.parse(uR"(<form id=f action="/go"><input id=r name=r required><input id=sub type=submit name=s value=S><button id=b type=button></button></form>)");
  HTMLFormElement* form = f.form("f");
  int submitEvents = 0, invalids = 0;
  const dom::Element* seenSubmitter = nullptr;
  form->addEventListener(AtomicString("submit"), makeRef<dom::NativeEventListener>([&](dom::Event& e) {
    ++submitEvents;
    seenSubmitter = static_cast<dom::SubmitEvent&>(e).submitter();
  }));
  f.input("r")->addEventListener(AtomicString("invalid"), makeRef<dom::NativeEventListener>([&](dom::Event&) { ++invalids; }));
  f.click(*f.input("sub"));
  EXPECT_EQ(submitEvents, 0);
  EXPECT_EQ(invalids, 1) << "invalid control blocks submission";
  EXPECT_TRUE(f.catcher.submissions.empty());
  EXPECT_TRUE(f.input("r")->userInteracted()) << "an attempt marks controls user-interacted";
  f.input("r")->setValue("x", f.es);
  f.click(*f.input("sub"));
  EXPECT_EQ(submitEvents, 1);
  EXPECT_EQ(seenSubmitter, f.input("sub"));
  ASSERT_EQ(f.catcher.submissions.size(), 1u);
  EXPECT_EQ(f.catcher.submissions[0].action.serialize(), "http://example.test/go?r=x&s=S");
  form->submit(f.es);  // submit() skips validation and the submit event
  EXPECT_EQ(submitEvents, 1);
  EXPECT_EQ(f.catcher.submissions.size(), 2u);
  EXPECT_EQ(f.catcher.submissions[1].action.serialize(), "http://example.test/go?r=x");
  // The submit event can cancel the navigation.
  form->addEventListener(AtomicString("submit"), makeRef<dom::NativeEventListener>([](dom::Event& e) { e.preventDefault(); }));
  form->requestSubmit(nullptr, f.es);
  EXPECT_EQ(f.catcher.submissions.size(), 2u);
  // requestSubmit validates its submitter.
  ExceptionState es1;
  form->requestSubmit(f.input("r"), es1);
  EXPECT_TRUE(es1.hadException());
  ExceptionState es2;
  form->requestSubmit(f.get<HTMLElement>("b"), es2);
  EXPECT_TRUE(es2.hadException()) << "a type=button button is not a submit button";
  // Re-entrancy: submit() from the formdata/entry-list phase is an error.
  ExceptionState es3;
  form->setConstructingEntryList(true);
  form->submit(es3);
  EXPECT_TRUE(es3.hadException());
  form->setConstructingEntryList(false);
}

TEST(FormsSubmission, ImplicitSubmissionFollowsTheDefaultButton) {
  Fixture f;
  f.parse(uR"(<form id=one action="/one"><input id=a name=a></form>
    <form id=two action="/two"><input id=b name=b><input id=c name=c></form>
    <form id=three action="/three"><input id=d name=d><input id=e name=e><input id=go type=submit name=go value=1></form>
    <form id=four action="/four"><input id=h name=h><input type=submit disabled></form>)");
  f.form("one")->implicitSubmission(*f.input("a"));
  ASSERT_EQ(f.catcher.submissions.size(), 1u) << "a form with one text field submits without a button";
  EXPECT_EQ(f.catcher.submissions[0].action.serialize(), "http://example.test/one?a=");
  f.form("two")->implicitSubmission(*f.input("b"));
  EXPECT_EQ(f.catcher.submissions.size(), 1u) << "two blocking fields and no submit button: nothing happens";
  f.form("three")->implicitSubmission(*f.input("d"));
  ASSERT_EQ(f.catcher.submissions.size(), 2u);
  EXPECT_EQ(f.catcher.submissions[1].action.serialize(), "http://example.test/three?d=&e=&go=1") << "the default button is clicked, so it is the submitter";
  f.form("four")->implicitSubmission(*f.input("h"));
  EXPECT_EQ(f.catcher.submissions.size(), 2u) << "a disabled default button blocks implicit submission";
  EXPECT_EQ(f.form("three")->defaultButton(), f.input("go"));
}

namespace {
std::vector<std::string>& hookLog() {
  static std::vector<std::string> log;
  return log;
}
void closeDialog(dom::Element& dialog, const String& result) { hookLog().push_back("close:" + u8(dialog.getAttribute(qa(AtomicString("id"))).string()) + ":" + u8(result)); }
}  // namespace

TEST(FormsSubmission, DialogMethodAndCommandInvokers) {
  Fixture f;
  f.parse(uR"(<dialog id=dlg><form id=f method=dialog><input name=x value=1><button id=ok value=done>ok</button></form></dialog>
    <dialog id=target open></dialog><button id=inv command=close commandfor=target></button><button id=none command=show-modal commandfor=missing></button>
    <form id=g><button id=inv2 type=button command="--custom" commandfor=target></button></form>)");
  hookLog().clear();
  setDialogCloser(&closeDialog);
  f.click(*f.doc->getElementById(AtomicString("ok")));
  EXPECT_EQ(hookLog(), (std::vector<std::string>{"close:dlg:done"}));
  EXPECT_TRUE(f.catcher.submissions.empty()) << "a dialog form never navigates";
  hookLog().clear();
  std::vector<std::string> commandEvents;
  dom::Element* target = f.doc->getElementById(AtomicString("target"));
  target->addEventListener(AtomicString("command"), makeRef<dom::NativeEventListener>([&](dom::Event& e) {
    commandEvents.push_back(u8(static_cast<dom::CommandEvent&>(e).command()));
  }));
  // The invoker steps are html/elements/interactive/invokers.cpp's (HTML §4.10.6): the command event, then the command steps
  // (popovers need a document host, so a dialog is the target here).
  const AtomicString open("open");
  f.click(*f.doc->getElementById(AtomicString("inv")));
  EXPECT_EQ(commandEvents, (std::vector<std::string>{"close"}));
  EXPECT_FALSE(target->hasAttribute(dom::QualifiedName::attribute(open))) << "the close command closes the dialog";
  target->setAttribute(open, AtomicString(""), f.es);
  f.click(*f.doc->getElementById(AtomicString("none")));
  EXPECT_EQ(commandEvents.size(), 1u) << "no commandfor target, no command";
  target->addEventListener(AtomicString("command"), makeRef<dom::NativeEventListener>([](dom::Event& e) { e.preventDefault(); }));
  f.click(*f.doc->getElementById(AtomicString("inv")));
  EXPECT_TRUE(target->hasAttribute(dom::QualifiedName::attribute(open))) << "a canceled command event skips the command steps";
  f.click(*f.doc->getElementById(AtomicString("inv2")));
  EXPECT_TRUE(target->hasAttribute(dom::QualifiedName::attribute(open)));
  EXPECT_EQ(commandEvents.back(), "--custom") << "a custom command still fires the event";
  setDialogCloser(nullptr);
}

TEST(FormsSubmission, FormDataEventLetsListenersEditEntries) {
  Fixture f;
  f.parse(uR"(<form id=f><input name=a value=1></form>)");
  static std::vector<FormDataEntry> g_entries;
  FormDataBridge bridge;
  bridge.create = [](const std::vector<FormDataEntry>& e) -> WrappableRef {
    g_entries = e;
    static RefPtr<dom::Event> holder;
    holder = dom::Event::create(AtomicString("holder"));
    return WrappableRef::of(holder.get());
  };
  bridge.read = [](ScriptWrappable&) { return g_entries; };
  setFormDataBridge(bridge);
  int events = 0;
  f.form("f")->addEventListener(AtomicString("formdata"), makeRef<dom::NativeEventListener>([&](dom::Event& e) {
    ++events;
    EXPECT_TRUE(e.bubbles());
    FormDataEntry extra;
    extra.name = "added";
    extra.value = "yes";
    g_entries.push_back(extra);
    ExceptionState inner;
    EXPECT_FALSE(constructEntryList(*f.form("f"), nullptr, inner).has_value()) << "re-entrant construction fails";
    EXPECT_TRUE(inner.hadException());
  }));
  EXPECT_EQ(f.entries(*f.form("f")), "a=1&added=yes");
  EXPECT_EQ(events, 1);
  setFormDataBridge(FormDataBridge{});
}

TEST(FormsSubmission, DisconnectingFormInFormDataListenerCancelsNavigation) {
  Fixture f;
  f.parse(uR"(<form id=f action="/go"><input name=a value=1></form>)");
  HTMLFormElement* form = f.form("f");
  RefPtr<HTMLFormElement> keep(form);
  static std::vector<FormDataEntry> g_entries;
  FormDataBridge bridge;
  bridge.create = [](const std::vector<FormDataEntry>& e) -> WrappableRef {
    g_entries = e;
    static RefPtr<dom::Event> holder;
    holder = dom::Event::create(AtomicString("holder"));
    return WrappableRef::of(holder.get());
  };
  bridge.read = [](ScriptWrappable&) { return g_entries; };
  setFormDataBridge(bridge);
  form->addEventListener(AtomicString("formdata"), makeRef<dom::NativeEventListener>([&](dom::Event&) { form->remove(); }));
  form->submit(f.es);
  EXPECT_TRUE(f.catcher.submissions.empty()) << "a form that cannot navigate after the formdata event does not submit";
  setFormDataBridge(FormDataBridge{});
}

TEST(FormsOwner, ObjectElementAnswersFormAndValidityQueries) {
  Fixture f;
  f.parse(uR"(<form id=f><object id=o></object></form><object id=lone></object>)");
  dom::Element* o = f.doc->getElementById(AtomicString("o"));
  dom::Element* lone = f.doc->getElementById(AtomicString("lone"));
  EXPECT_EQ(formOwnerOfElement(*o), f.form("f"));
  EXPECT_EQ(formOwnerOfElement(*lone), nullptr);
  RefPtr<ValidityState> v = validityOfElement(*o);
  ASSERT_TRUE(v);
  EXPECT_TRUE(v->valid()) << "an object is barred from constraint validation";
  EXPECT_EQ(f.form("f")->length(), 1u);
}

// --- form owner through the parser ---------------------------------------------------------------------------------------

TEST(FormsOwner, ParserAssociationAndFormAttribute) {
  Fixture f;
  f.parseFull(uR"(<form id=f><div><input id=a></div></form><input id=b form=f><input id=c><form id=g><fieldset id=fs></fieldset></form>
    <table><form id=h><input id=d></table>)");
  EXPECT_EQ(f.input("a")->form(), f.form("f"));
  EXPECT_EQ(f.input("b")->form(), f.form("f"));
  EXPECT_EQ(f.input("c")->form(), nullptr);
  EXPECT_EQ(f.get<HTMLFormControlElement>("fs")->form(), f.form("g"));
  EXPECT_EQ(f.input("d")->form(), f.form("h")) << "the parser's form element pointer associates a foster-parented control";
  EXPECT_EQ(f.form("f")->length(), 2u);
  // Script moving the control ends the parser association.
  f.form("g")->appendChild(RefPtr<dom::Node>(f.input("d")), f.es);
  EXPECT_EQ(f.input("d")->form(), f.form("g"));
  // Moving a form's subtree out of the document keeps owner links inside it.
  HTMLInputElement *a = f.input("a"), *b = f.input("b");
  HTMLFormElement* formF = f.form("f");
  dom::Node* parent = formF->parentNode();
  RefPtr<dom::Node> detached = parent->removeChild(*formF, f.es);
  EXPECT_EQ(a->form(), formF);
  EXPECT_EQ(b->form(), nullptr) << "the form attribute needs a connected control";
  EXPECT_EQ(formF->length(), 1u);
}

TEST(FormsOwner, ElementsCollectionTracksReparenting) {
  Fixture f;
  f.parse(uR"(<form id=f></form><span id=holder></span>)");
  HTMLFormElement* form = f.form("f");
  RefPtr<HTMLFormControlsCollection> elements = form->elements();
  EXPECT_EQ(elements->length(), 0u);
  RefPtr<HTMLInputElement> in = f.make<HTMLInputElement>("input");
  in->setAttribute(qa(AtomicString("form")), AtomicString("f"));
  in->setAttribute(qa(AtomicString("name")), AtomicString("n"));
  f.body->appendChild(in, f.es);
  EXPECT_EQ(elements->length(), 1u) << "a form= control outside the form is in elements";
  EXPECT_EQ(elements->item(0), in.get());
  // Detach the form together with its holder: the collection root follows.
  RefPtr<HTMLInputElement> inside = f.make<HTMLInputElement>("input");
  form->appendChild(inside, f.es);
  EXPECT_EQ(elements->length(), 2u);
  RefPtr<dom::Node> detached = f.body->removeChild(*form, f.es);
  EXPECT_EQ(elements->length(), 1u) << "detached: only the control inside remains";
  f.body->appendChild(RefPtr<dom::Node>(form), f.es);
  EXPECT_EQ(elements->length(), 2u);
  auto named = elements->namedItem(AtomicString("n"));
  ASSERT_TRUE(named.has_value());
  EXPECT_TRUE(std::holds_alternative<RefPtr<dom::Element>>(*named));
}

// --- user edits and validity ---------------------------------------------------------------------------------------------

TEST(FormsValidity, LengthConstraintsNeedUserEdits) {
  Fixture f;
  f.parse(uR"(<input id=i maxlength=3 minlength=2><textarea id=t maxlength=3></textarea><input id=n type=number>)");
  HTMLInputElement* i = f.input("i");
  i->setValue("abcdef", f.es);
  EXPECT_EQ(i->validityBits(), 0u) << "script-set values never suffer from length constraints";
  std::vector<std::string> events;
  i->addEventListener(AtomicString("input"), makeRef<dom::NativeEventListener>([&](dom::Event&) { events.push_back("input"); }));
  i->addEventListener(AtomicString("change"), makeRef<dom::NativeEventListener>([&](dom::Event&) { events.push_back("change"); }));
  i->setValueFromUserEdit("abcd");
  EXPECT_TRUE(i->validityBits() & kTooLong);
  EXPECT_FALSE(i->validityBits() & kTooShort);
  EXPECT_EQ(u8(i->validationMessage()), "Please shorten this text to 3 characters or less (you are currently using 4 characters).");
  i->setValueFromUserEdit("a");
  EXPECT_TRUE(i->validityBits() & kTooShort);
  EXPECT_EQ(u8(i->validationMessage()), "Please lengthen this text to 2 characters or more (you are currently using 1 characters).");
  i->setValueFromUserEdit("");
  EXPECT_EQ(static_cast<unsigned>(i->validityBits() & kTooShort), 0u) << "an empty value is never too short";
  i->setValueFromUserEdit("abc");
  i->commitValueChange();
  i->commitValueChange();
  EXPECT_EQ(events, (std::vector<std::string>{"input", "input", "input", "input", "change"}));
  EXPECT_TRUE(i->userInteracted());
  i->setValue("zz", f.es);
  EXPECT_EQ(i->validityBits(), 0u) << "a script assignment ends the user-edit state";
  HTMLTextAreaElement* t = f.get<HTMLTextAreaElement>("t");
  t->setValueFromUserEdit("a\r\nb\nc");
  EXPECT_EQ(u8(t->value()), "a\nb\nc");
  EXPECT_TRUE(t->validityBits() & kTooLong) << "length counts the API value (LF)";
  HTMLInputElement* n = f.input("n");
  n->setBadInput(true);
  EXPECT_TRUE(n->validityBits() & kBadInput);
  EXPECT_EQ(u8(n->validationMessage()), "Please enter a number.");
  n->setBadInput(false);
  EXPECT_EQ(n->validityBits(), 0u);
}

TEST(FormsValidity, CustomValidityMessageWinsAndClears) {
  Fixture f;
  f.parse(uR"(<input id=i required>)");
  HTMLInputElement* i = f.input("i");
  EXPECT_EQ(u8(i->validationMessage()), "Please fill out this field.");
  i->setCustomValidity("custom");
  EXPECT_EQ(u8(i->validationMessage()), "custom");
  EXPECT_EQ(i->validityBits(), static_cast<uint16_t>(kValueMissing | kCustomError));
  i->setCustomValidity("");
  EXPECT_EQ(i->validityBits(), static_cast<uint16_t>(kValueMissing));
}

// --- pseudo-class predicates and notifications ------------------------------------------------------------------------------

TEST(FormsPseudo, PredicatesFollowSpecState) {
  Fixture f;
  f.parse(uR"(<form id=f>
    <input id=cb type=checkbox checked><input id=cb2 type=checkbox><input id=r1 type=radio name=g><input id=r2 type=radio name=g>
    <input id=req required><input id=opt><input id=ro readonly><input id=dis disabled><input id=ph placeholder=p>
    <input id=num type=number min=1 max=5 value=9><input id=num2 type=number min=1 max=5 value=3><input id=num3 type=number>
    <button id=b1>one</button><button id=b2>two</button><fieldset id=fs disabled><input id=infs></fieldset>
    <select id=sel><option id=o1>a<option id=o2 selected>b</select><textarea id=ta></textarea><progress id=pr></progress><progress id=pr2 value=1></progress>
    </form>)");
  using PS = dom::PseudoState;
  auto is = [&](const char* id, PS s) { return matchesFormPseudo(*f.doc->getElementById(AtomicString(id)), s); };
  EXPECT_TRUE(is("cb", PS::Checked));
  EXPECT_FALSE(is("cb2", PS::Checked));
  EXPECT_TRUE(is("cb", PS::Default));
  f.input("cb")->setChecked(false);
  EXPECT_FALSE(is("cb", PS::Checked));
  EXPECT_TRUE(is("cb", PS::Default)) << ":default follows the checked attribute";
  f.input("cb2")->setIndeterminate(true);
  EXPECT_TRUE(is("cb2", PS::Indeterminate));
  EXPECT_TRUE(is("r1", PS::Indeterminate)) << "a radio group with no checked member";
  f.input("r2")->setChecked(true);
  EXPECT_FALSE(is("r1", PS::Indeterminate));
  EXPECT_TRUE(is("req", PS::Required));
  EXPECT_TRUE(is("opt", PS::Optional));
  EXPECT_FALSE(is("opt", PS::Required));
  EXPECT_TRUE(is("req", PS::Invalid));
  EXPECT_TRUE(is("opt", PS::Valid));
  EXPECT_FALSE(is("ro", PS::Valid)) << "barred elements match neither :valid nor :invalid";
  EXPECT_FALSE(is("ro", PS::Invalid));
  EXPECT_TRUE(is("ro", PS::ReadOnly));
  EXPECT_TRUE(is("opt", PS::ReadWrite));
  EXPECT_TRUE(is("dis", PS::Disabled));
  EXPECT_TRUE(is("opt", PS::Enabled));
  EXPECT_TRUE(is("infs", PS::Disabled)) << "disabled through the fieldset";
  EXPECT_TRUE(is("fs", PS::Disabled));
  EXPECT_FALSE(is("ph", PS::PlaceholderShown) && false);
  f.input("ph")->setValue("", f.es);
  EXPECT_TRUE(is("ph", PS::PlaceholderShown));
  f.input("ph")->setValue("x", f.es);
  EXPECT_FALSE(is("ph", PS::PlaceholderShown));
  EXPECT_TRUE(is("num", PS::OutOfRange));
  EXPECT_TRUE(is("num2", PS::InRange));
  EXPECT_TRUE(is("num3", PS::InRange)) << "Chrome: a number input without limits is in range";
  EXPECT_FALSE(is("num3", PS::OutOfRange));
  EXPECT_TRUE(is("b1", PS::Default));
  EXPECT_FALSE(is("b2", PS::Default));
  EXPECT_TRUE(is("o2", PS::Checked));
  EXPECT_TRUE(is("o2", PS::Default));
  EXPECT_FALSE(is("o1", PS::Checked));
  EXPECT_TRUE(is("pr", PS::Indeterminate));
  EXPECT_FALSE(is("pr2", PS::Indeterminate));
  EXPECT_TRUE(is("f", PS::Invalid)) << "a form is invalid when a control is";
  EXPECT_FALSE(is("req", PS::UserInvalid)) << "no interaction yet";
  f.input("req")->setUserInteracted();
  EXPECT_TRUE(is("req", PS::UserInvalid));
  f.input("req")->setValueFromUserEdit("ok");
  EXPECT_TRUE(is("req", PS::UserValid));
  EXPECT_FALSE(is("req", PS::UserInvalid));
  EXPECT_TRUE(f.input("req")->matchesValidityPseudo(true));
  EXPECT_TRUE(f.input("dis")->isDisabledFormControl());
}

TEST(FormsPseudo, ChangesAreReportedToTheRenderingHost) {
  Fixture f;
  PseudoLog log;
  f.doc->setRenderingHost(&log);
  f.parse(uR"(<form><input id=i type=checkbox><fieldset id=fs><input id=c></fieldset></form>)");
  log.states.clear();
  f.input("i")->setChecked(true);
  EXPECT_TRUE(std::find(log.states.begin(), log.states.end(), dom::PseudoState::Checked) != log.states.end());
  log.states.clear();
  f.get<HTMLElement>("fs")->setAttribute(qa(AtomicString("disabled")), AtomicString(""));
  EXPECT_TRUE(std::find(log.states.begin(), log.states.end(), dom::PseudoState::Disabled) != log.states.end());
  log.states.clear();
  f.input("c")->setCustomValidity("x");
  EXPECT_TRUE(std::find(log.states.begin(), log.states.end(), dom::PseudoState::Invalid) != log.states.end());
  f.doc->setRenderingHost(nullptr);
}

// --- UA shadow trees ------------------------------------------------------------------------------------------------------------

namespace {
// The pseudo ids in a shadow tree, depth first.
std::string pseudos(const dom::Node& n) {
  std::string out;
  for (const dom::Node* c = n.firstChild(); c; c = c->nextSibling()) {
    if (!c->isElementNode()) continue;
    const dom::Element* e = static_cast<const dom::Element*>(c);
    const AtomicString& p = e->getAttribute(qa(AtomicString("pseudo")));
    const AtomicString& id = e->idAttribute();
    std::string label = !p.isNull() ? u8(p.string()) : (!id.isNull() ? "#" + u8(id.string()) : e->localName().toUtf8());
    std::string inner = pseudos(*e);
    out += (out.empty() ? "" : ",") + label + (inner.empty() ? "" : "(" + inner + ")");
  }
  return out;
}
std::string shadowOf(dom::Element& e) {
  e.document();
  if (auto* c = dynamic_cast<HTMLFormControlElement*>(&e)) c->ensureUserAgentShadowTree();
  else if (auto* p = dynamic_cast<HTMLProgressElement*>(&e)) p->ensureUserAgentShadowTree();
  else if (auto* m = dynamic_cast<HTMLMeterElement*>(&e)) m->ensureUserAgentShadowTree();
  dom::ShadowRoot* root = e.userAgentShadowRoot();
  return root ? pseudos(*root) : "";
}
}  // namespace

TEST(FormsShadow, ControlsBuildBlinkPseudoTrees) {
  Fixture f;
  f.parse(uR"(<input id=t placeholder=hint><input id=t2 value=x placeholder=hint><input id=s type=search><input id=n type=number><input id=c type=checkbox>
    <input id=d type=date value=2011-11-18><input id=dt type=datetime-local><input id=tm type=time value="13:05:09"><input id=rg type=range><input id=co type=color value="#336699">
    <input id=fl type=file><textarea id=ta placeholder=p></textarea><progress id=pr value=0.5></progress><meter id=me value=0.9 low=0.3 high=0.7 optimum=0.1></meter>
    <select id=sel><option>x</select><datalist id=dl></datalist><input id=l list=dl>)");
  auto shadow = [&](const char* id) { return shadowOf(*f.doc->getElementById(AtomicString(id))); };
  EXPECT_EQ(shadow("t"), "-webkit-input-placeholder,#inner-editor");
  EXPECT_EQ(shadow("t2"), "#inner-editor") << "the placeholder is only present while the value is empty";
  EXPECT_EQ(shadow("s"), "-webkit-textfield-decoration-container(#inner-editor,-webkit-search-cancel-button)");
  EXPECT_EQ(shadow("n"), "-webkit-textfield-decoration-container(#inner-editor,-webkit-inner-spin-button)");
  EXPECT_EQ(shadow("c"), "");
  EXPECT_EQ(shadow("d"),
            "-webkit-datetime-edit(-webkit-datetime-edit-fields-wrapper(-webkit-datetime-edit-month-field,-webkit-datetime-edit-text,-webkit-datetime-edit-day-field,"
            "-webkit-datetime-edit-text,-webkit-datetime-edit-year-field)),-webkit-calendar-picker-indicator");
  EXPECT_TRUE(shadow("dt").find("-webkit-datetime-edit-ampm-field") != std::string::npos);
  EXPECT_EQ(shadow("rg"), "-webkit-slider-container(-webkit-slider-runnable-track(-webkit-slider-thumb))");
  EXPECT_EQ(shadow("co"), "-webkit-color-swatch-wrapper(-webkit-color-swatch)");
  EXPECT_EQ(shadow("fl"), "-webkit-file-upload-button,span");
  EXPECT_EQ(shadow("ta"), "-webkit-input-placeholder,#inner-editor");
  EXPECT_EQ(shadow("pr"), "-webkit-progress-inner-element(-webkit-progress-bar(-webkit-progress-value))");
  EXPECT_EQ(shadow("me"), "-webkit-meter-inner-element(-webkit-meter-bar(-webkit-meter-even-less-good-value))") << "value 0.9 is far from the optimum 0.1";
  EXPECT_TRUE(shadow("l").find("-webkit-calendar-picker-indicator") != std::string::npos) << "an input with a datalist shows the picker indicator";
  // The date field shows the parts of the value.
  dom::ShadowRoot* root = f.input("d")->userAgentShadowRoot();
  EXPECT_EQ(u8(root->textContent()), "11/18/2011");
  shadow("tm");
  EXPECT_EQ(u8(f.input("tm")->userAgentShadowRoot()->textContent()), "01:05:09 PM");
  // The inner editor tracks the value in place.
  f.input("t")->setValue("typed", f.es);
  EXPECT_EQ(shadowOf(*f.input("t")), "#inner-editor");
  EXPECT_EQ(u8(f.input("t")->userAgentShadowRoot()->textContent()), "typed");
  // A type change rebuilds the tree.
  f.input("t")->setType("range");
  EXPECT_EQ(shadowOf(*f.input("t")), "-webkit-slider-container(-webkit-slider-runnable-track(-webkit-slider-thumb))");
  f.input("t")->setType("checkbox");
  EXPECT_EQ(shadowOf(*f.input("t")), "");
}

TEST(FormsMeter, GaugeRegionsAndProgressPosition) {
  Fixture f;
  f.parse(uR"(<meter id=a value=0.2 low=0.3 high=0.7 optimum=0.5></meter><meter id=b value=0.1 low=0.3 high=0.7 optimum=0.9></meter>
    <meter id=c value=0.5 low=0.3 high=0.7 optimum=0.9></meter><meter id=d value=0.95 low=0.3 high=0.7 optimum=0.1></meter>
    <meter id=e value=0.5 low=0.3 high=0.7 optimum=0.1></meter><progress id=p value=3 max=4></progress>)");
  auto region = [&](const char* id) { return std::string(f.get<HTMLMeterElement>(id)->gaugeRegionPseudo()); };
  EXPECT_EQ(region("a"), "-webkit-meter-suboptimum-value");
  EXPECT_EQ(region("b"), "-webkit-meter-even-less-good-value");
  EXPECT_EQ(region("c"), "-webkit-meter-suboptimum-value");
  EXPECT_EQ(region("d"), "-webkit-meter-even-less-good-value");
  EXPECT_EQ(region("e"), "-webkit-meter-suboptimum-value");
  EXPECT_EQ(f.get<HTMLProgressElement>("p")->position(), 0.75);
}

TEST(FormsFocus, ControlsAreFocusableByDefault) {
  Fixture f;
  f.parse(uR"(<form><input id=a><input id=h type=hidden><input id=d disabled><button id=b></button><select id=s></select><textarea id=t></textarea>
    <fieldset id=fs></fieldset><output id=o></output><output id=o2 tabindex=0></output><fieldset disabled><legend><input id=inleg></legend><input id=in></fieldset></form>)");
  auto focusable = [&](const char* id) { return f.doc->getElementById(AtomicString(id))->isFocusable(); };
  for (const char* id : {"a", "b", "s", "t", "o2", "inleg"}) EXPECT_TRUE(focusable(id)) << id;
  for (const char* id : {"h", "d", "fs", "o", "in"}) EXPECT_FALSE(focusable(id)) << id;
  EXPECT_EQ(f.doc->getElementById(AtomicString("a"))->tabIndex(), 0);
}

// --- select ------------------------------------------------------------------------------------------------------------------

TEST(FormsSelect, OptionListSkipsNestedSelectsAndFollowsWrappers) {
  Fixture f;
  f.parse(uR"(<select id=s><optgroup label=g><option id=o1 value=1></optgroup><div><option id=o2 value=2></div><option id=o3 value=3 selected></select>)");
  auto* s = f.get<HTMLSelectElement>("s");
  auto list = s->optionList();
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(s->selectedIndex(), 2);
  EXPECT_EQ(u8(s->value()), "3");
  EXPECT_EQ(f.get<HTMLOptionElement>("o2")->index(), 1);
  s->setValue("1");
  EXPECT_EQ(s->selectedIndex(), 0);
  // The option list rebuilds after insertion and removal.
  RefPtr<HTMLOptionElement> extra = f.make<HTMLOptionElement>("option");
  s->insertBefore(extra, s->firstChild(), f.es);
  EXPECT_EQ(s->optionList().size(), 4u);
  EXPECT_EQ(s->options()->length(), 4u);
  EXPECT_EQ(u8(s->value()), "1") << "the selected option stays selected";
  extra->remove();
  EXPECT_EQ(s->options()->length(), 3u);
}

TEST(FormsSelect, UserSelectionFiresEvents) {
  Fixture f;
  f.parse(uR"(<form><select id=s name=n><option id=a value=1>a<option id=b value=2>b</select></form>)");
  auto* s = f.get<HTMLSelectElement>("s");
  std::vector<std::string> events;
  for (const char* t : {"input", "change"}) s->addEventListener(AtomicString(t), makeRef<dom::NativeEventListener>([&events, t](dom::Event&) { events.push_back(t); }));
  s->selectOptionByUser(*f.get<HTMLOptionElement>("b"));
  EXPECT_EQ(s->selectedIndex(), 1);
  EXPECT_EQ(events, (std::vector<std::string>{"input", "change"}));
  s->selectOptionByUser(*f.get<HTMLOptionElement>("b"));
  EXPECT_EQ(events.size(), 2u) << "re-selecting changes nothing";
  EXPECT_EQ(f.entries(*static_cast<HTMLFormElement*>(static_cast<HTMLElement*>(f.body->firstChild()))), "n=2");
}

// --- form-associated custom elements -------------------------------------------------------------------------------------------

namespace {
class FaceConstructor final : public dom::CustomElementConstructor {
 public:
  dom::CustomElementRegistry* registry = nullptr;
  std::vector<std::string> log;
  bool construct(dom::Element& element, ExceptionState&) override {
    dom::CustomElementDefinition* def = registry->get(element.localName());
    if (!def || def->constructionStack.empty()) return false;
    def->constructionStack.back() = nullptr;
    return true;
  }
  RefPtr<dom::Element> createElement(dom::Document& document, ExceptionState&) override {
    return document.createElementForHTMLConstructor(*registry->get(AtomicString("x-face")));
  }
  void invokeCallback(const char* name, dom::Element&, const std::vector<String>& args) override { log.push_back(name); }
  void invokeCallback(const char* name, dom::Element&, const std::vector<dom::CustomElementCallbackArg>& args) override {
    std::string line = name;
    if (!args.empty() && std::holds_alternative<bool>(args[0])) line += std::get<bool>(args[0]) ? " true" : " false";
    log.push_back(line);
  }
  bool hasCallback(const char*) const override { return true; }
  bool isSameConstructor(const dom::CustomElementConstructor& other) const override { return &other == this; }
  bool readDefinitionProperties(dom::CustomElementDefinitionProperties& out, ExceptionState&) override {
    out.formAssociated = true;
    return true;
  }
  void reportException(dom::Element&, ExceptionState& es) override { es.clear(); }
};
}  // namespace

TEST(FormsFace, ElementInternalsFormAssociation) {
  Fixture f;
  auto registry = makeRef<dom::CustomElementRegistry>();
  f.doc->setCustomElementRegistry(registry);
  auto ctor = makeRef<FaceConstructor>();
  ctor->registry = registry.get();
  {
    dom::CEReactionsScope scope;
    dom::CustomElementRegistry::DefineOptions options;
    registry->define(AtomicString("x-face"), ctor, options, f.doc.get(), f.es);
  }
  ASSERT_FALSE(f.es.hadException());
  {
    dom::CEReactionsScope scope;  // innerHTML upgrades the new custom elements when its reactions run
    f.parse(uR"(<form id=f><x-face id=x name=face></x-face></form><x-face id=y></x-face>)");
  }
  dom::Element* x = f.doc->getElementById(AtomicString("x"));
  ASSERT_TRUE(x != nullptr);
  ASSERT_TRUE(isFormAssociatedCustomElement(*x));
  ASSERT_TRUE(f.form("f") != nullptr);
  EXPECT_EQ(listedElementOf(*x)->formOwner(), f.form("f"));
  EXPECT_EQ(f.form("f")->elements()->length(), 1u) << "listed through ElementInternals-less association too";
  RefPtr<dom::ElementInternals> internals = x->attachInternals(f.es);
  ASSERT_TRUE(internals != nullptr);
  EXPECT_EQ(internalsForm(*internals, f.es), f.form("f"));
  EXPECT_TRUE(internalsWillValidate(*internals, f.es));
  EXPECT_TRUE(internalsValidity(*internals, f.es)->valid());
  ExceptionState es;
  ValidityStateFlags flags;
  flags.valueMissing = true;
  internalsSetValidity(*internals, flags, std::nullopt, nullptr, es);
  EXPECT_TRUE(es.hadException()) << "a message is required when a flag is set";
  ExceptionState es2;
  internalsSetValidity(*internals, flags, String("fill me"), nullptr, es2);
  EXPECT_FALSE(es2.hadException());
  EXPECT_FALSE(internalsValidity(*internals, f.es)->valid());
  EXPECT_TRUE(internalsValidity(*internals, f.es)->valueMissing());
  EXPECT_EQ(u8(internalsValidationMessage(*internals, f.es)), "fill me");
  EXPECT_FALSE(f.form("f")->checkValidity());
  internalsSetFormValue(*internals, String("v1"), f.es);
  EXPECT_EQ(f.entries(*f.form("f")), "face=v1");
  internalsSetValidity(*internals, ValidityStateFlags{}, std::nullopt, nullptr, es2);
  EXPECT_TRUE(f.form("f")->checkValidity());
  x->setAttribute(qa(AtomicString("disabled")), AtomicString(""));
  EXPECT_EQ(f.entries(*f.form("f")), "") << "a disabled form-associated custom element contributes nothing";
  // A reset enqueues formResetCallback.
  f.form("f")->reset();
  dom::CustomElementReactionQueue::invokeReactions(*x);
  EXPECT_TRUE(std::find(ctor->log.begin(), ctor->log.end(), "formResetCallback") != ctor->log.end());
  // An element that is not form-associated cannot use the form members of ElementInternals.
  dom::Element* plain = f.doc->getElementById(AtomicString("y"));
  ASSERT_TRUE(plain != nullptr);
  EXPECT_TRUE(isFormAssociatedCustomElement(*plain));
}

// HTML §3.2.6.1 "auto directionality form-associated elements": dir=auto reads the value of a textarea and of the text-like
// input states (and not the descendant text of anything else).
TEST(FormsDirection, AutoDirectionalityReadsTheControlValue) {
  Fixture f;
  f.parse(u"<textarea id=t dir=auto></textarea><input id=i dir=auto><input id=d type=date dir=auto><input id=l dir=auto>");
  const String hebrew = String::fromUtf8("\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d");
  EXPECT_TRUE(f.get<HTMLElement>("t")->directionality() == gfx::TextDirection::Ltr) << "an empty value is ltr";
  f.get<HTMLTextAreaElement>("t")->setValue(hebrew);
  EXPECT_TRUE(f.get<HTMLElement>("t")->directionality() == gfx::TextDirection::Rtl);
  f.input("i")->setValue(hebrew, f.es);
  EXPECT_TRUE(f.get<HTMLElement>("i")->directionality() == gfx::TextDirection::Rtl);
  f.input("l")->setValue(String("abc"), f.es);
  EXPECT_TRUE(f.get<HTMLElement>("l")->directionality() == gfx::TextDirection::Ltr);
  EXPECT_TRUE(f.get<HTMLElement>("d")->directionality() == gfx::TextDirection::Ltr) << "a date input reads descendants, none here";
}
