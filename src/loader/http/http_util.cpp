#include "loader/http/http_util.h"

#include <algorithm>

#include "base/string_utils.h"
#include "loader/cookie_jar.h"

namespace web::loader {

namespace {
std::string_view trimOWS(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}
}  // namespace

// RFC 9112 §4 (status line) and §5 (field lines); obs-fold per §5.2.
bool parseResponseHeaderBlock(std::string_view block, int& status, std::string& statusText, HttpHeaders& headers) {
  headers.list.clear();
  size_t pos = 0;
  bool first = true;
  std::string lastName, lastValue;
  bool haveLast = false;
  auto flush = [&] {
    if (haveLast) headers.append(lastName, lastValue);
    haveLast = false;
  };
  while (pos < block.size()) {
    size_t eol = block.find('\n', pos);
    std::string_view line = block.substr(pos, eol == std::string_view::npos ? std::string_view::npos : eol - pos);
    pos = eol == std::string_view::npos ? block.size() : eol + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (first) {
      first = false;
      if (line.substr(0, 5) != "HTTP/") return false;
      size_t sp = line.find(' ');
      if (sp == std::string_view::npos) return false;
      std::string_view rest = line.substr(sp + 1);
      size_t n = 0;
      int code = 0;
      while (n < rest.size() && n < 3 && isASCIIDigit(static_cast<unsigned char>(rest[n]))) code = code * 10 + (rest[n++] - '0');
      if (n != 3) return false;
      status = code;
      statusText = std::string(trimOWS(rest.substr(n)));
      continue;
    }
    if (line.empty()) break;
    if ((line[0] == ' ' || line[0] == '\t') && haveLast) {  // obs-fold: continuation of the previous value
      lastValue += " ";
      lastValue += std::string(trimOWS(line));
      continue;
    }
    size_t colon = line.find(':');
    if (colon == 0 || colon == std::string_view::npos) continue;
    std::string_view name = line.substr(0, colon);
    if (!isHttpToken(name)) continue;
    flush();
    lastName = std::string(name);
    lastValue = std::string(trimOWS(line.substr(colon + 1)));
    haveLast = true;
  }
  flush();
  return !first;
}

bool isHttpToken(std::string_view s) {
  if (s.empty()) return false;
  for (unsigned char c : s) {
    if (isASCIIAlphanumeric(c)) continue;
    if (std::string_view("!#$%&'*+-.^_`|~").find(static_cast<char>(c)) == std::string_view::npos) return false;
  }
  return true;
}

std::vector<std::string> splitCommaList(std::string_view value) {
  std::vector<std::string> out;
  std::string cur;
  bool quoted = false;
  auto push = [&] {
    std::string_view t = trimOWS(cur);
    if (!t.empty()) out.emplace_back(t);
    cur.clear();
  };
  for (size_t i = 0; i < value.size(); ++i) {
    char c = value[i];
    if (quoted && c == '\\' && i + 1 < value.size()) {
      cur += c;
      cur += value[++i];
      continue;
    }
    if (c == '"') quoted = !quoted;
    if (c == ',' && !quoted) push();
    else cur += c;
  }
  push();
  return out;
}

// RFC 9111 §5.2.2 request/response directives; invalid delta-seconds are ignored (treated as absent). Chrome clamps
// values above 2^31 - 1.
CacheControl parseCacheControl(std::string_view value) {
  CacheControl cc;
  for (const std::string& part : splitCommaList(value)) {
    size_t eq = part.find('=');
    std::string name = toASCIILowerString(trimOWS(std::string_view(part).substr(0, eq)));
    std::string arg = eq == std::string::npos ? "" : std::string(trimOWS(std::string_view(part).substr(eq + 1)));
    if (arg.size() >= 2 && arg.front() == '"' && arg.back() == '"') arg = arg.substr(1, arg.size() - 2);
    auto seconds = [&]() -> std::optional<double> {
      if (arg.empty() || !std::all_of(arg.begin(), arg.end(), [](char ch) { return isASCIIDigit(static_cast<unsigned char>(ch)); })) return std::nullopt;
      double v = 0;
      for (char ch : arg) v = std::min(v * 10 + (ch - '0'), 2147483647.0);
      return v;
    };
    if (name == "max-age") { if (!cc.maxAge) cc.maxAge = seconds(); }
    else if (name == "s-maxage") { if (!cc.sMaxAge) cc.sMaxAge = seconds(); }
    else if (name == "no-store") cc.noStore = true;
    else if (name == "no-cache") cc.noCache = true;
    else if (name == "must-revalidate" || name == "proxy-revalidate") cc.mustRevalidate = true;
    else if (name == "public") cc.isPublic = true;
    else if (name == "private") cc.isPrivate = true;
    else if (name == "immutable") cc.immutable = true;
  }
  return cc;
}

bool isRedirectStatus(int s) { return s == 301 || s == 302 || s == 303 || s == 307 || s == 308; }

// Chrome's default Accept values (content/browser/loader / third_party/blink/renderer/platform/loader/fetch), less
// image/avif: AVIF cannot be decoded (codec scope), and image CDNs that negotiate the format from this header (Cloudinary
// f_auto, imgix auto=format, Cloudflare Polish, ...) would otherwise send AVIF for a .jpg or .png URL, a broken image.
// Add it back only together with an AVIF decoder.
const char* defaultAccept(ResourceType t) {
  switch (t) {
    case ResourceType::MainDocument:
    case ResourceType::Frame:
      return "text/html,application/xhtml+xml,application/xml;q=0.9,image/webp,image/apng,*/*;q=0.8,application/signed-exchange;v=b3;q=0.7";
    case ResourceType::Image:
    case ResourceType::Favicon:
      return "image/webp,image/apng,image/svg+xml,image/*,*/*;q=0.8";
    case ResourceType::Stylesheet: return "text/css,*/*;q=0.1";
    case ResourceType::Media:
    case ResourceType::Track: return "*/*";
    case ResourceType::EventSource: return "text/event-stream";
    case ResourceType::Manifest: return "application/manifest+json,*/*;q=0.8";
    default: return "*/*";
  }
}

const char* secFetchDest(ResourceType t) {
  switch (t) {
    case ResourceType::MainDocument: return "document";
    case ResourceType::Frame: return "iframe";
    case ResourceType::Script:
    case ResourceType::Module: return "script";
    case ResourceType::Stylesheet: return "style";
    case ResourceType::Image:
    case ResourceType::Favicon: return "image";
    case ResourceType::Font: return "font";
    case ResourceType::Media: return "video";
    case ResourceType::Track: return "track";
    case ResourceType::Manifest: return "manifest";
    default: return "empty";
  }
}

Priority defaultPriority(ResourceType t) {
  switch (t) {
    case ResourceType::MainDocument:
    case ResourceType::Frame: return Priority::VeryHigh;
    case ResourceType::Stylesheet:
    case ResourceType::Font:
    case ResourceType::Script:
    case ResourceType::Module:
    case ResourceType::Fetch:
    case ResourceType::XHR: return Priority::High;
    case ResourceType::Image:
    case ResourceType::Media: return Priority::Low;
    case ResourceType::Beacon:
    case ResourceType::Favicon: return Priority::VeryLow;
    default: return Priority::Medium;
  }
}

ReferrerPolicy parseReferrerPolicy(std::string_view header) {
  static const std::pair<const char*, ReferrerPolicy> kTokens[] = {
      {"no-referrer", ReferrerPolicy::NoReferrer},
      {"no-referrer-when-downgrade", ReferrerPolicy::NoReferrerWhenDowngrade},
      {"same-origin", ReferrerPolicy::SameOrigin},
      {"origin", ReferrerPolicy::Origin},
      {"strict-origin", ReferrerPolicy::StrictOrigin},
      {"origin-when-cross-origin", ReferrerPolicy::OriginWhenCrossOrigin},
      {"strict-origin-when-cross-origin", ReferrerPolicy::StrictOriginWhenCrossOrigin},
      {"unsafe-url", ReferrerPolicy::UnsafeUrl}};
  ReferrerPolicy result = ReferrerPolicy::Default;
  for (const std::string& tok : splitCommaList(header)) {
    std::string t = toASCIILowerString(tok);
    for (auto& [name, policy] : kTokens)
      if (t == name) result = policy;  // the last recognised token wins (§8.1)
  }
  return result;
}

std::string computeReferer(const url::URL& referrer, const url::URL& target, ReferrerPolicy policy) {
  if (!referrer.isValid() || !referrer.isHttpFamily() || !referrer.host()) return "";  // local schemes never leak (§8.3 step 5)
  if (policy == ReferrerPolicy::Default) policy = ReferrerPolicy::StrictOriginWhenCrossOrigin;
  // §8.5 strip: no credentials, no fragment; origin-only form when the full form is over 4096 bytes.
  std::string origin = referrer.origin() + "/";
  std::string full = referrer.scheme() + "://" + referrer.serializeHost() + referrer.serializePath() +
                     (referrer.query() ? "?" + *referrer.query() : "");
  if (full.size() > 4096) full = origin;
  const bool sameOrigin = referrer.isSameOrigin(target);
  const bool downgrade = isPotentiallyTrustworthy(referrer) && !isPotentiallyTrustworthy(target);
  switch (policy) {
    case ReferrerPolicy::NoReferrer: return "";
    case ReferrerPolicy::NoReferrerWhenDowngrade: return downgrade ? "" : full;
    case ReferrerPolicy::Origin: return origin;
    case ReferrerPolicy::OriginWhenCrossOrigin: return sameOrigin ? full : origin;
    case ReferrerPolicy::SameOrigin: return sameOrigin ? full : "";
    case ReferrerPolicy::StrictOrigin: return downgrade ? "" : origin;
    case ReferrerPolicy::UnsafeUrl: return full;
    default: return sameOrigin ? full : (downgrade ? "" : origin);  // strict-origin-when-cross-origin
  }
}

}  // namespace web::loader
