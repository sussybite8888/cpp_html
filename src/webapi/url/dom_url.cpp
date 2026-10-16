// URL Standard §6 API objects over url::URL. Owner after wave 0: webapi-url-encoding-file.
#include "webapi/url/dom_url.h"

#include <algorithm>

#include "dom/execution_context.h"
#include "loader/blob_registry.h"
#include "webapi/file/blob.h"

namespace web::webapi {

namespace {
String fromAscii(const std::string& s) { return String::fromUtf8(s); }

// URL Standard §6.1 "API URL parser": parse base first, then url against it.
std::optional<url::URL> apiParse(const String& input, const std::optional<String>& base) {
  if (base) {
    url::URL parsedBase = url::URL::parse(base->toWellFormed().view());
    if (!parsedBase.isValid()) return std::nullopt;
    url::URL u = url::URL::parse(input.toWellFormed().view(), &parsedBase);
    return u.isValid() ? std::optional<url::URL>(u) : std::nullopt;
  }
  url::URL u = url::URL::parse(input.toWellFormed().view());
  return u.isValid() ? std::optional<url::URL>(u) : std::nullopt;
}
}  // namespace

// --- URLSearchParams -----------------------------------------------------------------------------------------

RefPtr<URLSearchParams> URLSearchParams::create(dom::ExecutionContext&, const String& init, ExceptionState&) {
  auto params = makeRef<URLSearchParams>();
  // §6.2 constructor step 3: a string init has a leading "?" removed, then is parsed as urlencoded.
  String s = init;
  if (!s.isEmpty() && s[0] == u'?') s = s.substring(1);
  params->list_ = url::parseFormUrlEncoded(s.toUtf8());
  return params;
}

RefPtr<URLSearchParams> URLSearchParams::create(dom::ExecutionContext&, const Pairs& init, ExceptionState&) {
  auto params = makeRef<URLSearchParams>();
  params->list_ = init;
  return params;
}

RefPtr<URLSearchParams> URLSearchParams::createForURL(DOMURL& owner) {
  auto params = makeRef<URLSearchParams>();
  params->owner_ = &owner;
  if (owner.url().query()) params->list_ = url::parseFormUrlEncoded(*owner.url().query());
  return params;
}

void URLSearchParams::append(const String& name, const String& value) {
  list_.emplace_back(name, value);
  update();
}

void URLSearchParams::remove(const String& name, const std::optional<String>& value) {
  list_.erase(std::remove_if(list_.begin(), list_.end(),
                             [&](const auto& p) { return p.first == name && (!value || p.second == *value); }),
              list_.end());
  update();
}

String URLSearchParams::get(const String& name) const {
  for (const auto& p : list_)
    if (p.first == name) return p.second;
  return String();
}

std::vector<String> URLSearchParams::getAll(const String& name) const {
  std::vector<String> out;
  for (const auto& p : list_)
    if (p.first == name) out.push_back(p.second);
  return out;
}

bool URLSearchParams::has(const String& name, const std::optional<String>& value) const {
  return std::any_of(list_.begin(), list_.end(),
                     [&](const auto& p) { return p.first == name && (!value || p.second == *value); });
}

// §6.2 set(): replace the first match, remove the others, or append.
void URLSearchParams::set(const String& name, const String& value) {
  bool found = false;
  for (auto it = list_.begin(); it != list_.end();) {
    if (it->first != name) {
      ++it;
      continue;
    }
    if (!found) {
      it->second = value;
      found = true;
      ++it;
    } else {
      it = list_.erase(it);
    }
  }
  if (!found) list_.emplace_back(name, value);
  update();
}

void URLSearchParams::sort() {
  std::stable_sort(list_.begin(), list_.end(), [](const auto& a, const auto& b) { return a.first.view() < b.first.view(); });
  update();
}

String URLSearchParams::toString() const { return fromAscii(url::serializeFormUrlEncoded(list_)); }

void URLSearchParams::setFromQuery(std::string_view query) { list_ = url::parseFormUrlEncoded(query); }

const ScriptWrappable* URLSearchParams::wrapperOwner() const { return owner_; }

void URLSearchParams::update() {
  if (owner_) owner_->setQueryFromSearchParams(url::serializeFormUrlEncoded(list_));
}

// --- DOMURL --------------------------------------------------------------------------------------------------

DOMURL::DOMURL(url::URL u) : url_(std::move(u)) {}
DOMURL::~DOMURL() = default;

RefPtr<DOMURL> DOMURL::create(dom::ExecutionContext&, const String& input, const std::optional<String>& base,
                              ExceptionState& es) {
  std::optional<url::URL> parsed = apiParse(input, base);
  if (!parsed) {
    es.throwTypeError("Failed to construct 'URL': Invalid URL");
    return nullptr;
  }
  return adoptRef(new DOMURL(*parsed));
}

RefPtr<DOMURL> DOMURL::parse(dom::ExecutionContext&, const String& input, const std::optional<String>& base) {
  std::optional<url::URL> parsed = apiParse(input, base);
  return parsed ? adoptRef(new DOMURL(*parsed)) : nullptr;
}

bool DOMURL::canParse(dom::ExecutionContext&, const String& input, const std::optional<String>& base) {
  return apiParse(input, base).has_value();
}

String DOMURL::createObjectURL(dom::ExecutionContext& context, Blob& blob) {
  loader::BlobData data;
  data.bytes = blob.data();
  data.mimeType = blob.type().toUtf8();
  data.origin = context.origin();
  return fromAscii(loader::BlobRegistry::instance().registerBlob(std::move(data)));
}

void DOMURL::revokeObjectURL(dom::ExecutionContext&, const String& u) {
  loader::BlobRegistry::instance().revoke(u.toUtf8());
}

String DOMURL::href() const { return fromAscii(url_.serialize()); }
void DOMURL::setHref(const String& v, ExceptionState& es) {
  url::URL parsed = url::URL::parse(v.toWellFormed().view());
  if (!parsed.isValid()) {
    es.throwTypeError("Failed to set the 'href' property on 'URL': Invalid URL");
    return;
  }
  url_ = parsed;
  if (searchParams_) searchParams_->setFromQuery(url_.query() ? *url_.query() : std::string());
}
String DOMURL::origin() const { return fromAscii(url_.isFileURL() ? std::string("file://") : url_.origin()); }
String DOMURL::protocol() const { return fromAscii(url_.protocol()); }
void DOMURL::setProtocol(const String& v) { url_.setProtocol(v.toWellFormed().view()); }
String DOMURL::username() const { return fromAscii(url_.username()); }
void DOMURL::setUsername(const String& v) { url_.setUsername(v.toWellFormed().view()); }
String DOMURL::password() const { return fromAscii(url_.password()); }
void DOMURL::setPassword(const String& v) { url_.setPassword(v.toWellFormed().view()); }
String DOMURL::host() const { return fromAscii(url_.serializeHost()); }
void DOMURL::setHost(const String& v) { url_.setHost(v.toWellFormed().view()); }
String DOMURL::hostname() const { return fromAscii(url_.hostname()); }
void DOMURL::setHostname(const String& v) { url_.setHostname(v.toWellFormed().view()); }
String DOMURL::port() const { return fromAscii(url_.portString()); }
void DOMURL::setPort(const String& v) { url_.setPort(v.toWellFormed().view()); }
String DOMURL::pathname() const { return fromAscii(url_.pathname()); }
void DOMURL::setPathname(const String& v) { url_.setPathname(v.toWellFormed().view()); }
String DOMURL::search() const { return fromAscii(url_.search()); }
void DOMURL::setSearch(const String& v) {
  url_.setSearch(v.toWellFormed().view());
  if (searchParams_) searchParams_->setFromQuery(url_.query() ? *url_.query() : std::string());
}
String DOMURL::hash() const { return fromAscii(url_.hash()); }
void DOMURL::setHash(const String& v) { url_.setHash(v.toWellFormed().view()); }

URLSearchParams& DOMURL::searchParams() {
  if (!searchParams_) searchParams_ = URLSearchParams::createForURL(*this);
  return *searchParams_;
}

// §6.2 "update steps": an empty list sets the query to null.
void DOMURL::setQueryFromSearchParams(const std::string& serialized) {
  url_.setSearch(String::fromUtf8(serialized).view());
}

// --- URLPattern (wave-0 stub) -----------------------------------------------------------------------------

RefPtr<URLPattern> URLPattern::create(dom::ExecutionContext&, const URLPatternInit&, ExceptionState&) {
  return makeRef<URLPattern>();
}
RefPtr<URLPattern> URLPattern::create(dom::ExecutionContext&, const String&, const std::optional<String>&,
                                      ExceptionState&) {
  return makeRef<URLPattern>();
}
bool URLPattern::test(const String&, const std::optional<String>&, ExceptionState&) const { return false; }
std::optional<URLPatternResult> URLPattern::exec(const String&, const std::optional<String>&, ExceptionState&) const {
  return std::nullopt;
}

}  // namespace web::webapi
