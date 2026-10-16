// Owner: loader-http. CookieJar skeleton (no cookies stored until RFC 6265bis lands).
// Split out of loader_stub.cpp by w0-lower-modules (moved verbatim).
#include "loader/cookie_jar.h"

namespace web::loader {

bool CookieJar::setCookieFromHeader(const url::URL&, const std::string&, bool) { return false; }
std::string CookieJar::cookieHeader(const url::URL&, bool, bool) const { return ""; }
std::string CookieJar::documentCookie(const url::URL&) const { return ""; }
bool CookieJar::setDocumentCookie(const url::URL&, const std::string&) { return false; }
void CookieJar::clear() { cookies_.clear(); }

}  // namespace web::loader
