// Owner: url-idna. WHATWG URL Standard (https://url.spec.whatwg.org/): the basic URL parser (§4.4) with state
// override for the API setters (§6.2), the host parser (§3.5), the serializers and origin (§4.1, §4.3), the
// percent-encode sets (§1.3) and application/x-www-form-urlencoded (§5). data: URLs follow Fetch §4.3.
#include "url/url.h"

#include <algorithm>

#include "base/base64.h"
#include "base/file.h"
#include "base/string_utils.h"
#include "base/utf.h"
#include "encoding/encoding.h"
#include "unicode/idna.h"

namespace web::url {

namespace {

constexpr char32_t kEOF = 0xFFFFFFFF;

bool isSpecialScheme(std::string_view s) {
  return s == "http" || s == "https" || s == "ws" || s == "wss" || s == "ftp" || s == "file";
}

std::optional<uint16_t> defaultPortFor(std::string_view s) {
  if (s == "http" || s == "ws") return 80;
  if (s == "https" || s == "wss") return 443;
  if (s == "ftp") return 21;
  return std::nullopt;
}

// base/utf.h's isSurrogate()/isScalarValue() mask 0xF800 without bounding the value, so U+1D800.. look like
// surrogates; the helpers below are exact (contract change request in the report).
bool isSurrogateCp(uint32_t c) { return c >= 0xD800 && c <= 0xDFFF; }

void appendUtf8Cp(std::string& out, char32_t c) {
  if (c < 0x80) {
    out.push_back(static_cast<char>(c));
  } else if (c < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (c >> 6)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  } else if (c < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (c >> 12)));
    out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (c >> 18)));
    out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  }
}

// USVString -> code points: a lone surrogate becomes U+FFFD (WebIDL USVString conversion).
std::u32string toCodePoints(StringView s) {
  std::u32string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    char16_t c = s[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
      out.push_back(0x10000 + ((static_cast<char32_t>(c) - 0xD800) << 10) + (s[i + 1] - 0xDC00));
      ++i;
    } else {
      out.push_back(isSurrogateCp(c) ? 0xFFFD : c);
    }
  }
  return out;
}

// UTF-8 decode (invalid sequences -> U+FFFD, WHATWG Encoding "UTF-8 decode without BOM").
std::u32string utf8ToCodePoints(std::string_view s) {
  std::u32string out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) out.push_back(decodeUtf8(s, i));
  return out;
}

std::string codePointsToUtf8(const std::u32string& s) {
  std::string out;
  for (char32_t c : s) appendUtf8Cp(out, c);
  return out;
}

std::string utf16ToUtf8Exact(StringView s) { return codePointsToUtf8(toCodePoints(s)); }

String utf8ToString(std::string_view s) {
  std::u16string out;
  size_t i = 0;
  while (i < s.size()) appendUtf16(out, decodeUtf8(s, i));
  return String(out);
}

bool isAlpha(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool isDigit(char32_t c) { return c >= '0' && c <= '9'; }
bool isHex(char32_t c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
char32_t lower(char32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// --- percent-encode sets (URL §1.3) --------------------------------------------------------------------------

bool inSet(unsigned char c, EncodeSet set) {
  if (c < 0x20 || c > 0x7E) return true;  // C0 control percent-encode set
  switch (set) {
    case EncodeSet::C0Control: return false;
    case EncodeSet::Fragment: return c == ' ' || c == '"' || c == '<' || c == '>' || c == '`';
    case EncodeSet::Query: return c == ' ' || c == '"' || c == '#' || c == '<' || c == '>';
    case EncodeSet::SpecialQuery: return inSet(c, EncodeSet::Query) || c == '\'';
    case EncodeSet::Path: return inSet(c, EncodeSet::Query) || c == '?' || c == '^' || c == '`' || c == '{' || c == '}';
    case EncodeSet::Userinfo:
      return inSet(c, EncodeSet::Path) || c == '/' || c == ':' || c == ';' || c == '=' || c == '@' || (c >= '[' && c <= '^') ||
             c == '|';
    case EncodeSet::Component: return inSet(c, EncodeSet::Userinfo) || (c >= '$' && c <= '&') || c == '+' || c == ',';
    case EncodeSet::FormUrlEncoded:
      return inSet(c, EncodeSet::Component) || c == '!' || (c >= '\'' && c <= ')') || c == '~';
  }
  return false;
}

void appendPercentEncodedByte(std::string& out, unsigned char c, EncodeSet set) {
  if (inSet(c, set)) {
    out.push_back('%');
    out += toHex(c, 2);
  } else {
    out.push_back(static_cast<char>(c));
  }
}

// UTF-8 percent-encode of one code point (URL §1.3).
void appendPercentEncodedCp(std::string& out, char32_t c, EncodeSet set) {
  if (c < 0x80) {
    appendPercentEncodedByte(out, static_cast<unsigned char>(c), set);
    return;
  }
  std::string bytes;
  appendUtf8Cp(bytes, c);
  for (unsigned char b : bytes) appendPercentEncodedByte(out, b, set);
}

// --- hosts (URL §3.5) -----------------------------------------------------------------------------------------

bool isForbiddenHostCp(unsigned char c) {
  switch (c) {
    case 0: case '\t': case '\n': case '\r': case ' ': case '#': case '/': case ':': case '<': case '>': case '?':
    case '@': case '[': case '\\': case ']': case '^': case '|': return true;
    default: return false;
  }
}

bool isForbiddenDomainCp(unsigned char c) { return isForbiddenHostCp(c) || c <= 0x1F || c == '%' || c == 0x7F; }

// IPv4 number parser (§3.5.3). Returns nullopt for failure; values saturate above 2^32.
std::optional<uint64_t> parseIPv4Number(std::string_view s) {
  if (s.empty()) return std::nullopt;
  int radix = 10;
  if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s.remove_prefix(2);
    radix = 16;
  } else if (s.size() >= 2 && s[0] == '0') {
    s.remove_prefix(1);
    radix = 8;
  }
  uint64_t value = 0;
  for (char ch : s) {
    int d = hexDigitValue(static_cast<unsigned char>(ch));
    if (d < 0 || d >= radix) return std::nullopt;
    value = std::min<uint64_t>(value * static_cast<uint64_t>(radix) + static_cast<uint64_t>(d), 1ull << 40);
  }
  return value;
}

std::vector<std::string_view> splitDots(std::string_view s) {
  std::vector<std::string_view> parts;
  size_t start = 0;
  while (true) {
    size_t dot = s.find('.', start);
    if (dot == std::string_view::npos) {
      parts.push_back(s.substr(start));
      return parts;
    }
    parts.push_back(s.substr(start, dot - start));
    start = dot + 1;
  }
}

// "ends in a number checker" (§3.5.2).
bool endsInANumber(std::string_view s) {
  std::vector<std::string_view> parts = splitDots(s);
  if (parts.back().empty()) {
    if (parts.size() == 1) return false;
    parts.pop_back();
  }
  std::string_view last = parts.back();
  if (!last.empty() && std::all_of(last.begin(), last.end(), [](char c) { return isDigit(static_cast<unsigned char>(c)); }))
    return true;
  return parseIPv4Number(last).has_value();
}

// IPv4 parser (§3.5.4).
std::optional<uint32_t> parseIPv4(std::string_view s) {
  std::vector<std::string_view> parts = splitDots(s);
  if (parts.back().empty() && parts.size() > 1) parts.pop_back();
  if (parts.size() > 4) return std::nullopt;
  std::vector<uint64_t> numbers;
  for (std::string_view p : parts) {
    auto n = parseIPv4Number(p);
    if (!n) return std::nullopt;
    numbers.push_back(*n);
  }
  for (size_t i = 0; i + 1 < numbers.size(); ++i)
    if (numbers[i] > 255) return std::nullopt;
  uint64_t last = numbers.back();
  if (last >= (1ull << (8 * (5 - numbers.size())))) return std::nullopt;
  uint64_t ipv4 = last;
  for (size_t i = 0; i + 1 < numbers.size(); ++i) ipv4 += numbers[i] << (8 * (3 - i));
  return static_cast<uint32_t>(ipv4);
}

// IPv6 parser (§3.5.5).
bool parseIPv6(std::string_view in, uint16_t (&address)[8]) {
  std::fill(std::begin(address), std::end(address), 0);
  int pieceIndex = 0, compress = -1;
  size_t p = 0;
  auto at = [&](size_t i) -> int { return i < in.size() ? static_cast<unsigned char>(in[i]) : -1; };
  if (at(p) == ':') {
    if (at(p + 1) != ':') return false;
    p += 2;
    ++pieceIndex;
    compress = pieceIndex;
  }
  while (at(p) != -1) {
    if (pieceIndex == 8) return false;
    if (at(p) == ':') {
      if (compress != -1) return false;
      ++p;
      ++pieceIndex;
      compress = pieceIndex;
      continue;
    }
    uint32_t value = 0;
    int length = 0;
    while (length < 4 && at(p) != -1 && isHex(static_cast<char32_t>(at(p)))) {
      value = value * 16 + static_cast<uint32_t>(hexDigitValue(static_cast<unsigned char>(at(p))));
      ++p;
      ++length;
    }
    if (at(p) == '.') {
      if (length == 0) return false;
      p -= static_cast<size_t>(length);
      if (pieceIndex > 6) return false;
      int numbersSeen = 0;
      while (at(p) != -1) {
        int ipv4Piece = -1;
        if (numbersSeen > 0) {
          if (at(p) == '.' && numbersSeen < 4) ++p;
          else return false;
        }
        if (at(p) == -1 || !isDigit(static_cast<char32_t>(at(p)))) return false;
        while (at(p) != -1 && isDigit(static_cast<char32_t>(at(p)))) {
          int number = at(p) - '0';
          if (ipv4Piece == -1) ipv4Piece = number;
          else if (ipv4Piece == 0) return false;
          else ipv4Piece = ipv4Piece * 10 + number;
          if (ipv4Piece > 255) return false;
          ++p;
        }
        address[pieceIndex] = static_cast<uint16_t>(address[pieceIndex] * 0x100 + ipv4Piece);
        ++numbersSeen;
        if (numbersSeen == 2 || numbersSeen == 4) ++pieceIndex;
      }
      if (numbersSeen != 4) return false;
      break;
    } else if (at(p) == ':') {
      ++p;
      if (at(p) == -1) return false;
    } else if (at(p) != -1) {
      return false;
    }
    address[pieceIndex] = static_cast<uint16_t>(value);
    ++pieceIndex;
  }
  if (compress != -1) {
    int swaps = pieceIndex - compress;
    pieceIndex = 7;
    while (pieceIndex != 0 && swaps > 0) {
      std::swap(address[pieceIndex], address[compress + swaps - 1]);
      --pieceIndex;
      --swaps;
    }
  } else if (pieceIndex != 8) {
    return false;
  }
  return true;
}

}  // namespace

std::string Host::serialize() const {
  switch (kind) {
    case Kind::Empty: return "";
    case Kind::Domain:
    case Kind::Opaque: return domainOrOpaque;
    case Kind::IPv4:  // §3.5.7 IPv4 serializer
      return std::to_string(ipv4 >> 24) + "." + std::to_string((ipv4 >> 16) & 255) + "." + std::to_string((ipv4 >> 8) & 255) +
             "." + std::to_string(ipv4 & 255);
    case Kind::IPv6: {  // §3.5.8 IPv6 serializer: compress the first longest run of two or more zero pieces
      int bestStart = -1, bestLen = 0;
      for (int i = 0; i < 8;) {
        if (ipv6[i] != 0) {
          ++i;
          continue;
        }
        int j = i;
        while (j < 8 && ipv6[j] == 0) ++j;
        if (j - i > bestLen && j - i > 1) {
          bestStart = i;
          bestLen = j - i;
        }
        i = j;
      }
      std::string out = "[";
      bool ignore0 = false;
      for (int i = 0; i < 8; ++i) {
        if (ignore0 && ipv6[i] == 0) continue;
        ignore0 = false;
        if (i == bestStart) {
          out += i == 0 ? "::" : ":";
          ignore0 = true;
          continue;
        }
        out += toHex(ipv6[i], 1, false);
        if (i != 7) out += ":";
      }
      return out + "]";
    }
  }
  return "";
}

// Host parser (§3.5.1). `input` is UTF-8.
std::optional<Host> parseHost(std::string_view input, bool isOpaque) {
  Host host;
  if (!input.empty() && input[0] == '[') {
    if (input.back() != ']') return std::nullopt;
    host.kind = Host::Kind::IPv6;
    if (!parseIPv6(input.substr(1, input.size() - 2), host.ipv6)) return std::nullopt;
    return host;
  }
  if (isOpaque) {  // opaque-host parser (§3.5.6)
    for (unsigned char c : input)
      if (isForbiddenHostCp(c)) return std::nullopt;
    host.kind = input.empty() ? Host::Kind::Empty : Host::Kind::Opaque;
    for (unsigned char c : input) appendPercentEncodedByte(host.domainOrOpaque, c, EncodeSet::C0Control);
    return host;
  }
  std::string decoded = percentDecode(input);  // percent-decode, then UTF-8 decode without BOM
  std::optional<std::string> ascii = unicode::domainToASCII(utf8ToString(decoded), false);
  if (!ascii || ascii->empty()) return std::nullopt;
  for (unsigned char c : *ascii)
    if (isForbiddenDomainCp(c)) return std::nullopt;
  if (endsInANumber(*ascii)) {
    auto v4 = parseIPv4(*ascii);
    if (!v4) return std::nullopt;
    host.kind = Host::Kind::IPv4;
    host.ipv4 = *v4;
    return host;
  }
  host.kind = Host::Kind::Domain;
  host.domainOrOpaque = std::move(*ascii);
  return host;
}

// --- the basic URL parser (§4.4) --------------------------------------------------------------------------------

class Parser {
 public:
  enum class State {
    None, SchemeStart, Scheme, NoScheme, SpecialRelativeOrAuthority, PathOrAuthority, Relative, RelativeSlash,
    SpecialAuthoritySlashes, SpecialAuthorityIgnoreSlashes, Authority, Host, Hostname, Port, File, FileSlash,
    FileHost, PathStart, Path, OpaquePath, Query, Fragment
  };

  // Runs the parser over `in` (tabs/newlines already removed by the caller of run()). Returns false for failure.
  // `url` is modified in place; with a state override the caller passes a copy it can discard on failure.
  static bool run(std::u32string in, const URL* base, URL& url, State override_, const encoding::EncodingId* queryEncoding);
  // Basic URL parser with no state override (§4.4 steps 1-2: trim C0 controls and spaces); invalid URL on failure.
  static URL parse(std::u32string in, const URL* base, const encoding::EncodingId* queryEncoding) {
    size_t b = 0, e = in.size();
    while (b < e && in[b] <= 0x20) ++b;
    while (e > b && in[e - 1] <= 0x20) --e;
    URL url;
    if (base && !base->valid_) return URL();
    if (!run(in.substr(b, e - b), base, url, State::None, queryEncoding)) return URL();
    url.valid_ = true;
    return url;
  }
  // Runs a setter's state-override parse. The spec mutates the URL in place and a "return failure" only ends the
  // algorithm, so changes made before the failure persist (host "example.com:invalid" keeps the new host).
  static void apply(URL& target, std::u32string in, State state) { run(std::move(in), nullptr, target, state, nullptr); }
  static bool isWindowsDriveLetter(std::string_view s) {
    return s.size() == 2 && isAlpha(static_cast<unsigned char>(s[0])) && (s[1] == ':' || s[1] == '|');
  }
  static bool isNormalizedWindowsDriveLetter(std::string_view s) {
    return s.size() == 2 && isAlpha(static_cast<unsigned char>(s[0])) && s[1] == ':';
  }
  static void shortenPath(URL& url) {
    if (url.scheme_ == "file" && url.path_.size() == 1 && isNormalizedWindowsDriveLetter(url.path_[0])) return;
    if (!url.path_.empty()) url.path_.pop_back();
  }
  static void stripTrailingSpacesFromOpaquePath(URL& url) {
    if (!url.opaquePath_ || url.fragment_ || url.query_) return;
    while (!url.opaquePathValue_.empty() && url.opaquePathValue_.back() == ' ') url.opaquePathValue_.pop_back();
  }
};

namespace {

bool startsWithWindowsDriveLetter(const std::u32string& in, long p) {
  long n = static_cast<long>(in.size());
  if (n - p < 2) return false;
  if (!isAlpha(in[p]) || (in[p + 1] != ':' && in[p + 1] != '|')) return false;
  if (n - p == 2) return true;
  char32_t c = in[p + 2];
  return c == '/' || c == '\\' || c == '?' || c == '#';
}

bool isSingleDot(const std::string& b) { return b == "." || toASCIILowerString(b) == "%2e"; }
bool isDoubleDot(const std::string& b) {
  if (b == "..") return true;
  std::string l = toASCIILowerString(b);
  return l == ".%2e" || l == "%2e." || l == "%2e%2e";
}

size_t codePointCount(const std::string& utf8) {
  size_t n = 0;
  for (unsigned char c : utf8)
    if ((c & 0xC0) != 0x80) ++n;
  return n;
}

}  // namespace

bool Parser::run(std::u32string in, const URL* base, URL& url, State stateOverride, const encoding::EncodingId* queryEncoding) {
  using S = State;
  in.erase(std::remove_if(in.begin(), in.end(), [](char32_t c) { return c == '\t' || c == '\n' || c == '\r'; }), in.end());
  const bool hasOverride = stateOverride != S::None;
  S state = hasOverride ? stateOverride : S::SchemeStart;
  std::string buffer;
  bool atSignSeen = false, insideBrackets = false, passwordTokenSeen = false;
  long pointer = 0;
  const long n = static_cast<long>(in.size());
  auto remainingStartsWith = [&](char32_t ch) { return pointer + 1 < n && in[pointer + 1] == ch; };

  for (;; ++pointer) {
    const char32_t c = pointer >= 0 && pointer < n ? in[pointer] : kEOF;
    bool special = isSpecialScheme(url.scheme_);
    switch (state) {
      case S::SchemeStart:
        if (isAlpha(c)) {
          buffer.push_back(static_cast<char>(lower(c)));
          state = S::Scheme;
        } else if (!hasOverride) {
          state = S::NoScheme;
          --pointer;
        } else {
          return false;
        }
        break;

      case S::Scheme:
        if (c != kEOF && (isAlpha(c) || isDigit(c) || c == '+' || c == '-' || c == '.')) {
          buffer.push_back(static_cast<char>(lower(c)));
        } else if (c == ':') {
          if (hasOverride) {
            bool bufSpecial = isSpecialScheme(buffer);
            if (special != bufSpecial) return true;
            if ((url.includesCredentials() || url.port_) && buffer == "file") return true;
            if (url.scheme_ == "file" && url.host_ && url.host_->kind == Host::Kind::Empty) return true;
          }
          url.scheme_ = buffer;
          if (hasOverride) {
            if (url.port_ && defaultPortFor(url.scheme_) == url.port_) url.port_.reset();
            return true;
          }
          buffer.clear();
          if (url.scheme_ == "file") {
            state = S::File;
          } else if (isSpecialScheme(url.scheme_) && base && base->scheme_ == url.scheme_) {
            state = S::SpecialRelativeOrAuthority;
          } else if (isSpecialScheme(url.scheme_)) {
            state = S::SpecialAuthoritySlashes;
          } else if (remainingStartsWith('/')) {
            state = S::PathOrAuthority;
            ++pointer;
          } else {
            url.opaquePath_ = true;
            url.opaquePathValue_.clear();
            state = S::OpaquePath;
          }
        } else if (!hasOverride) {
          buffer.clear();
          state = S::NoScheme;
          pointer = -1;
        } else {
          return false;
        }
        break;

      case S::NoScheme:
        if (!base || (base->opaquePath_ && c != '#')) return false;
        if (base->opaquePath_ && c == '#') {
          url.scheme_ = base->scheme_;
          url.opaquePath_ = true;
          url.opaquePathValue_ = base->opaquePathValue_;
          url.path_ = base->path_;
          url.query_ = base->query_;
          url.fragment_ = "";
          state = S::Fragment;
        } else if (base->scheme_ != "file") {
          state = S::Relative;
          --pointer;
        } else {
          state = S::File;
          --pointer;
        }
        break;

      case S::SpecialRelativeOrAuthority:
        if (c == '/' && remainingStartsWith('/')) {
          state = S::SpecialAuthorityIgnoreSlashes;
          ++pointer;
        } else {
          state = S::Relative;
          --pointer;
        }
        break;

      case S::PathOrAuthority:
        if (c == '/') {
          state = S::Authority;
        } else {
          state = S::Path;
          --pointer;
        }
        break;

      case S::Relative:
        url.scheme_ = base->scheme_;
        special = isSpecialScheme(url.scheme_);
        if (c == '/') {
          state = S::RelativeSlash;
        } else if (special && c == '\\') {
          state = S::RelativeSlash;
        } else {
          url.username_ = base->username_;
          url.password_ = base->password_;
          url.host_ = base->host_;
          url.port_ = base->port_;
          url.path_ = base->path_;
          url.query_ = base->query_;
          if (c == '?') {
            url.query_ = "";
            state = S::Query;
          } else if (c == '#') {
            url.fragment_ = "";
            state = S::Fragment;
          } else if (c != kEOF) {
            url.query_.reset();
            Parser::shortenPath(url);
            state = S::Path;
            --pointer;
          }
        }
        break;

      case S::RelativeSlash:
        if (special && (c == '/' || c == '\\')) {
          state = S::SpecialAuthorityIgnoreSlashes;
        } else if (c == '/') {
          state = S::Authority;
        } else {
          url.username_ = base->username_;
          url.password_ = base->password_;
          url.host_ = base->host_;
          url.port_ = base->port_;
          state = S::Path;
          --pointer;
        }
        break;

      case S::SpecialAuthoritySlashes:
        if (c == '/' && remainingStartsWith('/')) {
          state = S::SpecialAuthorityIgnoreSlashes;
          ++pointer;
        } else {
          state = S::SpecialAuthorityIgnoreSlashes;
          --pointer;
        }
        break;

      case S::SpecialAuthorityIgnoreSlashes:
        if (c != '/' && c != '\\') {
          state = S::Authority;
          --pointer;
        }
        break;

      case S::Authority:
        if (c == '@') {
          if (atSignSeen) buffer.insert(0, "%40");
          atSignSeen = true;
          for (unsigned char b : buffer) {
            if (b == ':' && !passwordTokenSeen) {
              passwordTokenSeen = true;
              continue;
            }
            appendPercentEncodedByte(passwordTokenSeen ? url.password_ : url.username_, b, EncodeSet::Userinfo);
          }
          buffer.clear();
        } else if (c == kEOF || c == '/' || c == '?' || c == '#' || (special && c == '\\')) {
          if (atSignSeen && buffer.empty()) return false;
          pointer -= static_cast<long>(codePointCount(buffer)) + 1;
          buffer.clear();
          state = S::Host;
        } else {
          appendUtf8Cp(buffer, c);
        }
        break;

      case S::Host:
      case S::Hostname:
        if (hasOverride && url.scheme_ == "file") {
          --pointer;
          state = S::FileHost;
        } else if (c == ':' && !insideBrackets) {
          if (buffer.empty()) return false;
          if (stateOverride == S::Hostname) return false;
          auto host = parseHost(buffer, !special);
          if (!host) return false;
          url.host_ = *host;
          buffer.clear();
          state = S::Port;
        } else if (c == kEOF || c == '/' || c == '?' || c == '#' || (special && c == '\\')) {
          --pointer;
          if (special && buffer.empty()) return false;
          if (hasOverride && buffer.empty() && (url.includesCredentials() || url.port_)) return false;
          auto host = parseHost(buffer, !special);
          if (!host) return false;
          url.host_ = *host;
          buffer.clear();
          state = S::PathStart;
          if (hasOverride) return true;
        } else {
          if (c == '[') insideBrackets = true;
          if (c == ']') insideBrackets = false;
          appendUtf8Cp(buffer, c);
        }
        break;

      case S::Port:
        if (c != kEOF && isDigit(c)) {
          buffer.push_back(static_cast<char>(c));
        } else if (c == kEOF || c == '/' || c == '?' || c == '#' || (special && c == '\\') || hasOverride) {
          if (!buffer.empty()) {
            uint32_t port = 0;
            for (char d : buffer) {
              port = port * 10 + static_cast<uint32_t>(d - '0');
              if (port > 65535) return false;
            }
            url.port_ = defaultPortFor(url.scheme_) == std::optional<uint16_t>(static_cast<uint16_t>(port))
                            ? std::nullopt
                            : std::optional<uint16_t>(static_cast<uint16_t>(port));
            buffer.clear();
            if (hasOverride) return true;
          }
          if (hasOverride) return true;
          state = S::PathStart;
          --pointer;
        } else {
          return false;
        }
        break;

      case S::File:
        url.scheme_ = "file";
        url.host_ = Host{};
        if (c == '/' || c == '\\') {
          state = S::FileSlash;
        } else if (base && base->scheme_ == "file") {
          url.host_ = base->host_;
          url.path_ = base->path_;
          url.query_ = base->query_;
          if (c == '?') {
            url.query_ = "";
            state = S::Query;
          } else if (c == '#') {
            url.fragment_ = "";
            state = S::Fragment;
          } else if (c != kEOF) {
            url.query_.reset();
            if (!startsWithWindowsDriveLetter(in, pointer)) Parser::shortenPath(url);
            else url.path_.clear();
            state = S::Path;
            --pointer;
          }
        } else {
          state = S::Path;
          --pointer;
        }
        break;

      case S::FileSlash:
        if (c == '/' || c == '\\') {
          state = S::FileHost;
        } else {
          if (base && base->scheme_ == "file") {
            url.host_ = base->host_;
            if (!startsWithWindowsDriveLetter(in, pointer) && !base->path_.empty() &&
                Parser::isNormalizedWindowsDriveLetter(base->path_[0]))
              url.path_.push_back(base->path_[0]);
          }
          state = S::Path;
          --pointer;
        }
        break;

      case S::FileHost:
        if (c == kEOF || c == '/' || c == '\\' || c == '?' || c == '#') {
          --pointer;
          if (!hasOverride && Parser::isWindowsDriveLetter(buffer)) {
            state = S::Path;  // the buffer is kept: the path state consumes it as the drive letter
          } else if (buffer.empty()) {
            url.host_ = Host{};
            if (hasOverride) return true;
            state = S::PathStart;
          } else {
            auto host = parseHost(buffer, false);
            if (!host) return false;
            if (host->kind == Host::Kind::Domain && host->domainOrOpaque == "localhost") host = Host{};
            url.host_ = *host;
            if (hasOverride) return true;
            buffer.clear();
            state = S::PathStart;
          }
        } else {
          appendUtf8Cp(buffer, c);
        }
        break;

      case S::PathStart:
        if (special) {
          state = S::Path;
          if (c != '/' && c != '\\') --pointer;
        } else if (!hasOverride && c == '?') {
          url.query_ = "";
          state = S::Query;
        } else if (!hasOverride && c == '#') {
          url.fragment_ = "";
          state = S::Fragment;
        } else if (c != kEOF) {
          state = S::Path;
          if (c != '/') --pointer;
        } else if (hasOverride && !url.host_) {
          url.path_.push_back("");
        }
        break;

      case S::Path:
        if (c == kEOF || c == '/' || (special && c == '\\') || (!hasOverride && (c == '?' || c == '#'))) {
          const bool slash = c == '/' || (special && c == '\\');
          if (isDoubleDot(buffer)) {
            Parser::shortenPath(url);
            if (!slash) url.path_.push_back("");
          } else if (isSingleDot(buffer) && !slash) {
            url.path_.push_back("");
          } else if (!isSingleDot(buffer)) {
            if (url.scheme_ == "file" && url.path_.empty() && Parser::isWindowsDriveLetter(buffer)) buffer[1] = ':';
            url.path_.push_back(buffer);
          }
          buffer.clear();
          if (c == '?') {
            url.query_ = "";
            state = S::Query;
          }
          if (c == '#') {
            url.fragment_ = "";
            state = S::Fragment;
          }
        } else {
          appendPercentEncodedCp(buffer, c, EncodeSet::Path);
        }
        break;

      case S::OpaquePath:
        if (c == '?') {
          url.query_ = "";
          state = S::Query;
        } else if (c == '#') {
          url.fragment_ = "";
          state = S::Fragment;
        } else if (c == ' ') {  // a space before the query or fragment would be stripped by the setters: keep it
          if (remainingStartsWith('?') || remainingStartsWith('#')) url.opaquePathValue_ += "%20";
          else url.opaquePathValue_.push_back(' ');
        } else if (c != kEOF) {
          appendPercentEncodedCp(url.opaquePathValue_, c, EncodeSet::C0Control);
        }
        break;

      case S::Query:
        if ((!hasOverride && c == '#') || c == kEOF) {
          EncodeSet set = special ? EncodeSet::SpecialQuery : EncodeSet::Query;
          if (queryEncoding && *queryEncoding != encoding::EncodingId::Utf8 && special && url.scheme_ != "ws" &&
              url.scheme_ != "wss") {
            Bytes bytes = encoding::encodeLegacy(utf8ToString(buffer), *queryEncoding, true);
            for (uint8_t b : bytes) appendPercentEncodedByte(*url.query_, b, set);
          } else {
            for (unsigned char b : buffer) appendPercentEncodedByte(*url.query_, b, set);
          }
          buffer.clear();
          if (c == '#') {
            url.fragment_ = "";
            state = S::Fragment;
          }
        } else {
          appendUtf8Cp(buffer, c);
        }
        break;

      case S::Fragment:
        if (c != kEOF) appendPercentEncodedCp(*url.fragment_, c, EncodeSet::Fragment);
        break;

      case S::None: return false;
    }
    if (pointer >= n) return true;  // "if after a run pointer points to the EOF code point, break"
  }
}


// --- URL ------------------------------------------------------------------------------------------------------

bool URL::isSpecial() const { return isSpecialScheme(scheme_); }
std::optional<uint16_t> URL::defaultPort() const { return defaultPortFor(scheme_); }
// URL §4.1: "cannot have a username/password/port".
bool URL::cannotHaveUsernamePasswordPort() const { return !host_ || host_->kind == Host::Kind::Empty || scheme_ == "file"; }

URL URL::parse(StringView input, const URL* base) { return Parser::parse(toCodePoints(input), base, nullptr); }
URL URL::parse(StringView input, const URL* base, encoding::EncodingId queryEncoding) {
  return Parser::parse(toCodePoints(input), base, &queryEncoding);
}
URL URL::parse(std::string_view utf8, const URL* base) { return Parser::parse(utf8ToCodePoints(utf8), base, nullptr); }

URL URL::fromFilePath(const std::string& absolutePath) { return parse(std::string_view(pathToFileURL(absolutePath))); }

// URL serializer (§4.5 "URL path serializer", "URL serializer").
std::string URL::serializePath() const {
  if (opaquePath_) return opaquePathValue_;
  std::string out;
  for (const std::string& seg : path_) {
    out.push_back('/');
    out += seg;
  }
  return out;
}

std::string URL::serializeHost() const {
  if (!host_) return "";
  std::string out = host_->serialize();
  if (port_) out += ":" + std::to_string(*port_);
  return out;
}

std::string URL::serialize(bool excludeFragment) const {
  if (!valid_) return "";
  std::string out = scheme_ + ":";
  if (host_) {
    out += "//";
    if (includesCredentials()) {
      out += username_;
      if (!password_.empty()) out += ":" + password_;
      out += "@";
    }
    out += serializeHost();
  } else if (!opaquePath_ && path_.size() > 1 && path_[0].empty()) {
    out += "/.";  // keeps "web+demo:/.//not-a-host/" from re-parsing as an authority
  }
  out += serializePath();
  if (query_) out += "?" + *query_;
  if (!excludeFragment && fragment_) out += "#" + *fragment_;
  return out;
}

// URL §4.3 origin.
std::string URL::origin() const {
  if (!valid_) return "null";
  if (scheme_ == "blob") {
    URL inner = parse(std::string_view(serializePath()));
    if (inner.valid_ && (inner.scheme_ == "http" || inner.scheme_ == "https")) return inner.origin();
    return "null";
  }
  if (scheme_ == "http" || scheme_ == "https" || scheme_ == "ws" || scheme_ == "wss" || scheme_ == "ftp")
    return scheme_ + "://" + serializeHost();
  return "null";
}

bool URL::isSameOrigin(const URL& other) const {
  std::string a = origin(), b = other.origin();
  return a != "null" && a == b;
}

std::string URL::hostname() const { return host_ ? host_->serialize() : ""; }
std::string URL::portString() const { return port_ ? std::to_string(*port_) : ""; }
std::string URL::pathname() const { return serializePath(); }
std::string URL::search() const { return query_ && !query_->empty() ? "?" + *query_ : ""; }
std::string URL::hash() const { return fragment_ && !fragment_->empty() ? "#" + *fragment_ : ""; }

// --- API setters (URL §6.2): the basic URL parser with a state override ------------------------------------

bool URL::setHref(StringView v) {
  URL u = parse(v);
  if (!u.valid_) return false;
  *this = std::move(u);
  return true;
}

void URL::setProtocol(StringView v) {
  std::u32string in = toCodePoints(v);
  in.push_back(':');
  Parser::apply(*this, std::move(in), Parser::State::SchemeStart);
}

void URL::setUsername(StringView v) {
  if (cannotHaveUsernamePasswordPort()) return;
  username_.clear();
  for (char32_t c : toCodePoints(v)) appendPercentEncodedCp(username_, c, EncodeSet::Userinfo);
}

void URL::setPassword(StringView v) {
  if (cannotHaveUsernamePasswordPort()) return;
  password_.clear();
  for (char32_t c : toCodePoints(v)) appendPercentEncodedCp(password_, c, EncodeSet::Userinfo);
}

void URL::setHost(StringView v) {
  if (opaquePath_) return;
  Parser::apply(*this, toCodePoints(v), Parser::State::Host);
}

void URL::setHostname(StringView v) {
  if (opaquePath_) return;
  Parser::apply(*this, toCodePoints(v), Parser::State::Hostname);
}

void URL::setPort(StringView v) {
  if (cannotHaveUsernamePasswordPort()) return;
  if (v.empty()) {
    port_.reset();
    return;
  }
  Parser::apply(*this, toCodePoints(v), Parser::State::Port);
}

void URL::setPathname(StringView v) {
  if (opaquePath_) return;
  path_.clear();
  Parser::apply(*this, toCodePoints(v), Parser::State::PathStart);
}

void URL::setSearch(StringView v) {
  if (v.empty()) {
    query_.reset();
    Parser::stripTrailingSpacesFromOpaquePath(*this);
    return;
  }
  std::u32string in = toCodePoints(v);
  if (in[0] == '?') in.erase(0, 1);
  query_ = "";
  Parser::apply(*this, std::move(in), Parser::State::Query);
}

void URL::setHash(StringView v) {
  if (v.empty()) {
    fragment_.reset();
    Parser::stripTrailingSpacesFromOpaquePath(*this);
    return;
  }
  std::u32string in = toCodePoints(v);
  if (in[0] == '#') in.erase(0, 1);
  fragment_ = "";
  Parser::apply(*this, std::move(in), Parser::State::Fragment);
}

URL URL::withoutFragment() const {
  URL u = *this;
  u.fragment_.reset();
  return u;
}

std::optional<std::string> URL::toFilePath() const {
  if (!isFileURL()) return std::nullopt;
  return percentDecode(serializePath());
}

// --- percent-encoding (URL §1.3) --------------------------------------------------------------------------------

std::string percentEncode(std::string_view s, EncodeSet set, bool spaceAsPlus) {
  std::string out;
  for (unsigned char c : s) {
    if (spaceAsPlus && c == ' ') out.push_back('+');
    else appendPercentEncodedByte(out, c, set);
  }
  return out;
}

std::string percentEncode(StringView s, EncodeSet set, bool spaceAsPlus) {
  return percentEncode(std::string_view(utf16ToUtf8Exact(s)), set, spaceAsPlus);
}

// Percent-decode (§1.3): a "%" not followed by two hex digits stays.
std::string percentDecode(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && isASCIIHexDigit(static_cast<unsigned char>(s[i + 1])) &&
        isASCIIHexDigit(static_cast<unsigned char>(s[i + 2]))) {
      out.push_back(static_cast<char>(hexDigitValue(static_cast<unsigned char>(s[i + 1])) * 16 +
                                      hexDigitValue(static_cast<unsigned char>(s[i + 2]))));
      i += 2;
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

String percentDecodeToString(std::string_view s) { return utf8ToString(percentDecode(s)); }

// --- application/x-www-form-urlencoded (URL §5) --------------------------------------------------------------

std::vector<std::pair<String, String>> parseFormUrlEncoded(std::string_view bytes) {
  std::vector<std::pair<String, String>> out;
  size_t start = 0;
  while (start <= bytes.size()) {
    size_t amp = bytes.find('&', start);
    std::string_view seq = bytes.substr(start, amp == std::string_view::npos ? std::string_view::npos : amp - start);
    if (!seq.empty()) {
      size_t eq = seq.find('=');
      std::string name(seq.substr(0, eq)), value(eq == std::string_view::npos ? "" : seq.substr(eq + 1));
      std::replace(name.begin(), name.end(), '+', ' ');
      std::replace(value.begin(), value.end(), '+', ' ');
      out.emplace_back(percentDecodeToString(name), percentDecodeToString(value));
    }
    if (amp == std::string_view::npos) break;
    start = amp + 1;
  }
  return out;
}

std::string serializeFormUrlEncoded(const std::vector<std::pair<String, String>>& tuples) {
  std::string out;
  for (const auto& [name, value] : tuples) {
    if (!out.empty()) out.push_back('&');
    out += percentEncode(name.view(), EncodeSet::FormUrlEncoded, true);
    out.push_back('=');
    out += percentEncode(value.view(), EncodeSet::FormUrlEncoded, true);
  }
  return out;
}

// --- data: URLs (Fetch §4.3 "data: URL processor", MIME Sniffing §4 parse/serialize a MIME type) -----------

namespace {

bool isHttpTokenCp(unsigned char c) {
  return isASCIIAlphanumeric(c) || (c < 0x80 && std::string_view("!#$%&'*+-.^_`|~").find(static_cast<char>(c)) != std::string_view::npos);
}
bool isQuotedStringTokenCp(unsigned char c) { return c == '\t' || (c >= 0x20 && c <= 0x7E) || c >= 0x80; }
bool isHttpWhitespace(char c) { return c == '\t' || c == '\n' || c == '\r' || c == ' '; }

// Parses a MIME type; returns the serialization of the MIME type record, or nullopt for failure.
std::optional<std::string> parseAndSerializeMimeType(std::string_view input) {
  while (!input.empty() && isASCIIWhitespace(static_cast<unsigned char>(input.front()))) input.remove_prefix(1);
  while (!input.empty() && isASCIIWhitespace(static_cast<unsigned char>(input.back()))) input.remove_suffix(1);
  size_t slash = input.find('/');
  if (slash == std::string_view::npos || slash == 0) return std::nullopt;
  std::string_view type = input.substr(0, slash);
  if (!std::all_of(type.begin(), type.end(), [](char c) { return isHttpTokenCp(static_cast<unsigned char>(c)); }))
    return std::nullopt;
  size_t pos = slash + 1;
  size_t semi = input.find(';', pos);
  std::string_view subtype = input.substr(pos, semi == std::string_view::npos ? std::string_view::npos : semi - pos);
  while (!subtype.empty() && isASCIIWhitespace(static_cast<unsigned char>(subtype.back()))) subtype.remove_suffix(1);
  if (subtype.empty() || !std::all_of(subtype.begin(), subtype.end(), [](char c) { return isHttpTokenCp(static_cast<unsigned char>(c)); }))
    return std::nullopt;
  std::string out = toASCIILowerString(type) + "/" + toASCIILowerString(subtype);
  std::vector<std::pair<std::string, std::string>> params;
  pos = semi == std::string_view::npos ? input.size() : semi;
  while (pos < input.size()) {
    ++pos;  // skip ";"
    while (pos < input.size() && isASCIIWhitespace(static_cast<unsigned char>(input[pos]))) ++pos;
    size_t nameEnd = pos;
    while (nameEnd < input.size() && input[nameEnd] != ';' && input[nameEnd] != '=') ++nameEnd;
    std::string name = toASCIILowerString(input.substr(pos, nameEnd - pos));
    pos = nameEnd;
    if (pos >= input.size()) break;
    if (input[pos] == ';') continue;
    ++pos;  // skip "="
    std::string value;
    if (pos < input.size() && input[pos] == '"') {
      ++pos;
      while (pos < input.size()) {
        if (input[pos] == '\\') {
          ++pos;
          if (pos >= input.size()) {
            value.push_back('\\');
            break;
          }
          value.push_back(input[pos++]);
        } else if (input[pos] == '"') {
          ++pos;
          break;
        } else {
          value.push_back(input[pos++]);
        }
      }
      while (pos < input.size() && input[pos] != ';') ++pos;
    } else {
      size_t end = input.find(';', pos);
      if (end == std::string_view::npos) end = input.size();
      value = std::string(input.substr(pos, end - pos));
      while (!value.empty() && isASCIIWhitespace(static_cast<unsigned char>(value.back()))) value.pop_back();
      pos = end;
      if (value.empty()) continue;
    }
    if (name.empty() || !std::all_of(name.begin(), name.end(), [](char c) { return isHttpTokenCp(static_cast<unsigned char>(c)); }) ||
        !std::all_of(value.begin(), value.end(), [](char c) { return isQuotedStringTokenCp(static_cast<unsigned char>(c)); }))
      continue;
    if (std::any_of(params.begin(), params.end(), [&](const auto& p) { return p.first == name; })) continue;
    params.emplace_back(std::move(name), std::move(value));
  }
  for (const auto& [name, value] : params) {
    out += ";" + name + "=";
    if (value.empty() || !std::all_of(value.begin(), value.end(), [](char c) { return isHttpTokenCp(static_cast<unsigned char>(c)); })) {
      out.push_back('"');
      for (char c : value) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
      }
      out.push_back('"');
    } else {
      out += value;
    }
  }
  return out;
}

}  // namespace

std::optional<DataURLResult> processDataURL(const URL& url) {
  if (!url.isValid() || !url.isDataURL()) return std::nullopt;
  std::string s = url.serialize(true).substr(5);  // drop "data:"
  size_t comma = s.find(',');
  if (comma == std::string::npos) return std::nullopt;
  std::string_view mimeView = std::string_view(s).substr(0, comma);
  while (!mimeView.empty() && isHttpWhitespace(mimeView.front())) mimeView.remove_prefix(1);
  while (!mimeView.empty() && isHttpWhitespace(mimeView.back())) mimeView.remove_suffix(1);
  std::string mime(mimeView);
  std::string body = percentDecode(std::string_view(s).substr(comma + 1));
  DataURLResult result;
  // Ends with U+003B (;), optional ASCII whitespace, then an ASCII case-insensitive "base64".
  if (mime.size() >= 6 && toASCIILowerString(mime.substr(mime.size() - 6)) == "base64") {
    std::string head = mime.substr(0, mime.size() - 6);
    while (!head.empty() && isASCIIWhitespace(static_cast<unsigned char>(head.back()))) head.pop_back();
    if (!head.empty() && head.back() == ';') {
      head.pop_back();
      auto decoded = forgivingBase64Decode(body);
      if (!decoded) return std::nullopt;
      result.body = std::move(*decoded);
      mime = head;
    } else {
      result.body.assign(body.begin(), body.end());
    }
  } else {
    result.body.assign(body.begin(), body.end());
  }
  if (!mime.empty() && mime[0] == ';') mime = "text/plain" + mime;
  std::optional<std::string> parsed = parseAndSerializeMimeType(mime);
  result.mimeType = parsed ? *parsed : "text/plain;charset=US-ASCII";
  return result;
}

}  // namespace web::url
