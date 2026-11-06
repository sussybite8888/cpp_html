// FormData (XMLHttpRequest Standard §4.3) and the multipart/form-data and urlencoded encoders shared with fetch and
// XHR bodies. html encodes its own form submissions (it cannot link webapi) but reaches FormData through the
// html::FormDataBridge installed by form_data.cpp. Owner: webapi-url-encoding-file.
#pragma once

#include "html/elements/forms/html_form_element.h"
#include "webapi/file/blob.h"

namespace web::webapi {

// IDL (File or USVString), in IDL order.
using FormDataEntryValue = std::variant<RefPtr<File>, String>;

class FormData final : public RefCounted<FormData>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Entry {
    String name;
    FormDataEntryValue value;
  };
  // XHR §4.3 constructor: with a form, its entry list (InvalidStateError when re-entered); with a submitter that
  // is not a submit button TypeError, with one whose form owner is another form NotFoundError.
  static RefPtr<FormData> create(dom::ExecutionContext&, html::HTMLFormElement* form, html::HTMLElement* submitter,
                                 ExceptionState&);
  static RefPtr<FormData> create() { return makeRef<FormData>(); }
  static RefPtr<FormData> create(std::vector<Entry> entries);

  void append(const String& name, const String& value);
  void append(const String& name, Blob& blob, const std::optional<String>& filename);
  void remove(const String& name);  // IDL delete()
  std::optional<FormDataEntryValue> get(const String& name) const;
  std::vector<FormDataEntryValue> getAll(const String& name) const;
  bool has(const String& name) const;
  void set(const String& name, const String& value);
  void set(const String& name, Blob& blob, const std::optional<String>& filename);
  // pair iterable<USVString, FormDataEntryValue>
  size_t pairCount() const { return entries_.size(); }
  std::pair<String, FormDataEntryValue> pairAt(size_t i) const { return {entries_[i].name, entries_[i].value}; }
  const std::vector<Entry>& entries() const { return entries_; }

 private:
  static Entry makeEntry(const String& name, Blob& blob, const std::optional<String>& filename);
  void setEntry(Entry entry);
  std::vector<Entry> entries_;
};

// HTML §4.10.21.8 multipart/form-data encoding (RFC 7578) with Chrome's boundary form
// ("----WebKitFormBoundary" + 16 alphanumerics); returns the body and sets `contentType` (with the boundary).
Bytes encodeMultipart(const std::vector<FormData::Entry>& entries, std::string& contentType,
                      const std::string& boundary = std::string());
// HTML §4.10.21.7 application/x-www-form-urlencoded over the entries (files contribute their name).
std::string encodeUrlEncoded(const std::vector<FormData::Entry>& entries);

}  // namespace web::webapi
