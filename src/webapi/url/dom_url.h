// URL objects (URL Standard §6 "API"): URL (C++ name DOMURL) and URLSearchParams. URLPattern is in url_pattern.h.
// Owner: webapi-url-encoding-file.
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
  // The IDL union (sequence<sequence<USVString>> or record<USVString, USVString> or USVString), in IDL order.
  using Init = std::variant<std::vector<std::vector<String>>, Pairs, String>;
  // §6.2 constructor steps: sequence -> each inner list must hold exactly two items (TypeError otherwise);
  // record -> its pairs; string -> a leading "?" is removed, then parsed.
  static RefPtr<URLSearchParams> create(dom::ExecutionContext&, const Init& init, ExceptionState&);
  static RefPtr<URLSearchParams> create(dom::ExecutionContext&, const String& init, ExceptionState&);
  static RefPtr<URLSearchParams> createForURL(DOMURL& owner);
  ~URLSearchParams() override;

  size_t size() const { return list_.size(); }
  void append(const String& name, const String& value);
  void remove(const String& name, const std::optional<String>& value);  // IDL delete()
  String get(const String& name) const;                                  // null String when absent
  std::vector<String> getAll(const String& name) const;
  bool has(const String& name, const std::optional<String>& value) const;
  void set(const String& name, const String& value);
  void sort();  // stable, by UTF-16 code units of the name
  String toString() const;
  // pair iterable<USVString, USVString> (js.md §5)
  size_t pairCount() const { return list_.size(); }
  std::pair<String, String> pairAt(size_t i) const { return list_[i]; }

  // §6.2 "update": the list becomes the parse of `query` (no update steps back to the owner).
  void setFromQuery(std::string_view query);
  const ScriptWrappable* wrapperOwner() const override;

 private:
  friend class DOMURL;
  void update();  // the "update steps": write the serialization into the owner's query
  Pairs list_;
  DOMURL* owner_ = nullptr;  // raw back edge; the DOMURL owns this object and clears it on destruction
};

// IDL `URL` (URL Standard §6.1); named DOMURL in C++ to avoid clashing with url::URL.
class DOMURL final : public RefCounted<DOMURL>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // TypeError ("Invalid URL") when `url` or `base` does not parse.
  static RefPtr<DOMURL> create(dom::ExecutionContext&, const String& url, const std::optional<String>& base,
                               ExceptionState&);
  static RefPtr<DOMURL> parse(dom::ExecutionContext&, const String& url, const std::optional<String>& base);
  static bool canParse(dom::ExecutionContext&, const String& url, const std::optional<String>& base);
  // File API §8.3 blob URL store, through loader::BlobRegistry. The binding of createObjectURL is hand-written
  // (url_bindings.cpp) because its IDL union names MediaSource, which has no manifest.
  static String createObjectURL(dom::ExecutionContext&, Blob& blob);
  static void revokeObjectURL(dom::ExecutionContext&, const String& url);
  ~DOMURL() override;

  String href() const;
  void setHref(const String&, ExceptionState&);  // TypeError when it does not parse
  String origin() const;                         // "file://" for file: URLs, as Chrome (ARCHITECTURE.md §12)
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
  void resetSearchParams();  // §6.1: the query object's list becomes the parse of the URL's query
  url::URL url_;
  RefPtr<URLSearchParams> searchParams_;
};

}  // namespace web::webapi
