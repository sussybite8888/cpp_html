// XMLHttpRequest Standard: XMLHttpRequestEventTarget, XMLHttpRequestUpload, XMLHttpRequest (states, open/send/abort,
// synchronous mode through ResourceFetcher::fetchSync, responseType "", text, json, arraybuffer, blob, document,
// overrideMimeType, timeout, withCredentials, upload and progress events, responseURL, getAllResponseHeaders).
// Owner: webapi-fetch-xhr.
#pragma once

#include "dom/execution_context.h"
#include "html/event_handlers.h"
#include "loader/resource_loader.h"
#include "webapi/fetch/fetch.h"

namespace web::webapi {

// XHR §3.1 XMLHttpRequestEventTarget: the seven event handler IDL attributes shared by XHR and its upload object.
class XMLHttpRequestEventTarget : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
  void traceJS(JSTracer& tracer) const override;
#define WEBAPI_XHR_HANDLER(name)                                                                                   \
  dom::EventListener* on##name() { return attributeEventHandler(AtomicString(#name)); }                            \
  void setOn##name(RefPtr<dom::EventListener> listener) { setAttributeEventHandler(AtomicString(#name), std::move(listener)); }
  WEBAPI_XHR_HANDLER(loadstart)
  WEBAPI_XHR_HANDLER(progress)
  WEBAPI_XHR_HANDLER(abort)
  WEBAPI_XHR_HANDLER(error)
  WEBAPI_XHR_HANDLER(load)
  WEBAPI_XHR_HANDLER(timeout)
  WEBAPI_XHR_HANDLER(loadend)

 protected:
  XMLHttpRequestEventTarget() = default;
  WEBAPI_XHR_HANDLER(readystatechange)  // declared here so XMLHttpRequest shares the storage; exposed on XHR only

 private:
  html::EventHandlerMap handlers_;  // HTML §8.1.8.1: the listener keeps its place while the value changes
};

class XMLHttpRequestUpload final : public XMLHttpRequestEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<XMLHttpRequestUpload> create() { return adoptRef(new XMLHttpRequestUpload()); }

 private:
  XMLHttpRequestUpload() = default;
};

enum class XMLHttpRequestResponseType : uint8_t { Empty, ArrayBuffer, Blob, Document, Json, Text };
// IDL `(Document or XMLHttpRequestBodyInit)?`: Document, Blob, BufferSource, FormData, URLSearchParams, USVString (IDL order).
using XMLHttpRequestBodyVariant =
    std::variant<RefPtr<dom::Document>, RefPtr<Blob>, Bytes, RefPtr<FormData>, RefPtr<URLSearchParams>, String>;

class XMLHttpRequest final : public XMLHttpRequestEventTarget, public loader::ResourceClient, public dom::ContextDestroyedObserver {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class State : uint16_t { Unsent = 0, Opened = 1, HeadersReceived = 2, Loading = 3, Done = 4 };
  static RefPtr<XMLHttpRequest> create(dom::ExecutionContext&, ExceptionState&);
  ~XMLHttpRequest() override;

  // readystatechange handler (exposed on XMLHttpRequest only)
  dom::EventListener* onreadystatechange() { return XMLHttpRequestEventTarget::onreadystatechange(); }
  void setOnreadystatechange(RefPtr<dom::EventListener> l) { XMLHttpRequestEventTarget::setOnreadystatechange(std::move(l)); }

  unsigned short readyState() const { return static_cast<unsigned short>(state_); }
  void open(const std::string& method, const String& url, ExceptionState&);
  void open(const std::string& method, const String& url, bool async, const std::optional<String>& username,
            const std::optional<String>& password, ExceptionState&);
  void setRequestHeader(const std::string& name, const std::string& value, ExceptionState&);
  unsigned long timeout() const { return timeoutMs_; }
  void setTimeout(unsigned long ms, ExceptionState&);
  bool withCredentials() const { return withCredentials_; }
  void setWithCredentials(bool, ExceptionState&);
  XMLHttpRequestUpload& upload() { return *upload_; }  // [SameObject]
  void send(const std::optional<XMLHttpRequestBodyVariant>& body, ExceptionState&);
  void abort();

  String responseURL() const;
  unsigned short status() const { return status_; }
  std::string statusText() const { return statusText_; }
  std::optional<std::string> getResponseHeader(const std::string& name) const;
  std::string getAllResponseHeaders() const;
  void overrideMimeType(const String& mime, ExceptionState&);
  XMLHttpRequestResponseType responseType() const { return responseType_; }
  void setResponseType(XMLHttpRequestResponseType, ExceptionState&);
  String responseText(ExceptionState&);
  dom::Document* responseXML(ExceptionState&);

  // The `response` attribute (XHR §4.5.? "response"), before conversion to a JS value: the binding turns Bytes into
  // an ArrayBuffer and a JSON text into JS_ParseJSON's result, caching it in responseObject() as the standard's
  // "response object". Null (monostate) is `null`; an empty string is a text response.
  struct ResponseValue {
    enum class Kind : uint8_t { Null, Text, ArrayBuffer, Blob, Document, Json } kind = Kind::Null;
    String text;                  // Text and Json
    Bytes bytes;                  // ArrayBuffer
    RefPtr<Blob> blob;            // Blob
    RefPtr<dom::Document> document;
  };
  ResponseValue response(ExceptionState&);
  js::ValueHandle& responseObject() { return responseObject_; }
  const Bytes& responseBytes() const { return responseBody_; }

  // ActiveScriptWrappable (ARCHITECTURE.md §6.5): in flight with listeners (XHR §4.2 garbage collection).
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override;
  void traceJS(JSTracer& tracer) const override;

  // loader::ResourceClient
  void responseReceived(loader::Resource&, const loader::ResourceResponse&) override;
  void dataReceived(loader::Resource&, ByteSpan chunk) override;
  void loadFinished(loader::Resource&) override;
  void loadFailed(loader::Resource&, loader::LoadError) override;
  // dom::ContextDestroyedObserver
  void contextDestroyed(dom::ExecutionContext&) override;

 private:
  enum class ErrorKind : uint8_t { Error, Abort, Timeout };
  explicit XMLHttpRequest(dom::ExecutionContext& context);
  void changeState(State state, bool fire = true);
  void fireProgress(XMLHttpRequestEventTarget& target, const char* type, double loaded, double total);
  void requestErrorSteps(ErrorKind kind);
  void handleResponseEndOfBody();
  void terminateFetch();
  void resetResponse();
  void applyResponse(const loader::ResourceResponse&);
  void finishUploadSuccess();
  loader::ResourceRequest buildRequest() const;
  void sendSync(const loader::ResourceRequest&, ExceptionState&);
  std::string finalMimeType() const;     // essence of the override or the response's MIME type
  String finalMimeTypeSerialized() const;
  std::string finalCharset() const;
  String decodedText() const;
  RefPtr<dom::Document> parseDocument(bool htmlAllowed);

  dom::ExecutionContext* context_;  // null once the context is destroyed (it may be freed: never touch it then)
  bool windowContext_;              // captured at construction so it stays valid after context_ is cleared
  RefPtr<XMLHttpRequestUpload> upload_;
  State state_ = State::Unsent;
  std::string method_;
  url::URL url_;
  bool async_ = true, sendFlag_ = false, withCredentials_ = false;
  bool uploadListenerFlag_ = false, uploadCompleteFlag_ = false, timedOutFlag_ = false;
  bool observing_ = false;
  unsigned long timeoutMs_ = 0;
  loader::HttpHeaders requestHeaders_;
  RefPtr<SharedBuffer> requestBody_;  // null: no body
  XMLHttpRequestResponseType responseType_ = XMLHttpRequestResponseType::Empty;
  unsigned short status_ = 0;
  std::string statusText_;
  loader::ResourceResponse response_;  // headers already filtered for script
  bool haveResponse_ = false;          // a non-network-error response exists
  Bytes responseBody_;
  double receivedBytes_ = 0;
  double lastProgressLoaded_ = -1;  // loaded of the last progress event fired at the request (-1: none)
  std::string overrideMime_, overrideCharset_;  // overrideMimeType(): essence and charset (empty = none)
  RefPtr<dom::Document> responseDocument_;
  bool responseDocumentParsed_ = false;
  js::ValueHandle responseObject_;
  RefPtr<loader::Resource> resource_;
  RefPtr<XMLHttpRequest> keepAlive_;  // while an asynchronous request is in flight
  uint64_t generation_ = 0;           // bumped by open() and abort(): stale callbacks are ignored
};

}  // namespace web::webapi
