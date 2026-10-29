// The form submission algorithm (HTML §4.10.21.3): choosing action, method, enctype and target from the form and the
// submitter, mutating the action URL for GET and encoding the body for POST (§4.10.21.7-§4.10.21.9).
#include "html/forms/form_submission.h"

#include <random>

#include "base/string_utils.h"
#include "html/elements/forms/html_form_element.h"
#include "html/forms/form_support.h"

namespace web::html {

using namespace forms;

namespace forms {

encoding::EncodingId submissionEncoding(const dom::Element& form) {
  // §4.10.21.3 "pick an encoding": the first accept-charset token that names an encoding.
  const AtomicString& list = attrOf(form, attr_names::kAcceptCharset);
  if (!list.isNull()) {
    String s = list.string().replace(',', ' ');
    for (const String& token : s.splitOnWhitespace())
      if (auto id = encoding::encodingForLabel(token.view())) return encoding::outputEncoding(*id);
  }
  if (auto id = encoding::encodingForLabel(form.document().characterSet().view())) return encoding::outputEncoding(*id);
  return encoding::EncodingId::Utf8;
}

namespace {
// Encodes text with the HTML-mode error handler: unmappable code points become &#N;.
std::string toBytes(const String& s, encoding::EncodingId id) {
  Bytes b = encoding::encodeLegacy(s.view(), id, true);
  return std::string(reinterpret_cast<const char*>(b.data()), b.size());
}
String valueOf(const FormDataEntry& e) { return e.isFile ? e.fileName : e.value; }
}  // namespace

std::string encodeUrlEncoded(const std::vector<FormDataEntry>& entries, encoding::EncodingId id) {
  std::string out;
  for (const FormDataEntry& e : entries) {
    if (!out.empty()) out.push_back('&');
    out += url::percentEncode(toBytes(normalizeNewlines(e.name), id), url::EncodeSet::FormUrlEncoded, true);
    out.push_back('=');
    out += url::percentEncode(toBytes(normalizeNewlines(valueOf(e)), id), url::EncodeSet::FormUrlEncoded, true);
  }
  return out;
}

std::string encodeTextPlain(const std::vector<FormDataEntry>& entries, encoding::EncodingId id) {
  std::string out;
  for (const FormDataEntry& e : entries) out += toBytes(normalizeNewlines(e.name), id) + "=" + toBytes(normalizeNewlines(valueOf(e)), id) + "\r\n";
  return out;
}

Bytes encodeMultipart(const std::vector<FormDataEntry>& entries, encoding::EncodingId id, std::string& contentType, const std::string& boundaryIn) {
  std::string boundary = boundaryIn;
  if (boundary.empty()) {
    static std::mt19937_64 rng{std::random_device{}()};
    static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    boundary = "----WebKitFormBoundary";
    for (int i = 0; i < 16; ++i) boundary.push_back(alphabet[rng() % 62]);
  }
  contentType = "multipart/form-data; boundary=" + boundary;
  // RFC 7578 §4.2 / HTML §4.10.21.8: quotes, CR and LF in names and file names are percent-escaped.
  auto escape = [&](const String& s) {
    std::string out;
    for (char c : toBytes(s, id)) {
      if (c == '"') out += "%22";
      else if (c == '\r') out += "%0D";
      else if (c == '\n') out += "%0A";
      else out.push_back(c);
    }
    return out;
  };
  std::string body;
  for (const FormDataEntry& e : entries) {
    body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + escape(normalizeNewlines(e.name)) + "\"";
    if (e.isFile) {
      body += "; filename=\"" + escape(e.fileName) + "\"\r\nContent-Type: " + e.fileType.toUtf8() + "\r\n\r\n";
      // File contents belong to webapi's File; the entry list carries none, so a file part is empty here.
      body += "\r\n";
    } else {
      body += "\r\n\r\n" + toBytes(normalizeNewlines(e.value), id) + "\r\n";
    }
  }
  body += "--" + boundary + "--\r\n";
  return Bytes(body.begin(), body.end());
}

}  // namespace forms

std::optional<FormSubmission> HTMLFormElement::planSubmission(dom::Element* submitter, const std::vector<FormDataEntry>& entries) const {
  // §4.10.21.3 steps 17-23: the submitter's formaction/formmethod/formenctype/formtarget override the form's.
  auto fromSubmitter = [&](const AtomicString& name) -> const AtomicString& { return submitter ? attrOf(*submitter, name) : AtomicString::null(); };
  const AtomicString& methodAttr = !fromSubmitter(attr_names::kFormmethod).isNull() ? fromSubmitter(attr_names::kFormmethod) : attrOf(*this, attr_names::kMethod);
  const char* methodKw = matchKeyword(methodAttr, {"get", "post", "dialog"});
  const AtomicString& encAttr = !fromSubmitter(attr_names::kFormenctype).isNull() ? fromSubmitter(attr_names::kFormenctype) : attrOf(*this, attr_names::kEnctype);
  const char* encKw = matchKeyword(encAttr, {"application/x-www-form-urlencoded", "multipart/form-data", "text/plain"});
  FormSubmission sub;
  sub.method = methodKw && String(methodKw) == "post" ? FormSubmission::Method::Post
               : methodKw && String(methodKw) == "dialog" ? FormSubmission::Method::Dialog
                                                           : FormSubmission::Method::Get;
  sub.enctype = encKw ? encKw : "application/x-www-form-urlencoded";
  const AtomicString& targetAttr = !fromSubmitter(attr_names::kFormtarget).isNull() ? fromSubmitter(attr_names::kFormtarget) : attrOf(*this, attr_names::kTarget);
  sub.target = targetAttr.isNull() ? String::emptyString() : targetAttr.string();
  const AtomicString& rel = attrOf(*this, attr_names::kRel);
  for (const String& token : rel.isNull() ? std::vector<String>{} : rel.string().splitOnWhitespace())
    if (token.equalsIgnoringASCIICase(u"noopener") || token.equalsIgnoringASCIICase(u"noreferrer")) sub.noopener = true;
  if (sub.method == FormSubmission::Method::Dialog) {
    if (submitter) sub.dialogResult = attrString(*submitter, attr_names::kValue);
    return sub;
  }
  const AtomicString& actionAttr = !fromSubmitter(attr_names::kFormaction).isNull() ? fromSubmitter(attr_names::kFormaction) : attrOf(*this, attr_names::kAction);
  String actionText = stripLeadingAndTrailingWhitespace(actionAttr.isNull() ? String::emptyString() : actionAttr.string());
  url::URL action = actionText.isEmpty() ? document().url() : url::URL::parse(actionText.view(), &document().baseURL());
  if (!action.isValid()) return std::nullopt;
  sub.action = action;
  encoding::EncodingId id = submissionEncoding(*this);
  const std::string& scheme = action.scheme();
  if (scheme == "mailto") {
    // §4.10.21.3 "mail with headers" (get) / "mail with body" (post): spaces are %20 in a mailto URL.
    // "mail with body": the encoded entry list becomes the percent-encoded value of a body= pair.
    std::string query = sub.method == FormSubmission::Method::Post
                            ? "body=" + url::percentEncode(sub.enctype == "text/plain" ? encodeTextPlain(entries, id) : encodeUrlEncoded(entries, id),
                                                           url::EncodeSet::Component)
                            : encodeUrlEncoded(entries, id);
    if (sub.method == FormSubmission::Method::Get || sub.enctype != "text/plain") {
      std::string fixed;
      for (char c : query) fixed += c == '+' ? std::string("%20") : std::string(1, c);
      query = fixed;
    }
    sub.action.setSearch(String(query.c_str()).view());
    sub.method = FormSubmission::Method::Get;
    return sub;
  }
  if (sub.method == FormSubmission::Method::Get || !(action.isHttpFamily() || scheme == "ftp")) {
    // "Mutate action URL": GET sends the query in the URL; POST to a scheme that cannot carry a body navigates to the action.
    if (sub.method == FormSubmission::Method::Get || scheme != "javascript") {
      if (sub.method == FormSubmission::Method::Get) sub.action.setSearch(String(encodeUrlEncoded(entries, id).c_str()).view());
    }
    sub.method = FormSubmission::Method::Get;
    return sub;
  }
  std::string contentType;
  Bytes body;
  if (sub.enctype == "multipart/form-data") {
    body = encodeMultipart(entries, id, contentType);
  } else if (sub.enctype == "text/plain") {
    std::string s = encodeTextPlain(entries, id);
    body.assign(s.begin(), s.end());
    contentType = "text/plain";
  } else {
    std::string s = encodeUrlEncoded(entries, id);
    body.assign(s.begin(), s.end());
    contentType = "application/x-www-form-urlencoded";
  }
  sub.contentType = contentType;
  sub.body = SharedBuffer::create(std::move(body));
  return sub;
}

}  // namespace web::html
