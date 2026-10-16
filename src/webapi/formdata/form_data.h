// FormData (XMLHttpRequest Standard §4.3) and the multipart/form-data and urlencoded encoders shared with form
// submission. Owner after wave 0: webapi-url-encoding-file.
// Wave 0: the entry list and its operations are real; the constructor from a form uses html::constructEntryList.
#pragma once

#include "html/forms/entry_list.h"
#include "webapi/file/blob.h"

namespace web::webapi {

using FormDataEntryValue = std::variant<String, RefPtr<File>>;

class FormData final : public RefCounted<FormData>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Entry {
    String name;
    FormDataEntryValue value;
  };
  // XHR §4.3 constructor: with a form, its entry list (InvalidStateError when re-entered); with a submitter that
  // is not a submit button of that form, TypeError / NotFoundError as the spec says.
  static RefPtr<FormData> create(dom::ExecutionContext&, dom::Element* form, dom::Element* submitter, ExceptionState&);
  static RefPtr<FormData> create() { return makeRef<FormData>(); }

  void append(const String& name, const String& value);
  void append(const String& name, Blob& blob, const std::optional<String>& filename);
  void remove(const String& name);                         // IDL delete()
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
// URL Standard §5.2 application/x-www-form-urlencoded serializer over the entries (files contribute their name).
std::string encodeUrlEncoded(const std::vector<FormData::Entry>& entries);

}  // namespace web::webapi
