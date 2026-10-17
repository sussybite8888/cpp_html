// HTTP helpers shared by the HTTP loader pieces: raw header block parsing, Cache-Control (RFC 9111 §5.2),
// request defaults as Chrome sends them, Referer computation (Referrer Policy §8), small list parsers.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "loader/resource_loader.h"

namespace web::loader {

// Parses one raw response header block ("HTTP/1.1 200 OK\r\nName: v\r\n...\r\n\r\n"). Handles obs-fold, bare LF and
// malformed lines (skipped). Returns false if there is no valid status line. Header names are lowercased.
bool parseResponseHeaderBlock(std::string_view block, int& status, std::string& statusText, HttpHeaders& headers);

struct CacheControl {
  std::optional<double> maxAge, sMaxAge;  // seconds
  bool noStore = false, noCache = false, mustRevalidate = false, isPublic = false, isPrivate = false, immutable = false;
};
CacheControl parseCacheControl(std::string_view value);

// Splits a comma-separated header value into trimmed non-empty tokens (quoted strings are kept whole).
std::vector<std::string> splitCommaList(std::string_view value);
bool isHttpToken(std::string_view s);

bool isRedirectStatus(int status);  // 301 302 303 307 308
// Default Accept header for the resource type, as Chrome sends it; Sec-Fetch-Dest for the same.
const char* defaultAccept(ResourceType type);
const char* secFetchDest(ResourceType type);
Priority defaultPriority(ResourceType type);
// The last valid token of a Referrer-Policy header (Referrer Policy §8.1 "parse a referrer policy"); Default if none.
ReferrerPolicy parseReferrerPolicy(std::string_view header);
// Referrer Policy §8.3 "determine request's Referrer" + §8.5 "strip url for use as a referrer"; empty = no Referer.
std::string computeReferer(const url::URL& referrer, const url::URL& target, ReferrerPolicy policy);

}  // namespace web::loader
