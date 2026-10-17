// Owner: loader-core. MIME type parsing (MIME Sniffing §4) and sniffing (§6-§8).
#include <algorithm>
#include <cstring>

#include "base/file.h"
#include "base/string_utils.h"
#include "loader/resource_loader.h"

using namespace std::literals;

namespace web::loader {

namespace {

constexpr size_t kHeaderLimit = 1445;  // MIME Sniffing §5: resource header length

bool isHttpWhitespace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// HTTP token code points (RFC 9110 §5.6.2).
bool isTokenChar(unsigned char c) {
  if (c >= '0' && c <= '9') return true;
  if ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') return true;
  return c != 0 && std::strchr("!#$%&'*+-.^_`|~", c) != nullptr;
}
bool isToken(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return isTokenChar(static_cast<unsigned char>(c)); });
}
// HTTP quoted-string token code point: 0x09, 0x20-0x7E, 0x80-0xFF.
bool isQuotedStringTokenChar(unsigned char c) { return c == 0x09 || (c >= 0x20 && c != 0x7F); }

std::string_view trimHttp(std::string_view s) {
  while (!s.empty() && isHttpWhitespace(s.front())) s.remove_prefix(1);
  while (!s.empty() && isHttpWhitespace(s.back())) s.remove_suffix(1);
  return s;
}

}  // namespace

std::optional<std::string> MimeType::parameter(std::string_view name) const {
  for (const auto& [n, v] : parameters)
    if (n == name) return v;
  return std::nullopt;
}

// MIME Sniffing §4.4 "parse a MIME type".
std::optional<MimeType> parseMimeType(std::string_view input) {
  input = trimHttp(input);
  size_t pos = 0;
  size_t slash = input.find('/');
  if (slash == std::string_view::npos) return std::nullopt;
  std::string_view type = input.substr(0, slash);
  if (!isToken(type)) return std::nullopt;
  pos = slash + 1;
  size_t semi = input.find(';', pos);
  std::string_view subtype = input.substr(pos, semi == std::string_view::npos ? std::string_view::npos : semi - pos);
  while (!subtype.empty() && isHttpWhitespace(subtype.back())) subtype.remove_suffix(1);
  if (!isToken(subtype)) return std::nullopt;
  MimeType mime;
  mime.type = toASCIILowerString(type);
  mime.subtype = toASCIILowerString(subtype);
  pos = semi == std::string_view::npos ? input.size() : semi;
  while (pos < input.size()) {
    ++pos;  // skip ';'
    while (pos < input.size() && isHttpWhitespace(input[pos])) ++pos;
    size_t start = pos;
    while (pos < input.size() && input[pos] != ';' && input[pos] != '=') ++pos;
    std::string name = toASCIILowerString(input.substr(start, pos - start));
    if (pos >= input.size()) break;
    if (input[pos] == ';') continue;
    ++pos;  // skip '='
    std::string value;
    if (pos < input.size() && input[pos] == '"') {
      // Collect an HTTP quoted string (Fetch infra), then discard up to the next ';'.
      ++pos;
      while (pos < input.size()) {
        while (pos < input.size() && input[pos] != '"' && input[pos] != '\\') value += input[pos++];
        if (pos >= input.size()) break;
        char q = input[pos++];
        if (q == '\\') {
          if (pos >= input.size()) {
            value += '\\';
            break;
          }
          value += input[pos++];
        } else {
          break;
        }
      }
      while (pos < input.size() && input[pos] != ';') ++pos;
    } else {
      size_t vs = pos;
      while (pos < input.size() && input[pos] != ';') ++pos;
      std::string_view raw = input.substr(vs, pos - vs);
      while (!raw.empty() && isHttpWhitespace(raw.back())) raw.remove_suffix(1);
      if (raw.empty()) continue;
      value = std::string(raw);
    }
    bool valueOk = std::all_of(value.begin(), value.end(), [](char c) { return isQuotedStringTokenChar(static_cast<unsigned char>(c)); });
    if (isToken(name) && valueOk && !mime.parameter(name)) mime.parameters.emplace_back(std::move(name), std::move(value));
  }
  return mime;
}

// Fetch "extract a MIME type": the header values are joined with ", " by HttpHeaders::get; split them again outside
// quoted strings.
std::optional<MimeType> extractMimeType(std::string_view values) {
  std::vector<std::string_view> parts;
  size_t start = 0;
  bool quoted = false;
  for (size_t i = 0; i < values.size(); ++i) {
    char c = values[i];
    if (quoted && c == '\\') ++i;
    else if (c == '"') quoted = !quoted;
    else if (c == ',' && !quoted) {
      parts.push_back(values.substr(start, i - start));
      start = i + 1;
    }
  }
  parts.push_back(values.substr(start));
  std::optional<MimeType> result;
  std::optional<std::string> charset;
  std::string essence;
  for (auto part : parts) {
    auto parsed = parseMimeType(part);
    if (!parsed || parsed->essence() == "*/*") continue;
    result = std::move(parsed);
    if (result->essence() != essence) {
      charset.reset();
      if (auto cs = result->parameter("charset")) charset = *cs;
      essence = result->essence();
    } else if (!result->parameter("charset") && charset) {
      result->parameters.emplace_back("charset", *charset);
    }
  }
  return result;
}

void parseContentType(const std::string& contentType, std::string& essence, std::string& charset) {
  essence.clear();
  charset.clear();
  auto mime = extractMimeType(contentType);
  if (!mime) return;
  essence = mime->essence();
  if (auto cs = mime->parameter("charset")) charset = toASCIILowerString(*cs);
}

// --- MIME type groups (MIME Sniffing §4.6)

namespace {
bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool endsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }
}  // namespace

bool isImageMimeType(std::string_view e) { return startsWith(e, "image/"); }
bool isAudioOrVideoMimeType(std::string_view e) { return startsWith(e, "audio/") || startsWith(e, "video/") || e == "application/ogg"; }
bool isFontMimeType(std::string_view e) {
  return startsWith(e, "font/") || e == "application/font-cff" || e == "application/font-off" || e == "application/font-sfnt" ||
         e == "application/font-ttf" || e == "application/font-woff" || e == "application/vnd.ms-fontobject" ||
         e == "application/vnd.ms-opentype";
}
bool isZipBasedMimeType(std::string_view e) { return endsWith(e, "+zip") || e == "application/zip"; }
bool isArchiveMimeType(std::string_view e) {
  return e == "application/x-rar-compressed" || e == "application/zip" || e == "application/x-gzip";
}
bool isXMLMimeType(std::string_view e) { return endsWith(e, "+xml") || e == "text/xml" || e == "application/xml"; }
bool isHTMLMimeType(std::string_view e) { return e == "text/html"; }
bool isScriptableMimeType(std::string_view e) { return isXMLMimeType(e) || isHTMLMimeType(e) || e == "application/pdf"; }
bool isJavaScriptMimeType(std::string_view e) {
  static const char* const kTypes[] = {"application/ecmascript", "application/javascript", "application/x-ecmascript",
                                       "application/x-javascript", "text/ecmascript", "text/javascript", "text/javascript1.0",
                                       "text/javascript1.1", "text/javascript1.2", "text/javascript1.3", "text/javascript1.4",
                                       "text/javascript1.5", "text/jscript", "text/livescript", "text/x-ecmascript",
                                       "text/x-javascript"};
  return std::any_of(std::begin(kTypes), std::end(kTypes), [&](const char* t) { return e == t; });
}
bool isJSONMimeType(std::string_view e) { return endsWith(e, "+json") || e == "application/json" || e == "text/json"; }

// --- File extension table (Chrome net/base/mime_util.cc primary mappings plus the macOS additions)

std::string mimeTypeForFileExtension(std::string_view extension) {
  static const std::pair<std::string_view, std::string_view> kTable[] = {
      {"aac", "audio/aac"}, {"apng", "image/apng"}, {"avif", "image/avif"}, {"avi", "video/x-msvideo"},
      {"bmp", "image/bmp"}, {"crx", "application/x-chrome-extension"}, {"css", "text/css"}, {"csv", "text/csv"},
      {"eot", "application/vnd.ms-fontobject"}, {"flac", "audio/flac"}, {"gif", "image/gif"}, {"gz", "application/gzip"},
      {"htm", "text/html"}, {"html", "text/html"}, {"ico", "image/vnd.microsoft.icon"}, {"jfif", "image/jpeg"},
      {"jpeg", "image/jpeg"}, {"jpg", "image/jpeg"}, {"js", "text/javascript"}, {"json", "application/json"},
      {"m4a", "audio/x-m4a"}, {"m4v", "video/mp4"}, {"md", "text/markdown"}, {"mjs", "text/javascript"},
      {"mov", "video/quicktime"}, {"mp3", "audio/mpeg"}, {"mp4", "video/mp4"}, {"mpeg", "video/mpeg"},
      {"mpg", "video/mpeg"}, {"oga", "audio/ogg"}, {"ogg", "audio/ogg"}, {"ogv", "video/ogg"}, {"opus", "audio/ogg"},
      {"otf", "font/otf"}, {"pdf", "application/pdf"}, {"pjp", "image/jpeg"}, {"pjpeg", "image/jpeg"},
      {"png", "image/png"}, {"shtml", "text/html"}, {"svg", "image/svg+xml"}, {"svgz", "image/svg+xml"},
      {"tar", "application/x-tar"}, {"text", "text/plain"}, {"ttc", "font/collection"}, {"ttf", "font/ttf"},
      {"txt", "text/plain"}, {"vtt", "text/vtt"}, {"wasm", "application/wasm"}, {"wav", "audio/wav"},
      {"webm", "video/webm"}, {"webp", "image/webp"}, {"woff", "font/woff"}, {"woff2", "font/woff2"},
      {"xht", "application/xhtml+xml"}, {"xhtm", "application/xhtml+xml"}, {"xhtml", "application/xhtml+xml"},
      {"xml", "text/xml"}, {"xsl", "text/xml"}, {"xslt", "text/xml"}, {"zip", "application/zip"}};
  std::string ext = toASCIILowerString(extension);
  for (const auto& [e, mime] : kTable)
    if (e == ext) return std::string(mime);
  return {};
}

// --- Pattern matching (MIME Sniffing §6.1 "matching a mime type pattern")

namespace {

struct Signature {
  std::string_view pattern;
  std::string_view mask;  // empty = all 0xFF
  bool skipWhitespace;
  std::string_view mime;
};

bool isSniffWhitespace(uint8_t b) { return b == 0x09 || b == 0x0A || b == 0x0C || b == 0x0D || b == 0x20; }

bool matchSignature(ByteSpan input, const Signature& sig) {
  if (input.size() < sig.pattern.size()) return false;
  size_t s = 0;
  if (sig.skipWhitespace)
    while (s < input.size() && isSniffWhitespace(input[s])) ++s;
  for (size_t p = 0; p < sig.pattern.size(); ++p, ++s) {
    if (s >= input.size()) return false;
    uint8_t mask = sig.mask.empty() ? 0xFF : static_cast<uint8_t>(sig.mask[p]);
    if ((input[s] & mask) != static_cast<uint8_t>(sig.pattern[p])) return false;
  }
  return true;
}

ByteSpan limitHeader(ByteSpan h) { return h.subspan(0, std::min(h.size(), kHeaderLimit)); }

bool isBinaryDataByte(uint8_t b) { return b <= 0x08 || b == 0x0B || (b >= 0x0E && b <= 0x1A) || (b >= 0x1C && b <= 0x1F); }

// §8.? "mp3 without ID3": parse one frame header; returns the frame size or 0 on failure.
size_t parseMp3Frame(ByteSpan d, size_t s) {
  if (s + 4 > d.size()) return 0;
  if (d[s] != 0xFF || (d[s + 1] & 0xE0) != 0xE0) return 0;
  int versionBits = (d[s + 1] >> 3) & 3, layerBits = (d[s + 1] >> 1) & 3;
  if (versionBits == 1 || layerBits == 0) return 0;
  int version = versionBits == 3 ? 1 : 2;  // MPEG-1, or MPEG-2 / 2.5
  int layer = 4 - layerBits;
  int bitrateIdx = d[s + 2] >> 4, rateIdx = (d[s + 2] >> 2) & 3;
  if (bitrateIdx == 0 || bitrateIdx == 15 || rateIdx == 3) return 0;
  static const int kV1[3][16] = {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0},
                                 {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},
                                 {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0}};
  static const int kV2[2][16] = {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},
                                 {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0}};
  int kbps = version == 1 ? kV1[layer - 1][bitrateIdx] : kV2[layer == 1 ? 0 : 1][bitrateIdx];
  static const int kRates[3] = {44100, 48000, 32000};
  int rate = kRates[rateIdx];
  if (versionBits != 3) rate /= (versionBits == 2 ? 2 : 4);
  int pad = (d[s + 2] >> 1) & 1;
  size_t bitrate = static_cast<size_t>(kbps) * 1000;
  size_t size = layer == 1 ? (12 * bitrate / rate + pad) * 4 : ((layer == 3 && version == 2 ? 72 : 144) * bitrate / rate + pad);
  return size >= 4 ? size : 0;
}

// EBML variable-size integer (Matroska); returns the value and advances `it`.
bool parseVint(ByteSpan d, size_t& it, uint64_t& value) {
  if (it >= d.size()) return false;
  uint8_t first = d[it];
  int bytes = 1;
  uint8_t mask = 0x80;
  while (bytes < 8 && !(first & mask)) {
    mask >>= 1;
    ++bytes;
  }
  if (it + bytes > d.size()) return false;
  value = first & (mask - 1);
  for (int i = 1; i < bytes; ++i) value = (value << 8) | d[it + i];
  it += bytes;
  return true;
}

}  // namespace

std::string sniffImageMimeType(ByteSpan header) {
  header = limitHeader(header);
  static const Signature kImages[] = {
      {"\x00\x00\x01\x00"sv, {}, false, "image/x-icon"},
      {"\x00\x00\x02\x00"sv, {}, false, "image/x-icon"},
      {"BM"sv, {}, false, "image/bmp"},
      {"GIF87a"sv, {}, false, "image/gif"},
      {"GIF89a"sv, {}, false, "image/gif"},
      {"RIFF\0\0\0\0WEBPVP"sv, "\xFF\xFF\xFF\xFF\x00\x00\x00\x00\xFF\xFF\xFF\xFF\xFF\xFF"sv, false, "image/webp"},
      {"\x89PNG\r\n\x1A\n"sv, {}, false, "image/png"},
      {"\xFF\xD8\xFF"sv, {}, false, "image/jpeg"},
  };
  for (const auto& sig : kImages)
    if (matchSignature(header, sig)) return std::string(sig.mime);
  return {};
}

std::string sniffAudioVideoMimeType(ByteSpan header) {
  header = limitHeader(header);
  static const Signature kSigs[] = {
      {"FORM\0\0\0\0AIFF"sv, "\xFF\xFF\xFF\xFF\x00\x00\x00\x00\xFF\xFF\xFF\xFF"sv, false, "audio/aiff"},
      {"ID3"sv, {}, false, "audio/mpeg"},
      {"OggS\0"sv, {}, false, "application/ogg"},
      {"MThd\0\0\0\x06"sv, {}, false, "audio/midi"},
      {"RIFF\0\0\0\0AVI "sv, "\xFF\xFF\xFF\xFF\x00\x00\x00\x00\xFF\xFF\xFF\xFF"sv, false, "video/avi"},
      {"RIFF\0\0\0\0WAVE"sv, "\xFF\xFF\xFF\xFF\x00\x00\x00\x00\xFF\xFF\xFF\xFF"sv, false, "audio/wave"},
  };
  for (const auto& sig : kSigs)
    if (matchSignature(header, sig)) return std::string(sig.mime);

  // MP4 (§8.2 "signature for MP4"): ftyp box whose major or compatible brands start with "mp4".
  if (header.size() >= 12) {
    uint32_t boxSize = (uint32_t{header[0]} << 24) | (uint32_t{header[1]} << 16) | (uint32_t{header[2]} << 8) | header[3];
    if (header.size() >= boxSize && boxSize % 4 == 0 && std::memcmp(header.data() + 4, "ftyp", 4) == 0) {
      if (std::memcmp(header.data() + 8, "mp4", 3) == 0) return "video/mp4";
      for (size_t i = 16; i + 3 <= boxSize; i += 4)
        if (std::memcmp(header.data() + i, "mp4", 3) == 0) return "video/mp4";
    }
  }
  // WebM (§8.2 "signature for WebM"): EBML header with DocType "webm" within the first 38 bytes.
  if (header.size() >= 4 && header[0] == 0x1A && header[1] == 0x45 && header[2] == 0xDF && header[3] == 0xA3) {
    size_t it = 4;
    while (it < header.size() && it < 38) {
      if (it + 1 < header.size() && header[it] == 0x42 && header[it + 1] == 0x82) {
        it += 2;
        uint64_t len = 0;
        if (!parseVint(header, it, len)) break;
        if (len == 4 && it + 4 <= header.size() && std::memcmp(header.data() + it, "webm", 4) == 0) return "video/webm";
        break;
      }
      ++it;
    }
  }
  // MP3 without ID3 (§8.2): two consecutive valid frame headers.
  if (header.size() >= 4) {
    size_t first = parseMp3Frame(header, 0);
    if (first && first <= header.size() && parseMp3Frame(header, first)) return "audio/mpeg";
  }
  return {};
}

std::string sniffArchiveMimeType(ByteSpan header) {
  header = limitHeader(header);
  static const Signature kSigs[] = {
      {"\x1F\x8B\x08"sv, {}, false, "application/x-gzip"},
      {"PK\x03\x04"sv, {}, false, "application/zip"},
      {"Rar!\x1A\x07\x00"sv, {}, false, "application/x-rar-compressed"},
  };
  for (const auto& sig : kSigs)
    if (matchSignature(header, sig)) return std::string(sig.mime);
  return {};
}

std::string sniffFontMimeType(ByteSpan header) {
  header = limitHeader(header);
  static const Signature kSigs[] = {
      {std::string_view("\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0LP", 36),
       std::string_view("\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\xFF\xFF", 36), false,
       "application/vnd.ms-fontobject"},
      {"\x00\x01\x00\x00"sv, {}, false, "font/ttf"},
      {"OTTO"sv, {}, false, "font/otf"},
      {"ttcf"sv, {}, false, "font/collection"},
      {"wOFF"sv, {}, false, "font/woff"},
      {"wOF2"sv, {}, false, "font/woff2"},
  };
  // The EOT row has an all-zero mask for its first 34 bytes (any value), so build it explicitly.
  if (header.size() >= 36 && header[34] == 'L' && header[35] == 'P') return "application/vnd.ms-fontobject";
  for (size_t i = 1; i < std::size(kSigs); ++i)
    if (matchSignature(header, kSigs[i])) return std::string(kSigs[i].mime);
  return {};
}

// MIME Sniffing §7.3 "rules for distinguishing if a resource is text or binary".
std::string sniffTextOrBinaryMimeType(ByteSpan header) {
  header = limitHeader(header);
  if (header.size() >= 2 && ((header[0] == 0xFE && header[1] == 0xFF) || (header[0] == 0xFF && header[1] == 0xFE))) return "text/plain";
  if (header.size() >= 3 && header[0] == 0xEF && header[1] == 0xBB && header[2] == 0xBF) return "text/plain";
  for (uint8_t b : header)
    if (isBinaryDataByte(b)) return "application/octet-stream";
  return "text/plain";
}

namespace {

// §7.1 scriptable rows: "<TAG" followed by a tag-terminating byte (space or '>'); letters match case-insensitively.
bool matchHtmlTag(ByteSpan input, std::string_view tag, bool needsTerminator) {
  size_t s = 0;
  while (s < input.size() && isSniffWhitespace(input[s])) ++s;
  if (s + tag.size() + (needsTerminator ? 1 : 0) > input.size()) return false;
  for (char c : tag) {
    uint8_t b = input[s++];
    bool letter = c >= 'A' && c <= 'Z';
    if (letter ? (b & 0xDF) != static_cast<uint8_t>(c) : b != static_cast<uint8_t>(c)) return false;
  }
  return !needsTerminator || input[s] == 0x20 || input[s] == 0x3E;
}

}  // namespace

std::string sniffUnknownMimeType(ByteSpan header, bool sniffScripting) {
  header = limitHeader(header);
  if (sniffScripting) {
    static const char* const kTags[] = {"<!DOCTYPE HTML", "<HTML", "<HEAD", "<SCRIPT", "<IFRAME", "<H1", "<DIV", "<FONT",
                                        "<TABLE", "<A", "<STYLE", "<TITLE", "<B", "<BODY", "<BR", "<P", "<!--"};
    for (const char* tag : kTags)
      if (matchHtmlTag(header, tag, true)) return "text/html";
    if (matchHtmlTag(header, "<?xml", false)) return "text/xml";
  }
  static const Signature kNonScriptable[] = {
      {"%PDF-"sv, {}, false, "application/pdf"},
      {"%!PS-Adobe-"sv, {}, false, "application/postscript"},
      {"\xFE\xFF"sv, {}, false, "text/plain"},
      {"\xFF\xFE"sv, {}, false, "text/plain"},
      {"\xEF\xBB\xBF"sv, {}, false, "text/plain"},
  };
  for (const auto& sig : kNonScriptable)
    if (matchSignature(header, sig)) return std::string(sig.mime);
  if (auto m = sniffImageMimeType(header); !m.empty()) return m;
  if (auto m = sniffAudioVideoMimeType(header); !m.empty()) return m;
  if (auto m = sniffArchiveMimeType(header); !m.empty()) return m;
  return sniffTextOrBinaryMimeType(header);
}

// §7.2 "determining the computed MIME type of a resource".
std::string sniffMimeType(ByteSpan header, const std::string& contentTypeHeader, const url::URL& url, bool noSniff) {
  header = limitHeader(header);
  std::string supplied;
  if (auto mime = extractMimeType(contentTypeHeader)) supplied = mime->essence();
  // Chrome deviation: file: URLs take their type from the extension when the transport supplies none.
  if (supplied.empty() && url.isFileURL()) supplied = mimeTypeForFileExtension(pathExtension(url.pathname()));
  if (supplied.empty() || supplied == "unknown/unknown" || supplied == "application/unknown" || supplied == "*/*")
    return sniffUnknownMimeType(header, !noSniff);
  if (noSniff) return supplied;
  if (isXMLMimeType(supplied)) return supplied;
  if (supplied == "text/html") return supplied;
  // The "Apache bug": these exact headers mean a server default for unconfigured types (§7.2 step 5).
  if (supplied == "text/plain") {
    static const char* const kApache[] = {"text/plain", "text/plain; charset=ISO-8859-1", "text/plain; charset=iso-8859-1",
                                          "text/plain; charset=UTF-8"};
    for (const char* v : kApache)
      if (contentTypeHeader == v) return sniffTextOrBinaryMimeType(header);
    return supplied;
  }
  if (isImageMimeType(supplied)) {
    if (auto m = sniffImageMimeType(header); !m.empty()) return m;
    return supplied;
  }
  if (isAudioOrVideoMimeType(supplied)) {
    if (auto m = sniffAudioVideoMimeType(header); !m.empty()) return m;
    return supplied;
  }
  return supplied;
}

}  // namespace web::loader
