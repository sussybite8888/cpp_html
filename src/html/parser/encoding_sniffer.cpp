// Encoding sniffing (HTML §13.2.3.2) and "extracting a character encoding
// from a meta element" (HTML §2.6.4 in the microsyntaxes, used by
// http-equiv content-type in §4.2.5.3 and the prescan).
#include <string>

#include "base/string_utils.h"
#include "html/parser/html_parser.h"

namespace web::html {

namespace {

constexpr bool isSpaceByte(uint8_t b) { return b == 0x09 || b == 0x0A || b == 0x0C || b == 0x0D || b == 0x20; }

// HTML §13.2.3.2 "prescan a byte stream to determine its encoding". Running
// out of bytes anywhere (including inside "get an attribute") aborts the
// prescan with failure.
class Prescanner {
 public:
  explicit Prescanner(ByteSpan bytes) : bytes_(bytes) {}

  std::optional<encoding::EncodingId> run() {
    // "Prescan for UTF-16 XML declarations".
    if (startsWith({0x3C, 0x00, 0x3F, 0x00, 0x78, 0x00})) return encoding::EncodingId::Utf16le;
    if (startsWith({0x00, 0x3C, 0x00, 0x3F, 0x00, 0x78})) return encoding::EncodingId::Utf16be;
    while (pos_ < bytes_.size()) {
      if (startsWith({'<', '!', '-', '-'})) {
        // The '>' of the first "-->" after the "<!" (the two dashes may be
        // those of "<!--").
        size_t i = pos_ + 4;
        while (i < bytes_.size() && !(bytes_[i] == '>' && bytes_[i - 1] == '-' && bytes_[i - 2] == '-')) ++i;
        if (i >= bytes_.size()) return std::nullopt;
        pos_ = i;
      } else if (matchesMeta()) {
        pos_ += 5;  // at the space or slash after "<meta"
        bool failed = false;
        if (auto enc = processMeta(failed)) return enc;
        if (failed) return std::nullopt;
      } else if (at(pos_) == '<' && tagStart()) {
        // "<" + optional "/" + ASCII letter: skip the tag name, then its attributes.
        for (;;) {
          int b = at(pos_);
          if (b < 0) return std::nullopt;
          if (isSpaceByte(static_cast<uint8_t>(b)) || b == '>') break;
          ++pos_;
        }
        for (;;) {
          Attr a = getAttribute();
          if (a == Attr::OutOfBytes) return std::nullopt;
          if (a == Attr::None) break;
        }
      } else if (startsWith({'<', '!'}) || startsWith({'<', '/'}) || startsWith({'<', '?'})) {
        size_t i = pos_ + 1;
        while (i < bytes_.size() && bytes_[i] != '>') ++i;
        if (i >= bytes_.size()) return std::nullopt;
        pos_ = i;
      }
      ++pos_;  // "next byte"
    }
    return std::nullopt;
  }

 private:
  enum class Attr : uint8_t { Found, None, OutOfBytes };

  int at(size_t i) const { return i < bytes_.size() ? bytes_[i] : -1; }
  bool startsWith(std::initializer_list<uint8_t> seq) const {
    size_t i = pos_;
    for (uint8_t b : seq) {
      if (i >= bytes_.size() || bytes_[i] != b) return false;
      ++i;
    }
    return true;
  }
  bool matchesMeta() const {
    if (pos_ + 5 >= bytes_.size() || bytes_[pos_] != '<') return false;
    const char* m = "meta";
    for (int i = 0; i < 4; ++i)
      if (toASCIILower(bytes_[pos_ + 1 + i]) != static_cast<uint8_t>(m[i])) return false;
    uint8_t after = bytes_[pos_ + 5];
    return isSpaceByte(after) || after == '/';
  }
  bool tagStart() const {
    size_t i = pos_ + 1;
    if (i < bytes_.size() && bytes_[i] == '/') ++i;
    return i < bytes_.size() && isASCIIAlpha(bytes_[i]);
  }
  static char lowerByte(int b) { return static_cast<char>(toASCIILower(static_cast<uint32_t>(b))); }

  // "Get an attribute".
  Attr getAttribute() {
    name_.clear();
    value_.clear();
    int b;
    while ((b = at(pos_)) >= 0 && (isSpaceByte(static_cast<uint8_t>(b)) || b == '/')) ++pos_;
    if (b < 0) return Attr::OutOfBytes;
    if (b == '>') return Attr::None;
    for (;;) {
      b = at(pos_);
      if (b < 0) return Attr::OutOfBytes;
      if (b == '=' && !name_.empty()) {
        ++pos_;
        return readValue();
      }
      if (isSpaceByte(static_cast<uint8_t>(b))) break;
      if (b == '/' || b == '>') return Attr::Found;
      name_.push_back(lowerByte(b));
      ++pos_;
    }
    while ((b = at(pos_)) >= 0 && isSpaceByte(static_cast<uint8_t>(b))) ++pos_;  // spaces
    if (b < 0) return Attr::OutOfBytes;
    if (b != '=') return Attr::Found;
    ++pos_;
    return readValue();
  }
  Attr readValue() {
    int b;
    while ((b = at(pos_)) >= 0 && isSpaceByte(static_cast<uint8_t>(b))) ++pos_;
    if (b < 0) return Attr::OutOfBytes;
    if (b == '"' || b == '\'') {
      for (;;) {
        int c = at(++pos_);
        if (c < 0) return Attr::OutOfBytes;
        if (c == b) {
          ++pos_;
          return Attr::Found;
        }
        value_.push_back(lowerByte(c));
      }
    }
    if (b == '>') return Attr::Found;
    value_.push_back(lowerByte(b));
    for (;;) {
      int c = at(++pos_);
      if (c < 0) return Attr::OutOfBytes;
      if (isSpaceByte(static_cast<uint8_t>(c)) || c == '>') return Attr::Found;
      value_.push_back(lowerByte(c));
    }
  }

  // The <meta> branch: its attributes, then the "processing" steps.
  std::optional<encoding::EncodingId> processMeta(bool& failed) {
    std::vector<std::string> seen;
    bool gotPragma = false;
    int needPragma = -1;  // null
    bool charsetSet = false;
    std::optional<encoding::EncodingId> charset;
    for (;;) {
      Attr a = getAttribute();
      if (a == Attr::OutOfBytes) {
        failed = true;
        return std::nullopt;
      }
      if (a == Attr::None) break;
      bool dup = false;
      for (const std::string& s : seen) dup = dup || s == name_;
      if (dup) continue;
      seen.push_back(name_);
      if (name_ == "http-equiv") {
        if (value_ == "content-type") gotPragma = true;
      } else if (name_ == "content") {
        if (auto enc = extractEncodingFromMetaContent(std::string_view(value_)); enc && !charsetSet) {
          charset = enc;
          charsetSet = true;
          needPragma = 1;
        }
      } else if (name_ == "charset") {
        charset = encoding::encodingForLabel(std::string_view(value_));
        charsetSet = true;
        needPragma = 0;
      }
    }
    if (needPragma == -1 || (needPragma == 1 && !gotPragma) || !charset) return std::nullopt;
    if (*charset == encoding::EncodingId::Utf16be || *charset == encoding::EncodingId::Utf16le) return encoding::EncodingId::Utf8;
    if (*charset == encoding::EncodingId::XUserDefined) return encoding::EncodingId::Windows1252;
    return charset;
  }

  ByteSpan bytes_;
  size_t pos_ = 0;
  std::string name_, value_;
};

// "Extracting a character encoding from a meta element" over code units.
template <typename Char>
std::optional<encoding::EncodingId> extractEncoding(std::basic_string_view<Char> s) {
  auto lower = [](Char c) { return static_cast<char32_t>(toASCIILower(static_cast<uint32_t>(c))); };
  size_t pos = 0;
  for (;;) {
    // "Find the first seven characters ... that are an ASCII case-insensitive match for 'charset'."
    size_t found = std::basic_string_view<Char>::npos;
    for (size_t i = pos; i + 7 <= s.size(); ++i) {
      bool match = true;
      for (size_t k = 0; k < 7 && match; ++k) match = lower(s[i + k]) == static_cast<char32_t>("charset"[k]);
      if (match) {
        found = i;
        break;
      }
    }
    if (found == std::basic_string_view<Char>::npos) return std::nullopt;
    pos = found + 7;
    while (pos < s.size() && isASCIIWhitespace(static_cast<uint32_t>(s[pos]))) ++pos;
    if (pos >= s.size() || s[pos] != '=') continue;  // "jump back to the step labeled loop"
    ++pos;
    while (pos < s.size() && isASCIIWhitespace(static_cast<uint32_t>(s[pos]))) ++pos;
    if (pos >= s.size()) return std::nullopt;
    Char c = s[pos];
    std::string label;
    if (c == '"' || c == '\'') {
      size_t end = s.find(c, pos + 1);
      if (end == std::basic_string_view<Char>::npos) return std::nullopt;
      for (size_t i = pos + 1; i < end; ++i) label.push_back(static_cast<uint32_t>(s[i]) < 0x80 ? static_cast<char>(s[i]) : '?');
    } else {
      for (size_t i = pos; i < s.size() && !isASCIIWhitespace(static_cast<uint32_t>(s[i])) && s[i] != ';'; ++i)
        label.push_back(static_cast<uint32_t>(s[i]) < 0x80 ? static_cast<char>(s[i]) : '?');
    }
    return encoding::encodingForLabel(std::string_view(label));
  }
}

}  // namespace

std::optional<encoding::EncodingId> prescanForEncoding(ByteSpan bytes) {
  return Prescanner(bytes.subspan(0, std::min<size_t>(bytes.size(), 1024))).run();
}

std::optional<encoding::EncodingId> extractEncodingFromMetaContent(StringView content) { return extractEncoding(content); }
std::optional<encoding::EncodingId> extractEncodingFromMetaContent(std::string_view content) { return extractEncoding(content); }

// ARCHITECTURE.md §12: Chrome runs a statistical detector for unlabelled
// documents; this approximation matches it on UTF-8 and Latin-1 content.
// A sequence cut by the end of the sample counts as valid.
bool looksLikeUTF8(ByteSpan bytes) {
  bool nonASCII = false;
  size_t i = 0, n = bytes.size();
  while (i < n) {
    uint8_t b = bytes[i];
    if (b < 0x80) {
      ++i;
      continue;
    }
    nonASCII = true;
    size_t len = 0;
    uint8_t lowerBound = 0x80, upperBound = 0xBF;
    if (b >= 0xC2 && b <= 0xDF) {
      len = 1;
    } else if (b >= 0xE0 && b <= 0xEF) {
      len = 2;
      if (b == 0xE0) lowerBound = 0xA0;
      if (b == 0xED) upperBound = 0x9F;
    } else if (b >= 0xF0 && b <= 0xF4) {
      len = 3;
      if (b == 0xF0) lowerBound = 0x90;
      if (b == 0xF4) upperBound = 0x8F;
    } else {
      return false;
    }
    for (size_t k = 1; k <= len; ++k) {
      if (i + k >= n) return nonASCII;  // truncated at the end of the sample
      uint8_t c = bytes[i + k];
      if (c < (k == 1 ? lowerBound : 0x80) || c > (k == 1 ? upperBound : 0xBF)) return false;
    }
    i += len + 1;
  }
  return nonASCII;
}

// HTML §13.2.3.2 "determining the character encoding", steps 1-9.
SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport,
                              std::optional<encoding::EncodingId> parentEncoding, bool prescanOnly) {
  size_t bomLength = 0;
  if (auto bom = encoding::sniffBOM(firstBytes, &bomLength)) return {*bom, SniffedEncoding::Confidence::Certain};
  if (transport) return {*transport, SniffedEncoding::Confidence::Certain};
  if (auto meta = prescanForEncoding(firstBytes)) return {*meta, SniffedEncoding::Confidence::Tentative};
  if (parentEncoding) return {*parentEncoding, SniffedEncoding::Confidence::Tentative};
  if (!prescanOnly && looksLikeUTF8(firstBytes.subspan(0, std::min<size_t>(firstBytes.size(), 4096))))
    return {encoding::EncodingId::Utf8, SniffedEncoding::Confidence::Tentative};
  // Chrome's default for unlabelled documents in an English locale.
  return {encoding::EncodingId::Windows1252, SniffedEncoding::Confidence::Tentative};
}

SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport, bool prescanOnly) {
  return sniffEncoding(firstBytes, transport, std::nullopt, prescanOnly);
}

}  // namespace web::html
