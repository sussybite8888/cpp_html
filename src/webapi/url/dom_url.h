// URL objects (URL Standard §6 "API", URLPattern Standard). Owner after wave 0: webapi-url-encoding-file.
// Wave 0 (w0-webapi-browser): DOMURL and URLSearchParams are real over url::URL (the setters and the
// application/x-www-form-urlencoded parser/serializer already exist there); URLPattern is a stub that matches
// nothing.
#pragma once

#include "url/url.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

class DOMURL;

// URL Standard §6.2 URLSearchParams: an ordered list of name-value pairs, optionally attached to a DOMURL whose
// query it writes back ("update steps").
class URLSearchParams final : public RefCounted<URLSearchParams>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using Pairs = std::vector<std::pair<String, String>>;
  // init is a sequence of pairs, a record or a string (the bindings resolve the union; a leading "?" is stripped).
  static RefPtr<URLSearchParams> create(dom::ExecutionContext&, const String& init, ExceptionState&);
  static RefPtr<URLSearchParams> create(dom::ExecutionContext&, const Pairs& init, ExceptionState&);
  static RefPtr<URLSearchParams> createForURL(DOMURL& owner);

  size_t size() const { return list_.size(); }
  void append(const String& name, const String& value);
  void remove(const String& name, const std::optional<String>& value);  // IDL delete()
  String get(const String& name) const;                                  // null String when absent
  std::vector<String> getAll(const String& name) const;
  bool has(const String& name, const std::optional<String>& value) const;
  void set(const String& name, const String& value);
  void sort();                                                           // stable, by UTF-16 code units
  String toString() const;
  // pair iterable<USVString, USVString> (js.md §5)
  size_t pairCount() const { return list_.size(); }
  std::pair<String, String> pairAt(size_t i) const { return list_[i]; }

  // URL Standard §6.2 "update" from the owning URL's query (no update steps back).
  void setFromQuery(std::string_view query);
  const ScriptWrappable* wrapperOwner() const override;

 private:
  void update();  // the "update steps": write the serialization into the owner's query
  Pairs list_;
  DOMURL* owner_ = nullptr;  // raw back edge; the DOMURL owns this object
};

// IDL `URL` (URL Standard §6.1); named DOMURL in C++ to avoid clashing with url::URL.
class DOMURL final : public RefCounted<DOMURL>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMURL> create(dom::ExecutionContext&, const String& url, const std::optional<String>& base,
                               ExceptionState&);
  static RefPtr<DOMURL> parse(dom::ExecutionContext&, const String& url, const std::optional<String>& base);
  static bool canParse(dom::ExecutionContext&, const String& url, const std::optional<String>& base);
  // File API §8 blob URL store, through loader::BlobRegistry.
  static String createObjectURL(dom::ExecutionContext&, Blob& blob);
  static void revokeObjectURL(dom::ExecutionContext&, const String& url);
  ~DOMURL() override;

  String href() const;
  void setHref(const String&, ExceptionState&);
  String origin() const;  // "file://" for file: URLs, as Chrome (ARCHITECTURE.md §12)
  String protocol() const;
  void setProtocol(const String&);
  String username() const;
  void setUsername(const String&);
  String password() const;
  void setPassword(const String&);
  String host() const;
  void setHost(const String&);
  String hostname() const;
  void setHostname(const String&);
  String port() const;
  void setPort(const String&);
  String pathname() const;
  void setPathname(const String&);
  String search() const;
  void setSearch(const String&);
  URLSearchParams& searchParams();  // [SameObject]
  String hash() const;
  void setHash(const String&);
  String toJSON() const { return href(); }

  const url::URL& url() const { return url_; }
  void setQueryFromSearchParams(const std::string& serialized);  // URLSearchParams update steps

 private:
  explicit DOMURL(url::URL url);
  url::URL url_;
  RefPtr<URLSearchParams> searchParams_;
};

// URLPattern Standard §1. Wave-0 stub (webapi-url-encoding-file compiles patterns with the url parser).
struct URLPatternInit {
  std::optional<String> protocol, username, password, hostname, port, pathname, search, hash, baseURL;
};
struct URLPatternComponentResult {
  String input;
  std::vector<std::pair<String, String>> groups;
};
struct URLPatternResult {
  std::vector<String> inputs;
  URLPatternComponentResult protocol, username, password, hostname, port, pathname, search, hash;
};
class URLPattern final : public RefCounted<URLPattern>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<URLPattern> create(dom::ExecutionContext&, const URLPatternInit& input, ExceptionState&);
  static RefPtr<URLPattern> create(dom::ExecutionContext&, const String& input, const std::optional<String>& baseURL,
                                   ExceptionState&);
  bool test(const String& input, const std::optional<String>& baseURL, ExceptionState&) const;
  std::optional<URLPatternResult> exec(const String& input, const std::optional<String>& baseURL,
                                       ExceptionState&) const;
  String protocol() const { return components_[0]; }
  String username() const { return components_[1]; }
  String password() const { return components_[2]; }
  String hostname() const { return components_[3]; }
  String port() const { return components_[4]; }
  String pathname() const { return components_[5]; }
  String search() const { return components_[6]; }
  String hash() const { return components_[7]; }
  bool hasRegExpGroups() const { return false; }

 private:
  String components_[8];
};

}  // namespace web::webapi
