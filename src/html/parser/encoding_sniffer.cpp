// Encoding sniffing and prescan (HTML §13.2.3.2).
// Owner: html-parser (split verbatim from src/html/parser/parser_stub.cpp by w0-existing).
#include <algorithm>
#include "base/log.h"
#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/tokenizer.h"
#include "html/parser/tree_builder.h"
#include "dom/range.h"
#include "html/serializer.h"

namespace web::html {

std::optional<encoding::EncodingId> prescanForEncoding(ByteSpan bytes) {
  // Simplified prescan: find <meta charset=...> or content="...charset=..." in the first 1024 bytes.
  std::string head(asStringView(bytes.subspan(0, std::min<size_t>(bytes.size(), 1024))));
  std::string lower = toASCIILowerString(head);
  size_t pos = 0;
  while ((pos = lower.find("<meta", pos)) != std::string::npos) {
    size_t end = lower.find('>', pos);
    std::string tag = lower.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    size_t cs = tag.find("charset");
    if (cs != std::string::npos) {
      size_t eq = tag.find('=', cs);
      if (eq != std::string::npos) {
        size_t s = eq + 1;
        while (s < tag.size() && isASCIIWhitespace(static_cast<unsigned char>(tag[s]))) ++s;
        char quote = 0;
        if (s < tag.size() && (tag[s] == '"' || tag[s] == '\'')) quote = tag[s++];
        size_t e = s;
        while (e < tag.size() && (quote ? tag[e] != quote : !(isASCIIWhitespace(static_cast<unsigned char>(tag[e])) || tag[e] == ';' || tag[e] == '/' || tag[e] == '>')))
          ++e;
        std::string label = tag.substr(s, e - s);
        if (auto enc = encoding::encodingForLabel(std::string_view(label))) {
          if (*enc == encoding::EncodingId::Utf16be || *enc == encoding::EncodingId::Utf16le) return encoding::EncodingId::Utf8;
          if (*enc == encoding::EncodingId::XUserDefined) return encoding::EncodingId::Windows1252;
          return enc;
        }
      }
    }
    pos = end == std::string::npos ? lower.size() : end;
  }
  return std::nullopt;
}

SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport, bool) {
  size_t bomLen = 0;
  if (auto bom = encoding::sniffBOM(firstBytes, &bomLen)) return {*bom, SniffedEncoding::Confidence::Certain};
  if (transport) return {*transport, SniffedEncoding::Confidence::Certain};
  if (auto meta = prescanForEncoding(firstBytes)) return {*meta, SniffedEncoding::Confidence::Tentative};
  // Chrome's default for unlabelled documents in an English locale.
  return {encoding::EncodingId::Windows1252, SniffedEncoding::Confidence::Tentative};
}

}  // namespace web::html
