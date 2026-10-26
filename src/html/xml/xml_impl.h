// Internal declarations shared by the XML parser's translation units
// (xml_parser.cpp: driver, content and tags; xml_dtd.cpp: XML declaration,
// DOCTYPE and internal subset; xml_errors.cpp: the <parsererror> document).
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/atomic_string.h"
#include "dom/node.h"
#include "encoding/encoding.h"
#include "html/xml/xml_parser.h"

namespace web::dom {
class Document;
class Element;
}  // namespace web::dom

namespace web::html::xml {

using U16 = std::u16string;
using U16View = std::u16string_view;

// --- character classes (XML 1.0 §2.2, §2.3) ----------------------------------------------

inline bool isXMLWhitespace(int c) { return c == 0x20 || c == 0x09 || c == 0x0A || c == 0x0D; }
// [2] Char.
inline bool isXMLChar(uint32_t c) {
  return c == 0x9 || c == 0xA || c == 0xD || (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0x10FFFF);
}
// [4] NameStartChar (':' included; callers split qualified names).
inline bool isNameStartChar(uint32_t c) {
  return c == ':' || (c >= 'A' && c <= 'Z') || c == '_' || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) ||
         (c >= 0xF8 && c <= 0x2FF) || (c >= 0x370 && c <= 0x37D) || (c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) ||
         (c >= 0x2070 && c <= 0x218F) || (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFDCF) ||
         (c >= 0xFDF0 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0xEFFFF);
}
// [4a] NameChar.
inline bool isNameChar(uint32_t c) {
  return isNameStartChar(c) || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 0xB7 || (c >= 0x300 && c <= 0x36F) || (c >= 0x203F && c <= 0x2040);
}

// Result of parsing one construct.
enum class St : uint8_t { Ok, More, Fail };

struct Binding {
  AtomicString prefix, uri;  // prefix null for the default namespace; uri null when undeclared
};

// One open element.
struct OpenElement {
  RefPtr<dom::Element> element;
  size_t bindingBase = 0;  // bindings.size() before this element's declarations
  AtomicString prefix, local, ns;
  U16 qname;
};

struct AttDef {
  U16 name;
  U16 value;  // normalized default value
  bool hasDefault = false;
};
struct EntityDef {
  U16 text;
  bool external = false;
};

// An entity replacement text that was spliced into the input (virtual text:
// not counted for line/column positions).
struct VirtualFrame {
  size_t end = 0;  // index in buf one past the spliced text
};

struct ParsedAttribute {
  U16 qname;
  U16 value;
  size_t nameIndex = 0, endIndex = 0;  // first character of the name; closing quote
  size_t colon = U16::npos;
};
struct ParsedTag {
  U16 qname;
  size_t colon = U16::npos;
  size_t nameEnd = 0;  // index just past the element name
  size_t end = 0;      // index just past '>'
  bool empty = false;
  std::vector<ParsedAttribute> attributes;
};

U16 hex4(uint32_t v);
U16 quirk(U16View s);
U16 tokenOf(const U16& text, size_t i, bool withPIEnd);
bool startsWithAt(const U16& s, size_t i, const char16_t* literal);
AtomicString atom(U16View v);

}  // namespace web::html::xml

namespace web::html {

struct XMLDocumentParser::Impl {
  Impl(dom::Document& document, const XMLDocumentParser::Options& options);

  // --- entry points -------------------------------------------------------------------------
  void appendBytes(ByteSpan bytes);
  void appendText(StringView text);
  void finish();

  // --- configuration and results ------------------------------------------------------------
  dom::Document* doc;
  XMLDocumentParser::Options options;
  dom::ContainerNode* container;  // the document, or the fragment of fragment mode
  bool fragmentMode = false;
  bool failed = false, finished = false, finalInput = false;
  XMLParseError error;

  // --- input ----------------------------------------------------------------------------------
  xml::U16 buf;
  size_t pos = 0;            // first unconsumed character
  size_t line = 1, col = 1;  // line/column of buf[pos] (real characters only)
  bool pendingCR = false, atStart = true;
  bool classificationError = false;  // the current error was found before a construct was committed to
  std::unique_ptr<encoding::TextDecoder> decoder;
  Bytes sniffed;
  bool decoderReady = false;
  std::vector<xml::VirtualFrame> frames;
  size_t expandedCharacters = 0, defaultedAttributes = 0;
  int expansionRefs = 0;  // entity references started since the outermost expansion began

  // --- document state -------------------------------------------------------------------------
  enum class Phase : uint8_t { Prolog, Content, Epilog } phase = Phase::Prolog;
  bool seenDoctype = false, xhtmlEntities = false;
  xml::U16 pendingText;
  std::vector<xml::OpenElement> stack;
  std::vector<xml::Binding> bindings;
  std::unordered_map<const StringImpl*, std::vector<AtomicString>> scopes;  // prefix -> declared namespaces, innermost last
  std::unordered_map<xml::U16, xml::EntityDef> entities, parameterEntities;
  std::unordered_map<xml::U16, std::vector<xml::AttDef>> attlists;

  // --- driver ---------------------------------------------------------------------------------
  void run();
  xml::St step();
  void compact();
  int at(size_t i) const { return i < buf.size() ? buf[i] : -1; }
  uint32_t codePointAt(size_t i, size_t* length = nullptr) const;
  void advanceTo(size_t newPos);
  void lineColAt(size_t index, size_t& l, size_t& c) const;
  xml::St fail(const xml::U16& message, size_t index);
  xml::St eofPlain();
  xml::St eofContent();
  xml::St eofTag();
  xml::St markupConstruct();
  xml::U16 tokenAt(size_t i, bool withPIEnd = false) const;
  xml::St unexpected(const char* what, size_t index, bool withPIEnd = false);
  xml::U16 simpleTokenAt(size_t i, bool withPIEnd) const;
  bool needsLookahead(size_t index, bool withPIEnd) const;
  xml::St unexpectedChar(size_t index, bool withPIEnd = false);
  bool lonelyAngle(size_t index) const;
  xml::St angleBefore(size_t index);
  xml::St unexpectedInside(const char* where, size_t index, bool plainEof, bool withPIEnd = false);

  // --- constructs -----------------------------------------------------------------------------
  xml::St stepMisc();
  xml::St stepContent();
  xml::St keywordMismatch(size_t i);
  xml::St parseComment(size_t i, bool discard = false);
  xml::St parseProcessingInstruction(size_t i);
  xml::St parseCDATA(size_t i);
  xml::St parseStartTag(size_t i, xml::ParsedTag& tag);
  xml::St parseQualifiedName(size_t& j, xml::U16& qname, size_t& colon, int firstOffset, bool plainEof, xml::U16View terminators);
  xml::St checkNamespaceDeclaration(const xml::ParsedAttribute& attr);
  xml::St parseAttributeValue(size_t& j, xml::U16& value, size_t& closing, bool declaration);
  xml::St parseReference(size_t i, xml::U16& out, bool inAttribute, size_t& end, const xml::EntityDef** entity);
  xml::St startElement(const xml::ParsedTag& tag, size_t tagIndex);
  xml::St endTag(size_t i);
  void finishElement(dom::Element& element);
  void flushText();
  void emptyTextOnError();
  void appendNode(RefPtr<dom::Node> node);
  xml::St spliceEntity(const xml::EntityDef& def, size_t afterIndex);
  bool lookup(const AtomicString& prefix, AtomicString& uri) const;
  void pushBinding(const AtomicString& prefix, const AtomicString& uri);
  void popBindings(size_t base);
  AtomicString prefixOf(const xml::U16& qname, size_t colon) const;
  bool checkChars(size_t from, size_t to);

  // --- XML declaration and DTD (xml_dtd.cpp) ---------------------------------------------------
  xml::St parseXMLDeclaration(size_t i);
  xml::St parseDoctype(size_t i);

  // --- errors (xml_errors.cpp) ----------------------------------------------------------------
  void insertErrorDocument();
};

}  // namespace web::html
