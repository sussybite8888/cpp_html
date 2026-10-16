// URL skeleton. The full state machine is the url package; this version
// parses the common shape "scheme://host[:port]/path?query#fragment" and
// file: URLs well enough for html_render to open local files. Every API is
// present so dependents compile; the conformance runner reports progress.
#include "url/url.h"

#include <algorithm>

#include "base/base64.h"
#include "base/file.h"
#include "base/string_utils.h"
#include "base/utf.h"
#include "unicode/idna.h"

namespace web::url {

namespace {
bool isSpecialScheme(std::string_view s) {
  return s == "http" || s == "https" || s == "ws" || s == "wss" || s == "ftp" || s == "file";
}
std::optional<uint16_t> defaultPortFor(std::string_view s) {
  if (s == "http" || s == "ws") return 80;
  if (s == "https" || s == "wss") return 443;
  if (s == "ftp") return 21;
  return std::nullopt;
}
}  // namespace

std::string Host::serialize() const {
  switch (kind) {
    case Kind::Empty: return "";
    case Kind::Domain:
    case Kind::Opaque: return domainOrOpaque;
    case Kind::IPv4: {
      return std::to_string(ipv4 >> 24) + "." + std::to_string((ipv4 >> 16) & 255) + "." + std::to_string((ipv4 >> 8) & 255) +
             "." + std::to_string(ipv4 & 255);
    }
    case Kind::IPv6: {
      // Compress the longest run of zeros (URL §3.5.6 IPv6 serializer).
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

bool URL::isSpecial() const { return isSpecialScheme(scheme_); }
std::optional<uint16_t> URL::defaultPort() const { return defaultPortFor(scheme_); }
bool URL::cannotHaveUsernamePasswordPort() const { return !host_ || host_->kind == Host::Kind::Empty || scheme_ == "file"; }

URL URL::parse(StringView input, const URL* base) {
  // Strip leading/trailing C0 controls and spaces, remove tab/newline.
  std::string ascii;
  size_t b = 0, e = input.size();
  while (b < e && input[b] <= 0x20) ++b;
  while (e > b && input[e - 1] <= 0x20) --e;
  std::u16string cleaned;
  for (size_t i = b; i < e; ++i)
    if (input[i] != '\t' && input[i] != '\n' && input[i] != '\r') cleaned.push_back(input[i]);
  // Non-ASCII is percent-encoded as UTF-8 for this simplified parser.
  std::string utf8 = utf16ToUtf8(cleaned);
  return parse(std::string_view(utf8), base);
}

URL URL::parse(std::string_view input, const URL* base) {
  URL url;
  // Scheme.
  size_t colon = input.find(':');
  bool hasScheme = false;
  if (colon != std::string_view::npos && colon > 0 && isASCIIAlpha(static_cast<unsigned char>(input[0]))) {
    hasScheme = true;
    for (size_t i = 1; i < colon; ++i) {
      unsigned char c = static_cast<unsigned char>(input[i]);
      if (!(isASCIIAlphanumeric(c) || c == '+' || c == '-' || c == '.')) {
        hasScheme = false;
        break;
      }
    }
  }
  std::string_view rest;
  if (hasScheme) {
    url.scheme_ = toASCIILowerString(input.substr(0, colon));
    rest = input.substr(colon + 1);
  } else {
    if (!base || !base->valid_) return URL();
    url.scheme_ = base->scheme_;
    rest = input;
    if (base->opaquePath_) {
      if (!rest.empty() && rest[0] == '#') {
        url = *base;
        url.fragment_ = percentEncode(rest.substr(1), EncodeSet::Fragment);
        return url;
      }
      return URL();
    }
  }
  bool special = isSpecialScheme(url.scheme_);
  // Split fragment and query.
  std::string_view fragment, query;
  bool hasFragment = false, hasQuery = false;
  if (size_t h = rest.find('#'); h != std::string_view::npos) {
    fragment = rest.substr(h + 1);
    hasFragment = true;
    rest = rest.substr(0, h);
  }
  if (size_t q = rest.find('?'); q != std::string_view::npos) {
    query = rest.substr(q + 1);
    hasQuery = true;
    rest = rest.substr(0, q);
  }
  auto normalizeSlashes = [&](std::string_view s) {
    std::string out(s);
    if (special)
      for (char& c : out)
        if (c == '\\') c = '/';
    return out;
  };
  std::string restStr = normalizeSlashes(rest);
  rest = restStr;

  bool hasAuthority = rest.substr(0, 2) == "//";
  if (hasAuthority) {
    rest = rest.substr(2);
    size_t end = rest.find('/');
    std::string_view authority = rest.substr(0, end);
    rest = end == std::string_view::npos ? std::string_view() : rest.substr(end);
    if (size_t at = authority.rfind('@'); at != std::string_view::npos) {
      std::string_view cred = authority.substr(0, at);
      authority = authority.substr(at + 1);
      size_t c = cred.find(':');
      url.username_ = percentEncode(cred.substr(0, c), EncodeSet::Userinfo);
      if (c != std::string_view::npos) url.password_ = percentEncode(cred.substr(c + 1), EncodeSet::Userinfo);
    }
    std::string_view hostPart = authority;
    if (!authority.empty() && authority[0] == '[') {
      size_t close = authority.find(']');
      if (close == std::string_view::npos) return URL();
      hostPart = authority.substr(0, close + 1);
      authority = authority.substr(close + 1);
      if (!authority.empty() && authority[0] != ':') return URL();
    } else if (size_t c = authority.rfind(':'); c != std::string_view::npos) {
      hostPart = authority.substr(0, c);
      authority = authority.substr(c);
    } else {
      authority = std::string_view();
    }
    if (!authority.empty()) {  // ":port"
      std::string_view portStr = authority.substr(1);
      if (!portStr.empty()) {
        uint32_t port = 0;
        for (char c : portStr) {
          if (!isASCIIDigit(static_cast<unsigned char>(c))) return URL();
          port = port * 10 + static_cast<uint32_t>(c - '0');
          if (port > 65535) return URL();
        }
        if (defaultPortFor(url.scheme_) != port) url.port_ = static_cast<uint16_t>(port);
      }
    }
    if (special && hostPart.empty() && url.scheme_ != "file") return URL();
    auto host = parseHost(hostPart, !special);
    if (!host) return URL();
    url.host_ = *host;
  } else if (!hasScheme && base) {
    // Relative reference: inherit authority (and path for relative paths).
    url.username_ = base->username_;
    url.password_ = base->password_;
    url.host_ = base->host_;
    url.port_ = base->port_;
    if (rest.empty()) {
      url.path_ = base->path_;
      if (!hasQuery) {
        url.query_ = base->query_;
      }
    } else if (rest[0] != '/') {
      url.path_ = base->path_;
      if (!url.path_.empty()) url.path_.pop_back();
    }
  } else if (special) {
    if (url.scheme_ == "file") {
      url.host_ = Host{};
      if (base && base->scheme_ == "file" && !rest.empty() && rest[0] != '/') {
        url.host_ = base->host_;
        url.path_ = base->path_;
        if (!url.path_.empty()) url.path_.pop_back();
      } else if (base && base->scheme_ == "file" && rest.empty()) {
        url = *base;
        url.fragment_.reset();
        url.query_.reset();
      }
    } else {
      // "http:foo" with a base of the same scheme behaves relative (special
      // relative-or-authority state); without a base it needs a host.
      if (base && base->scheme_ == url.scheme_) {
        url.host_ = base->host_;
        url.port_ = base->port_;
        if (!rest.empty() && rest[0] != '/') {
          url.path_ = base->path_;
          if (!url.path_.empty()) url.path_.pop_back();
        }
      } else {
        // Leading slashes followed by authority handled above; otherwise fail.
        size_t slashes = 0;
        while (slashes < rest.size() && rest[slashes] == '/') ++slashes;
        if (slashes == 0) return URL();
        std::string again = url.scheme_ + "://" + std::string(rest.substr(slashes));
        if (hasQuery) again += "?" + std::string(query);
        if (hasFragment) again += "#" + std::string(fragment);
        return parse(std::string_view(again), nullptr);
      }
    }
  } else {
    // Non-special scheme without authority: opaque path unless it starts with '/'.
    if (rest.empty() || rest[0] != '/') {
      url.opaquePath_ = true;
      url.opaquePathValue_ = percentEncode(rest, EncodeSet::C0Control);
    }
  }

  if (!url.opaquePath_) {
    // Path segments with dot-segment removal.
    std::string_view p = rest;
    if (!p.empty() && p[0] == '/') p = p.substr(1);
    if (!rest.empty() || hasAuthority) {
      if (!rest.empty() && rest[0] == '/') url.path_.clear();
      size_t start = 0;
      bool any = !rest.empty();
      while (any) {
        size_t slash = p.find('/', start);
        std::string_view seg = p.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        bool last = slash == std::string_view::npos;
        std::string lowered = toASCIILowerString(seg);
        bool isDot = seg == "." || lowered == "%2e";
        bool isDotDot = seg == ".." || lowered == ".%2e" || lowered == "%2e." || lowered == "%2e%2e";
        if (isDotDot) {
          if (!url.path_.empty() && !(url.scheme_ == "file" && url.path_.size() == 1 && url.path_[0].size() == 2 &&
                                       isASCIIAlpha(static_cast<unsigned char>(url.path_[0][0])) && url.path_[0][1] == ':'))
            url.path_.pop_back();
          if (last) url.path_.push_back("");
        } else if (isDot) {
          if (last) url.path_.push_back("");
        } else {
          url.path_.push_back(percentEncode(seg, EncodeSet::Path));
        }
        if (last) break;
        start = slash + 1;
      }
    }
    if (special && url.path_.empty()) url.path_.push_back("");
  }
  if (hasQuery) url.query_ = percentEncode(query, special ? EncodeSet::SpecialQuery : EncodeSet::Query);
  if (hasFragment) url.fragment_ = percentEncode(fragment, EncodeSet::Fragment);
  url.valid_ = true;
  return url;
}

URL URL::fromFilePath(const std::string& absolutePath) { return parse(std::string_view(pathToFileURL(absolutePath))); }

std::string URL::serializePath() const {
  if (opaquePath_) return opaquePathValue_;
  std::string out;
  for (const std::string& seg : path_) out += "/" + seg;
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
    out += "/.";
  }
  out += serializePath();
  if (query_) out += "?" + *query_;
  if (!excludeFragment && fragment_) out += "#" + *fragment_;
  return out;
}

std::string URL::origin() const {
  if (scheme_ == "blob") {
    URL inner = parse(std::string_view(serializePath()));
    if (inner.valid_ && (inner.scheme_ == "http" || inner.scheme_ == "https" || inner.scheme_ == "file")) return inner.origin();
    return "null";
  }
  if (scheme_ == "http" || scheme_ == "https" || scheme_ == "ws" || scheme_ == "wss" || scheme_ == "ftp") return scheme_ + "://" + serializeHost();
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

bool URL::setHref(StringView v) {
  URL u = parse(v);
  if (!u.valid_) return false;
  *this = u;
  return true;
}
// Setters with state override are part of the url package.
void URL::setProtocol(StringView) {}
void URL::setUsername(StringView v) {
  if (!cannotHaveUsernamePasswordPort()) username_ = percentEncode(v, EncodeSet::Userinfo);
}
void URL::setPassword(StringView v) {
  if (!cannotHaveUsernamePasswordPort()) password_ = percentEncode(v, EncodeSet::Userinfo);
}
void URL::setHost(StringView) {}
void URL::setHostname(StringView) {}
void URL::setPort(StringView) {}
void URL::setPathname(StringView) {}
void URL::setSearch(StringView v) {
  std::string s = utf16ToUtf8(v);
  if (s.empty()) {
    query_.reset();
    return;
  }
  if (s[0] == '?') s = s.substr(1);
  query_ = percentEncode(std::string_view(s), isSpecial() ? EncodeSet::SpecialQuery : EncodeSet::Query);
}
void URL::setHash(StringView v) {
  std::string s = utf16ToUtf8(v);
  if (s.empty()) {
    fragment_.reset();
    return;
  }
  if (s[0] == '#') s = s.substr(1);
  fragment_ = percentEncode(std::string_view(s), EncodeSet::Fragment);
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

// --- percent encoding ---------------------------------------------------------------

namespace {
bool inSet(unsigned char c, EncodeSet set) {
  if (c < 0x20 || c > 0x7E) return true;  // C0 control set
  switch (set) {
    case EncodeSet::C0Control: return false;
    case EncodeSet::Fragment: return c == ' ' || c == '"' || c == '<' || c == '>' || c == '`';
    case EncodeSet::Query: return c == ' ' || c == '"' || c == '#' || c == '<' || c == '>';
    case EncodeSet::SpecialQuery: return c == ' ' || c == '"' || c == '#' || c == '<' || c == '>' || c == '\'';
    case EncodeSet::Path: return c == ' ' || c == '"' || c == '#' || c == '<' || c == '>' || c == '?' || c == '`' || c == '{' || c == '}';
    case EncodeSet::Userinfo:
      return inSet(c, EncodeSet::Path) || c == '/' || c == ':' || c == ';' || c == '=' || c == '@' || (c >= '[' && c <= '^') || c == '|';
    case EncodeSet::Component: return inSet(c, EncodeSet::Userinfo) || (c >= '$' && c <= '&') || c == '+' || c == ',';
    case EncodeSet::FormUrlEncoded: return inSet(c, EncodeSet::Component) || c == '!' || (c >= '\'' && c <= ')') || c == '~';
  }
  return false;
}
}  // namespace

std::string percentEncode(std::string_view s, EncodeSet set, bool spaceAsPlus) {
  std::string out;
  for (unsigned char c : s) {
    if (spaceAsPlus && c == ' ') {
      out.push_back('+');
    } else if (inSet(c, set)) {
      out.push_back('%');
      out += toHex(c, 2);
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  return out;
}

std::string percentEncode(StringView s, EncodeSet set, bool spaceAsPlus) { return percentEncode(std::string_view(utf16ToUtf8(s)), set, spaceAsPlus); }

std::string percentDecode(std::string_view s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && isASCIIHexDigit(static_cast<unsigned char>(s[i + 1])) &&
        isASCIIHexDigit(static_cast<unsigned char>(s[i + 2]))) {
      out.push_back(static_cast<char>(hexDigitValue(static_cast<unsigned char>(s[i + 1])) * 16 + hexDigitValue(static_cast<unsigned char>(s[i + 2]))));
      i += 2;
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

String percentDecodeToString(std::string_view s) { return String::fromUtf8(percentDecode(s)); }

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

std::optional<DataURLResult> processDataURL(const URL& url) {
  if (!url.isDataURL()) return std::nullopt;
  std::string s = url.serialize();
  s = s.substr(5);  // "data:"
  if (size_t h = s.find('#'); h != std::string::npos) s = s.substr(0, h);
  size_t comma = s.find(',');
  if (comma == std::string::npos) return std::nullopt;
  std::string mime = stripASCIIWhitespace(s.substr(0, comma));
  std::string body = percentDecode(s.substr(comma + 1));
  DataURLResult result;
  bool base64 = false;
  std::string lowerMime = toASCIILowerString(mime);
  if (lowerMime.size() >= 7 && lowerMime.compare(lowerMime.size() - 7, 7, ";base64") == 0) {
    base64 = true;
    mime = mime.substr(0, mime.size() - 7);
  } else if (size_t pos = lowerMime.find(";base64;"); pos != std::string::npos) {
    base64 = true;
    mime.erase(pos, 7);
  }
  if (base64) {
    auto decoded = forgivingBase64Decode(body);
    if (!decoded) return std::nullopt;
    result.body = *decoded;
  } else {
    result.body.assign(body.begin(), body.end());
  }
  if (mime.empty() || mime[0] == ';') mime = "text/plain;charset=US-ASCII" + (mime.empty() ? "" : mime.substr(0));
  result.mimeType = mime;
  return result;
}

std::optional<Host> parseHost(std::string_view input, bool isNotSpecial) {
  Host host;
  if (input.empty()) {
    host.kind = Host::Kind::Empty;
    return host;
  }
  if (input[0] == '[') {
    if (input.back() != ']') return std::nullopt;
    std::string_view inner = input.substr(1, input.size() - 2);
    // Minimal IPv6: hex groups with one optional "::".
    host.kind = Host::Kind::IPv6;
    std::vector<uint16_t> head, tail;
    bool seenCompress = false;
    size_t i = 0;
    std::vector<uint16_t>* cur = &head;
    while (i <= inner.size()) {
      size_t colon = inner.find(':', i);
      std::string_view part = inner.substr(i, colon == std::string_view::npos ? std::string_view::npos : colon - i);
      if (part.empty()) {
        if (colon == std::string_view::npos) break;
        if (seenCompress && i != 0) return std::nullopt;
        seenCompress = true;
        cur = &tail;
        i = colon + 1;
        if (i < inner.size() && inner[i] == ':') ++i;
        continue;
      }
      if (part.size() > 4) return std::nullopt;
      uint32_t v = 0;
      for (char c : part) {
        int d = hexDigitValue(static_cast<unsigned char>(c));
        if (d < 0) return std::nullopt;
        v = v * 16 + static_cast<uint32_t>(d);
      }
      cur->push_back(static_cast<uint16_t>(v));
      if (colon == std::string_view::npos) break;
      i = colon + 1;
    }
    if (head.size() + tail.size() > 8 || (!seenCompress && head.size() != 8)) return std::nullopt;
    for (size_t k = 0; k < head.size(); ++k) host.ipv6[k] = head[k];
    for (size_t k = 0; k < tail.size(); ++k) host.ipv6[8 - tail.size() + k] = tail[k];
    return host;
  }
  if (isNotSpecial) {
    host.kind = Host::Kind::Opaque;
    host.domainOrOpaque = percentEncode(input, EncodeSet::C0Control);
    return host;
  }
  std::string decoded = percentDecode(input);
  auto ascii = unicode::domainToASCII(String::fromUtf8(decoded));
  if (!ascii || ascii->empty()) return std::nullopt;
  for (unsigned char c : *ascii)
    if (c <= 0x20 || c == '#' || c == '/' || c == ':' || c == '<' || c == '>' || c == '?' || c == '@' || c == '[' || c == '\\' ||
        c == ']' || c == '^' || c == '|' || c == '%' || c == 0x7F)
      return std::nullopt;
  // IPv4 if the last label is numeric.
  size_t lastDot = ascii->rfind('.');
  std::string last = lastDot == std::string::npos ? *ascii : ascii->substr(lastDot + 1);
  if (last.empty() && lastDot != std::string::npos) {
    ascii->pop_back();
    lastDot = ascii->rfind('.');
    last = lastDot == std::string::npos ? *ascii : ascii->substr(lastDot + 1);
  }
  bool numeric = !last.empty() && (std::all_of(last.begin(), last.end(), [](char c) { return isASCIIDigit(static_cast<unsigned char>(c)); }) ||
                                   (last.size() > 2 && last[0] == '0' && (last[1] == 'x' || last[1] == 'X')));
  if (numeric) {
    std::vector<uint64_t> parts;
    size_t start = 0;
    while (true) {
      size_t dot = ascii->find('.', start);
      std::string part = ascii->substr(start, dot == std::string::npos ? std::string::npos : dot - start);
      uint64_t v = 0;
      int base = 10;
      if (part.size() > 1 && part[0] == '0' && (part[1] == 'x' || part[1] == 'X')) {
        base = 16;
        part = part.substr(2);
      } else if (part.size() > 1 && part[0] == '0') {
        base = 8;
        part = part.substr(1);
      }
      for (char c : part) {
        int d = hexDigitValue(static_cast<unsigned char>(c));
        if (d < 0 || d >= base) return std::nullopt;
        v = v * base + static_cast<uint64_t>(d);
        if (v > 0xFFFFFFFFull) return std::nullopt;
      }
      parts.push_back(v);
      if (dot == std::string::npos) break;
      start = dot + 1;
    }
    if (parts.size() > 4) return std::nullopt;
    uint64_t ipv4 = parts.back();
    if (ipv4 >= (1ull << (8 * (5 - parts.size())))) return std::nullopt;
    for (size_t k = 0; k + 1 < parts.size(); ++k) {
      if (parts[k] > 255) return std::nullopt;
      ipv4 += parts[k] << (8 * (3 - k));
    }
    host.kind = Host::Kind::IPv4;
    host.ipv4 = static_cast<uint32_t>(ipv4);
    return host;
  }
  host.kind = Host::Kind::Domain;
  host.domainOrOpaque = *ascii;
  return host;
}

}  // namespace web::url
