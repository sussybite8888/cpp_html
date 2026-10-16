// XMLHttpRequest Standard: XMLHttpRequestEventTarget, XMLHttpRequestUpload, XMLHttpRequest (states, open/send/abort,
// synchronous mode through ResourceFetcher::fetchSync, responseType "", text, json, arraybuffer, blob, document,
// overrideMimeType, timeout, withCredentials, upload and progress events, responseURL, getAllResponseHeaders).
// Owner after wave 0: webapi-fetch-xhr. Wave 0: state checks of open()/send()/setRequestHeader() are real; send()
// completes as a network error (readyState DONE, status 0) delivered as a task.
#pragma once

#include "loader/resource_loader.h"
#include "webapi/fetch/fetch.h"

namespace web::webapi {

class XMLHttpRequestEventTarget : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();
};

class XMLHttpRequestUpload final : public XMLHttpRequestEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<XMLHttpRequestUpload> create() { return adoptRef(new XMLHttpRequestUpload()); }

 private:
  XMLHttpRequestUpload() = default;
};

enum class XMLHttpRequestResponseType : uint8_t { Empty, ArrayBuffer, Blob, Document, Json, Text };
using XMLHttpRequestBody = std::variant<std::monostate, RefPtr<dom::Document>, BodyInit>;

class XMLHttpRequest final : public XMLHttpRequestEventTarget, public loader::ResourceClient {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class State : uint16_t { Unsent = 0, Opened = 1, HeadersReceived = 2, Loading = 3, Done = 4 };
  static RefPtr<XMLHttpRequest> create(dom::ExecutionContext&, ExceptionState&);
  ~XMLHttpRequest() override;

  State readyState() const { return state_; }
  void open(const std::string& method, const String& url, ExceptionState&);
  void open(const std::string& method, const String& url, bool async, const std::optional<String>& username,
            const std::optional<String>& password, ExceptionState&);
  void setRequestHeader(const std::string& name, const std::string& value, ExceptionState&);
  unsigned long timeout() const { return timeoutMs_; }
  void setTimeout(unsigned long ms, ExceptionState&);
  bool withCredentials() const { return withCredentials_; }
  void setWithCredentials(bool, ExceptionState&);
  XMLHttpRequestUpload& upload() { return *upload_; }  // [SameObject]
  void send(const XMLHttpRequestBody& body, ExceptionState&);
  void abort();

  String responseURL() const;
  unsigned short status() const { return status_; }
  std::string statusText() const { return statusText_; }
  std::optional<std::string> getResponseHeader(const std::string& name) const;
  std::string getAllResponseHeaders() const;
  void overrideMimeType(const String& mime, ExceptionState&);
  XMLHttpRequestResponseType responseType() const { return responseType_; }
  void setResponseType(XMLHttpRequestResponseType, ExceptionState&);
  // `response` per responseType; the binding converts (json via ScriptPromiseResolver-style JS_ParseJSON).
  String responseText(ExceptionState&) const;
  dom::Document* responseXML(ExceptionState&) const;
  const Bytes& responseBytes() const { return responseBody_; }

  // ActiveScriptWrappable (ARCHITECTURE.md §6.5): in flight with listeners.
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override;

  // loader::ResourceClient
  void loadFinished(loader::Resource&) override;
  void loadFailed(loader::Resource&, loader::LoadError) override;

 private:
  explicit XMLHttpRequest(dom::ExecutionContext& context);
  void failWithNetworkError();
  dom::ExecutionContext* context_;
  RefPtr<XMLHttpRequestUpload> upload_;
  State state_ = State::Unsent;
  std::string method_;
  url::URL url_;
  bool async_ = true, sendFlag_ = false, withCredentials_ = false;
  unsigned long timeoutMs_ = 0;
  loader::HttpHeaders requestHeaders_;
  XMLHttpRequestResponseType responseType_ = XMLHttpRequestResponseType::Empty;
  unsigned short status_ = 0;
  std::string statusText_;
  loader::ResourceResponse response_;
  Bytes responseBody_;
  RefPtr<loader::Resource> resource_;
};

}  // namespace web::webapi
