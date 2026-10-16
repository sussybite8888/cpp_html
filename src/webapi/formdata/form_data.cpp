// XMLHttpRequest Standard §4.3 FormData. Wave-0 stubs (w0-webapi-browser): the entry list is kept in order
// without the spec's set()/File-wrapping rules; the encoders produce empty bodies. Owner: webapi-url-encoding-file.
#include "webapi/formdata/form_data.h"

#include <algorithm>

#include "dom/element.h"

namespace web::webapi {

RefPtr<FormData> FormData::create(dom::ExecutionContext&, dom::Element*, dom::Element*, ExceptionState&) {
  return makeRef<FormData>();
}

FormData::Entry FormData::makeEntry(const String& name, Blob& blob, const std::optional<String>&) {
  RefPtr<File> file = blob.isFile() ? RefPtr<File>(static_cast<File*>(&blob)) : nullptr;
  return {name, file};
}
void FormData::setEntry(Entry entry) {
  remove(entry.name);
  entries_.push_back(std::move(entry));
}
void FormData::append(const String& name, const String& value) { entries_.push_back({name, value}); }
void FormData::append(const String& name, Blob& blob, const std::optional<String>& filename) {
  entries_.push_back(makeEntry(name, blob, filename));
}
void FormData::remove(const String& name) {
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == name; }),
                 entries_.end());
}
std::optional<FormDataEntryValue> FormData::get(const String& name) const {
  for (const Entry& e : entries_)
    if (e.name == name) return e.value;
  return std::nullopt;
}
std::vector<FormDataEntryValue> FormData::getAll(const String& name) const {
  std::vector<FormDataEntryValue> out;
  for (const Entry& e : entries_)
    if (e.name == name) out.push_back(e.value);
  return out;
}
bool FormData::has(const String& name) const { return get(name).has_value(); }
void FormData::set(const String& name, const String& value) { setEntry({name, value}); }
void FormData::set(const String& name, Blob& blob, const std::optional<String>& filename) {
  setEntry(makeEntry(name, blob, filename));
}

Bytes encodeMultipart(const std::vector<FormData::Entry>&, std::string& contentType, const std::string& boundary) {
  contentType = "multipart/form-data; boundary=" + boundary;
  return Bytes();
}
std::string encodeUrlEncoded(const std::vector<FormData::Entry>&) { return std::string(); }

}  // namespace web::webapi
