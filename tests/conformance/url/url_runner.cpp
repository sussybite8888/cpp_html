// WHATWG URL conformance runner.
//
//   url_runner <whatwg-dir> [--min-pass N] [--min-pass-file F] [--suite name]... [--verbose]
//
// <whatwg-dir> is third_party/whatwg. Four suites, each printed as
// "url-<suite>: <pass>/<total> (<pct>%)", then "url: <pass>/<total> (<pct>%)":
//
//   urltestdata  urltestdata.json: parse input against base (URL §4.4 basic URL
//                parser), compare href/origin/protocol/username/password/host/
//                hostname/port/pathname/search/hash, or require failure.
//   setters      setters_tests.json: parse href, invoke the attribute setter
//                (URL §6.2 API setters = basic URL parser with state override),
//                compare the expected getters.
//   toascii      toascii.json, as web-platform-tests runs it: the host parser (URL §3.5,
//                which wraps unicode::domainToASCII with beStrict = false and adds the
//                forbidden-domain-code-point and IPv4 steps) over "https://<input>/x";
//                a null output means the URL must fail to parse.
//   idna         IdnaTestV2.json: the same over the UTS #46 conformance data filtered by
//                the WPT tooling (std3 / bidi / ipv4-like cases excluded).
//
// --min-pass-file reads tests/conformance/url/threshold.txt: one "<suite> >= pct"
// line per suite (framework/threshold.h); a missing key is a usage error (exit 2).
// Exit 1 when any selected suite is below its threshold (or below --min-pass).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "base/string.h"
#include "framework/threshold.h"
#include "unicode/idna.h"
#include "url/url.h"

using namespace web;

namespace {

struct Options {
  std::string dir;
  double minPass = -1;
  std::string minPassFile;
  std::vector<std::string> suites;
  bool verbose = false;
};

struct Tally {
  int pass = 0, total = 0;
  double pct() const { return total ? 100.0 * pass / total : 0; }
};

// JsonValue stores lone surrogates WTF-8 style (json.h); decode to UTF-16 ourselves
// so test inputs reach the URL parser unchanged.
std::u16string wtf8ToUtf16(std::string_view s) {
  std::u16string out;
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp;
    int extra;
    if (c < 0x80) { cp = c; extra = 0; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
    // base/json.cpp writes a supplementary code point whose low 11 bits look like a surrogate (U+1D800..) through
    // its WTF-8 lone-surrogate branch (base/utf.h isSurrogate() masks 0xF800): lead 0xF8..0xFF, 3 bytes, 5 bits.
    else if (c >= 0xF8) { cp = c & 0x1F; extra = 2; }
    else { cp = 0xFFFD; extra = 0; }
    ++i;
    for (int k = 0; k < extra && i < s.size(); ++k, ++i) cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>(cp));
    }
  }
  return out;
}

std::optional<JsonValue> loadJson(const std::string& dir, const char* name) {
  std::string path = joinPath(dir, name);
  auto text = readTextFile(path);
  if (!text) {
    std::fprintf(stderr, "url_runner: cannot read %s\n", path.c_str());
    return std::nullopt;
  }
  std::string err;
  auto json = JsonValue::parse(*text, &err);
  if (!json) std::fprintf(stderr, "url_runner: %s: %s\n", path.c_str(), err.c_str());
  return json;
}

// The URL interface getter named `attribute`; nullopt for an unknown attribute.
std::optional<std::string> getAttribute(const url::URL& u, const std::string& attribute) {
  if (attribute == "href") return u.href();
  if (attribute == "origin") return u.origin();
  if (attribute == "protocol") return u.protocol();
  if (attribute == "username") return u.username();
  if (attribute == "password") return u.password();
  if (attribute == "host") return u.serializeHost();
  if (attribute == "hostname") return u.hostname();
  if (attribute == "port") return u.portString();
  if (attribute == "pathname") return u.pathname();
  if (attribute == "search") return u.search();
  if (attribute == "hash") return u.hash();
  return std::nullopt;
}

bool applySetter(url::URL& u, const std::string& attribute, StringView value) {
  if (attribute == "href") return u.setHref(value);
  if (attribute == "protocol") u.setProtocol(value);
  else if (attribute == "username") u.setUsername(value);
  else if (attribute == "password") u.setPassword(value);
  else if (attribute == "host") u.setHost(value);
  else if (attribute == "hostname") u.setHostname(value);
  else if (attribute == "port") u.setPort(value);
  else if (attribute == "pathname") u.setPathname(value);
  else if (attribute == "search") u.setSearch(value);
  else if (attribute == "hash") u.setHash(value);
  else return false;
  return true;
}

Tally runUrlTestData(const Options& opts, const JsonValue& tests) {
  static const char* const kFields[] = {"href", "origin", "protocol", "username", "password",
                                        "host", "hostname", "port", "pathname", "search", "hash"};
  Tally tally;
  for (const JsonValue& test : tests.asArray()) {
    if (!test.isObject()) continue;  // comment strings
    ++tally.total;
    const std::string input = test.get("input").asString();
    std::optional<url::URL> base;
    bool baseOk = true;
    if (test.get("base").isString()) {
      base = url::URL::parse(StringView(wtf8ToUtf16(test.get("base").asString())));
      baseOk = base->isValid();
    }
    url::URL parsed = baseOk ? url::URL::parse(StringView(wtf8ToUtf16(input)), base ? &*base : nullptr) : url::URL();
    bool expectFailure = test.get("failure").asBool(false);
    std::string why;
    if (expectFailure) {
      if (parsed.isValid()) why = "expected failure, got " + parsed.href();
    } else if (!parsed.isValid()) {
      why = "expected success, parse failed";
    } else {
      for (const char* field : kFields) {
        if (!test.has(field)) continue;
        std::optional<std::string> actual = getAttribute(parsed, field);
        if (!actual || *actual != test.get(field).asString()) {
          why = std::string(field) + ": expected \"" + test.get(field).asString() + "\" got \"" + actual.value_or("?") + "\"";
          break;
        }
      }
    }
    if (why.empty()) ++tally.pass;
    else if (opts.verbose)
      std::printf("FAIL urltestdata %s (base %s): %s\n", jsonQuote(input).c_str(), test.get("base").isString() ? test.get("base").asString().c_str() : "null", why.c_str());
  }
  return tally;
}

Tally runSetters(const Options& opts, const JsonValue& root) {
  Tally tally;
  for (const auto& [attribute, cases] : root.asObject()) {
    if (attribute == "comment" || !cases.isArray()) continue;
    for (const JsonValue& test : cases.asArray()) {
      ++tally.total;
      url::URL u = url::URL::parse(StringView(wtf8ToUtf16(test.get("href").asString())));
      std::string why;
      if (!u.isValid()) {
        why = "href does not parse";
      } else {
        applySetter(u, attribute, StringView(wtf8ToUtf16(test.get("new_value").asString())));
        for (const auto& [key, expected] : test.get("expected").asObject()) {
          std::optional<std::string> actual = getAttribute(u, key);
          if (!actual || *actual != expected.asString()) {
            why = key + ": expected \"" + expected.asString() + "\" got \"" + actual.value_or("?") + "\"";
            break;
          }
        }
      }
      if (why.empty()) ++tally.pass;
      else if (opts.verbose)
        std::printf("FAIL setters %s: %s -> %s: %s\n", attribute.c_str(), test.get("href").asString().c_str(),
                    jsonQuote(test.get("new_value").asString()).c_str(), why.c_str());
    }
  }
  return tally;
}

// toascii.json and IdnaTestV2.json share one shape: {input, output: string | null}.
Tally runDomainToASCII(const Options& opts, const char* suite, const JsonValue& tests) {
  Tally tally;
  for (const JsonValue& test : tests.asArray()) {
    if (!test.isObject() || !test.has("input")) continue;
    ++tally.total;
    std::optional<std::string> actual;
    if (test.get("input").asString().empty()) {  // "https:///x" has no empty host; the empty string converts to itself
      actual = unicode::domainToASCII(String(), false);
    } else {
      url::URL parsed = url::URL::parse(StringView(wtf8ToUtf16("https://" + test.get("input").asString() + "/x")));
      if (parsed.isValid()) actual = parsed.hostname();
    }
    bool expectNull = test.get("output").isNull();
    bool ok = expectNull ? !actual.has_value() : (actual && *actual == test.get("output").asString());
    if (ok) ++tally.pass;
    else if (opts.verbose)
      std::printf("FAIL %s %s: expected %s got %s\n", suite, jsonQuote(test.get("input").asString()).c_str(),
                  expectNull ? "failure" : jsonQuote(test.get("output").asString()).c_str(),
                  actual ? jsonQuote(*actual).c_str() : "failure");
  }
  return tally;
}

}  // namespace

int main(int argc, char** argv) {
  Options opts;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--min-pass") && i + 1 < argc) opts.minPass = std::atof(argv[++i]);
    else if (!std::strcmp(argv[i], "--min-pass-file") && i + 1 < argc) opts.minPassFile = argv[++i];
    else if (!std::strcmp(argv[i], "--suite") && i + 1 < argc) opts.suites.push_back(argv[++i]);
    else if (!std::strcmp(argv[i], "--verbose")) opts.verbose = true;
    else if (argv[i][0] != '-' && opts.dir.empty()) opts.dir = argv[i];
    else {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  if (opts.dir.empty()) {
    std::fprintf(stderr, "usage: url_runner <whatwg-dir> [--min-pass N] [--min-pass-file F] [--suite urltestdata|setters|toascii|idna]... [--verbose]\n");
    return 2;
  }
  static const char* const kAll[] = {"urltestdata", "setters", "toascii", "idna"};
  if (opts.suites.empty()) opts.suites.assign(std::begin(kAll), std::end(kAll));

  int status = 0;
  Tally overall;
  for (const std::string& suite : opts.suites) {
    Tally tally;
    std::optional<JsonValue> json;
    if (suite == "urltestdata") {
      if (!(json = loadJson(opts.dir, "urltestdata.json"))) return 1;
      tally = runUrlTestData(opts, *json);
    } else if (suite == "setters") {
      if (!(json = loadJson(opts.dir, "setters_tests.json"))) return 1;
      tally = runSetters(opts, *json);
    } else if (suite == "toascii") {
      if (!(json = loadJson(opts.dir, "toascii.json"))) return 1;
      tally = runDomainToASCII(opts, "toascii", *json);
    } else if (suite == "idna") {
      if (!(json = loadJson(opts.dir, "IdnaTestV2.json"))) return 1;
      tally = runDomainToASCII(opts, "idna", *json);
    } else {
      std::fprintf(stderr, "unknown suite %s\n", suite.c_str());
      return 2;
    }
    std::printf("url-%s: %d/%d (%.2f%%)\n", suite.c_str(), tally.pass, tally.total, tally.pct());
    overall.pass += tally.pass;
    overall.total += tally.total;

    double floor = opts.minPass;
    if (!opts.minPassFile.empty()) {
      std::optional<double> fromFile = testing::readThreshold(opts.minPassFile, suite);
      if (!fromFile) {
        std::fprintf(stderr, "%s: no \"%s >= N\" line\n", opts.minPassFile.c_str(), suite.c_str());
        return 2;
      }
      if (*fromFile > floor) floor = *fromFile;
    }
    if (!testing::meetsThreshold(tally.pct(), floor)) {
      std::printf("url-%s: below threshold %.2f%%\n", suite.c_str(), floor);
      status = 1;
    }
  }
  std::printf("url: %d/%d (%.2f%%)\n", overall.pass, overall.total, overall.pct());
  return status;
}
