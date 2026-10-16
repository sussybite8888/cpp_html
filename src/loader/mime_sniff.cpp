// Owner: loader-core. Content-Type parsing and MIME sniffing.
// Split out of loader_stub.cpp by w0-lower-modules (moved verbatim).
#include <algorithm>
#include "base/file.h"
#include "base/string_utils.h"
#include "loader/resource_loader.h"

namespace web::loader {

void parseContentType(const std::string& contentType, std::string& essence, std::string& charset) {
  essence.clear();
  charset.clear();
  size_t semi = contentType.find(';');
  essence = toASCIILowerString(stripASCIIWhitespace(contentType.substr(0, semi)));
  if (semi == std::string::npos) return;
  std::string params = contentType.substr(semi + 1);
  size_t pos = 0;
  while (pos < params.size()) {
    size_t next = params.find(';', pos);
    std::string param = stripASCIIWhitespace(params.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
    size_t eq = param.find('=');
    if (eq != std::string::npos) {
      std::string name = toASCIILowerString(stripASCIIWhitespace(param.substr(0, eq)));
      std::string value = stripASCIIWhitespace(param.substr(eq + 1));
      if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
      if (name == "charset" && charset.empty()) charset = toASCIILowerString(value);
    }
    if (next == std::string::npos) break;
    pos = next + 1;
  }
}

std::string sniffMimeType(ByteSpan header, const std::string& contentTypeHeader, const url::URL& url, bool noSniff) {
  std::string essence, charset;
  parseContentType(contentTypeHeader, essence, charset);
  if (!essence.empty() && essence != "unknown/unknown" && essence != "application/unknown" && essence != "*/*") {
    if (noSniff) return essence;
    // text/plain upgrade rules etc. are the loader-http package's job.
    return essence;
  }
  // File extension fallback for file: URLs.
  std::string ext = pathExtension(url.pathname());
  static const std::pair<const char*, const char*> kExt[] = {
      {"html", "text/html"}, {"htm", "text/html"}, {"xhtml", "application/xhtml+xml"}, {"css", "text/css"},
      {"js", "text/javascript"}, {"mjs", "text/javascript"}, {"json", "application/json"}, {"svg", "image/svg+xml"},
      {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"webp", "image/webp"},
      {"ico", "image/x-icon"}, {"bmp", "image/bmp"}, {"txt", "text/plain"}, {"xml", "text/xml"}, {"woff", "font/woff"},
      {"woff2", "font/woff2"}, {"ttf", "font/ttf"}, {"otf", "font/otf"}, {"mp4", "video/mp4"}, {"webm", "video/webm"},
      {"mp3", "audio/mpeg"}, {"wasm", "application/wasm"}, {"pdf", "application/pdf"}, {"md", "text/markdown"}};
  for (const auto& [e, mime] : kExt)
    if (ext == e) return mime;
  // Pattern sniffing for images.
  if (header.size() >= 8 && header[0] == 0x89 && header[1] == 'P') return "image/png";
  if (header.size() >= 3 && header[0] == 0xFF && header[1] == 0xD8) return "image/jpeg";
  if (header.size() >= 6 && asStringView(header.subspan(0, 3)) == "GIF") return "image/gif";
  std::string_view text = asStringView(header.subspan(0, std::min<size_t>(header.size(), 512)));
  if (text.find("<html") != std::string_view::npos || text.find("<!DOCTYPE") != std::string_view::npos ||
      text.find("<!doctype") != std::string_view::npos)
    return "text/html";
  return "text/plain";
}

}  // namespace web::loader
