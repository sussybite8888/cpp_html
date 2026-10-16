// URL Standard §6 API objects. Wave-0 stubs (w0-webapi-browser): DOMURL parses and reads through url::URL;
// URLSearchParams keeps its pairs without the update steps; URLPattern matches nothing.
// Owner: webapi-url-encoding-file.
#include "webapi/url/dom_url.h"

#include <algorithm>

#include "dom/execution_context.h"

namespace web::webapi {

namespace {
String ascii(const std::string& s) { return String::fromUtf8(s); }
}  // namespace

RefPtr<URLSearchParams> URLSearchParams::create(dom::ExecutionContext&, const String& init, ExceptionState&) {
  auto params = makeRef<URLSearchParams>();
  params->setFromQuery(init.toUtf8());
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
  return params;
}
void URLSearchParams::append(const String& name, const String& value) { list_.emplace_back(name, value); }
void URLSearchParams::remove(const String& name, const std::optional<String>&) {
  list_.erase(std::remove_if(list_.begin(), list_.end(), [&](const auto& p) { return p.first == name; }), list_.end());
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
bool URLSearchParams::has(const String& name, const std::optional<String>&) const { return !get(name).isNull(); }
void URLSearchParams::set(const String& name, const String& value) {
  remove(name, std::nullopt);
  append(name, value);
}
void URLSearchParams::sort() {}
String URLSearchParams::toString() const { return ascii(url::serializeFormUrlEncoded(list_)); }
void URLSearchParams::setFromQuery(std::string_view query) { list_ = url::parseFormUrlEncoded(query); }
const ScriptWrappable* URLSearchParams::wrapperOwner() const { return owner_; }
void URLSearchParams::update() {}

DOMURL::DOMURL(url::URL u) : url_(std::move(u)) {}
DOMURL::~DOMURL() = default;
RefPtr<DOMURL> DOMURL::create(dom::ExecutionContext& context, const String& input, const std::optional<String>& base,
                              ExceptionState& es) {
  RefPtr<DOMURL> u = parse(context, input, base);
  if (!u) es.throwTypeError(String("Failed to construct 'URL': Invalid URL"));
  return u;
}
RefPtr<DOMURL> DOMURL::parse(dom::ExecutionContext&, const String& input, const std::optional<String>& base) {
  url::URL parsedBase = base ? url::URL::parse(base->view()) : url::URL();
  url::URL u = url::URL::parse(input.view(), base ? &parsedBase : nullptr);
  return u.isValid() ? adoptRef(new DOMURL(u)) : nullptr;
}
bool DOMURL::canParse(dom::ExecutionContext& context, const String& input, const std::optional<String>& base) {
  return parse(context, input, base) != nullptr;
}
String DOMURL::createObjectURL(dom::ExecutionContext&, Blob&) { return String::emptyString(); }
void DOMURL::revokeObjectURL(dom::ExecutionContext&, const String&) {}
String DOMURL::href() const { return ascii(url_.serialize()); }
void DOMURL::setHref(const String& v, ExceptionState&) { url_.setHref(v.view()); }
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
void DOMURL::setSearch(const String& v) { url_.setSearch(v.view()); }
String DOMURL::hash() const { return ascii(url_.hash()); }
void DOMURL::setHash(const String& v) { url_.setHash(v.view()); }
URLSearchParams& DOMURL::searchParams() {
  if (!searchParams_) searchParams_ = URLSearchParams::createForURL(*this);
  return *searchParams_;
}
void DOMURL::setQueryFromSearchParams(const std::string& serialized) { url_.setSearch(String::fromUtf8(serialized).view()); }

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
