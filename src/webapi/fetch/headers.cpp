// Fetch Standard §5.2 Headers (guards, forbidden header names, "sort and combine"). Owner: webapi-fetch-xhr.
#include <algorithm>

#include "base/string_utils.h"
#include "loader/http/cors.h"
#include "loader/http/http_util.h"
#include "webapi/fetch/fetch.h"

namespace web::webapi {

namespace {

bool isHttpWhitespace(unsigned char c) { return c == 0x09 || c == 0x0A || c == 0x0D || c == 0x20; }

// Fetch §2.2.2 "forbidden request-header" names (the fixed list; the proxy- and sec- prefixes are tested apart).
constexpr const char* kForbiddenRequestHeaders[] = {
    "accept-charset", "accept-encoding", "access-control-request-headers", "access-control-request-method",
    "connection", "content-length", "cookie", "cookie2", "date", "dnt", "expect", "host", "keep-alive", "origin",
    "referer", "set-cookie", "te", "trailer", "transfer-encoding", "upgrade", "via"};

bool isForbiddenMethod(const std::string& method) {
  std::string up = toASCIIUpperString(method);
  return up == "CONNECT" || up == "TRACE" || up == "TRACK";
}

}  // namespace

bool Headers::isValidName(const std::string& name) { return loader::isHttpToken(name); }

// §2.2 "header value": no leading or trailing HTTP whitespace, and no 0x00, 0x0A or 0x0D byte.
bool Headers::isValidValue(const std::string& value) {
  if (!value.empty() && (isHttpWhitespace(static_cast<unsigned char>(value.front())) || isHttpWhitespace(static_cast<unsigned char>(value.back()))))
    return false;
  return value.find_first_of(std::string("\0\r\n", 3)) == std::string::npos;
}

// §2.2 "normalize a byte sequence": strips leading and trailing HTTP whitespace bytes.
std::string Headers::normalizeValue(const std::string& value) {
  size_t b = 0, e = value.size();
  while (b < e && isHttpWhitespace(static_cast<unsigned char>(value[b]))) ++b;
  while (e > b && isHttpWhitespace(static_cast<unsigned char>(value[e - 1]))) --e;
  return value.substr(b, e - b);
}

// §2.2.2 "forbidden request-header": the fixed names, the proxy-/sec- prefixes, and the method-override headers
// whose value names a forbidden method.
bool Headers::isForbiddenRequestHeader(const std::string& lowerName, const std::string& value) {
  for (const char* name : kForbiddenRequestHeaders)
    if (lowerName == name) return true;
  if (lowerName.rfind("proxy-", 0) == 0 || lowerName.rfind("sec-", 0) == 0) return true;
  if (lowerName == "x-http-method" || lowerName == "x-http-method-override" || lowerName == "x-method-override") {
    // The value is a comma-separated list (§2.2.2 step 3: "extract header list values").
    size_t from = 0;
    while (from <= value.size()) {
      size_t comma = value.find(',', from);
      std::string item = normalizeValue(value.substr(from, comma == std::string::npos ? std::string::npos : comma - from));
      if (isForbiddenMethod(item)) return true;
      if (comma == std::string::npos) break;
      from = comma + 1;
    }
  }
  return false;
}

bool Headers::isForbiddenResponseHeaderName(const std::string& lowerName) {
  return lowerName == "set-cookie" || lowerName == "set-cookie2";
}

// §2.2.2 "no-CORS-safelisted request-header": the four names whose value passes the CORS-safelist checks.
bool Headers::isNoCorsSafelisted(const std::string& lowerName, const std::string& value) {
  if (lowerName != "accept" && lowerName != "accept-language" && lowerName != "content-language" && lowerName != "content-type")
    return false;
  return loader::isCorsSafelistedRequestHeader(lowerName, value);
}

RefPtr<Headers> Headers::create(dom::ExecutionContext&, const std::optional<HeadersInit>& init, ExceptionState& es) {
  auto headers = makeRef<Headers>();
  if (init) headers->fill(*init, es);
  return es.hadException() ? nullptr : headers;
}

RefPtr<Headers> Headers::create(Guard guard, const loader::HttpHeaders& list) {
  auto headers = makeRef<Headers>();
  headers->list_ = list;
  headers->guard_ = guard;
  return headers;
}

// §5.2 "fill a Headers object": a sequence needs pairs of exactly two items (TypeError otherwise); each pair is
// appended through the validating, guard-aware append().
void Headers::fill(const HeadersInit& init, ExceptionState& es) {
  if (const auto* sequence = std::get_if<std::vector<std::vector<std::string>>>(&init)) {
    for (const auto& pair : *sequence) {
      if (pair.size() != 2) {
        es.throwTypeError(String("Invalid value"));
        return;
      }
      append(pair[0], pair[1], es);
      if (es.hadException()) return;
    }
  } else {
    for (const auto& [name, value] : std::get<std::vector<std::pair<String, std::string>>>(init)) {
      append(name.toUtf8(), value, es);  // record keys are ByteStrings already checked to be <= 0xFF
      if (es.hadException()) return;
    }
  }
}
void Headers::fill(const Init& init, ExceptionState& es) {
  for (const auto& [name, value] : init) {
    append(name, value, es);
    if (es.hadException()) return;
  }
}

// §5.2 "validate": the name must be a token, the (normalized) value must have no NUL, CR or LF.
bool Headers::validate(const std::string& name, const std::string& value, ExceptionState& es) const {
  if (!isValidName(name)) {
    es.throwTypeError(String::fromUtf8("Invalid name"));
    return false;
  }
  if (!isValidValue(value)) {
    es.throwTypeError(String("Invalid value"));
    return false;
  }
  return true;
}

// §5.2 "append a header" steps 3-5 (also used by set): immutable guard -> TypeError; request guard drops forbidden
// request headers; response guard drops forbidden response header names; request-no-cors keeps only
// no-CORS-safelisted headers.
bool Headers::guardAllows(const std::string& lower, const std::string& value, ExceptionState& es) const {
  switch (guard_) {
    case Guard::Immutable:
      es.throwTypeError(String("Headers are immutable"));
      return false;
    case Guard::Request:
      return !isForbiddenRequestHeader(lower, value);
    case Guard::RequestNoCors:
      return !isForbiddenRequestHeader(lower, value);
    case Guard::Response:
      return !isForbiddenResponseHeaderName(lower);
    case Guard::None:
      return true;
  }
  return true;
}

void Headers::append(const std::string& name, const std::string& rawValue, ExceptionState& es) {
  std::string value = normalizeValue(rawValue);
  if (!validate(name, value, es)) return;
  std::string lower = toASCIILowerString(name);
  if (!guardAllows(lower, value, es)) return;
  if (guard_ == Guard::RequestNoCors) {
    // Step 6: the combined value (existing + ", " + new) must still be no-CORS-safelisted.
    std::string combined = list_.get(lower).value_or("");
    combined = combined.empty() && !list_.has(lower) ? value : combined + ", " + value;
    if (!isNoCorsSafelisted(lower, combined)) return;
  }
  ++version_;
  list_.append(lower, value);
}

// §5.2 delete(): same checks as append (with an empty value for the no-CORS test); a missing header is a no-op.
void Headers::remove(const std::string& name, ExceptionState& es) {
  if (!isValidName(name)) {
    es.throwTypeError(String("Invalid name"));
    return;
  }
  std::string lower = toASCIILowerString(name);
  if (!guardAllows(lower, std::string(), es)) return;
  // §5.2 delete() step 3: request-no-cors tests the name only (no-CORS-safelisted names plus the privileged "range").
  if (guard_ == Guard::RequestNoCors && lower != "accept" && lower != "accept-language" && lower != "content-language" &&
      lower != "content-type" && lower != "range")
    return;
  if (!list_.has(lower)) return;
  ++version_;
  list_.remove(lower);
}

std::optional<std::string> Headers::get(const std::string& name, ExceptionState& es) const {
  if (!isValidName(name)) {
    es.throwTypeError(String("Invalid name"));
    return std::nullopt;
  }
  return list_.get(name);
}

std::vector<std::string> Headers::getSetCookie() const { return list_.getAll("set-cookie"); }

bool Headers::has(const std::string& name, ExceptionState& es) const {
  if (!isValidName(name)) {
    es.throwTypeError(String("Invalid name"));
    return false;
  }
  return list_.has(name);
}

// §5.2 set(): the first matching header takes the value and the others are removed (position of the first kept).
void Headers::set(const std::string& name, const std::string& rawValue, ExceptionState& es) {
  std::string value = normalizeValue(rawValue);
  if (!validate(name, value, es)) return;
  std::string lower = toASCIILowerString(name);
  if (!guardAllows(lower, value, es)) return;
  if (guard_ == Guard::RequestNoCors && !isNoCorsSafelisted(lower, value)) return;
  ++version_;
  auto first = std::find_if(list_.list.begin(), list_.list.end(), [&](const auto& kv) { return kv.first == lower; });
  if (first == list_.list.end()) {
    list_.append(lower, value);
    return;
  }
  first->second = value;
  list_.list.erase(std::remove_if(first + 1, list_.list.end(), [&](const auto& kv) { return kv.first == lower; }),
                   list_.list.end());
}

// §2.2.2 "sort and combine": names sorted by byte order, same-named values joined with ", " (Set-Cookie stays one
// pair per value).
const std::vector<std::pair<std::string, std::string>>& Headers::sortedAndCombined() const {
  if (cachedVersion_ == version_) return cached_;
  cached_.clear();
  std::vector<std::string> names;
  for (const auto& kv : list_.list) names.push_back(kv.first);
  std::sort(names.begin(), names.end());
  names.erase(std::unique(names.begin(), names.end()), names.end());
  for (const std::string& name : names) {
    if (name == "set-cookie") {
      for (const std::string& v : list_.getAll(name)) cached_.emplace_back(name, v);
    } else {
      cached_.emplace_back(name, list_.get(name).value_or(""));
    }
  }
  cachedVersion_ = version_;
  return cached_;
}

size_t Headers::pairCount() const { return sortedAndCombined().size(); }
std::pair<std::string, std::string> Headers::pairAt(size_t i) const {
  const auto& list = sortedAndCombined();
  return i < list.size() ? list[i] : std::pair<std::string, std::string>();
}

}  // namespace web::webapi
