// URLPattern (URL Pattern Standard, https://urlpattern.spec.whatwg.org/): pattern string tokenizer and parser, the
// constructor string parser, URLPatternInit processing, component compilation to ECMAScript regular expressions and
// matching. Regular expressions run on the JS engine's RegExp (without scripting a URLPattern cannot be created).
// Owner: webapi-url-encoding-file.
#pragma once

#include <memory>

#include "webapi/webapi_types.h"

namespace web::webapi {

struct URLPatternInit {
  std::optional<String> protocol, username, password, hostname, port, pathname, search, hash, baseURL;
};
struct URLPatternOptions {
  bool ignoreCase = false;
};
// (USVString or URLPatternInit), in IDL order.
using URLPatternInput = std::variant<String, URLPatternInit>;
using URLPatternGroups = std::vector<std::pair<String, std::variant<std::monostate, String>>>;
struct URLPatternComponentResult {
  std::optional<String> input;
  std::optional<URLPatternGroups> groups;
};
struct URLPatternResult {
  std::optional<std::vector<URLPatternInput>> inputs;
  std::optional<URLPatternComponentResult> protocol, username, password, hostname, port, pathname, search, hash;
};

class URLPattern final : public RefCounted<URLPattern>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // §3 constructors: (input, baseURL, options) and (input = {}, options = {}); TypeError for an invalid pattern.
  static RefPtr<URLPattern> create(dom::ExecutionContext&, const URLPatternInput& input, const String& baseURL,
                                   const URLPatternOptions&, ExceptionState&);
  static RefPtr<URLPattern> create(dom::ExecutionContext&, const URLPatternInput& input, const URLPatternOptions&,
                                   ExceptionState&);
  ~URLPattern() override;
  bool test(const URLPatternInput& input, const std::optional<String>& baseURL, ExceptionState&) const;
  std::optional<URLPatternResult> exec(const URLPatternInput& input, const std::optional<String>& baseURL,
                                       ExceptionState&) const;
  // The normalized pattern strings of the components (§3 "generate a pattern string").
  String protocol() const;
  String username() const;
  String password() const;
  String hostname() const;
  String port() const;
  String pathname() const;
  String search() const;
  String hash() const;
  bool hasRegExpGroups() const;

  struct Impl;

 private:
  URLPattern();
  std::shared_ptr<Impl> impl_;
};

}  // namespace web::webapi
