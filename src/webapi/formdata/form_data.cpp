// XMLHttpRequest Standard §4.3 FormData and the form encoders. Owner after wave 0: webapi-url-encoding-file.
#include "webapi/formdata/form_data.h"

#include <algorithm>

#include "base/time.h"
#include "dom/element.h"
#include "encoding/encoding.h"
#include "url/url.h"

namespace web::webapi {

RefPtr<FormData> FormData::create(dom::ExecutionContext&, dom::Element* form, dom::Element* submitter,
                                  ExceptionState& es) {
  auto data = makeRef<FormData>();
  if (!form) return data;
  std::optional<std::vector<html::FormDataEntry>> list = html::constructEntryList(*form, submitter, es);
  if (!list) return nullptr;
  for (const html::FormDataEntry& e : *list) {
    if (!e.isFile) {
      data->entries_.push_back({e.name, e.value});
      continue;
    }
    // A file entry carries its webapi::File opaquely, or none for an empty file input (entry_list.h).
    RefPtr<File> file;
    if (e.file.object) file = RefPtr<File>(static_cast<File*>(e.file.object));
    if (!file) file = File::create(nullptr, e.fileName, e.fileType, static_cast<int64_t>(wallClockNow()));
    data->entries_.push_back({e.name, file});
  }
  return data;
}

// XHR §4.3 "create an entry": a non-File Blob becomes a File named "blob" (or the given filename).
FormData::Entry FormData::makeEntry(const String& name, Blob& blob, const std::optional<String>& filename) {
  RefPtr<File> file;
  if (blob.isFile() && !filename) {
    file = RefPtr<File>(static_cast<File*>(&blob));
  } else {
    String fileName = filename ? *filename : blob.isFile() ? static_cast<File&>(blob).name() : String("blob");
    int64_t modified = blob.isFile() ? static_cast<File&>(blob).lastModified() : static_cast<int64_t>(wallClockNow());
    file = File::create(blob.data(), fileName, blob.type(), modified);
  }
  return {name, file};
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

// XHR §4.3 set(): replace the first entry with the name, remove the rest, or append.
void FormData::setEntry(Entry entry) {
  auto first = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == entry.name; });
  if (first == entries_.end()) {
    entries_.push_back(std::move(entry));
    return;
  }
  *first = entry;
  entries_.erase(std::remove_if(first + 1, entries_.end(), [&](const Entry& e) { return e.name == entry.name; }),
                 entries_.end());
}
void FormData::set(const String& name, const String& value) { setEntry({name, value}); }
void FormData::set(const String& name, Blob& blob, const std::optional<String>& filename) {
  setEntry(makeEntry(name, blob, filename));
}

namespace {
// HTML §4.10.21.8: names and filenames escape LF, CR and '"' as %0A, %0D, %22; CR/LF normalization of values.
std::string escapeMultipartName(const String& s) {
  std::string out;
  for (char c : encoding::utf8Encode(s.view())) {
    if (c == '\n')
      out += "%0A";
    else if (c == '\r')
      out += "%0D";
    else if (c == '"')
      out += "%22";
    else
      out += c;
  }
  return out;
}
std::string normalizeNewlines(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\r' || s[i] == '\n') {
      out += "\r\n";
      if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
    } else {
      out += s[i];
    }
  }
  return out;
}
std::string generateBoundary() {
  static const char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
  static uint64_t counter = 0x5DEECE66DULL;
  std::string b = "----WebKitFormBoundary";
  for (int i = 0; i < 16; ++i) {
    counter = counter * 6364136223846793005ULL + 1442695040888963407ULL;
    b += kChars[(counter >> 33) % 62];
  }
  return b;
}
}  // namespace

Bytes encodeMultipart(const std::vector<FormData::Entry>& entries, std::string& contentType,
                      const std::string& boundaryIn) {
  std::string boundary = boundaryIn.empty() ? generateBoundary() : boundaryIn;
  contentType = "multipart/form-data; boundary=" + boundary;
  Bytes out;
  auto put = [&out](const std::string& s) { out.insert(out.end(), s.begin(), s.end()); };
  for (const FormData::Entry& e : entries) {
    put("--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + escapeMultipartName(e.name) + "\"");
    if (const auto* s = std::get_if<String>(&e.value)) {
      put("\r\n\r\n" + normalizeNewlines(encoding::utf8Encode(s->view())) + "\r\n");
      continue;
    }
    const RefPtr<File>& file = std::get<RefPtr<File>>(e.value);
    std::string type = file && !file->type().isEmpty() ? file->type().toUtf8() : std::string("application/octet-stream");
    put("; filename=\"" + (file ? escapeMultipartName(file->name()) : std::string()) + "\"\r\nContent-Type: " + type +
        "\r\n\r\n");
    if (file && file->data()) out.insert(out.end(), file->data()->bytes().begin(), file->data()->bytes().end());
    put("\r\n");
  }
  put("--" + boundary + "--\r\n");
  return out;
}

std::string encodeUrlEncoded(const std::vector<FormData::Entry>& entries) {
  std::vector<std::pair<String, String>> tuples;
  for (const FormData::Entry& e : entries) {
    if (const auto* s = std::get_if<String>(&e.value))
      tuples.emplace_back(e.name, *s);
    else
      tuples.emplace_back(e.name, std::get<RefPtr<File>>(e.value) ? std::get<RefPtr<File>>(e.value)->name() : String());
  }
  return url::serializeFormUrlEncoded(tuples);
}

}  // namespace web::webapi
