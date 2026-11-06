// URLPattern (URL Pattern Standard https://urlpattern.spec.whatwg.org/). Sections cited per function.
// Owner: webapi-url-encoding-file.
#include "webapi/url/url_pattern.h"

#include <algorithm>
#include <functional>

#include "dom/execution_context.h"
#include "unicode/properties.h"
#include "url/url.h"

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#endif

namespace web::webapi {

namespace {

using U32 = std::u32string;

struct PatternError {
  std::string message;
};
[[noreturn]] void fail(const std::string& message) { throw PatternError{message}; }

U32 toU32(StringView s) {
  U32 out;
  for (size_t i = 0; i < s.size(); ++i) {
    char32_t c = s[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
      c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
      ++i;
    }
    out.push_back(c);
  }
  return out;
}
String fromU32(const U32& s) {
  StringBuilder b;
  for (char32_t c : s) b.appendCodePoint(c);
  return b.releaseString();
}
std::string utf8Of(const U32& s) { return fromU32(s).toUtf8(); }
U32 u32(const char* ascii) { return U32(ascii, ascii + std::char_traits<char>::length(ascii)); }

// --- §1.5 tokenizer -----------------------------------------------------------------------------------------

enum class TokenType { InvalidChar, Open, Close, Regexp, Name, Char, EscapedChar, OtherModifier, Asterisk, End };
struct Token {
  TokenType type;
  size_t index;  // code point offset of the token start in the input
  U32 value;
};

bool isIdStart(char32_t c) {
  return c == '$' || c == '_' || unicode::isLetter(c) || unicode::generalCategory(c) == unicode::GeneralCategory::Nl;
}
// §1.5 "is a valid name code point": ID_Start / ID_Continue approximated through the general categories.
bool isNameCodePoint(char32_t c, bool first) {
  if (first) return isIdStart(c);
  if (c == '$' || c == 0x200C || c == 0x200D || isIdStart(c)) return true;
  auto gc = unicode::generalCategory(c);
  return gc == unicode::GeneralCategory::Mn || gc == unicode::GeneralCategory::Mc || gc == unicode::GeneralCategory::Nd ||
         gc == unicode::GeneralCategory::Pc;
}

// §1.5 "tokenize": strict throws on malformed input, lenient produces invalid-char tokens.
std::vector<Token> tokenize(const U32& in, bool strict) {
  std::vector<Token> tokens;
  size_t index = 0, n = in.size();
  auto add = [&](TokenType type, size_t next, size_t valuePos, size_t valueLen) {
    tokens.push_back({type, index, in.substr(valuePos, valueLen)});
    index = next;
  };
  auto error = [&](size_t next, size_t valuePos) {  // §1.5 "process a tokenizing error"
    if (strict) fail("Invalid pattern: tokenizer error at position " + std::to_string(valuePos));
    add(TokenType::InvalidChar, next, valuePos, next - valuePos);
  };
  while (index < n) {
    char32_t c = in[index];
    size_t next = index + 1;
    if (c == '*') { add(TokenType::Asterisk, next, index, 1); continue; }
    if (c == '+' || c == '?') { add(TokenType::OtherModifier, next, index, 1); continue; }
    if (c == '\\') {
      if (index == n - 1) { error(next, index); continue; }
      add(TokenType::EscapedChar, index + 2, index + 1, 1);
      continue;
    }
    if (c == '{') { add(TokenType::Open, next, index, 1); continue; }
    if (c == '}') { add(TokenType::Close, next, index, 1); continue; }
    if (c == ':') {
      size_t pos = next, start = pos;
      while (pos < n && isNameCodePoint(in[pos], pos == start)) ++pos;
      if (pos <= start) { error(start, index); continue; }
      add(TokenType::Name, pos, start, pos - start);
      continue;
    }
    if (c == '(') {
      int depth = 1;
      size_t pos = next, start = pos;
      bool bad = false;
      while (pos < n) {
        char32_t d = in[pos];
        if (d > 0x7F || (pos == start && d == '?')) { error(start, index); bad = true; break; }
        if (d == '\\') {
          if (pos == n - 1 || in[pos + 1] > 0x7F) { error(start, index); bad = true; break; }
          pos += 2;
          continue;
        }
        if (d == ')') {
          if (--depth == 0) { ++pos; break; }
        } else if (d == '(') {
          ++depth;
          if (pos == n - 1 || in[pos + 1] != '?') { error(start, index); bad = true; break; }  // capturing groups cannot nest
        }
        ++pos;
      }
      if (bad) continue;
      if (depth) { error(start, index); continue; }
      size_t len = pos - start - 1;
      if (len == 0) { error(start, index); continue; }
      add(TokenType::Regexp, pos, start, len);
      continue;
    }
    add(TokenType::Char, next, index, 1);
  }
  add(TokenType::End, n, n, 0);
  return tokens;
}

// --- §1.6 parts ------------------------------------------------------------------------------------------------

enum class PartType { FixedText, Regexp, SegmentWildcard, FullWildcard };
enum class Modifier { None, Optional, ZeroOrMore, OneOrMore };
struct Part {
  PartType type = PartType::FixedText;
  U32 value, name, prefix, suffix;
  Modifier modifier = Modifier::None;
};
// §1.1 parse options: delimiter and prefix code point (0 = the empty string).
struct Options {
  char32_t delimiter = 0, prefix = 0;
};
using Encoder = std::function<U32(const U32&)>;

U32 escapeWith(const U32& s, const char* special) {
  U32 out;
  for (char32_t c : s) {
    for (const char* p = special; *p; ++p)
      if (c == static_cast<char32_t>(*p)) { out.push_back('\\'); break; }
    out.push_back(c);
  }
  return out;
}
U32 escapeRegex(const U32& s) { return escapeWith(s, "^$\\.*+?()[]{}|/"); }       // §1.7 "escape a regexp string"
U32 escapePattern(const U32& s) { return escapeWith(s, "+*?:{}()\\"); }          // §1.8 "escape a pattern string"
U32 cp(char32_t c) { return c ? U32(1, c) : U32(); }
U32 segmentWildcard(const Options& o) { return u32("[^") + escapeRegex(cp(o.delimiter)) + u32("]+?"); }  // §1.7

// §1.6 "parse a pattern string".
class PatternParser {
 public:
  PatternParser(const U32& input, const Options& options, Encoder encode)
      : tokens_(tokenize(input, true)), options_(options), encode_(std::move(encode)), wildcard_(segmentWildcard(options)) {}

  std::vector<Part> parse() {
    while (index_ < tokens_.size()) {
      const Token* charToken = tryConsume(TokenType::Char);
      const Token* nameToken = tryConsume(TokenType::Name);
      const Token* regexpToken = tryConsume(TokenType::Regexp);
      if (!nameToken && !regexpToken) regexpToken = tryConsume(TokenType::Asterisk);
      if (nameToken || regexpToken) {
        U32 prefix = charToken ? charToken->value : U32();
        if (!prefix.empty() && !(options_.prefix && prefix == cp(options_.prefix))) {
          pending_ += prefix;
          prefix.clear();
        }
        flushPending();
        addPart(prefix, nameToken, regexpToken, U32(), tryConsumeModifier());
        continue;
      }
      const Token* fixed = charToken ? charToken : tryConsume(TokenType::EscapedChar);
      if (fixed) {
        pending_ += fixed->value;
        continue;
      }
      if (tryConsume(TokenType::Open)) {
        U32 prefix = consumeText();
        const Token* name = tryConsume(TokenType::Name);
        const Token* regexp = tryConsume(TokenType::Regexp);
        if (!name && !regexp) regexp = tryConsume(TokenType::Asterisk);
        U32 suffix = consumeText();
        consumeRequired(TokenType::Close);
        addPart(prefix, name, regexp, suffix, tryConsumeModifier());
        continue;
      }
      flushPending();
      consumeRequired(TokenType::End);
    }
    return std::move(parts_);
  }

 private:
  const Token* tryConsume(TokenType type) {
    if (index_ >= tokens_.size() || tokens_[index_].type != type) return nullptr;
    return &tokens_[index_++];
  }
  const Token* tryConsumeModifier() {
    const Token* t = tryConsume(TokenType::OtherModifier);
    return t ? t : tryConsume(TokenType::Asterisk);
  }
  void consumeRequired(TokenType type) {
    if (!tryConsume(type)) fail("Invalid pattern: unexpected token at position " + std::to_string(tokens_[std::min(index_, tokens_.size() - 1)].index));
  }
  U32 consumeText() {
    U32 result;
    for (;;) {
      const Token* t = tryConsume(TokenType::Char);
      if (!t) t = tryConsume(TokenType::EscapedChar);
      if (!t) break;
      result += t->value;
    }
    return result;
  }
  void flushPending() {  // "maybe add a part from the pending fixed value"
    if (pending_.empty()) return;
    Part p;
    p.value = encode_(pending_);
    parts_.push_back(std::move(p));
    pending_.clear();
  }
  void addPart(const U32& prefix, const Token* nameToken, const Token* regexpToken, const U32& suffix,
               const Token* modifierToken) {
    Modifier modifier = Modifier::None;
    if (modifierToken) {
      char32_t m = modifierToken->value[0];
      modifier = m == '?' ? Modifier::Optional : m == '*' ? Modifier::ZeroOrMore : Modifier::OneOrMore;
    }
    if (!nameToken && !regexpToken && modifier == Modifier::None) {
      pending_ += prefix;
      return;
    }
    flushPending();
    if (!nameToken && !regexpToken) {
      if (prefix.empty()) return;
      Part p;
      p.value = encode_(prefix);
      p.modifier = modifier;
      parts_.push_back(std::move(p));
      return;
    }
    U32 regexpValue = !regexpToken ? wildcard_ : regexpToken->type == TokenType::Asterisk ? u32(".*") : regexpToken->value;
    PartType type = PartType::Regexp;
    if (regexpValue == wildcard_) {
      type = PartType::SegmentWildcard;
      regexpValue.clear();
    } else if (regexpValue == u32(".*")) {
      type = PartType::FullWildcard;
      regexpValue.clear();
    }
    U32 name;
    if (nameToken) {
      name = nameToken->value;
    } else if (regexpToken) {
      std::string s = std::to_string(nextNumeric_++);
      name.assign(s.begin(), s.end());
    }
    for (const Part& p : parts_)
      if (p.type != PartType::FixedText && p.name == name) fail("Invalid pattern: duplicate group name " + utf8Of(name));
    Part p;
    p.type = type;
    p.value = std::move(regexpValue);
    p.name = std::move(name);
    p.prefix = encode_(prefix);
    p.suffix = encode_(suffix);
    p.modifier = modifier;
    parts_.push_back(std::move(p));
  }

  std::vector<Token> tokens_;
  Options options_;
  Encoder encode_;
  U32 wildcard_;
  size_t index_ = 0;
  U32 pending_;
  std::vector<Part> parts_;
  int nextNumeric_ = 0;
};

U32 modifierString(Modifier m) { return m == Modifier::Optional ? u32("?") : m == Modifier::ZeroOrMore ? u32("*") : m == Modifier::OneOrMore ? u32("+") : U32(); }

// §1.7 "generate a regular expression and name list".
U32 generateRegex(const std::vector<Part>& parts, const Options& options, std::vector<String>& names) {
  U32 r = u32("^");
  for (const Part& part : parts) {
    if (part.type == PartType::FixedText) {
      if (part.modifier == Modifier::None) r += escapeRegex(part.value);
      else r += u32("(?:") + escapeRegex(part.value) + u32(")") + modifierString(part.modifier);
      continue;
    }
    names.push_back(fromU32(part.name));
    U32 re = part.type == PartType::SegmentWildcard ? segmentWildcard(options) : part.type == PartType::FullWildcard ? u32(".*") : part.value;
    U32 mod = modifierString(part.modifier);
    if (part.prefix.empty() && part.suffix.empty()) {
      if (part.modifier == Modifier::None || part.modifier == Modifier::Optional) r += u32("(") + re + u32(")") + mod;
      else r += u32("((?:") + re + u32(")") + mod + u32(")");
      continue;
    }
    if (part.modifier == Modifier::None || part.modifier == Modifier::Optional) {
      r += u32("(?:") + escapeRegex(part.prefix) + u32("(") + re + u32(")") + escapeRegex(part.suffix) + u32(")") + mod;
      continue;
    }
    r += u32("(?:") + escapeRegex(part.prefix) + u32("((?:") + re + u32(")(?:") + escapeRegex(part.suffix) +
         escapeRegex(part.prefix) + u32("(?:") + re + u32("))*)") + escapeRegex(part.suffix) + u32(")");
    if (part.modifier == Modifier::ZeroOrMore) r += u32("?");
  }
  r += u32("$");
  return r;
}

// §1.8 "generate a pattern string".
String generatePattern(const std::vector<Part>& parts, const Options& options) {
  U32 r;
  for (size_t i = 0; i < parts.size(); ++i) {
    const Part& part = parts[i];
    const Part* previous = i > 0 ? &parts[i - 1] : nullptr;
    const Part* next = i + 1 < parts.size() ? &parts[i + 1] : nullptr;
    if (part.type == PartType::FixedText) {
      if (part.modifier == Modifier::None) r += escapePattern(part.value);
      else r += u32("{") + escapePattern(part.value) + u32("}") + modifierString(part.modifier);
      continue;
    }
    bool customName = !(part.name[0] >= '0' && part.name[0] <= '9');
    bool grouping = !part.suffix.empty() || (!part.prefix.empty() && !(options.prefix && part.prefix == cp(options.prefix)));
    if (!grouping && customName && part.type == PartType::SegmentWildcard && part.modifier == Modifier::None && next &&
        next->prefix.empty() && next->suffix.empty()) {
      if (next->type == PartType::FixedText) grouping = !next->value.empty() && isNameCodePoint(next->value[0], false);
      else grouping = next->name[0] >= '0' && next->name[0] <= '9';
    }
    if (!grouping && part.prefix.empty() && previous && previous->type == PartType::FixedText && !previous->value.empty() &&
        options.prefix && previous->value.back() == options.prefix)
      grouping = true;
    if (grouping) r += u32("{");
    r += escapePattern(part.prefix);
    if (customName) r += u32(":") + part.name;
    if (part.type == PartType::Regexp) {
      r += u32("(") + part.value + u32(")");
    } else if (part.type == PartType::SegmentWildcard && !customName) {
      r += u32("(") + segmentWildcard(options) + u32(")");
    } else if (part.type == PartType::FullWildcard) {
      if (!customName && (!previous || previous->type == PartType::FixedText || previous->modifier != Modifier::None || grouping || !part.prefix.empty()))
        r += u32("*");
      else
        r += u32("(.*)");
    }
    if (part.type == PartType::SegmentWildcard && customName && !part.suffix.empty() && isNameCodePoint(part.suffix[0], false)) r += u32("\\");
    r += escapePattern(part.suffix);
    if (grouping) r += u32("}");
    r += modifierString(part.modifier);
  }
  return fromU32(r);
}

// --- JS regular expressions ---------------------------------------------------------------------------------

#if CPP_HTML_ENABLE_JS
// A RegExp object of the running realm for `pattern` with flags "u" (+ "i").
bool compileRegex(const String& pattern, bool ignoreCase, js::ScriptValue& out) {
  js::Realm* realm = js::Realm::current();
  if (!realm) return false;
  JSContext* ctx = js::context(*realm);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue ctor = JS_GetPropertyStr(ctx, global, "RegExp");
  JS_FreeValue(ctx, global);
  std::string source = pattern.toUtf8();
  JSValue args[2] = {JS_NewStringLen(ctx, source.data(), source.size()), JS_NewString(ctx, ignoreCase ? "iu" : "u")};
  JSValue re = JS_CallConstructor(ctx, ctor, 2, args);
  JS_FreeValue(ctx, args[0]);
  JS_FreeValue(ctx, args[1]);
  JS_FreeValue(ctx, ctor);
  if (JS_IsException(re)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return false;
  }
  out = js::adopt(ctx, re);
  return true;
}

// RegExpBuiltinExec: nullopt when the input does not match, else the capture groups (nullopt = undefined).
std::optional<std::vector<std::optional<String>>> execRegex(const js::ScriptValue& regex, const String& input) {
  js::Realm* realm = js::Realm::current();
  if (!realm || regex.isEmpty()) return std::nullopt;
  JSContext* ctx = js::context(*realm);
  std::string utf8 = input.toUtf8();
  JSValue arg = JS_NewStringLen(ctx, utf8.data(), utf8.size());
  JSAtom exec = JS_NewAtom(ctx, "exec");
  JSValue result = JS_Invoke(ctx, js::raw(regex), exec, 1, &arg);
  JS_FreeAtom(ctx, exec);
  JS_FreeValue(ctx, arg);
  if (JS_IsException(result)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return std::nullopt;
  }
  if (JS_IsNull(result)) return std::nullopt;
  std::vector<std::optional<String>> groups;
  uint32_t length = 0;
  JSValue len = JS_GetPropertyStr(ctx, result, "length");
  JS_ToUint32(ctx, &length, len);
  JS_FreeValue(ctx, len);
  for (uint32_t i = 1; i < length && i < 4096; ++i) {
    JSValue item = JS_GetPropertyUint32(ctx, result, i);
    if (JS_IsString(item)) {
      size_t n = 0;
      const char* s = JS_ToCStringLen(ctx, &n, item);
      groups.push_back(s ? String::fromUtf8(std::string_view(s, n)) : String());
      if (s) JS_FreeCString(ctx, s);
    } else {
      groups.push_back(std::nullopt);
    }
    JS_FreeValue(ctx, item);
  }
  JS_FreeValue(ctx, result);
  return groups;
}
#else
bool compileRegex(const String&, bool, js::ScriptValue&) { return false; }
std::optional<std::vector<std::optional<String>>> execRegex(const js::ScriptValue&, const String&) { return std::nullopt; }
#endif

// --- §1.2 canonicalization callbacks ------------------------------------------------------------------------

bool isSpecialScheme(const std::string& s) {
  return s == "ftp" || s == "file" || s == "http" || s == "https" || s == "ws" || s == "wss";
}
std::optional<int> defaultPortOf(const std::string& scheme) {
  if (scheme == "ftp") return 21;
  if (scheme == "http" || scheme == "ws") return 80;
  if (scheme == "https" || scheme == "wss") return 443;
  return std::nullopt;
}

String canonProtocol(const String& v) {  // "canonicalize a protocol": the scheme start state with a ':' terminator
  if (v.isEmpty()) return v;
  std::string s = v.toUtf8();
  for (size_t i = 0; i < s.size(); ++i) {
    unsigned char c = s[i];
    bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (!(alpha || (i > 0 && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.')))) fail("Invalid protocol '" + s + "'");
  }
  return String::fromUtf8(s).toLowerASCII();
}
String canonUsername(const String& v) { return v.isEmpty() ? v : String::fromUtf8(url::percentEncode(v.view(), url::EncodeSet::Userinfo)); }
String canonHostname(const String& v) {
  if (v.isEmpty()) return v;
  std::string s = v.toUtf8();
  int depth = 0;
  for (char c : s) {  // hostname state override: ':' outside brackets is a failure
    if (c == '[') ++depth;
    else if (c == ']') --depth;
    else if (c == ':' && depth == 0) fail("Invalid hostname '" + s + "'");
  }
  std::optional<url::Host> host = url::parseHost(s, false);
  if (!host) fail("Invalid hostname '" + s + "'");
  return String::fromUtf8(host->serialize());
}
String canonIPv6Hostname(const String& v) {  // "canonicalize an IPv6 hostname"
  StringBuilder out;
  for (size_t i = 0; i < v.length(); ++i) {
    char16_t c = v[i];
    bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!hex && c != '[' && c != ']' && c != ':') fail("Invalid IPv6 hostname");
    out.append(c >= 'A' && c <= 'F' ? static_cast<char16_t>(c + 32) : c);
  }
  return out.releaseString();
}
String canonPort(const String& v, const std::string& protocol = std::string()) {
  if (v.isEmpty()) return v;
  std::string s = v.toUtf8();
  unsigned long value = 0;
  for (char c : s) {
    if (c < '0' || c > '9') fail("Invalid port '" + s + "'");
    value = value * 10 + (c - '0');
    if (value > 65535) fail("Invalid port '" + s + "'");
  }
  std::optional<int> def = defaultPortOf(protocol);
  if (def && static_cast<unsigned long>(*def) == value) return String::emptyString();
  return String(std::to_string(value).c_str());
}
String canonPathname(const String& v) {
  if (v.isEmpty()) return v;
  bool leadingSlash = v[0] == '/';
  String modified = leadingSlash ? v : String("/-") + v;
  url::URL dummy = url::URL::parse(std::string_view("https://example.com"));
  dummy.setPathname(modified.view());
  std::string path = dummy.pathname();
  if (!leadingSlash && path.size() >= 2) path.erase(0, 2);
  return String::fromUtf8(path);
}
String canonOpaquePathname(const String& v) {
  return v.isEmpty() ? v : String::fromUtf8(url::percentEncode(v.view(), url::EncodeSet::C0Control));
}
String canonSearch(const String& v) { return v.isEmpty() ? v : String::fromUtf8(url::percentEncode(v.view(), url::EncodeSet::Query)); }
String canonHash(const String& v) { return v.isEmpty() ? v : String::fromUtf8(url::percentEncode(v.view(), url::EncodeSet::Fragment)); }

// --- §2 URLPatternInit processing --------------------------------------------------------------------------------

enum class InitType { Pattern, URL };

String stripPrefix(const String& v, char16_t c) { return v.length() && v[0] == c ? v.substring(1) : v; }
String processProtocol(const String& v, InitType t) {
  String s = v.length() && v[v.length() - 1] == ':' ? v.substring(0, v.length() - 1) : v;
  return t == InitType::Pattern ? s : canonProtocol(s);
}
String processPathname(const String& v, const String& protocol, InitType t) {
  if (t == InitType::Pattern) return v;
  std::string p = protocol.toUtf8();
  return p.empty() || isSpecialScheme(p) ? canonPathname(v) : canonOpaquePathname(v);
}
bool isAbsolutePathname(const String& v, InitType t) {  // §2 "is an absolute pathname"
  if (v.isEmpty()) return false;
  if (v[0] == '/') return true;
  if (t == InitType::URL || v.length() < 2) return false;
  return (v[0] == '\\' || v[0] == '{') && v[1] == '/';
}
String baseString(const std::string& v, InitType t) {  // "process a base URL string"
  String s = String::fromUtf8(v);
  return t == InitType::Pattern ? fromU32(escapePattern(toU32(s.view()))) : s;
}

URLPatternInit processInit(const URLPatternInit& init, InitType type) {
  URLPatternInit r;
  url::URL base;
  bool hasBase = false;
  if (init.baseURL) {
    base = url::URL::parse(init.baseURL->view());
    if (!base.isValid()) fail("Invalid baseURL '" + init.baseURL->toUtf8() + "'");
    hasBase = true;
    r.baseURL = init.baseURL;
    bool noProtocol = !init.protocol, noHost = !init.hostname, noPort = !init.port, noUser = !init.username;
    if (noProtocol) r.protocol = baseString(base.scheme(), type);
    if (type != InitType::Pattern && noProtocol && noHost && noPort && noUser) r.username = baseString(base.username(), type);
    if (type != InitType::Pattern && noProtocol && noHost && noPort && noUser && !init.password) r.password = baseString(base.password(), type);
    if (noProtocol && noHost) r.hostname = baseString(base.hostname(), type);
    if (noProtocol && noHost && noPort) r.port = baseString(base.portString(), type);
    if (noProtocol && noHost && noPort && !init.pathname) r.pathname = baseString(base.pathname(), type);
    if (noProtocol && noHost && noPort && !init.pathname && !init.search) r.search = baseString(base.query().value_or(""), type);
    if (noProtocol && noHost && noPort && !init.pathname && !init.search && !init.hash) r.hash = baseString(base.fragment().value_or(""), type);
  }
  if (init.protocol) r.protocol = processProtocol(*init.protocol, type);
  if (init.username) r.username = type == InitType::Pattern ? *init.username : canonUsername(*init.username);
  if (init.password) r.password = type == InitType::Pattern ? *init.password : canonUsername(*init.password);
  if (init.hostname) r.hostname = type == InitType::Pattern ? *init.hostname : canonHostname(*init.hostname);
  if (init.port) r.port = type == InitType::Pattern ? *init.port : canonPort(*init.port, r.protocol ? r.protocol->toUtf8() : std::string());
  if (init.pathname) {
    String path = *init.pathname;
    if (hasBase && !base.hasOpaquePath() && !isAbsolutePathname(path, type)) {
      std::string basePath = base.pathname();
      size_t slash = basePath.rfind('/');
      if (slash != std::string::npos) path = String::fromUtf8(basePath.substr(0, slash + 1)) + path;
    }
    r.pathname = processPathname(path, r.protocol ? *r.protocol : String::emptyString(), type);
  }
  if (init.search) {
    String s = stripPrefix(*init.search, '?');
    r.search = type == InitType::Pattern ? s : canonSearch(s);
  }
  if (init.hash) {
    String s = stripPrefix(*init.hash, '#');
    r.hash = type == InitType::Pattern ? s : canonHash(s);
  }
  return r;
}

// --- §1.9 constructor string parser -----------------------------------------------------------------------------

}  // namespace

struct URLPattern::Impl {
  struct Component {
    String pattern;
    js::ScriptValue regex;
    std::vector<String> names;
    bool hasRegexpGroups = false;
  };
  Component components[8];
  bool protocolMatchesSpecial = false;
};

namespace {

using Component = URLPattern::Impl::Component;

// §3 "compile a component".
Component compileComponent(const String& input, const std::function<String(const String&)>& canonicalize, const Options& options,
                           bool ignoreCase) {
  Encoder encode = [&](const U32& s) { return toU32(canonicalize(fromU32(s)).view()); };
  std::vector<Part> parts = PatternParser(toU32(input.view()), options, encode).parse();
  Component c;
  U32 regex = generateRegex(parts, options, c.names);
  if (!compileRegex(fromU32(regex), ignoreCase, c.regex)) fail("Invalid pattern: the regular expression is not valid");
  c.pattern = generatePattern(parts, options);
  for (const Part& p : parts)
    if (p.type == PartType::Regexp) c.hasRegexpGroups = true;
  return c;
}

bool matchesSpecialScheme(const Component& protocol) {
  for (const char* scheme : {"ftp", "file", "http", "https", "ws", "wss"})
    if (execRegex(protocol.regex, String(scheme))) return true;
  return false;
}

class ConstructorStringParser {
 public:
  explicit ConstructorStringParser(const String& input) : input_(toU32(input.view())), tokens_(tokenize(input_, false)) {}

  URLPatternInit parse() {
    while (index_ < tokens_.size()) {
      increment_ = 1;
      const Token& token = tokens_[index_];
      if (token.type == TokenType::End) {
        if (state_ == State::Init) {
          rewind();
          if (isHashPrefix()) changeState(State::Hash, 1);
          else if (isSearchPrefix()) changeState(State::Search, 1);
          else changeState(State::Pathname, 0);
          index_ += increment_;
          continue;
        }
        if (state_ == State::Authority) {
          rewind();
          state_ = State::Hostname;
          index_ += increment_;
          continue;
        }
        changeState(State::Done, 0);
        break;
      }
      if (token.type == TokenType::Open) {
        ++groupDepth_;
        index_ += increment_;
        continue;
      }
      if (groupDepth_ > 0) {
        if (token.type == TokenType::Close) {
          --groupDepth_;
        } else {
          index_ += increment_;
          continue;
        }
      }
      switch (state_) {
        case State::Init:
          if (isProtocolSuffix()) {
            rewind();
            changeState(State::Protocol, 0);
          }
          break;
        case State::Protocol:
          if (isProtocolSuffix()) {
            computeSpecialFlag();
            State next = State::Pathname;
            size_t skip = 1;
            if (isNonSpecialPatternChar(index_ + 1, '/') && isNonSpecialPatternChar(index_ + 2, '/')) {
              next = State::Authority;
              skip = 3;
            } else if (protocolMatchesSpecial_) {
              next = State::Authority;
            }
            changeState(next, skip);
          }
          break;
        case State::Authority:
          if (isNonSpecialPatternChar(index_, '@')) {
            rewind();
            state_ = State::Username;
          } else if (isPathnameStart() || isSearchPrefix() || isHashPrefix()) {
            rewind();
            state_ = State::Hostname;
          }
          break;
        case State::Username:
          if (isNonSpecialPatternChar(index_, ':')) changeState(State::Password, 1);
          else if (isNonSpecialPatternChar(index_, '@')) changeState(State::Hostname, 1);
          break;
        case State::Password:
          if (isNonSpecialPatternChar(index_, '@')) changeState(State::Hostname, 1);
          break;
        case State::Hostname:
          if (isNonSpecialPatternChar(index_, '[')) ++ipv6Depth_;
          else if (isNonSpecialPatternChar(index_, ']')) --ipv6Depth_;
          else if (isNonSpecialPatternChar(index_, ':') && ipv6Depth_ == 0) changeState(State::Port, 1);
          else if (isPathnameStart()) changeState(State::Pathname, 0);
          else if (isSearchPrefix()) changeState(State::Search, 1);
          else if (isHashPrefix()) changeState(State::Hash, 1);
          break;
        case State::Port:
          if (isPathnameStart()) changeState(State::Pathname, 0);
          else if (isSearchPrefix()) changeState(State::Search, 1);
          else if (isHashPrefix()) changeState(State::Hash, 1);
          break;
        case State::Pathname:
          if (isSearchPrefix()) changeState(State::Search, 1);
          else if (isHashPrefix()) changeState(State::Hash, 1);
          break;
        case State::Search:
          if (isHashPrefix()) changeState(State::Hash, 1);
          break;
        case State::Hash:
        case State::Done:
          break;
      }
      index_ += increment_;
    }
    if (result_.hostname && !result_.port) result_.port = String::emptyString();
    return result_;
  }

 private:
  enum class State { Init, Protocol, Authority, Username, Password, Hostname, Port, Pathname, Search, Hash, Done };

  const Token& safeToken(size_t i) const { return tokens_[std::min(i, tokens_.size() - 1)]; }
  bool isNonSpecialPatternChar(size_t i, char32_t value) const {
    const Token& t = safeToken(i);
    return t.value.size() == 1 && t.value[0] == value &&
           (t.type == TokenType::Char || t.type == TokenType::EscapedChar || t.type == TokenType::InvalidChar);
  }
  bool isProtocolSuffix() const { return isNonSpecialPatternChar(index_, ':'); }
  bool isPathnameStart() const { return isNonSpecialPatternChar(index_, '/'); }
  bool isHashPrefix() const { return isNonSpecialPatternChar(index_, '#'); }
  bool isSearchPrefix() const {
    if (isNonSpecialPatternChar(index_, '?')) return true;
    const Token& t = tokens_[index_];
    if (t.value.size() != 1 || t.value[0] != '?') return false;
    if (index_ == 0) return true;
    TokenType prev = safeToken(index_ - 1).type;
    return !(prev == TokenType::Name || prev == TokenType::Regexp || prev == TokenType::Close || prev == TokenType::Asterisk);
  }
  void rewind() {
    index_ = componentStart_;
    increment_ = 0;
  }
  String makeComponentString() const {  // §1.9 "make a component string"
    size_t start = safeToken(componentStart_).index, end = tokens_[index_].index;
    return fromU32(input_.substr(start, end > start ? end - start : 0));
  }
  void computeSpecialFlag() {
    Component c = compileComponent(makeComponentString(), canonProtocol, Options(), false);
    protocolMatchesSpecial_ = matchesSpecialScheme(c);
  }
  void set(State s, const String& v) {
    switch (s) {
      case State::Protocol: result_.protocol = v; break;
      case State::Username: result_.username = v; break;
      case State::Password: result_.password = v; break;
      case State::Hostname: result_.hostname = v; break;
      case State::Port: result_.port = v; break;
      case State::Pathname: result_.pathname = v; break;
      case State::Search: result_.search = v; break;
      case State::Hash: result_.hash = v; break;
      default: break;
    }
  }
  void changeState(State next, size_t skip) {  // §1.9 "change state"
    if (state_ != State::Init && state_ != State::Authority && state_ != State::Done) set(state_, makeComponentString());
    if (state_ != State::Init && next != State::Done) {
      auto in = [&](std::initializer_list<State> list, State s) { return std::find(list.begin(), list.end(), s) != list.end(); };
      if (in({State::Protocol, State::Authority, State::Username, State::Password}, state_) &&
          in({State::Port, State::Pathname, State::Search, State::Hash}, next) && !result_.hostname)
        result_.hostname = String::emptyString();
      if (in({State::Protocol, State::Authority, State::Username, State::Password, State::Hostname, State::Port}, state_) &&
          in({State::Search, State::Hash}, next) && !result_.pathname)
        result_.pathname = protocolMatchesSpecial_ ? String("/") : String::emptyString();
      if (in({State::Protocol, State::Authority, State::Username, State::Password, State::Hostname, State::Port, State::Pathname}, state_) &&
          next == State::Hash && !result_.search)
        result_.search = String::emptyString();
    }
    state_ = next;
    index_ += skip;
    componentStart_ = index_;
    increment_ = 0;
  }

  U32 input_;
  std::vector<Token> tokens_;
  URLPatternInit result_;
  size_t componentStart_ = 0, index_ = 0, increment_ = 1;
  int groupDepth_ = 0, ipv6Depth_ = 0;
  bool protocolMatchesSpecial_ = false;
  State state_ = State::Init;
};

// URL-string decomposition for matching (§3 "match"): the URL components as the strings the regexes run on.
struct MatchInput {
  String parts[8];
};
MatchInput fromURL(const url::URL& u) {
  MatchInput m;
  m.parts[0] = String::fromUtf8(u.scheme());
  m.parts[1] = String::fromUtf8(u.username());
  m.parts[2] = String::fromUtf8(u.password());
  m.parts[3] = String::fromUtf8(u.hostname());
  m.parts[4] = String::fromUtf8(u.portString());
  m.parts[5] = String::fromUtf8(u.pathname());
  m.parts[6] = String::fromUtf8(u.query().value_or(""));
  m.parts[7] = String::fromUtf8(u.fragment().value_or(""));
  return m;
}

const std::optional<String>& initField(const URLPatternInit& i, int n) {
  const std::optional<String>* f[8] = {&i.protocol, &i.username, &i.password, &i.hostname, &i.port, &i.pathname, &i.search, &i.hash};
  return *f[n];
}
std::optional<String>& initFieldRef(URLPatternInit& i, int n) {
  std::optional<String>* f[8] = {&i.protocol, &i.username, &i.password, &i.hostname, &i.port, &i.pathname, &i.search, &i.hash};
  return *f[n];
}

}  // namespace

URLPattern::URLPattern() = default;
URLPattern::~URLPattern() = default;

// §3 "initialize".
RefPtr<URLPattern> URLPattern::create(dom::ExecutionContext&, const URLPatternInput& input, const String& baseURL,
                                      const URLPatternOptions& options, ExceptionState& es) {
  try {
    URLPatternInit init;
    if (const auto* s = std::get_if<String>(&input)) {
      init = ConstructorStringParser(*s).parse();
      if (!init.protocol && baseURL.isNull()) fail("Relative constructorString must have a base URL");
      if (!baseURL.isNull()) init.baseURL = baseURL;
    } else {
      if (!baseURL.isNull()) fail("Invalid baseURL: a base URL cannot be combined with an init dictionary");
      init = std::get<URLPatternInit>(input);
    }
    URLPatternInit processed = processInit(init, InitType::Pattern);
    // "If processedInit["protocol"] is a special scheme and port is its default port, set port to the empty string."
    if (processed.protocol && processed.port) {
      std::string protocol = processed.protocol->toUtf8();
      std::optional<int> def = defaultPortOf(protocol);
      if (isSpecialScheme(protocol) && def && *processed.port == String(std::to_string(*def).c_str())) processed.port = String::emptyString();
    }
    for (int i = 0; i < 8; ++i)
      if (!initFieldRef(processed, i)) initFieldRef(processed, i) = String("*");
    auto pattern = adoptRef(new URLPattern());
    pattern->impl_ = std::make_shared<Impl>();
    Impl& impl = *pattern->impl_;
    bool ic = options.ignoreCase;
    impl.components[0] = compileComponent(*processed.protocol, canonProtocol, Options(), ic);
    impl.components[1] = compileComponent(*processed.username, canonUsername, Options(), ic);
    impl.components[2] = compileComponent(*processed.password, canonUsername, Options(), ic);
    String hostname = *processed.hostname;
    bool ipv6 = hostname.startsWith(StringView(u"[")) || hostname.startsWith(StringView(u"{[")) || hostname.startsWith(StringView(u"\\["));
    impl.components[3] = ipv6 ? compileComponent(hostname, canonIPv6Hostname, Options(), ic)
                              : compileComponent(hostname, canonHostname, Options{'.', 0}, ic);
    impl.components[4] = compileComponent(*processed.port, [](const String& v) { return canonPort(v); }, Options(), ic);
    impl.protocolMatchesSpecial = matchesSpecialScheme(impl.components[0]);
    impl.components[5] = impl.protocolMatchesSpecial ? compileComponent(*processed.pathname, canonPathname, Options{'/', '/'}, ic)
                                                     : compileComponent(*processed.pathname, canonOpaquePathname, Options(), ic);
    impl.components[6] = compileComponent(*processed.search, canonSearch, Options(), ic);
    impl.components[7] = compileComponent(*processed.hash, canonHash, Options(), ic);
    return pattern;
  } catch (const PatternError& e) {
    es.throwTypeError(String::fromUtf8(e.message));
    return nullptr;
  }
}
RefPtr<URLPattern> URLPattern::create(dom::ExecutionContext& context, const URLPatternInput& input,
                                      const URLPatternOptions& options, ExceptionState& es) {
  return create(context, input, String(), options, es);
}

String URLPattern::protocol() const { return impl_->components[0].pattern; }
String URLPattern::username() const { return impl_->components[1].pattern; }
String URLPattern::password() const { return impl_->components[2].pattern; }
String URLPattern::hostname() const { return impl_->components[3].pattern; }
String URLPattern::port() const { return impl_->components[4].pattern; }
String URLPattern::pathname() const { return impl_->components[5].pattern; }
String URLPattern::search() const { return impl_->components[6].pattern; }
String URLPattern::hash() const { return impl_->components[7].pattern; }
bool URLPattern::hasRegExpGroups() const {
  for (const auto& c : impl_->components)
    if (c.hasRegexpGroups) return true;
  return false;
}

// §3 "match": nullopt when the input does not parse or a component does not match.
std::optional<URLPatternResult> URLPattern::exec(const URLPatternInput& input, const std::optional<String>& baseURL,
                                                 ExceptionState& es) const {
  MatchInput m;
  URLPatternResult result;
  std::vector<URLPatternInput> inputs;
  try {
    if (const auto* init = std::get_if<URLPatternInit>(&input)) {
      if (baseURL) {
        es.throwTypeError(String("Failed to execute 'exec' on 'URLPattern': invalid input: a base URL cannot be combined with an init dictionary"));
        return std::nullopt;
      }
      inputs.push_back(*init);
      URLPatternInit processed;
      try {
        processed = processInit(*init, InitType::URL);
      } catch (const PatternError&) {
        return std::nullopt;
      }
      for (int i = 0; i < 8; ++i) m.parts[i] = initField(processed, i).value_or(String::emptyString());
    } else {
      const String& s = std::get<String>(input);
      inputs.push_back(s);
      url::URL base;
      if (baseURL) {
        base = url::URL::parse(baseURL->view());
        if (!base.isValid()) return std::nullopt;
        inputs.push_back(*baseURL);
      }
      url::URL u = url::URL::parse(s.view(), baseURL ? &base : nullptr);
      if (!u.isValid()) return std::nullopt;
      m = fromURL(u);
    }
  } catch (const PatternError&) {
    return std::nullopt;
  }
  std::optional<URLPatternComponentResult>* slots[8] = {&result.protocol, &result.username, &result.password, &result.hostname,
                                                         &result.port,     &result.pathname, &result.search,   &result.hash};
  for (int i = 0; i < 8; ++i) {
    const Impl::Component& c = impl_->components[i];
    std::optional<std::vector<std::optional<String>>> match = execRegex(c.regex, m.parts[i]);
    if (!match) return std::nullopt;
    URLPatternComponentResult cr;
    cr.input = m.parts[i];
    URLPatternGroups groups;
    for (size_t g = 0; g < match->size() && g < c.names.size(); ++g) {
      if ((*match)[g]) groups.emplace_back(c.names[g], std::variant<std::monostate, String>(*(*match)[g]));
      else groups.emplace_back(c.names[g], std::variant<std::monostate, String>(std::monostate()));
    }
    cr.groups = std::move(groups);
    *slots[i] = std::move(cr);
  }
  result.inputs = std::move(inputs);
  return result;
}
bool URLPattern::test(const URLPatternInput& input, const std::optional<String>& baseURL, ExceptionState& es) const {
  return exec(input, baseURL, es).has_value();
}

}  // namespace web::webapi
