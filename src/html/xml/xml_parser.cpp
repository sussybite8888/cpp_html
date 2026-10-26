// XML parser driver, content, tags and tree construction. Owner: xml-parser.
//
// Behavior reference: Chrome 156's XML parser (error texts and positions were
// captured with tests/probes/xml-parser/*.js into the *.chrome.json files);
// grammar: XML 1.0 (5th ed.) productions cited at each routine, Namespaces
// in XML 1.0 (3rd ed.) for prefix resolution, HTML "Parsing XML documents"
// for the script hooks.
//
// The parser is incremental: input is appended to a buffer and the loop in
// Impl::run() consumes one complete construct at a time (a tag, comment, PI,
// CDATA section, DOCTYPE, reference or run of text). A construct that is not
// yet complete leaves the buffer untouched (St::More) and is retried when
// more input arrives, so chunking never changes the result.
#include <algorithm>
#include <cstdio>
#include <set>
#include <unordered_set>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "html/elements/scripting/script_runner.h"
#include "html/parser/tokenizer.h"
#include "html/xml/xml_impl.h"

namespace web::html {
namespace xml {

U16 hex4(uint32_t v) {
  char b[16];
  snprintf(b, sizeof b, "%04X", v);
  U16 out;
  for (const char* p = b; *p; ++p) out.push_back(static_cast<char16_t>(*p));
  return out;
}

// Chrome builds the "unexpected token" text from UTF-8 bytes widened one by
// one to Latin-1, so non-ASCII characters appear as mojibake. Reproduced.
U16 quirk(U16View s) {
  U16 out;
  for (size_t i = 0; i < s.size();) {
    uint32_t c = s[i++];
    if (c >= 0xD800 && c <= 0xDBFF && i < s.size() && s[i] >= 0xDC00 && s[i] <= 0xDFFF) c = 0x10000 + ((c - 0xD800) << 10) + (s[i++] - 0xDC00);
    if (c < 0x80) {
      out.push_back(static_cast<char16_t>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char16_t>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char16_t>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
      out.push_back(static_cast<char16_t>(0xE0 | (c >> 12)));
      out.push_back(static_cast<char16_t>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char16_t>(0x80 | (c & 0x3F)));
    } else {
      out.push_back(static_cast<char16_t>(0xF0 | (c >> 18)));
      out.push_back(static_cast<char16_t>(0x80 | ((c >> 12) & 0x3F)));
      out.push_back(static_cast<char16_t>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char16_t>(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

bool startsWithAt(const U16& s, size_t i, const char16_t* lit) {
  size_t n = 0;
  while (lit[n]) ++n;
  return i + n <= s.size() && s.compare(i, n, lit) == 0;
}

AtomicString atom(U16View v) { return AtomicString(StringView(v.data(), v.size())); }

// The token Chrome prints after "Unexpected token": a multi-character
// delimiter where one starts at `i`, otherwise the single character.
U16 tokenOf(const U16& text, size_t i, bool withPIEnd) {
  static const char16_t* const kTokens[] = {u"<![CDATA[", u"<!--", u"<!DOCTYPE", u"<?", u"</", u"<", u"]]>", u"/>"};
  for (const char16_t* t : kTokens)
    if (startsWithAt(text, i, t)) return t;
  if (withPIEnd && startsWithAt(text, i, u"?>")) return u"?>";
  if (i >= text.size()) return U16();
  size_t n = 1;
  if (text[i] >= 0xD800 && text[i] <= 0xDBFF && i + 1 < text.size()) n = 2;
  return quirk(U16View(text).substr(i, n));
}

}  // namespace xml

using namespace xml;

namespace {

constexpr size_t kMaxNameLength = 262144;   // Chrome: longer names exceed the parser configuration
constexpr size_t kMaxElementDepth = 5000;   // Chrome: "Excessive node nesting."
constexpr size_t kMaxAttributes = 65535;
constexpr size_t kMaxExpandedCharacters = size_t{1} << 25;  // total entity replacement text per document
constexpr size_t kMaxDefaultedAttributes = size_t{1} << 20;
constexpr int kMaxEntityRefs = 10;          // Chrome: nested entity reference budget ("Entity too big")
const char16_t kTooComplex[] = u"This document is larger/more complex than allowed by the parser's configuration";

// "{ns}qualified-name" for namespaced names, the raw qualified name otherwise
// (the format of Chrome's mismatch and duplicate messages).
U16 expandedName(const AtomicString& ns, const U16& qname) {
  if (ns.isEmpty()) return qname;
  return U16(u"{") + U16(ns.view()) + u"}" + qname;
}

bool is(const AtomicString& a, U16View v) { return a.view() == v; }

bool isPredefined(const U16& name, char16_t& out) {
  if (name == u"amp") out = '&';
  else if (name == u"lt") out = '<';
  else if (name == u"gt") out = '>';
  else if (name == u"quot") out = '"';
  else if (name == u"apos") out = '\'';
  else return false;
  return true;
}

}  // namespace

XMLDocumentParser::Impl::Impl(dom::Document& document, const XMLDocumentParser::Options& opts)
    : doc(&document), options(opts), container(&document) {}

// --- positions and errors ----------------------------------------------------------------------

uint32_t XMLDocumentParser::Impl::codePointAt(size_t i, size_t* length) const {
  uint32_t c = buf[i];
  size_t n = 1;
  if (c >= 0xD800 && c <= 0xDBFF && i + 1 < buf.size() && buf[i + 1] >= 0xDC00 && buf[i + 1] <= 0xDFFF) {
    c = 0x10000 + ((c - 0xD800) << 10) + (buf[i + 1] - 0xDC00);
    n = 2;
  }
  if (length) *length = n;
  return c;
}

// Line/column of buf[index]: lines are counted over normalized newlines,
// columns in code points, and text spliced in from entity replacement texts
// (virtual) does not advance either.
void XMLDocumentParser::Impl::lineColAt(size_t index, size_t& l, size_t& c) const {
  l = line;
  c = col;
  size_t virtualEnd = frames.empty() ? 0 : frames.front().end;
  index = std::min(index, buf.size());
  for (size_t i = pos; i < index; ++i) {
    if (i < virtualEnd) continue;
    if (buf[i] == '\n') {
      ++l;
      c = 1;
    } else if (!(buf[i] >= 0xDC00 && buf[i] <= 0xDFFF && i > 0 && buf[i - 1] >= 0xD800 && buf[i - 1] <= 0xDBFF)) {
      ++c;
    }
  }
}

void XMLDocumentParser::Impl::advanceTo(size_t newPos) {
  size_t virtualEnd = frames.empty() ? 0 : frames.front().end;
  newPos = std::min(newPos, buf.size());
  for (size_t i = pos; i < newPos; ++i) {
    if (i < virtualEnd) continue;
    if (buf[i] == '\n') {
      ++line;
      col = 1;
    } else if (!(buf[i] >= 0xDC00 && buf[i] <= 0xDFFF && i > 0 && buf[i - 1] >= 0xD800 && buf[i - 1] <= 0xDBFF)) {
      ++col;
    }
  }
  pos = std::max(pos, newPos);
  while (!frames.empty() && frames.back().end <= pos) frames.pop_back();
}

St XMLDocumentParser::Impl::fail(const U16& message, size_t index) {
  if (failed) return St::Fail;
  size_t l, c;
  lineColAt(index, l, c);
  failed = true;
  error.message = String(StringView(message.data(), message.size()));
  error.line = static_cast<int>(l);
  error.column = static_cast<int>(c);
  return St::Fail;
}

// EOF inside a construct (start tag, comment, PI, CDATA, DOCTYPE, quoted value).
St XMLDocumentParser::Impl::eofPlain() {
  if (!finalInput) return St::More;
  return fail(u"Unexpected end of stream", buf.size());
}

// EOF inside a start tag or attribute: plain for the root element's tag, "still inside" within the root.
St XMLDocumentParser::Impl::eofTag() { return stack.empty() ? eofPlain() : eofContent(); }

// EOF where Chrome reports where the document ended (text, entities, closing tags).
St XMLDocumentParser::Impl::eofContent() {
  if (!finalInput) return St::More;
  if (phase == Phase::Prolog) return fail(u"Unexpected end of stream: no root element found", buf.size());
  return fail(u"Unexpected end of stream: still inside the root element", buf.size());
}

U16 XMLDocumentParser::Impl::tokenAt(size_t i, bool withPIEnd) const { return tokenOf(buf, i, withPIEnd); }

// The token of simpler contexts (DOCTYPE, XML declaration): one character, or "?>".
U16 XMLDocumentParser::Impl::simpleTokenAt(size_t i, bool withPIEnd) const {
  if (withPIEnd && startsWithAt(buf, i, u"?>")) return u"?>";
  if (i >= buf.size()) return U16();
  size_t n = 1;
  codePointAt(i, &n);
  return quirk(U16View(buf).substr(i, n));
}
St XMLDocumentParser::Impl::unexpectedChar(size_t index, bool withPIEnd) {
  if (index >= buf.size() || needsLookahead(index, withPIEnd)) return eofPlain();
  if (buf[index] == '<' && !withPIEnd) return unexpected("", index);
  return fail(U16(u"Unexpected token: ") + simpleTokenAt(index, withPIEnd), index);
}

// True while the tokenization of the character at `index` may depend on input that has not arrived.
bool XMLDocumentParser::Impl::needsLookahead(size_t index, bool withPIEnd) const {
  if (finalInput || index >= buf.size()) return false;
  size_t available = buf.size() - index;
  char16_t c = buf[index];
  return (c == '<' && available < 9) || (c == ']' && available < 3) || (c == '/' && available < 2) || (withPIEnd && c == '?' && available < 2);
}

// A '<' that starts none of the multi-character tokens is reported as "Unexpected token '<' before 'c'".
bool XMLDocumentParser::Impl::lonelyAngle(size_t index) const {
  char16_t d = buf[index + 1];
  if (d == '!') return !(startsWithAt(buf, index, u"<!--") || startsWithAt(buf, index, u"<![CDATA[") || startsWithAt(buf, index, u"<!DOCTYPE"));
  return !(d == '/' || d == '?' || isNameChar(d) || isXMLWhitespace(d) || d >= 0x80);
}
St XMLDocumentParser::Impl::angleBefore(size_t index) {
  size_t prefix = buf[index + 1] == '!' ? 2 : 1;
  size_t n = 1;
  if (index + prefix >= buf.size()) return eofPlain();
  codePointAt(index + prefix, &n);
  return fail(U16(u"Unexpected token '") + buf.substr(index, prefix) + u"' before '" + quirk(U16View(buf).substr(index + prefix, n)) + u"'", index);
}

// "Unexpected token <what>: <token>" at `index`. A '<' or '/' that is the last
// available character needs lookahead to be tokenized: more input, or (at the
// end) a plain end-of-stream error as Chrome reports.
St XMLDocumentParser::Impl::unexpected(const char* what, size_t index, bool withPIEnd) {
  int c = at(index);
  if (needsLookahead(index, withPIEnd)) return St::More;
  if ((c == '<' || c == '/') && index + 1 >= buf.size()) return eofPlain();
  if (c == '<' && !withPIEnd && lonelyAngle(index)) return angleBefore(index);
  U16 message(u"Unexpected token");
  for (const char* p = what; *p; ++p) message.push_back(static_cast<char16_t>(*p));
  message += u": ";
  message += tokenAt(index, withPIEnd);
  return fail(message, index);
}

// --- input -------------------------------------------------------------------------------------

void XMLDocumentParser::Impl::appendText(StringView text) {
  if (failed || finished) return;
  if (buf.empty() && pos == 0 && line == 1 && col == 1 && !text.empty() && text[0] == 0xFEFF) text.remove_prefix(1);
  buf.reserve(buf.size() + text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    char16_t c = text[i];
    if (pendingCR) {
      pendingCR = false;
      if (c == '\n') continue;
    }
    if (c == '\r') {
      pendingCR = true;
      c = '\n';
    }
    buf.push_back(c);
  }
  run();
}

void XMLDocumentParser::Impl::appendBytes(ByteSpan bytes) {
  if (failed || finished) return;
  if (!decoderReady) {
    sniffed.insert(sniffed.end(), bytes.begin(), bytes.end());
    if (sniffed.size() < 128 && !finalInput) return;
    // Encoding detection (XML 1.0 Appendix F): byte order mark, UTF-16 without
    // a BOM by the "<?" pattern, then the encoding pseudo-attribute of the
    // XML declaration, then UTF-8.
    encoding::EncodingId id = encoding::EncodingId::Utf8;
    size_t bomLength = 0;
    if (auto bom = encoding::sniffBOM(ByteSpan(sniffed), &bomLength)) {
      id = *bom;
    } else if (sniffed.size() >= 2 && sniffed[0] == '<' && sniffed[1] == 0) {
      id = encoding::EncodingId::Utf16le;  // XML 1.0 Appendix F: "<" without a byte order mark
    } else if (sniffed.size() >= 2 && sniffed[0] == 0 && sniffed[1] == '<') {
      id = encoding::EncodingId::Utf16be;
    } else {
      std::string head(reinterpret_cast<const char*>(sniffed.data()), std::min<size_t>(sniffed.size(), 256));
      if (head.rfind("<?xml", 0) == 0) {
        size_t end = head.find("?>");
        size_t e = head.find("encoding");
        if (e != std::string::npos && (end == std::string::npos || e < end)) {
          size_t q = head.find_first_of("\"'", e);
          size_t q2 = q == std::string::npos ? q : head.find(head[q], q + 1);
          if (q2 != std::string::npos) {
            auto label = encoding::encodingForLabel(std::string_view(head).substr(q + 1, q2 - q - 1));
            // An ASCII-compatible stream cannot be UTF-16 (the declaration would be unreadable).
            if (label && *label != encoding::EncodingId::Utf16le && *label != encoding::EncodingId::Utf16be) id = *label;
          }
        }
      }
    }
    decoder = std::make_unique<encoding::TextDecoder>(id, encoding::TextDecoder::ErrorMode::Replacement, false);
    decoderReady = true;
    doc->setCharacterSet(String(encoding::encodingName(id)));
    Bytes pending = std::move(sniffed);
    sniffed.clear();
    StringBuilder out;
    decoder->decode(ByteSpan(pending), out, !finalInput);
    appendText(out.view());
    return;
  }
  StringBuilder out;
  decoder->decode(bytes, out, !finalInput);
  appendText(out.view());
}

// Releases the consumed prefix of the buffer.
void XMLDocumentParser::Impl::compact() {
  if (pos < (1u << 16) || pos * 2 < buf.size()) return;
  buf.erase(0, pos);
  for (VirtualFrame& f : frames) f.end -= pos;
  pos = 0;
}

void XMLDocumentParser::Impl::run() {
  while (!failed && !finished) {
    if (pos >= buf.size()) {
      // End of input between constructs: fine after the root element, otherwise it ended too soon.
      if (finalInput && phase != Phase::Epilog) eofContent();
      break;
    }
    St s = step();
    if (s == St::More) {
      if (finalInput) fail(u"Unexpected end of stream", buf.size());
      break;
    }
    if (s == St::Fail) break;
    atStart = false;
  }
  compact();
}

St XMLDocumentParser::Impl::step() { return phase == Phase::Content ? stepContent() : stepMisc(); }

// --- tree helpers ------------------------------------------------------------------------------

void XMLDocumentParser::Impl::appendNode(RefPtr<dom::Node> node) {
  dom::ContainerNode* parent = stack.empty() ? container : stack.back().element.get();
  parent->appendChildInternal(std::move(node), true);
}

// Chrome quirk: rejecting an element name (or a mismatched end tag) leaves the
// pending character data behind as an empty Text node.
void XMLDocumentParser::Impl::emptyTextOnError() {
  if (pendingText.empty()) return;
  pendingText.clear();
  appendNode(dom::Text::create(*doc, String("")));
}

void XMLDocumentParser::Impl::flushText() {
  if (pendingText.empty()) return;
  RefPtr<dom::Text> t = dom::Text::create(*doc, String(StringView(pendingText.data(), pendingText.size())));
  pendingText.clear();
  appendNode(t);
}

bool XMLDocumentParser::Impl::lookup(const AtomicString& prefix, AtomicString& uri) const {
  auto it = scopes.find(prefix.impl());
  if (it == scopes.end() || it->second.empty()) return false;
  uri = it->second.back();
  return true;
}

void XMLDocumentParser::Impl::pushBinding(const AtomicString& prefix, const AtomicString& uri) {
  bindings.push_back({prefix, uri});
  scopes[prefix.impl()].push_back(uri);
}

void XMLDocumentParser::Impl::popBindings(size_t base) {
  while (bindings.size() > base) {
    scopes[bindings.back().prefix.impl()].pop_back();
    bindings.pop_back();
  }
}

// Scripts of XHTML (and SVG) documents: when the end tag of a script element
// has been processed, "prepare the script element" (HTML "Parsing XML
// documents": the XML parser runs the scripting hooks of the HTML parser).
void XMLDocumentParser::Impl::finishElement(dom::Element& element) {
  if (!options.scriptingEnabled || fragmentMode || !doc->scriptingEnabled()) return;
  if (element.localName().view() != u"script") return;
  if (!element.isHTMLElement() && element.namespaceURI() != ns_names::kSVG) return;
  html::TextPosition position{static_cast<uint32_t>(line), static_cast<uint32_t>(col)};
  ScriptRunner::of(*doc).prepareScriptElement(element, true, position);
}

// --- content (XML 1.0 §3) ------------------------------------------------------------------------

// Reports the first non-Char character in [from, to); false when there is one.
bool XMLDocumentParser::Impl::checkChars(size_t from, size_t to) {
  for (size_t i = from; i < to;) {
    size_t n = 1;
    uint32_t c = codePointAt(i, &n);
    if (!isXMLChar(c)) {
      fail(U16(u"Invalid character U+") + hex4(c), i);
      return false;
    }
    i += n;
  }
  return true;
}

// The keyword-matching errors of "<!": Chrome reports the longest prefix of
// the closest keyword that matched and the character that did not.
St XMLDocumentParser::Impl::keywordMismatch(size_t i) {
  static const char16_t* const kWords[] = {u"<!--", u"<![CDATA[", u"<!DOCTYPE"};
  classificationError = true;
  size_t k = 2;
  for (;; ++k) {
    if (i + k >= buf.size()) return eofPlain();
    bool any = false;
    for (const char16_t* w : kWords)
      if (std::char_traits<char16_t>::length(w) > k && buf.compare(i, k, w, k) == 0 && buf[i + k] == w[k]) any = true;
    if (!any) break;
  }
  size_t n = 1;
  codePointAt(i + k, &n);
  return fail(U16(u"Unexpected token '") + buf.substr(i, k) + u"' before '" + quirk(U16View(buf).substr(i + k, n)) + u"'", i);
}

// The construct starting at '<' (at least one more character is available).
St XMLDocumentParser::Impl::markupConstruct() {
  char16_t d = buf[pos + 1];
  if (d == '/') return endTag(pos);
  if (d == '?') return parseProcessingInstruction(pos);
  if (d == '!') {
    if (!finalInput && buf.size() - pos < 9) return St::More;
    if (startsWithAt(buf, pos, u"<!--")) return parseComment(pos);
    if (startsWithAt(buf, pos, u"<![CDATA[")) return parseCDATA(pos);
    if (startsWithAt(buf, pos, u"<!DOCTYPE")) {
      classificationError = true;
      return unexpected("", pos);
    }
    return keywordMismatch(pos);
  }
  ParsedTag tag;
  St s = parseStartTag(pos, tag);
  if (s != St::Ok) return s;
  return startElement(tag, pos);
}

St XMLDocumentParser::Impl::stepContent() {
  char16_t c = buf[pos];
  if (c == '<') {
    if (pos + 1 >= buf.size()) return finalInput ? eofPlain() : St::More;
    // Chrome quirk: an error inside a markup construct leaves the pending character data behind as an
    // empty Text node (errors found while classifying the '<' do not).
    classificationError = false;
    St s = markupConstruct();
    if (s == St::Fail && !classificationError) emptyTextOnError();
    return s;
  }
  if (c == '&') {
    U16 text;
    size_t end = 0;
    const EntityDef* entity = nullptr;
    St s = parseReference(pos, text, false, end, &entity);
    if (s != St::Ok) return s;
    if (!entity) {
      pendingText += text;
      advanceTo(end);
      return St::Ok;
    }
    // A general entity: within the 10-deep reference budget the replacement
    // text is parsed as content in place of the reference.
    if (frames.empty()) expansionRefs = 0;
    else if (++expansionRefs >= kMaxEntityRefs) return fail(u"Entity too big", end - 1);
    return spliceEntity(*entity, end);
  }
  // Character data (XML 1.0 [14]): up to '<' or '&'; "]]>" and non-Char
  // characters are errors. The text before the problem still reaches the tree.
  size_t j = pos;
  while (j < buf.size() && buf[j] != '<' && buf[j] != '&') ++j;
  size_t scanEnd = j;
  if (j == buf.size()) {
    // Keep a possible "]]" (needs a lookahead that the end of the stream cannot give) and a split surrogate pair.
    for (int held = 0; held < 2 && scanEnd > pos && buf[scanEnd - 1] == ']'; ++held) --scanEnd;
    if (!finalInput && scanEnd > pos && buf[scanEnd - 1] >= 0xD800 && buf[scanEnd - 1] <= 0xDBFF) --scanEnd;
  }
  size_t k = pos;
  while (k < scanEnd) {
    size_t n = 1;
    uint32_t cp = codePointAt(k, &n);
    bool badChar = !isXMLChar(cp);
    bool badTail = cp == ']' && k + 2 < j && buf[k + 1] == ']' && buf[k + 2] == '>';
    if (badChar || badTail) {
      // Chrome reports "]]>" at its first bracket, but at the '>' when more than two brackets precede it.
      bool longRun = (k > pos && buf[k - 1] == ']') || (k == pos && !pendingText.empty() && pendingText.back() == ']');
      pendingText.append(buf, pos, k - pos);
      advanceTo(k);
      return badChar ? fail(U16(u"Invalid character U+") + hex4(cp), k) : fail(u"Unexpected token: ]]>", longRun ? k + 2 : k);
    }
    k += n;
  }
  if (scanEnd == pos) return finalInput && j == buf.size() ? eofPlain() : St::More;
  pendingText.append(buf, pos, scanEnd - pos);
  advanceTo(scanEnd);
  return St::Ok;
}

// Replaces the reference (already scanned up to `afterIndex`) with the
// entity's replacement text, which the following steps parse as content. The
// text is written into the consumed part of the buffer just before the read
// position, so the unread input does not move.
St XMLDocumentParser::Impl::spliceEntity(const EntityDef& def, size_t afterIndex) {
  advanceTo(afterIndex);
  if (def.external || def.text.empty()) return St::Ok;
  expandedCharacters += def.text.size();
  if (expandedCharacters > kMaxExpandedCharacters) return fail(u"Entity too big", pos);
  const size_t length = def.text.size();
  if (pos < length) {
    // No room before the read position: open a gap at the front (amortized by the slack).
    const size_t gap = length + 4096;
    buf.insert(0, gap, u' ');
    for (VirtualFrame& f : frames) f.end += gap;
    pos += gap;
  }
  frames.push_back({pos});
  pos -= length;
  buf.replace(pos, length, def.text);
  return St::Ok;
}

// Character and entity references (XML 1.0 [66] CharRef, [68] EntityRef).
// Character references and predefined/XHTML entities are expanded into
// `out`. A general entity declared in the DTD is returned through `entity` in
// content (the caller splices its replacement text) and appended as raw text
// in attribute values. `end` is the index past the ';'.
St XMLDocumentParser::Impl::parseReference(size_t i, U16& out, bool inAttribute, size_t& end, const EntityDef** entity) {
  auto eof = [&]() { return inAttribute ? eofTag() : eofContent(); };
  size_t j = i + 1;
  if (j >= buf.size()) return eof();
  if (buf[j] == '#') {
    ++j;
    size_t s = j;
    while (j < buf.size() && ((buf[j] >= '0' && buf[j] <= '9') || (buf[j] >= 'a' && buf[j] <= 'z') || (buf[j] >= 'A' && buf[j] <= 'Z'))) ++j;
    if (j >= buf.size()) return eof();
    if (buf[j] != ';') return unexpectedInside("entity", j, inAttribute);
    U16 body = buf.substr(s, j - s);
    bool hex = !body.empty() && body[0] == 'x';
    U16 digits = hex ? body.substr(1) : body;
    uint64_t value = 0;
    bool valid = !digits.empty();
    for (char16_t d : digits) {
      int v = (d >= '0' && d <= '9') ? d - '0' : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10 : hex && d >= 'A' && d <= 'F' ? d - 'A' + 10 : -1;
      if (v < 0 || (!hex && v > 9)) {
        valid = false;
        break;
      }
      value = std::min<uint64_t>(value * (hex ? 16 : 10) + v, 0x7FFFFFFF);
    }
    if (!valid) return fail(U16(u"Invalid numeric entity: ") + body, j);
    if (!isXMLChar(static_cast<uint32_t>(value))) return fail(U16(u"Invalid character U+") + hex4(static_cast<uint32_t>(value)), j);
    uint32_t cp = static_cast<uint32_t>(value);
    if (cp >= 0x10000) {
      out.push_back(static_cast<char16_t>(0xD800 + ((cp - 0x10000) >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + ((cp - 0x10000) & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>(cp));
    }
    end = j + 1;
    return St::Ok;
  }
  if (buf[j] == ';') return fail(u"Encountered empty entity", j);
  size_t n = 1;
  uint32_t first = codePointAt(j, &n);
  if (!isNameStartChar(first)) return unexpectedInside("entity", j, inAttribute);
  size_t s = j;
  while (j < buf.size()) {
    size_t m = 1;
    if (!isNameChar(codePointAt(j, &m))) break;
    j += m;
  }
  if (j >= buf.size()) return eof();
  if (buf[j] != ';') return unexpectedInside("entity", j, inAttribute);
  U16 name = buf.substr(s, j - s);
  end = j + 1;
  char16_t predefined;
  if (isPredefined(name, predefined)) {
    out.push_back(predefined);
    return St::Ok;
  }
  if (xhtmlEntities) {
    uint32_t a = 0, b = 0;
    U16 key = name + u";";
    if (Tokenizer::matchNamedEntity(StringView(key.data(), key.size()), a, b) == key.size()) {
      appendUtf16(out, a);
      if (b) appendUtf16(out, b);
      return St::Ok;
    }
  }
  auto it = entities.find(name);
  if (it == entities.end()) return fail(U16(u"Unexpected entity: ") + quirk(name), j);
  if (inAttribute) {
    if (!it->second.external) out += it->second.text;
    return St::Ok;
  }
  *entity = &it->second;
  return St::Ok;
}

// "Unexpected token inside <where>: <token>" at `index`, with the end-of-input
// handling of the surrounding context.
St XMLDocumentParser::Impl::unexpectedInside(const char* where, size_t index, bool plainEof, bool withPIEnd) {
  int c = at(index);
  if (c < 0) return plainEof ? eofTag() : eofContent();
  if (needsLookahead(index, withPIEnd)) return St::More;
  if (((c == '<' || c == '/') && index + 1 >= buf.size()) || (c == ']' && index + 2 >= buf.size())) return plainEof ? eofTag() : eofPlain();
  if (c == '<' && !withPIEnd && lonelyAngle(index)) return angleBefore(index);
  U16 message(u"Unexpected token inside ");
  for (const char* p = where; *p; ++p) message.push_back(static_cast<char16_t>(*p));
  message += u": ";
  message += tokenAt(index, withPIEnd);
  return fail(message, index);
}

// Comment (XML 1.0 [15]): "--" may only appear as the start of "-->".
St XMLDocumentParser::Impl::parseComment(size_t i, bool discard) {
  size_t j = i + 4;
  for (;; ++j) {
    if (j >= buf.size()) return eofPlain();
    if (buf[j] == '-') {
      if (j + 1 >= buf.size()) return eofPlain();
      if (buf[j + 1] == '-') {
        if (j + 2 >= buf.size()) return eofPlain();
        if (buf[j + 2] == '>') break;
        size_t n = 1;
        codePointAt(j + 2, &n);
        return fail(U16(u"Unexpected token '--' before '") + quirk(U16View(buf).substr(j + 2, n)) + u"'", j);
      }
    }
  }
  if (!checkChars(i + 4, j)) return St::Fail;
  if (!discard) {
    flushText();
    appendNode(dom::Comment::create(*doc, String(StringView(buf.data() + i + 4, j - i - 4))));
  }
  advanceTo(j + 3);
  return St::Ok;
}

// CDATA section (XML 1.0 [18]).
St XMLDocumentParser::Impl::parseCDATA(size_t i) {
  size_t j = buf.find(u"]]>", i + 9);
  if (j == U16::npos) {
    if (finalInput) return fail(u"Unexpected end of stream", buf.size());
    return St::More;
  }
  if (!checkChars(i + 9, j)) return St::Fail;
  flushText();
  ExceptionState es;
  appendNode(dom::CDATASection::create(*doc, String(StringView(buf.data() + i + 9, j - i - 9))));
  advanceTo(j + 3);
  return St::Ok;
}

// Processing instruction (XML 1.0 [16]). The target "xml" is reserved.
St XMLDocumentParser::Impl::parseProcessingInstruction(size_t i) {
  size_t j = i + 2;
  if (j >= buf.size()) return eofPlain();
  if (isXMLWhitespace(buf[j])) return fail(u"Encountered processing instruction without a name", j);
  size_t n = 1;
  if (!isNameStartChar(codePointAt(j, &n)))
    return fail(U16(u"Unexpected token inside processing instruction: <?") + quirk(U16View(buf).substr(j, n)), j);
  size_t s = j;
  while (j < buf.size()) {
    size_t m = 1;
    if (!isNameChar(codePointAt(j, &m))) break;
    j += m;
  }
  if (j >= buf.size()) return eofPlain();
  U16 target = buf.substr(s, j - s);
  if (!(isXMLWhitespace(buf[j]) || buf[j] == '?')) {
    size_t m = 1;
    codePointAt(j, &m);
    return fail(U16(u"Unexpected token inside processing instruction: <?") + quirk(target) + quirk(U16View(buf).substr(j, m)), j);
  }
  if (target.size() == 3 && (target[0] | 0x20) == 'x' && (target[1] | 0x20) == 'm' && (target[2] | 0x20) == 'l')
    return fail(U16(u"Invalid processing instruction: <?") + target +
                    u"\nThe XML spec only allows \"<?xml\" at the very beginning of the file, with no whitespace, comments, or any elements before it",
                j);
  while (j < buf.size() && isXMLWhitespace(buf[j])) ++j;
  size_t dataStart = j;
  size_t end = buf.find(u"?>", j);
  if (end == U16::npos) return eofPlain();
  if (!checkChars(dataStart, end)) return St::Fail;
  flushText();
  appendNode(dom::ProcessingInstruction::create(*doc, String(StringView(target.data(), target.size())),
                                                 String(StringView(buf.data() + dataStart, end - dataStart))));
  advanceTo(end + 2);
  return St::Ok;
}

// --- tags --------------------------------------------------------------------------------------

// Qualified name (Namespaces [7]) starting at `j`. `firstOffset` is the
// column adjustment Chrome applies to an invalid first character (1 in start
// tags, 0 in end tags); `plainEof` selects the end-of-stream variant.
St XMLDocumentParser::Impl::parseQualifiedName(size_t& j, U16& qname, size_t& colon, int firstOffset, bool plainEof, U16View terminators) {
  auto eof = [&]() { return plainEof ? eofTag() : eofContent(); };
  const size_t s = j;
  const size_t offset = static_cast<size_t>(std::abs(firstOffset));
  // The run of name characters is read first: a second colon is reported on the spot, the end of
  // the input and an invalid terminator before the name itself is judged.
  size_t colons = 0;
  colon = U16::npos;
  while (j < buf.size()) {
    size_t m = 1;
    uint32_t c = codePointAt(j, &m);
    if (!isNameChar(c)) break;
    if (c == ':' && ++colons == 1) colon = j - s;
    else if (c == ':') return fail(u"Unexpected token inside qualified name: :", j);
    j += m;
    if (j - s > kMaxNameLength) return fail(kTooComplex, s + kMaxNameLength + 1);
  }
  if (j >= buf.size()) return eof();
  if (j > s && terminators.find(buf[j]) == U16View::npos) return unexpectedInside("qualified name", j, plainEof);
  size_t n = 1;
  if (j == s) {  // not a name character at all (end tags)
    if (isXMLWhitespace(buf[j]) || (firstOffset == 0 && buf[j] == '>')) return fail(u"Qualified name is invalid: ", j + offset);
    return fail(U16(u"Unexpected token inside qualified name: ") + tokenAt(j), j + offset);
  }
  uint32_t first = codePointAt(s, &n);
  if (!isNameStartChar(first) || first == ':') return fail(U16(u"Unexpected token inside qualified name: ") + tokenAt(s), s + offset);
  qname = buf.substr(s, j - s);
  if (colon != U16::npos) {
    bool localOk = colon + 1 < qname.size() && isNameStartChar(qname[colon + 1]) && qname[colon + 1] != ':';
    if (!localOk) return fail(U16(u"Qualified name is invalid: ") + qname, j);
  }
  return St::Ok;
}

// Attribute value (XML 1.0 [10], [3.3.3] normalization): `j` at the opening
// quote on entry, past the closing quote on exit; `closing` is the index of
// the closing quote. Whitespace becomes a space, references are expanded.
St XMLDocumentParser::Impl::parseAttributeValue(size_t& j, U16& value, size_t& closing, bool declaration) {
  char16_t quote = buf[j];
  size_t k = j + 1;
  for (;;) {
    if (k >= buf.size()) return declaration ? eofPlain() : eofTag();
    char16_t c = buf[k];
    if (c == quote) break;
    if (c == '<') {
      if (declaration) return fail(u"'<' is not allowed in attributes", k);
      if (k + 1 >= buf.size()) return eofTag();
      char16_t d = buf[k + 1];
      if (d == '/') {  // "</" is accepted in a value
        value.push_back('<');
        ++k;
        continue;
      }
      if (needsLookahead(k, false)) return St::More;
      if (startsWithAt(buf, k, u"<![CDATA[") && buf.find(u"]]>", k + 9) == U16::npos) return eofTag();  // Chrome scans these even inside a value
      if (startsWithAt(buf, k, u"<!--") && buf.find(u"-->", k + 4) == U16::npos) return eofTag();
      if (lonelyAngle(k)) return angleBefore(k);
      return fail(u"'<' is not allowed in attributes", k);
    }
    if (c == '&' && !declaration) {
      size_t end = 0;
      const EntityDef* none = nullptr;
      St s = parseReference(k, value, true, end, &none);
      if (s != St::Ok) return s;
      k = end;
      continue;
    }
    size_t n = 1;
    uint32_t cp = codePointAt(k, &n);
    if (!isXMLChar(cp)) return fail(U16(u"Invalid character U+") + hex4(cp), k);
    if (c == '\t' || c == '\n') value.push_back(' ');
    else value.append(buf, k, n);
    k += n;
  }
  closing = k;
  j = k + 1;
  return St::Ok;
}

// STag / EmptyElemTag (XML 1.0 [40], [44]) with the error texts of Chrome.
// A token right after a name (no whitespace) is reported "inside qualified
// name", anywhere else in the tag "inside opening tag".
St XMLDocumentParser::Impl::parseStartTag(size_t i, ParsedTag& tag) {
  size_t j = i + 1;
  if (j >= buf.size()) return eofPlain();
  size_t n = 1;
  if (!isXMLWhitespace(buf[j]) && !isNameChar(codePointAt(j, &n))) {
    classificationError = true;
    return fail(U16(u"Unexpected token '<' before '") + quirk(U16View(buf).substr(j, n)) + u"'", i);
  }
  St s = parseQualifiedName(j, tag.qname, tag.colon, 1, true, u" \t\n/>");
  if (s != St::Ok) return s;
  tag.nameEnd = j;
  if (tag.colon != U16::npos) {
    U16 prefix = tag.qname.substr(0, tag.colon);
    if (prefix == u"xml" || prefix == u"xmlns") return fail(U16(u"'") + prefix + u"' cannot be an element name prefix", j);
  }
  bool afterName = true;  // directly after a name: no whitespace seen yet
  bool afterValue = false;
  for (;;) {
    if (j >= buf.size()) return eofTag();
    bool space = false;
    while (j < buf.size() && isXMLWhitespace(buf[j])) {
      ++j;
      space = true;
    }
    if (j >= buf.size()) return eofTag();
    char16_t c = buf[j];
    if (c == '>') {
      tag.end = j + 1;
      return St::Ok;
    }
    if (c == '/') {
      if (j + 1 >= buf.size()) return eofTag();
      if (buf[j + 1] == '>') {
        tag.empty = true;
        tag.end = j + 2;
        return St::Ok;
      }
      return fail(afterName && !space ? u"Unexpected token inside qualified name: /" : u"Unexpected token inside opening tag: /", j);
    }
    if (!space && (afterName || afterValue)) return unexpectedInside(afterName ? "qualified name" : "opening tag", j, true);
    if (!isNameStartChar(codePointAt(j, &n))) return unexpectedInside("opening tag", j, true);
    if (tag.attributes.size() >= kMaxAttributes) return fail(kTooComplex, j);
    ParsedAttribute attr;
    attr.nameIndex = j;
    s = parseQualifiedName(j, attr.qname, attr.colon, -1, true, u" \t\n=");
    if (s != St::Ok) return s;
    // Eq (XML 1.0 [25]): S? '=' S?
    if (isXMLWhitespace(buf[j])) {
      while (j < buf.size() && isXMLWhitespace(buf[j])) ++j;
      if (j >= buf.size()) return eofTag();
      if (buf[j] != '=') return unexpectedInside("opening tag", j, true);
    } else if (buf[j] != '=') {
      return unexpectedInside("qualified name", j, true);
    }
    ++j;
    while (j < buf.size() && isXMLWhitespace(buf[j])) ++j;
    if (j >= buf.size()) return eofTag();
    if (buf[j] != '"' && buf[j] != '\'') {
      if (needsLookahead(j, false)) return St::More;
      if (buf[j] == '<' && j + 1 < buf.size() && !startsWithAt(buf, j, u"</")) {
        if (startsWithAt(buf, j, u"<![CDATA[") || startsWithAt(buf, j, u"<?")) return unexpected("", j);
        return lonelyAngle(j) ? angleBefore(j) : fail(u"'<' is not allowed in attributes", j);
      }
      return unexpected("", j);
    }
    s = parseAttributeValue(j, attr.value, attr.endIndex, false);
    if (s != St::Ok) return s;
    s = checkNamespaceDeclaration(attr);
    if (s != St::Ok) return s;
    tag.attributes.push_back(std::move(attr));
    afterName = false;
    afterValue = true;
  }
}

AtomicString XMLDocumentParser::Impl::prefixOf(const U16& qname, size_t colon) const {
  return colon == U16::npos ? AtomicString::null() : atom(U16View(qname).substr(0, colon));
}

// Validity of an xmlns declaration (Namespaces in XML 1.0 §3, §6.3), checked as
// soon as the attribute has been read. Chrome reports it at the closing quote,
// one column later when the value ends with '/'.
St XMLDocumentParser::Impl::checkNamespaceDeclaration(const ParsedAttribute& attr) {
  const bool isDefault = attr.qname == u"xmlns";
  if (!isDefault && !(attr.colon != U16::npos && U16View(attr.qname).substr(0, attr.colon) == u"xmlns")) return St::Ok;
  const size_t where = attr.endIndex + (!attr.value.empty() && attr.value.back() == '/' ? 1 : 0);
  if (isDefault) {
    if (attr.value == u"xmlns" || attr.value == ns_names::kXMLNS.view() || attr.value == ns_names::kXML.view())
      return fail(U16(u"Namespace '") + attr.value + u"' cannot be default", where);
    return St::Ok;
  }
  U16 prefix = attr.qname.substr(attr.colon + 1);
  if (prefix == u"xmlns") return fail(u"Cannot redefine XMLNS prefix", where);
  if (prefix == u"xml" && attr.value != ns_names::kXML.view()) return fail(u"Default XMLNS prefix cannot be rebound to another value", where);
  if (attr.value.empty()) return fail(U16(u"Cannot undefine prefix '") + prefix + u"'", where);
  return St::Ok;
}

// Namespace resolution and element creation for a complete start tag
// (Namespaces in XML 1.0 §6.1-§6.3, with Chrome's errors and positions).
St XMLDocumentParser::Impl::startElement(const ParsedTag& tag, size_t tagIndex) {
  const size_t base = bindings.size();
  auto reject = [&](const U16& message, size_t index) {
    popBindings(base);
    return fail(message, index);
  };
  // ATTLIST defaults (XML 1.0 §3.3.2) join the specified attributes before
  // namespace resolution: a declared default xmlns also binds.
  std::vector<ParsedAttribute> all = tag.attributes;
  auto defaults = attlists.find(tag.qname);
  if (defaults != attlists.end()) {
    for (const AttDef& def : defaults->second) {
      if (!def.hasDefault) continue;
      bool present = false;
      for (const ParsedAttribute& attr : tag.attributes) present |= attr.qname == def.name;
      if (present) continue;
      ParsedAttribute attr;
      attr.qname = def.name;
      attr.value = def.value;
      attr.nameIndex = attr.endIndex = tag.nameEnd;
      attr.colon = def.name.find(u':');
      if (++defaultedAttributes > kMaxDefaultedAttributes) return reject(kTooComplex, tag.nameEnd);
      all.push_back(std::move(attr));
    }
  }
  // 1. xmlns declarations bind first, so they apply to the whole tag (the
  // first declaration of a prefix wins; later ones are dropped).
  std::vector<bool> dropped(all.size(), false);
  std::unordered_set<const StringImpl*> declared;
  for (size_t a = 0; a < all.size(); ++a) {
    const ParsedAttribute& attr = all[a];
    bool isDefault = attr.qname == u"xmlns";
    bool isPrefixed = attr.colon != U16::npos && U16View(attr.qname).substr(0, attr.colon) == u"xmlns";
    if (!isDefault && !isPrefixed) continue;
    AtomicString prefix = isDefault ? AtomicString::null() : atom(U16View(attr.qname).substr(attr.colon + 1));
    AtomicString uri = attr.value.empty() ? AtomicString::null() : atom(attr.value);
    if (is(prefix, u"xml")) continue;  // the implicit binding of the xml prefix
    if (!declared.insert(prefix.impl()).second) {
      dropped[a] = true;
      continue;
    }
    pushBinding(prefix, uri);
  }
  // 2. The element's name. Name errors are reported at the last token of the tag ('>' or "/>").
  const size_t tagEnd = tag.empty ? tag.end - 2 : tag.end - 1;
  AtomicString elementPrefix = prefixOf(tag.qname, tag.colon);
  AtomicString local = tag.colon == U16::npos ? atom(tag.qname) : atom(U16View(tag.qname).substr(tag.colon + 1));
  AtomicString elementNs;
  if (!elementPrefix.isNull()) {
    if (!lookup(elementPrefix, elementNs) || elementNs.isNull()) return reject(U16(u"Element ") + tag.qname + u" prefix is unbound", tagEnd);
  } else {
    lookup(AtomicString::null(), elementNs);
  }
  // 3. Attributes. Chrome orders them: the default namespace declaration,
  // the prefixed declarations, then everything else, each in source order.
  std::vector<dom::Attribute> defaultDeclaration, prefixedDeclarations, others;
  std::set<std::pair<const StringImpl*, const StringImpl*>> seenNames;  // (namespace, local)
  for (size_t a = 0; a < all.size(); ++a) {
    if (dropped[a]) continue;
    const ParsedAttribute& attr = all[a];
    AtomicString prefix = prefixOf(attr.qname, attr.colon);
    AtomicString alocal = attr.colon == U16::npos ? atom(attr.qname) : atom(U16View(attr.qname).substr(attr.colon + 1));
    AtomicString ans;
    const bool declaration = attr.qname == u"xmlns" || is(prefix, u"xmlns");
    if (declaration) {
      ans = ns_names::kXMLNS;
    } else if (!prefix.isNull()) {
      if (is(prefix, u"xml")) ans = ns_names::kXML;
      else if (!lookup(prefix, ans) || ans.isNull()) return reject(U16(u"Attribute ") + attr.qname + u" prefix is unbound", attr.nameIndex);
    }
    if (!seenNames.emplace(ans.impl(), alocal.impl()).second)
      return reject(U16(u"Attribute '") + expandedName(ans, attr.qname) + u"' is redefined", attr.nameIndex);
    dom::Attribute built{dom::QualifiedName(prefix, alocal, ans), AtomicString(StringView(attr.value.data(), attr.value.size()))};
    (declaration ? (attr.qname == u"xmlns" ? defaultDeclaration : prefixedDeclarations) : others).push_back(std::move(built));
  }
  std::vector<dom::Attribute> attributes = std::move(defaultDeclaration);
  for (auto* group : {&prefixedDeclarations, &others})
    for (dom::Attribute& a : *group) attributes.push_back(std::move(a));

  RefPtr<dom::Element> element = doc->createElement(dom::QualifiedName(elementPrefix, local, elementNs), true);
  if (!attributes.empty()) element->parserSetAttributes(std::move(attributes));
  flushText();
  appendNode(element);
  // Chrome creates the element that exceeds the nesting limit before it reports the error.
  if (stack.size() >= kMaxElementDepth) {
    popBindings(base);
    return fail(u"Excessive node nesting.", tagIndex);
  }
  advanceTo(tag.end);
  if (phase == Phase::Prolog) phase = Phase::Content;
  if (tag.empty) {
    finishElement(*element);
    popBindings(base);
    if (stack.empty()) phase = Phase::Epilog;
    return St::Ok;
  }
  stack.push_back({element, base, elementPrefix, local, elementNs, tag.qname});
  return St::Ok;
}

// ETag (XML 1.0 [42]) and the well-formedness constraint "Element Type Match".
St XMLDocumentParser::Impl::endTag(size_t i) {
  size_t j = i + 2;
  if (j >= buf.size()) return eofContent();
  U16 qname;
  size_t colon;
  St s = parseQualifiedName(j, qname, colon, 0, false, u" \t\n>");
  if (s != St::Ok) return s;
  size_t nameEnd = j;
  while (j < buf.size() && isXMLWhitespace(buf[j])) ++j;
  if (j >= buf.size()) return eofContent();
  if (buf[j] != '>') {
    if (j == nameEnd) {
      if ((buf[j] == '/' || buf[j] == '<') && j + 1 >= buf.size()) return eofPlain();
      return fail(U16(u"Unexpected token inside qualified name: ") + tokenAt(j), j);
    }
    return unexpectedInside("closing tag", j, false);
  }
  AtomicString prefix = prefixOf(qname, colon);
  AtomicString local = colon == U16::npos ? atom(qname) : atom(U16View(qname).substr(colon + 1));
  AtomicString ns;
  if (!prefix.isNull()) {
    bool bound = is(prefix, u"xml") ? (ns = ns_names::kXML, true) : lookup(prefix, ns);
    if (!bound || ns.isNull()) return fail(U16(u"Element ") + qname + u" prefix is unbound", nameEnd);
  } else {
    lookup(AtomicString::null(), ns);
  }
  const OpenElement& top = stack.back();
  if (!(top.local == local && top.ns == ns && top.prefix == prefix)) {
    emptyTextOnError();
    return fail(U16(u"Unexpected closing tag: ") + quirk(expandedName(ns, qname)) + u" != " + quirk(expandedName(top.ns, top.qname)), j);
  }
  flushText();
  advanceTo(j + 1);
  RefPtr<dom::Element> element = top.element;
  popBindings(top.bindingBase);
  stack.pop_back();
  finishElement(*element);
  if (stack.empty()) phase = Phase::Epilog;
  return St::Ok;
}

// --- prolog and epilog (XML 1.0 [22], [27]) -----------------------------------------------------

St XMLDocumentParser::Impl::stepMisc() {
  // The XML declaration is only recognized at the very first character.
  if (atStart && pos == 0 && !fragmentMode) {
    if (!finalInput && buf.size() < 6 && U16(u"<?xml ").compare(0, buf.size(), buf) == 0) return St::More;
    if (buf.size() >= 6 && startsWithAt(buf, 0, u"<?xml") && isXMLWhitespace(buf[5])) return parseXMLDeclaration(0);
  }
  size_t j = pos;
  while (j < buf.size() && isXMLWhitespace(buf[j])) ++j;
  if (j > pos) {
    advanceTo(j);
    return St::Ok;
  }
  char16_t c = buf[pos];
  if (c != '<') {
    if (c >= 0xD800 && c <= 0xDBFF && pos + 1 >= buf.size() && !finalInput) return St::More;
    // '/' and ']' may start "/>" and "]]>": look one or two characters ahead.
    if ((c == '/' && pos + 1 >= buf.size()) || (c == ']' && pos + 2 >= buf.size() && !(pos + 1 < buf.size() && buf[pos + 1] != ']')))
      return finalInput ? eofPlain() : St::More;
    // Chrome calls a few more characters tokens at the very first position of the document.
    U16 token = tokenAt(pos);
    const bool first = atStart && pos == 0;
    bool isToken = c == '&' || c == ';' || token == u"]]>" || (first && (c == '>' || c == '=' || c == '"' || c == '\'' || token == u"/>"));
    return fail((isToken ? U16(u"Unexpected token: ") : U16(u"Unexpected characters outside the root element: ")) + token, pos);
  }
  if (pos + 1 >= buf.size()) return finalInput ? eofPlain() : St::More;
  char16_t d = buf[pos + 1];
  if (d == '?') return parseProcessingInstruction(pos);
  if (d == '!') {
    if (!finalInput && buf.size() - pos < 9) return St::More;
    if (startsWithAt(buf, pos, u"<!--")) return parseComment(pos);
    if (startsWithAt(buf, pos, u"<!DOCTYPE")) {
      if (phase == Phase::Epilog || seenDoctype) return unexpected("", pos);
      return parseDoctype(pos);
    }
    if (startsWithAt(buf, pos, u"<![CDATA[")) return unexpected("", pos);
    return keywordMismatch(pos);
  }
  if (phase == Phase::Epilog || d == '/') return unexpected("", pos);
  ParsedTag tag;
  St s = parseStartTag(pos, tag);
  if (s != St::Ok) return s;
  return startElement(tag, pos);
}

// --- completion --------------------------------------------------------------------------------

void XMLDocumentParser::Impl::finish() {
  if (finished) return;
  finalInput = true;
  if (!decoderReady && !sniffed.empty()) appendBytes(ByteSpan());
  if (decoder) {
    StringBuilder out;
    decoder->decode(ByteSpan(), out, false);
    if (!out.isEmpty()) appendText(out.view());
  }
  if (pendingCR) pendingCR = false;
  run();
  if (failed && !fragmentMode) insertErrorDocument();
  finished = true;
}

}  // namespace web::html
