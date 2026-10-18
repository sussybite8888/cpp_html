// WHATWG URL Standard.
//
// URL is a parsed URL record (scheme, username, password, host, port, path,
// query, fragment) with the standard's serializer and getters/setters. The
// parser is the full state machine including state override (for the
// setters), special schemes, IPv4/IPv6/opaque hosts, IDNA via unicode::
// domainToASCII, percent-encode sets, and Windows drive letters for file:.
// URLs are byte strings internally (ASCII after parsing); inputs are USVString.
//
// Conformance: third_party/whatwg/urltestdata.json and setters_tests.json
// (tests/conformance/url).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/bytes.h"
#include "base/string.h"
#include "encoding/encoding.h"

namespace web::url {

struct Host {
  enum class Kind : uint8_t { Empty, Domain, IPv4, IPv6, Opaque };
  Kind kind = Kind::Empty;
  std::string domainOrOpaque;  // ASCII (punycoded) domain or opaque host
  uint32_t ipv4 = 0;
  uint16_t ipv6[8] = {};
  std::string serialize() const;
  bool operator==(const Host&) const = default;
};

class URL {
 public:
  URL() = default;  // invalid/empty URL
  // Parses `input` against an optional base. Returns an invalid URL (isValid()
  // false) on failure, as the spec's "failure".
  static URL parse(StringView input, const URL* base = nullptr);
  static URL parse(std::string_view utf8Input, const URL* base = nullptr);
  // Query strings of special non-ws(s) URLs are encoded in `queryEncoding` (URL §4.4 query state).
  static URL parse(StringView input, const URL* base, encoding::EncodingId queryEncoding);
  static URL fromFilePath(const std::string& absolutePath);

  bool isValid() const { return valid_; }
  explicit operator bool() const { return valid_; }

  // Record components.
  const std::string& scheme() const { return scheme_; }
  const std::string& username() const { return username_; }
  const std::string& password() const { return password_; }
  const std::optional<Host>& host() const { return host_; }
  std::optional<uint16_t> port() const { return port_; }
  const std::vector<std::string>& path() const { return path_; }  // segments (special or non-opaque)
  bool hasOpaquePath() const { return opaquePath_; }
  const std::string& opaquePath() const { return opaquePathValue_; }
  const std::optional<std::string>& query() const { return query_; }
  const std::optional<std::string>& fragment() const { return fragment_; }
  bool isSpecial() const;
  bool includesCredentials() const { return !username_.empty() || !password_.empty(); }
  bool cannotHaveUsernamePasswordPort() const;
  std::optional<uint16_t> defaultPort() const;  // for the scheme

  // Serialization (ASCII).
  std::string serialize(bool excludeFragment = false) const;
  std::string serializePath() const;
  std::string serializeHost() const;  // host with port
  std::string origin() const;         // ASCII serialization of the origin ("null" for opaque)
  bool isSameOrigin(const URL& other) const;
  String toString() const { return String::fromLatin1(serialize()); }

  // API getters (URL interface), ASCII strings.
  std::string href() const { return serialize(); }
  std::string protocol() const { return scheme_ + ":"; }
  std::string hostname() const;
  std::string portString() const;
  std::string pathname() const;
  std::string search() const;  // "?q" or ""
  std::string hash() const;    // "#f" or ""

  // API setters ("basic URL parser" with state override); return false when
  // the input was rejected (state remains unchanged as the spec requires).
  bool setHref(StringView v);
  void setProtocol(StringView v);
  void setUsername(StringView v);
  void setPassword(StringView v);
  void setHost(StringView v);
  void setHostname(StringView v);
  void setPort(StringView v);
  void setPathname(StringView v);
  void setSearch(StringView v);
  void setHash(StringView v);

  // Returns a copy with the fragment removed (for resource keys).
  URL withoutFragment() const;
  bool isFileURL() const { return scheme_ == "file"; }
  bool isDataURL() const { return scheme_ == "data"; }
  bool isBlobURL() const { return scheme_ == "blob"; }
  bool isHttpFamily() const { return scheme_ == "http" || scheme_ == "https"; }
  // Local file path for file: URLs (percent-decoded), nullopt otherwise.
  std::optional<std::string> toFilePath() const;

  bool operator==(const URL& o) const { return valid_ == o.valid_ && serialize() == o.serialize(); }

 private:
  friend class Parser;
  bool valid_ = false;
  std::string scheme_, username_, password_;
  std::optional<Host> host_;
  std::optional<uint16_t> port_;
  std::vector<std::string> path_;
  bool opaquePath_ = false;
  std::string opaquePathValue_;
  std::optional<std::string> query_, fragment_;
};

// Percent-encoding helpers (URL §1.3). Sets: C0 control, fragment, query,
// special-query, path, userinfo, component, application/x-www-form-urlencoded.
enum class EncodeSet : uint8_t { C0Control, Fragment, Query, SpecialQuery, Path, Userinfo, Component, FormUrlEncoded };
std::string percentEncode(std::string_view utf8, EncodeSet set, bool spaceAsPlus = false);
std::string percentEncode(StringView s, EncodeSet set, bool spaceAsPlus = false);
std::string percentDecode(std::string_view s);  // bytes out (may be invalid UTF-8)
String percentDecodeToString(std::string_view s);  // UTF-8 decode without BOM

// application/x-www-form-urlencoded (URL §5).
std::vector<std::pair<String, String>> parseFormUrlEncoded(std::string_view bytes);
std::string serializeFormUrlEncoded(const std::vector<std::pair<String, String>>& tuples);

// data: URL processor (fetch §12.1): returns MIME type string and bytes.
struct DataURLResult {
  std::string mimeType;
  Bytes body;
};
std::optional<DataURLResult> processDataURL(const URL& url);

// Host parsing exposed for tests and the loader.
std::optional<Host> parseHost(std::string_view input, bool isNotSpecial);

}  // namespace web::url
