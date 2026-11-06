// XMLHttpRequest Standard §4.3 FormData, the encoders of HTML §4.10.21.7-8 and the html::FormDataBridge.
// Owner: webapi-url-encoding-file.
#include "webapi/formdata/form_data.h"

#include <algorithm>
#include <random>

#include "dom/element.h"
#include "url/url.h"

namespace web::webapi {

namespace {

// XHR §4.3 "create an entry": a non-File Blob becomes a File named `filename` or "blob"; a File with a given
// filename becomes a copy with that name (same lastModified); the type is kept.
FormData::Entry createEntry(const String& name, Blob& blob, const std::optional<String>& filename) {
  RefPtr<File> file;
  if (blob.isFile()) {
    auto& original = static_cast<File&>(blob);
    file = filename ? File::create(original.data(), *filename, original.type(), original.lastModified()) : RefPtr<File>(&original);
  } else {
    file = File::create(blob.data(), filename ? *filename : String("blob"), blob.type(),
                        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  }
  return {name, std::move(file)};
}

// html::FormDataEntry -> FormData::Entry (the bridge's create): file entries without a File object become an empty File
// with the recorded name and type (HTML §4.10.21.4: an input with no selected file).
FormData::Entry fromHTMLEntry(const html::FormDataEntry& e) {
  if (!e.isFile) return {e.name, e.value};
  RefPtr<File> file(dynamic_cast<File*>(e.file.object));
  if (!file) file = File::create(SharedBuffer::create(Bytes()), e.fileName, e.fileType, 0);
  return {e.name, file};
}
html::FormDataEntry toHTMLEntry(const FormData::Entry& e) {
  html::FormDataEntry out;
  out.name = e.name;
  if (const auto* file = std::get_if<RefPtr<File>>(&e.value)) {
    out.isFile = true;
    out.file = WrappableRef::of(file->get());
    out.fileName = (*file)->name();
    out.fileType = (*file)->type().isEmpty() ? String("application/octet-stream") : (*file)->type();
  } else {
    out.value = std::get<String>(e.value);
  }
  return out;
}

bool installBridge() {
  html::FormDataBridge bridge;
  bridge.create = [](const std::vector<html::FormDataEntry>& entries) {
    std::vector<FormData::Entry> list;
    list.reserve(entries.size());
    for (const html::FormDataEntry& e : entries) list.push_back(fromHTMLEntry(e));
    RefPtr<FormData> data = FormData::create(std::move(list));
    return WrappableRef::of(data.get());
  };
  bridge.read = [](ScriptWrappable& object) {
    std::vector<html::FormDataEntry> out;
    if (auto* data = dynamic_cast<FormData*>(&object))
      for (const FormData::Entry& e : data->entries()) out.push_back(toHTMLEntry(e));
    return out;
  };
  html::setFormDataBridge(bridge);
  return true;
}
[[maybe_unused]] const bool kBridgeInstalled = installBridge();

// HTML §4.10.21.7-8 "replace every occurrence of CR not followed by LF, and LF not preceded by CR, with CRLF".
std::string normalizeNewlines(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\r') {
      out += "\r\n";
      if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
    } else if (s[i] == '\n') {
      out += "\r\n";
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

// HTML §4.10.21.8 "multipart/form-data escape": LF, CR and the quote become %0A, %0D and %22.
std::string escapeMultipart(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '\n') out += "%0A";
    else if (c == '\r') out += "%0D";
    else if (c == '"') out += "%22";
    else out.push_back(c);
  }
  return out;
}

void appendString(Bytes& out, const std::string& s) { out.insert(out.end(), s.begin(), s.end()); }

std::string makeBoundary() {
  static const char kAlphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  static std::mt19937_64 rng{std::random_device{}()};
  std::string b = "----WebKitFormBoundary";
  for (int i = 0; i < 16; ++i) b.push_back(kAlphabet[rng() % (sizeof(kAlphabet) - 1)]);
  return b;
}

}  // namespace

// --- FormData (XHR §4.3) ------------------------------------------------------------------------------------

RefPtr<FormData> FormData::create(std::vector<Entry> entries) {
  auto data = makeRef<FormData>();
  data->entries_ = std::move(entries);
  return data;
}

RefPtr<FormData> FormData::create(dom::ExecutionContext&, html::HTMLFormElement* form, html::HTMLElement* submitter,
                                  ExceptionState& es) {
  auto data = makeRef<FormData>();
  if (!form) return data;
  if (submitter) {
    auto* control = dynamic_cast<html::HTMLFormControlElement*>(submitter);
    if (!control || !control->isSubmitButton()) {
      es.throwTypeError(String("Failed to construct 'FormData': The specified element is not a submit button."));
      return nullptr;
    }
    if (control->form() != form) {
      es.throwDOMException(DOMExceptionCode::NotFoundError,
                           "Failed to construct 'FormData': The specified element is not owned by this form element.");
      return nullptr;
    }
  }
  std::optional<std::vector<html::FormDataEntry>> list = html::constructEntryList(*form, submitter, es);
  if (!list) {
    if (!es.hadException())
      es.throwDOMException(DOMExceptionCode::InvalidStateError, "Failed to construct 'FormData': the form is already being constructed.");
    return nullptr;
  }
  for (const html::FormDataEntry& e : *list) data->entries_.push_back(fromHTMLEntry(e));
  return data;
}

FormData::Entry FormData::makeEntry(const String& name, Blob& blob, const std::optional<String>& filename) {
  return createEntry(name, blob, filename);
}
// §4.3 set(): the first entry with the name is replaced (in place), the others removed; otherwise appended.
void FormData::setEntry(Entry entry) {
  auto first = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == entry.name; });
  if (first == entries_.end()) {
    entries_.push_back(std::move(entry));
    return;
  }
  size_t index = static_cast<size_t>(first - entries_.begin());
  String name = entry.name;
  entries_[index] = std::move(entry);
  entries_.erase(std::remove_if(entries_.begin() + index + 1, entries_.end(), [&](const Entry& e) { return e.name == name; }),
                 entries_.end());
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
bool FormData::has(const String& name) const {
  return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == name; });
}
void FormData::set(const String& name, const String& value) { setEntry({name, value}); }
void FormData::set(const String& name, Blob& blob, const std::optional<String>& filename) {
  setEntry(makeEntry(name, blob, filename));
}

// --- encoders -----------------------------------------------------------------------------------------------

// HTML §4.10.21.8: each entry is "--boundary CRLF Content-Disposition: form-data; name=... [; filename=...] CRLF
// [Content-Type: ... CRLF] CRLF value CRLF"; the body ends with "--boundary-- CRLF". Names, filenames and string
// values are UTF-8 with newlines normalized (names and filenames escaped).
Bytes encodeMultipart(const std::vector<FormData::Entry>& entries, std::string& contentType, const std::string& boundaryIn) {
  std::string boundary = boundaryIn.empty() ? makeBoundary() : boundaryIn;
  contentType = "multipart/form-data; boundary=" + boundary;
  Bytes out;
  for (const FormData::Entry& e : entries) {
    appendString(out, "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" +
                          escapeMultipart(normalizeNewlines(e.name.toUtf8())) + "\"");
    if (const auto* file = std::get_if<RefPtr<File>>(&e.value)) {
      String type = (*file)->type().isEmpty() ? String("application/octet-stream") : (*file)->type();
      appendString(out, "; filename=\"" + escapeMultipart((*file)->name().toUtf8()) + "\"\r\nContent-Type: " + type.toUtf8() + "\r\n\r\n");
      if ((*file)->data()) out.insert(out.end(), (*file)->data()->bytes().begin(), (*file)->data()->bytes().end());
    } else {
      appendString(out, "\r\n\r\n" + normalizeNewlines(std::get<String>(e.value).toUtf8()));
    }
    appendString(out, "\r\n");
  }
  appendString(out, "--" + boundary + "--\r\n");
  return out;
}

std::string encodeUrlEncoded(const std::vector<FormData::Entry>& entries) {
  std::vector<std::pair<String, String>> tuples;
  tuples.reserve(entries.size());
  for (const FormData::Entry& e : entries) {
    String name = String::fromUtf8(normalizeNewlines(e.name.toUtf8()));
    String value = std::holds_alternative<RefPtr<File>>(e.value)
                       ? std::get<RefPtr<File>>(e.value)->name()
                       : String::fromUtf8(normalizeNewlines(std::get<String>(e.value).toUtf8()));
    tuples.emplace_back(std::move(name), std::move(value));
  }
  return url::serializeFormUrlEncoded(tuples);
}

}  // namespace web::webapi
