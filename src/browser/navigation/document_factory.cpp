// Documents by MIME type. Owner: browser-navigation.
#include "browser/navigation/document_factory.h"

#include <array>
#include <string_view>

namespace web::browser {

namespace {
bool endsWith(std::string_view s, std::string_view suffix) { return s.size() > suffix.size() && s.substr(s.size() - suffix.size()) == suffix; }
bool startsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

String escapeAttribute(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '&') out += "&amp;";
    else if (c == '"') out += "&quot;";
    else out += c;
  }
  return String::fromUtf8(out);
}
}  // namespace

// Blink's MIMETypeRegistry: IsSupportedNonImageMIMEType, IsSupportedImagePrefixedMIMEType, plus DOMImplementation::CreateDocument's
// order (XML types first). A response with no type at all reads as HTML (the loader's sniffer found nothing against it).
DocumentKind documentKindForMIMEType(const std::string& m) {
  if (m.empty() || m == "text/html") return DocumentKind::HTML;
  if (m == "text/xml" || m == "application/xml" || m == "application/xhtml+xml" || m == "image/svg+xml" || m == "text/xsl" || endsWith(m, "+xml"))
    return DocumentKind::XML;
  if (m == "application/json" || m == "text/json" || endsWith(m, "+json")) return DocumentKind::JSON;
  static constexpr std::array<std::string_view, 8> kText = {"application/javascript", "application/x-javascript", "application/ecmascript", "application/x-ecmascript",
                                                             "application/jscript", "application/livescript", "application/x-json", "application/vnd.apple.mpegurl"};
  if (startsWith(m, "text/")) return DocumentKind::Text;
  for (std::string_view t : kText)
    if (m == t) return DocumentKind::Text;
  static constexpr std::array<std::string_view, 11> kImages = {"image/png", "image/jpeg", "image/jpg", "image/pjpeg", "image/gif", "image/webp",
                                                                "image/bmp", "image/x-ms-bmp", "image/x-icon", "image/vnd.microsoft.icon", "image/avif"};
  for (std::string_view t : kImages)
    if (m == t) return DocumentKind::Image;
  static constexpr std::array<std::string_view, 12> kMedia = {"video/mp4", "video/webm", "video/ogg", "audio/mp4", "audio/mpeg", "audio/mp3", "audio/webm",
                                                               "audio/ogg", "audio/wav", "audio/x-wav", "audio/flac", "audio/aac"};
  for (std::string_view t : kMedia)
    if (m == t) return DocumentKind::Media;
  return DocumentKind::None;
}

// Blink's TextDocumentParser and the JSON viewer's page. The newline after <pre> is the one the HTML parser drops, so that a leading
// newline of the response stays in the DOM (Chrome keeps it).
String textDocumentPrefix(DocumentKind kind) {
  if (kind == DocumentKind::JSON)
    return "<html><head><meta name=\"color-scheme\" content=\"light dark\"><meta charset=\"utf-8\"></head><body><pre>\n";
  return "<html><head><meta name=\"color-scheme\" content=\"light dark\"></head><body><pre style=\"word-wrap: break-word; white-space: pre-wrap;\">\n";
}

String textDocumentSuffix(DocumentKind kind) {
  if (kind == DocumentKind::JSON) return "</pre><div class=\"json-formatter-container\"></div></body></html>";
  return "</pre></body></html>";
}

String escapeTextForMarkup(StringView text) {
  StringBuilder out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '&') out.append("&amp;");
    else if (text[i] == '<') out.append("&lt;");
    else out.append(text[i]);
  }
  return out.releaseString();
}

String imageDocumentMarkup(const url::URL& u, bool topLevel) {
  std::string body = topLevel ? "margin: 0px; height: 100%; background-color: rgb(14, 14, 14);" : "margin: 0px; height: 100%;";
  std::string img = topLevel ? "display: block;-webkit-user-select: none;margin: auto;background-color: hsl(0, 0%, 90%);transition: background-color 300ms;"
                             : "display: block;-webkit-user-select: none;";
  return String::fromUtf8("<html style=\"height: 100%;\"><head><meta name=\"viewport\" content=\"width=device-width, minimum-scale=0.1\"></head><body style=\"" + body +
                          "\"><img style=\"" + img + "\" src=\"") +
         escapeAttribute(u.serialize()) + "\"></body></html>";
}

String mediaDocumentMarkup(const url::URL& u, const std::string& mimeType) {
  return String::fromUtf8("<html><head><meta name=\"viewport\" content=\"width=device-width\"></head><body><video controls=\"\" autoplay=\"\" name=\"media\"><source src=\"") +
         escapeAttribute(u.serialize()) + "\" type=\"" + escapeAttribute(mimeType) + "\"></video></body></html>";
}

String imageDocumentTitle(const url::URL& u, unsigned width, unsigned height) {
  std::string name;
  if (!u.path().empty()) name = u.path().back();
  return url::percentDecodeToString(name) + String::fromUtf8(" (" + std::to_string(width) + "\xC3\x97" + std::to_string(height) + ")");
}

}  // namespace web::browser
