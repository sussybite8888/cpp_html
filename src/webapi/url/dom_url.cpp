// URL Standard §6 API objects over url::URL (the basic URL parser, serializer and setters live in src/url).
// Owner: webapi-url-encoding-file.
#include "webapi/url/dom_url.h"

#include <algorithm>

#include "dom/execution_context.h"
#include "loader/blob_registry.h"
#include "webapi/file/blob.h"

namespace web::webapi {

namespace {
String ascii(const std::string& s) { return String::fromUtf8(s); }
}  // namespace

// --- URLSearchParams (URL Standard §6.2) ---------------------------------------------------------------------

URLSearchParams::~URLSearchParams() = default;

RefPtr<URLSearchParams> URLSearchParams::create(dom::ExecutionContext&, const Init& init, ExceptionState& es) {
  auto params = makeRef<URLSearchParams>();
  if (const auto* sequence = std::get_if<std::vector<std::vector<String>>>(&init)) {
    // Constructor step "sequence": each element must have exactly two items (name, value).
    for (const std::vector<String>& pair : *sequence) {
      if (pair.size() != 2) {
        es.throwTypeError(String("Failed to construct 'URLSearchParams': Each query pair must be an iterable [name, value] tuple"));
        return nullptr;
      }
      params->list_.emplace_back(pair[0], pair[1]);
    }
  } else if (const auto* record = std::get_if<Pairs>(&init)) {
    params->list_ = *record;
  } else {
    std::string query = std::get<String>(init).toUtf8();
    // "If init[0] is U+003F (?), then set init to init with its leading U+003F (?) removed."
    params->setFromQuery(!query.empty() && query[0] == '?' ? std::string_view(query).substr(1) : std::string_view(query));
  }
  return params;
}
RefPtr<URLSearchParams> URLSearchParams::create(dom::ExecutionContext& context, const String& init, ExceptionState& es) {
  return create(context, Init(init), es);
}
RefPtr<URLSearchParams> URLSearchParams::createForURL(DOMURL& owner) {
  auto params = makeRef<URLSearchParams>();
  params->owner_ = &owner;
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
  for (const auto& p : list_)
    if (p.first == name && (!value || p.second == *value)) return true;
  return false;
}
// §6.2 set(): the first pair with the name takes the value, later ones are removed; else append.
void URLSearchParams::set(const String& name, const String& value) {
  bool found = false;
  Pairs out;
  out.reserve(list_.size() + 1);
  for (auto& p : list_) {
    if (p.first != name) {
      out.push_back(std::move(p));
    } else if (!found) {
      found = true;
      out.emplace_back(name, value);
    }
  }
  if (!found) out.emplace_back(name, value);
  list_ = std::move(out);
  update();
}
// §6.2 sort(): stable by name in code unit order (std::u16string_view compares code units).
void URLSearchParams::sort() {
  std::stable_sort(list_.begin(), list_.end(), [](const auto& a, const auto& b) { return a.first.view() < b.first.view(); });
  update();
}
String URLSearchParams::toString() const { return ascii(url::serializeFormUrlEncoded(list_)); }
void URLSearchParams::setFromQuery(std::string_view query) { list_ = url::parseFormUrlEncoded(query); }
const ScriptWrappable* URLSearchParams::wrapperOwner() const { return owner_; }
// §6.2 update steps: no owner -> nothing; else the serialization becomes the URL's query, null when empty.
void URLSearchParams::update() {
  if (owner_) owner_->setQueryFromSearchParams(url::serializeFormUrlEncoded(list_));
}

// --- URL (URL Standard §6.1) ---------------------------------------------------------------------------------

DOMURL::DOMURL(url::URL u) : url_(std::move(u)) {}
DOMURL::~DOMURL() {
  if (searchParams_) searchParams_->owner_ = nullptr;
}
RefPtr<DOMURL> DOMURL::create(dom::ExecutionContext& context, const String& input, const std::optional<String>& base,
                              ExceptionState& es) {
  RefPtr<DOMURL> u = parse(context, input, base);
  if (!u) es.throwTypeError(String("Invalid URL"));
  return u;
}
// §6.1 "parse": a base that fails to parse fails; otherwise the basic URL parser with that base.
RefPtr<DOMURL> DOMURL::parse(dom::ExecutionContext&, const String& input, const std::optional<String>& base) {
  url::URL parsedBase;
  if (base) {
    parsedBase = url::URL::parse(base->view());
    if (!parsedBase.isValid()) return nullptr;
  }
  url::URL u = url::URL::parse(input.view(), base ? &parsedBase : nullptr);
  return u.isValid() ? adoptRef(new DOMURL(std::move(u))) : nullptr;
}
bool DOMURL::canParse(dom::ExecutionContext& context, const String& input, const std::optional<String>& base) {
  return parse(context, input, base) != nullptr;
}

// File API §8.3.1 "generate a new blob URL": blob:<serialized origin>/<uuid>; opaque origins serialize as "null"
// (Chrome: file: documents give blob:null/<uuid>).
String DOMURL::createObjectURL(dom::ExecutionContext& context, Blob& blob) {
  loader::BlobData data;
  data.bytes = blob.data() ? blob.data() : SharedBuffer::create(Bytes());
  data.mimeType = blob.type().toUtf8();
  data.origin = context.origin() == "file://" ? std::string("null") : context.origin();
  return ascii(loader::BlobRegistry::instance().registerBlob(std::move(data)));
}
// File API §8.3.2 revokeObjectURL: unparsable or unknown URLs are ignored.
void DOMURL::revokeObjectURL(dom::ExecutionContext&, const String& u) { loader::BlobRegistry::instance().revoke(u.toUtf8()); }

String DOMURL::href() const { return ascii(url_.serialize()); }
void DOMURL::setHref(const String& v, ExceptionState& es) {
  if (!url_.setHref(v.view())) {
    es.throwTypeError(String("Invalid URL"));
    return;
  }
  resetSearchParams();
}
String DOMURL::origin() const { return ascii(url_.isFileURL() ? std::string("file://") : url_.origin()); }
String DOMURL::protocol() const { return ascii(url_.protocol()); }
void DOMURL::setProtocol(const String& v) { url_.setProtocol(v.view()); }
String DOMURL::username() const { return ascii(url_.username()); }
void DOMURL::setUsername(const String& v) { url_.setUsername(v.view()); }
String DOMURL::password() const { return ascii(url_.password()); }
void DOMURL::setPassword(const String& v) { url_.setPassword(v.view()); }
String DOMURL::host() const { return ascii(url_.serializeHost()); }
void DOMURL::setHost(const String& v) { url_.setHost(v.view()); }
String DOMURL::hostname() const { return ascii(url_.hostname()); }
void DOMURL::setHostname(const String& v) { url_.setHostname(v.view()); }
String DOMURL::port() const { return ascii(url_.portString()); }
void DOMURL::setPort(const String& v) { url_.setPort(v.view()); }
String DOMURL::pathname() const { return ascii(url_.pathname()); }
void DOMURL::setPathname(const String& v) { url_.setPathname(v.view()); }
String DOMURL::search() const { return ascii(url_.search()); }
// §6.1 search setter: the query object's list follows the new query.
void DOMURL::setSearch(const String& v) {
  url_.setSearch(v.view());
  resetSearchParams();
}
String DOMURL::hash() const { return ascii(url_.hash()); }
void DOMURL::setHash(const String& v) { url_.setHash(v.view()); }
URLSearchParams& DOMURL::searchParams() {
  if (!searchParams_) {
    searchParams_ = URLSearchParams::createForURL(*this);
    resetSearchParams();
  }
  return *searchParams_;
}
void DOMURL::resetSearchParams() {
  if (searchParams_) searchParams_->setFromQuery(url_.query() ? std::string_view(*url_.query()) : std::string_view());
}
// URLSearchParams update steps (§6.2): the serialization is the new query; empty means a null query (and the
// opaque-path trailing-space strip, which url::URL::setSearch("") performs).
void DOMURL::setQueryFromSearchParams(const std::string& serialized) { url_.setSearch(String::fromUtf8(serialized).view()); }

}  // namespace web::webapi
