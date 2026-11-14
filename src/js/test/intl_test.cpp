// js_unit: the en-US ECMA-402 subset (src/js/intl, js-intl package):
// the Chrome probe (tests/probes/js-intl/intl.js against intl.chrome.json,
// >= 97% identical), targeted checks of each service, garbage collection of
// the cached bound functions, and truncation/corruption sweeps over options,
// language tags, time zones and number strings (untrusted input never
// crashes).
#if CPP_HTML_ENABLE_JS

#include <pthread.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>

#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "dom/execution_context.h"
#include "dom/timers.h"
#include "framework/test.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "loader/resource_loader.h"
#include "url/url.h"

using namespace web;
using namespace web::js;

namespace {

void runOnEngineThread(const std::function<void()>& fn) {
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 64u << 20);
  pthread_t thread;
  auto body = [](void* p) -> void* {
    (*static_cast<const std::function<void()>*>(p))();
    return nullptr;
  };
  pthread_create(&thread, &attr, body, const_cast<std::function<void()>*>(&fn));
  pthread_join(thread, nullptr);
  pthread_attr_destroy(&attr);
}

class IntlTestGlobal final : public RefCounted<IntlTestGlobal>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();
};

class IntlTestContext final : public dom::ExecutionContext {
 public:
  explicit IntlTestContext(EventLoop& loop)
      : loop_(loop), fetcher_(loop), url_(url::URL::parse(std::string_view("file:///test/intl.html"))), timers_(*this) {}
  EventLoop& eventLoop() override { return loop_; }
  TaskGroup& taskGroup() override { return group_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  const url::URL& url() const override { return url_; }
  const url::URL& baseURL() const override { return url_; }
  const std::string& origin() const override { return origin_; }
  const std::string& storageKey() const override { return origin_; }
  bool isSecureContext() const override { return true; }
  bool isWindowContext() const override { return true; }
  dom::DOMTimerManager& timers() override { return timers_; }
  void reportException(const String& message, const url::URL&, int, int) override {
    std::fprintf(stderr, "[intl] uncaught: %s\n", message.toUtf8().c_str());
  }
  dom::Document* responsibleDocument() override { return nullptr; }

 private:
  EventLoop& loop_;
  TaskGroup group_;
  loader::ResourceFetcher fetcher_;
  url::URL url_;
  std::string origin_ = "null";
  dom::DOMTimerManager timers_;
};

struct Env {
  EventLoop loop;
  IntlTestContext context{loop};
  RefPtr<IntlTestGlobal> window = makeRef<IntlTestGlobal>();
  Runtime runtime{loop};
  std::unique_ptr<Realm> realm =
      std::make_unique<Realm>(runtime, Realm::GlobalKind::Window, *window, static_cast<dom::ExecutionContext&>(context));

  // Evaluates `source` and returns String(completion value), or
  // "THROW <name>" when it throws.
  std::string eval(const std::string& source) {
    std::string wrapped = "(() => { try { return String((() => " + source +
                          ")()); } catch (e) { return 'THROW ' + (e && e.name); } })()";
    ClassicScriptResult r = evaluateClassicScript(*realm, String::fromUtf8(wrapped), context.url(), 1);
    if (!r.ok) return "<exception>";
    return toUtf8ForDisplay(js::context(*realm), raw(r.value));
  }
  ~Env() {
    realm.reset();
    runtime.shutdown();  // CHECKs zero wrappers and zero QuickJS objects
  }
};

std::string readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

#define EXPECT_JS(env, expr, expected) EXPECT_EQ((env).eval(expr), std::string(expected))

}  // namespace

// The Chrome probe: every case of tests/probes/js-intl/intl.js runs in our
// engine and is compared with Chrome's capture (WORKPLAN js-intl: >= 97%).
TEST(JsIntl, ChromeProbe) {
  runOnEngineThread([] {
    std::string dir = std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/js-intl/";
    std::string probe = readFile(dir + "intl.js");
    std::string reference = readFile(dir + "intl.chrome.json");
    ASSERT_TRUE(!probe.empty() && !reference.empty());
    Env env;
    std::string script = "(function () { const ref = " + reference + ";\nconst ours = (function () {\n" + probe +
                         "\n})();\nlet pass = 0, total = 0; const miss = [];\n"
                         "for (const k of Object.keys(ref)) { ++total; if (ours[k] === ref[k]) ++pass; else "
                         "miss.push(k + '\\n    ours:   ' + JSON.stringify(ours[k]) + '\\n    chrome: ' + "
                         "JSON.stringify(ref[k])); }\n"
                         "return pass + ' ' + total + '\\n' + miss.join('\\n'); })()";
    ClassicScriptResult r = evaluateClassicScript(*env.realm, String::fromUtf8(script), env.context.url(), 1);
    ASSERT_TRUE(r.ok);
    std::string out = toUtf8ForDisplay(js::context(*env.realm), raw(r.value));
    int pass = 0, total = 0;
    std::sscanf(out.c_str(), "%d %d", &pass, &total);
    std::fprintf(stderr, "[js_unit] intl probe: %d / %d cases match Chrome (%.1f%%)\n", pass, total,
                 total ? 100.0 * pass / total : 0.0);
    size_t nl = out.find('\n');
    if (nl != std::string::npos && nl + 1 < out.size()) std::fprintf(stderr, "[js_unit] mismatches:\n%s\n", out.c_str() + nl + 1);
    EXPECT_TRUE(total >= 300);
    EXPECT_TRUE(pass * 100 >= total * 99);  // the achieved floor (WORKPLAN: >= 97%)
  });
}

TEST(JsIntl, NumberFormat) {
  runOnEngineThread([] {
    Env env;
    EXPECT_JS(env, "new Intl.NumberFormat('en-US').format(1234567.891)", "1,234,567.891");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {maximumFractionDigits: 2}).format(1.005)", "1.01");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {style: 'currency', currency: 'EUR'}).format(-3.5)", "-\xE2\x82\xAC" "3.50");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {notation: 'compact'}).format(999999)", "1M");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {notation: 'engineering'}).format(0.1)", "100E-3");
    EXPECT_JS(env, "new Intl.NumberFormat('en').format('123456789012345678901234567890')",
              "123,456,789,012,345,678,901,234,567,890");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {maximumFractionDigits: 0, roundingMode: 'halfEven'}).format(2.5)", "2");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {style: 'unit', unit: 'liter-per-kilometer'}).format(3)", "3 L/km");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {style: 'unit', unit: 'megabyte', unitDisplay: 'long'}).format(1)",
              "1 megabyte");
    EXPECT_JS(env, "JSON.stringify(new Intl.NumberFormat('en-US').formatToParts(12345.6).map(p => p.type))",
              "[\"integer\",\"group\",\"integer\",\"decimal\",\"fraction\"]");
    EXPECT_JS(env, "new Intl.NumberFormat('de-DE').resolvedOptions().locale", "en-US");  // other locales -> en-US
    EXPECT_JS(env, "new Intl.NumberFormat('en', {style: 'currency', currency: 'USD'}).formatRange(-5, -3)",
              "-$5.00\xE2\x80\x93" "3.00");
    EXPECT_JS(env, "(1e21).toLocaleString('en', {notation: 'scientific'})", "1E21");
    EXPECT_JS(env, "new Intl.NumberFormat('en', {minimumSignificantDigits: 3}).format(0)", "0.00");
  });
}

TEST(JsIntl, DateTimeFormat) {
  runOnEngineThread([] {
    Env env;
    const char* d = "Date.UTC(2024, 1, 29, 23, 5, 7)";
    EXPECT_JS(env, std::string("new Intl.DateTimeFormat('en-US', {timeZone: 'UTC'}).format(") + d + ")", "2/29/2024");
    EXPECT_JS(env, std::string("new Intl.DateTimeFormat('en', {timeZone: 'UTC', dateStyle: 'full', timeStyle: 'short'}).format(") + d + ")",
              "Thursday, February 29, 2024 at 11:05 PM");
    EXPECT_JS(env, std::string("new Intl.DateTimeFormat('en', {timeZone: 'Asia/Kolkata', hour: 'numeric', minute: '2-digit'}).format(") + d + ")",
              "4:35 AM");
    EXPECT_JS(env, std::string("new Intl.DateTimeFormat('en', {timeZone: 'America/New_York', timeZoneName: 'short', hour: 'numeric'}).format(") + d + ")",
              "6 PM EST");
    // Past the last TZif transition the POSIX footer rule applies.
    EXPECT_JS(env, "new Intl.DateTimeFormat('en', {timeZone: 'America/New_York', timeZoneName: 'short', hour: 'numeric'}).format(Date.UTC(2090, 6, 1, 12))",
              "8 AM EDT");
    EXPECT_JS(env, "new Intl.DateTimeFormat('en', {timeZone: 'Australia/Sydney', timeZoneName: 'shortOffset', hour: 'numeric'}).format(Date.UTC(2091, 0, 1, 12))",
              "11 PM GMT+11");
    EXPECT_JS(env, "typeof Intl.DateTimeFormat().resolvedOptions().timeZone", "string");
    EXPECT_JS(env, "new Intl.DateTimeFormat('en', {timeZone: 'UTC', month: 'long', day: 'numeric'}).formatRange(Date.UTC(2024,0,30), Date.UTC(2024,1,2))",
              "January 30 \xE2\x80\x93 February 2");
    EXPECT_JS(env, "new Date(NaN).toLocaleDateString()", "Invalid Date");
    EXPECT_JS(env, "new Intl.DateTimeFormat('en', {timeZone: 'Nowhere/City'})", "THROW RangeError");
    EXPECT_JS(env, "new Intl.DateTimeFormat('en', {timeZone: '../../etc/passwd'})", "THROW RangeError");
  });
}

TEST(JsIntl, DateUsesTheVirtualClock) {
  runOnEngineThread([] {
    Env env;
    // format() without a date formats Date.now(), which follows the
    // runtime's (virtual) wall clock.
    EXPECT_JS(env, "new Intl.DateTimeFormat('en', {timeZone: 'UTC', year: 'numeric'}).format() === "
                   "new Intl.DateTimeFormat('en', {timeZone: 'UTC', year: 'numeric'}).format(Date.now())",
              "true");
  });
}

TEST(JsIntl, CollatorSegmenterAndOthers) {
  runOnEngineThread([] {
    Env env;
    EXPECT_JS(env, "['b', 'A', 'a', '\\u00e1', 'B'].sort(new Intl.Collator('en').compare).join('')", "aA\xC3\xA1" "bB");
    EXPECT_JS(env, "['x10', 'x9', 'x1'].sort(new Intl.Collator('en', {numeric: true}).compare).join()", "x1,x9,x10");
    EXPECT_JS(env, "'\\u00e9'.localeCompare('e\\u0301')", "0");
    EXPECT_JS(env, "'a'.localeCompare('\\u00e4', 'en', {sensitivity: 'base'})", "0");
    EXPECT_JS(env, "[...new Intl.Segmenter('en', {granularity: 'word'}).segment('Hi, you')].filter(s => s.isWordLike).map(s => s.segment).join('|')",
              "Hi|you");
    EXPECT_JS(env, "[...new Intl.Segmenter().segment('e\\u0301\\ud83d\\udc4d\\ud83c\\udffd')].length", "2");
    EXPECT_JS(env, "new Intl.ListFormat('en', {type: 'disjunction'}).format(['x', 'y', 'z'])", "x, y, or z");
    EXPECT_JS(env, "new Intl.RelativeTimeFormat('en', {numeric: 'auto'}).format(1, 'week')", "next week");
    EXPECT_JS(env, "new Intl.PluralRules('en', {type: 'ordinal'}).select(23)", "few");
    EXPECT_JS(env, "new Intl.DisplayNames(['en'], {type: 'currency'}).of('JPY')", "Japanese Yen");
    EXPECT_JS(env, "new Intl.Locale('zh-TW').maximize().toString()", "zh-Hant-TW");
    EXPECT_JS(env, "Intl.getCanonicalLocales('EN-gb')[0]", "en-GB");
    EXPECT_JS(env, "'i'.toLocaleUpperCase('tr')", "\xC4\xB0");
  });
}

// The bound format/compare functions reference their instance (a cycle the
// GC must collect); Env's destructor CHECKs that no QuickJS object leaks.
TEST(JsIntl, BoundFunctionsAreCollected) {
  runOnEngineThread([] {
    Env env;
    EXPECT_JS(env, "{ for (let i = 0; i < 200; ++i) { const nf = new Intl.NumberFormat(); nf.format(i); "
                   "new Intl.Collator().compare('a', 'b'); new Intl.DateTimeFormat('en', {timeZone: 'UTC'}).format(0); "
                   "[...new Intl.Segmenter().segment('ab')]; } return 'ok'; }",
              "ok");
    env.runtime.runGC();
  });
}

// Truncation and corruption sweeps: hostile tags, options, zones and
// numbers throw or format, never crash (WORKPLAN §0 rule 8).
TEST(JsIntl, HostileInputSweeps) {
  runOnEngineThread([] {
    Env env;
    std::string sweep = R"JS({
      const tags = ['en-US-u-ca-gregory-hc-h23-nu-latn', 'zh-Hant-TW-x-priv', 'de-DE-1996-u-co-phonebk', 'sr-Latn-RS-t-en-h0-hybrid'];
      const pieces = [];
      for (const t of tags) for (let i = 0; i <= t.length; ++i) { pieces.push(t.slice(0, i)); pieces.push(t.slice(i)); pieces.push(t.slice(0, i) + '\u0000-' + t.slice(i)); }
      let n = 0;
      for (const p of pieces) {
        for (const f of [() => Intl.getCanonicalLocales(p), () => new Intl.Locale(p).maximize().minimize().toString(),
                         () => new Intl.NumberFormat(p).format(1), () => new Intl.DisplayNames('en', {type: 'language'}).of(p),
                         () => new Intl.DateTimeFormat('en', {timeZone: p}).format(0)]) {
          try { f(); } catch (e) { if (!(e instanceof RangeError) && !(e instanceof TypeError)) throw e; }
          ++n;
        }
      }
      const values = [0, -0, NaN, Infinity, -Infinity, 1e308, -5e-324, 2 ** 53, '1e400', '-1e-400', '0x', '1e', '.', '+-1',
                      '1'.repeat(400), '9'.repeat(30) + '.5', 123n ** 20n, -(10n ** 50n), undefined, null, true, {}, [], 'abc'];
      const optionSets = [{}, {style: 'percent'}, {style: 'currency', currency: 'XXX'}, {notation: 'compact', compactDisplay: 'long'},
        {notation: 'scientific', maximumSignificantDigits: 1}, {notation: 'engineering', minimumFractionDigits: 100},
        {roundingIncrement: 5000, maximumFractionDigits: 3, minimumFractionDigits: 3}, {roundingMode: 'halfEven', roundingPriority: 'lessPrecision', maximumSignificantDigits: 1, maximumFractionDigits: 0},
        {style: 'unit', unit: 'petabyte-per-nanosecond', unitDisplay: 'long'}, {signDisplay: 'negative', useGrouping: 'min2'}];
      for (const o of optionSets) {
        const nf = new Intl.NumberFormat('en', o);
        for (const v of values) for (const w of values.slice(0, 8)) {
          try { nf.format(v); nf.formatToParts(v); nf.formatRange(v, w); } catch (e) { if (!(e instanceof RangeError) && !(e instanceof TypeError) && !(e instanceof SyntaxError)) throw e; }
          ++n;
        }
      }
      const dateOptions = ['weekday', 'era', 'year', 'month', 'day', 'dayPeriod', 'hour', 'minute', 'second', 'timeZoneName'];
      const widths = {weekday: ['narrow', 'long'], era: ['short', 'long'], year: ['2-digit'], month: ['narrow', '2-digit'], day: ['2-digit'],
                      dayPeriod: ['narrow'], hour: ['2-digit'], minute: ['numeric'], second: ['2-digit'], timeZoneName: ['longGeneric', 'shortOffset']};
      for (let mask = 1; mask < (1 << dateOptions.length); mask += 7) {
        const o = {timeZone: ['UTC', 'America/Los_Angeles', '+13:45', 'Pacific/Chatham'][mask % 4], hourCycle: ['h11', 'h12', 'h23', 'h24'][mask % 4], fractionalSecondDigits: mask % 3 ? undefined : 2};
        dateOptions.forEach((k, i) => { if (mask & (1 << i)) o[k] = widths[k][mask % widths[k].length]; });
        const df = new Intl.DateTimeFormat('en', o);
        for (const t of [0, -8.64e15, 8.64e15, -62198755200000, 1e12, 1709247600000]) {
          df.format(t); df.formatToParts(t); df.formatRange(t, t);
          try { df.formatRange(t, t + 3.6e6 * mask); } catch (e) { if (!(e instanceof RangeError)) throw e; }
        }
        df.resolvedOptions();
        ++n;
      }
      return n > 3000 ? 'ok' : 'few ' + n;
    })JS";
    EXPECT_EQ(env.eval(sweep), std::string("ok"));
  });
}

#endif  // CPP_HTML_ENABLE_JS
