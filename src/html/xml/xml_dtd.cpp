// XML declaration, DOCTYPE and the internal DTD subset (XML 1.0 §2.8, §4.2,
// §3.3.2). Owner: xml-parser.
//
// Honoured, as Chrome does: general and parameter entity declarations with
// internal replacement texts, ATTLIST default values, comments and PIs.
// Parsed and ignored: ELEMENT and NOTATION declarations, external entities
// (their references expand to nothing), the external subset (never fetched).
#include "dom/document.h"
#include "dom/document_type.h"
#include "html/xml/xml_impl.h"

namespace web::html {

using namespace xml;

namespace {

constexpr int kMaxParameterEntityDepth = 10;

const void* const kDeclarationKey = &kDeclarationKey;

class DeclarationHolder final : public RefCounted<DeclarationHolder> {
 public:
  XMLDeclaration declaration;
};

// DOCTYPE public identifiers for which the XHTML entity set is predefined
// (Chrome resolves these DTDs from a built-in copy and never loads them).
const char16_t* const kXHTMLPublicIds[] = {
    u"-//W3C//DTD XHTML 1.0 Transitional//EN",
    u"-//W3C//DTD XHTML 1.0 Strict//EN",
    u"-//W3C//DTD XHTML 1.0 Frameset//EN",
    u"-//W3C//DTD XHTML 1.1//EN",
    u"-//W3C//DTD XHTML Basic 1.0//EN",
    u"-//W3C//DTD XHTML 1.1 plus MathML 2.0//EN",
    u"-//W3C//DTD XHTML 1.1 plus MathML 2.0 plus SVG 1.1//EN",
    u"-//W3C//DTD MathML 2.0//EN",
    u"-//WAPFORUM//DTD XHTML Mobile 1.0//EN",
};

// Walks the internal subset (or the replacement text of a parameter entity
// expanded inside it). The main parser works on the input buffer itself and
// stops at the ']' that closes the subset; it needs more input (or reports the
// end of the stream) when the buffer ends first. Declarations are parsed as
// leniently as Chrome parses them: only the keyword spelling, names and
// literals are checked.
class SubsetParser {
 public:
  // `main`: parses the input buffer from `start`; otherwise `text` is a PE replacement text.
  SubsetParser(XMLDocumentParser::Impl& p, const U16& text, size_t start, bool main, int depth)
      : p_(p), t_(text), start_(start), main_(main), depth_(depth) {}

  size_t closeIndex() const { return close_; }

  St run() {
    size_t j = start_;
    for (;;) {
      skipSpace(j);
      if (j >= t_.size()) return main_ ? p_.eofPlain() : St::Ok;
      char16_t c = t_[j];
      if (c == ']' && main_) {
        close_ = j;
        return St::Ok;
      }
      if (main_ && !p_.finalInput && !complete(j)) return St::More;
      St s;
      if (c == '%') s = parameterReference(j);
      else if (c == '<') s = declaration(j);
      else return unexpectedAt(j);
      if (s != St::Ok) return s;
    }
  }

 private:
  XMLDocumentParser::Impl& p_;
  const U16& t_;
  size_t start_;
  bool main_;
  int depth_;
  size_t close_ = 0;
  size_t errorAnchor_ = 0;  // inside a parameter entity: the index of its reference

  // While input is still arriving, a declaration, comment, PI or reference is only parsed once it is entirely buffered.
  bool complete(size_t j) const {
    if (t_[j] == '%') return t_.find(';', j) != U16::npos;
    if (t_.size() - j < 4) return false;
    if (startsWithAt(t_, j, u"<!--")) return t_.find(u"-->", j + 4) != U16::npos;
    if (startsWithAt(t_, j, u"<?")) return t_.find(u"?>", j + 2) != U16::npos;
    for (size_t k = j + 1; k < t_.size(); ++k) {
      if (t_[k] == '"' || t_[k] == '\'') {
        k = t_.find(t_[k], k + 1);
        if (k == U16::npos) return false;
      } else if (t_[k] == '>') {
        return true;
      }
    }
    return false;
  }

  St err(const U16& message, size_t index) { return p_.fail(message, main_ ? index : errorAnchor_); }
  int at(size_t i) const { return i < t_.size() ? t_[i] : -1; }
  bool skipSpace(size_t& j) {
    size_t s = j;
    while (j < t_.size() && isXMLWhitespace(t_[j])) ++j;
    return j > s;
  }
  St endOfSubset() { return main_ ? p_.eofPlain() : err(u"Unexpected end of stream", t_.size()); }
  St unexpectedAt(size_t j, const char* where = "") {
    if (j >= t_.size()) return endOfSubset();
    if (t_[j] == '<') return err(u"Unexpected token '<!' before '<'", j);
    U16 m(u"Unexpected token");
    for (const char* q = where; *q; ++q) m.push_back(static_cast<char16_t>(*q));
    size_t n = 1;
    if (t_[j] >= 0xD800 && t_[j] <= 0xDBFF && j + 1 < t_.size()) n = 2;
    return err(m + u": " + quirk(U16View(t_).substr(j, n)), j);
  }

  // PEReference (XML 1.0 [69]): the replacement text is parsed as subset text.
  St parameterReference(size_t& j) {
    size_t s = ++j;
    while (j < t_.size()) {
      size_t n = 1;
      uint32_t c = t_[j];
      if (c >= 0xD800 && c <= 0xDBFF && j + 1 < t_.size()) n = 2;
      if (!isNameChar(c)) break;
      j += n;
    }
    if (j >= t_.size()) return endOfSubset();
    if (t_[j] != ';') return unexpectedAt(j, " inside entity");
    U16 name = t_.substr(s, j - s);
    auto it = p_.parameterEntities.find(name);
    if (it == p_.parameterEntities.end()) return err(U16(u"Undefined entity: %") + name, j);
    if (depth_ + 1 >= kMaxParameterEntityDepth) return err(u"Entity too big", j);
    size_t anchor = main_ ? j : errorAnchor_;
    ++j;
    U16 text = it->second.text;  // the map may grow while the nested declarations are parsed
    SubsetParser nested(p_, text, 0, false, depth_ + 1);
    nested.errorAnchor_ = anchor;
    return nested.run();
  }

  // The declaration, comment or PI starting at '<'. The keyword is the run of
  // letters after "<!": a non-letter right after "<!" is "Unexpected token '<!' before",
  // a keyword ended by anything but whitespace "Unexpected token: <char>", and an
  // unknown word "Unknown markup declaration".
  St declaration(size_t& j) {
    static const char16_t* const kWords[] = {u"ENTITY", u"ELEMENT", u"ATTLIST", u"NOTATION"};
    if (startsWithAt(t_, j, u"<!--")) return comment(j);
    if (startsWithAt(t_, j, u"<?")) {
      size_t end = t_.find(u"?>", j + 2);
      if (end == U16::npos) return endOfSubset();
      j = end + 2;
      return St::Ok;
    }
    if (j + 1 >= t_.size()) return endOfSubset();
    if (t_[j + 1] != '!') {
      size_t n = 1;
      if (isNameChar(t_[j + 1]) || isXMLWhitespace(t_[j + 1]) || t_[j + 1] == '/') return err(U16(u"Unexpected token: ") + tokenOf(t_, j, false), j);
      return err(U16(u"Unexpected token '<' before '") + quirk(U16View(t_).substr(j + 1, n)) + u"'", j);
    }
    size_t k = j + 2;
    if (k >= t_.size()) return endOfSubset();
    if (t_[k] != 'E' && t_[k] != 'A' && t_[k] != 'N') {
      size_t n = 1;
      if (t_[k] >= 0xD800 && t_[k] <= 0xDBFF && k + 1 < t_.size()) n = 2;
      if (t_[k] == '[') {
        if (k + 1 >= t_.size()) return endOfSubset();
        return err(U16(u"Unexpected token '<![' before '") + quirk(U16View(t_).substr(k + 1, 1)) + u"'", j);
      }
      return err(U16(u"Unexpected token '<!' before '") + quirk(U16View(t_).substr(k, n)) + u"'", j);
    }
    while (k < t_.size() && t_[k] >= 'A' && t_[k] <= 'Z') ++k;
    if (k >= t_.size()) return endOfSubset();
    if (!isXMLWhitespace(t_[k])) return unexpectedAt(k);
    U16 word = t_.substr(j + 2, k - j - 2);
    const char16_t* matched = nullptr;
    for (const char16_t* w : kWords)
      if (word == w) matched = w;
    if (!matched) return err(U16(u"Unknown markup declaration: ") + word, k);
    j = k;
    switch (matched[1]) {
      case 'N': return entityDeclaration(j);
      case 'T': return attlistDeclaration(j);
      default: return skippedDeclaration(j);
    }
  }

  St comment(size_t& j) {
    size_t k = j + 4;
    for (;; ++k) {
      if (k + 1 >= t_.size()) return endOfSubset();
      if (t_[k] == '-' && t_[k + 1] == '-') {
        if (k + 2 >= t_.size()) return endOfSubset();
        if (t_[k + 2] == '>') break;
        size_t n = 1;
        return err(U16(u"Unexpected token '--' before '") + quirk(U16View(t_).substr(k + 2, n)) + u"'", k);
      }
    }
    j = k + 3;
    return St::Ok;
  }

  // Skips to the '>' that ends a declaration, stepping over literals.
  St skipToEnd(size_t& j) {
    while (j < t_.size() && t_[j] != '>') {
      if (t_[j] == '<') return unexpectedAt(j);
      if (t_[j] == '"' || t_[j] == '\'') {
        size_t q = t_.find(t_[j], j + 1);
        if (q == U16::npos) return endOfSubset();
        j = q;
      }
      ++j;
    }
    if (j >= t_.size()) return endOfSubset();
    ++j;
    return St::Ok;
  }

  // ELEMENT and NOTATION declarations: the name is required, the rest is skipped.
  St skippedDeclaration(size_t& j) {
    skipSpace(j);
    U16 ignored;
    if (!name(j, ignored)) return unexpectedAt(j);
    return skipToEnd(j);
  }

  // Name (XML 1.0 [5]) at `j`; false when the first character cannot start one.
  bool name(size_t& j, U16& out) {
    if (j >= t_.size()) return false;
    size_t n = 1;
    uint32_t c = t_[j];
    if (c >= 0xD800 && c <= 0xDBFF && j + 1 < t_.size()) c = 0x10000 + ((c - 0xD800) << 10) + (t_[j + 1] - 0xDC00), n = 2;
    if (!isNameStartChar(c)) return false;
    size_t s = j;
    while (j < t_.size()) {
      c = t_[j];
      n = 1;
      if (c >= 0xD800 && c <= 0xDBFF && j + 1 < t_.size()) c = 0x10000 + ((c - 0xD800) << 10) + (t_[j + 1] - 0xDC00), n = 2;
      if (!isNameChar(c)) break;
      j += n;
    }
    out = t_.substr(s, j - s);
    return true;
  }

  // A quoted literal at `j`; the raw characters between the quotes.
  St literal(size_t& j, U16& out) {
    if (j >= t_.size()) return endOfSubset();
    char16_t q = t_[j];
    if (q != '"' && q != '\'') return unexpectedAt(j);
    size_t e = t_.find(q, j + 1);
    if (e == U16::npos) return endOfSubset();
    out = t_.substr(j + 1, e - j - 1);
    j = e + 1;
    return St::Ok;
  }

  // EntityValue (XML 1.0 [9]): character references and parameter-entity
  // references are expanded when the entity is declared; general entity
  // references are kept for expansion on use.
  St entityValue(const U16& raw, size_t at, U16& out) {
    for (size_t i = 0; i < raw.size();) {
      if (raw[i] == '&' && i + 1 < raw.size() && raw[i + 1] == '#') {
        size_t e = raw.find(';', i);
        if (e != U16::npos) {
          U16 body = raw.substr(i + 2, e - i - 2);
          bool hex = !body.empty() && body[0] == 'x';
          U16 digits = hex ? body.substr(1) : body;
          uint64_t v = 0;
          bool ok = !digits.empty();
          for (char16_t d : digits) {
            int x = (d >= '0' && d <= '9') ? d - '0' : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10 : hex && d >= 'A' && d <= 'F' ? d - 'A' + 10 : -1;
            if (x < 0) {
              ok = false;
              break;
            }
            v = std::min<uint64_t>(v * (hex ? 16 : 10) + x, 0x7FFFFFFF);
          }
          if (!ok) return err(U16(u"Invalid numeric entity: ") + body, at);
          if (!isXMLChar(static_cast<uint32_t>(v))) return err(U16(u"Invalid character U+") + hex4(static_cast<uint32_t>(v)), at);
          appendUtf16(out, static_cast<uint32_t>(v));
          i = e + 1;
          continue;
        }
      }
      if (raw[i] == '%') {
        size_t e = raw.find(';', i);
        if (e != U16::npos && e > i + 1) {
          auto it = p_.parameterEntities.find(raw.substr(i + 1, e - i - 1));
          if (it != p_.parameterEntities.end()) {
            out += it->second.text;
            i = e + 1;
            continue;
          }
        }
      }
      out.push_back(raw[i++]);
    }
    return St::Ok;
  }

  // EntityDecl (XML 1.0 [70]-[76]); the first declaration of a name wins.
  St entityDeclaration(size_t& j) {
    skipSpace(j);
    bool parameter = false;
    if (at(j) == '%') {
      parameter = true;
      ++j;
      skipSpace(j);
    }
    U16 entityName;
    if (j >= t_.size()) return endOfSubset();
    if (!name(j, entityName)) return unexpectedAt(j, " inside entity");
    if (j < t_.size() && !isXMLWhitespace(t_[j])) return unexpectedAt(j, " inside entity");
    skipSpace(j);
    if (j >= t_.size()) return endOfSubset();
    EntityDef def;
    if (t_[j] == '"' || t_[j] == '\'') {
      U16 raw;
      St s = literal(j, raw);
      if (s != St::Ok) return s;
      s = entityValue(raw, j - 1, def.text);
      if (s != St::Ok) return s;
    } else if (startsWithAt(t_, j, u"SYSTEM") || startsWithAt(t_, j, u"PUBLIC")) {
      // External entities are never loaded: they expand to nothing.
      j += 6;
      def.external = true;
    } else {
      return unexpectedAt(j, " inside entity");
    }
    St s = skipToEnd(j);
    if (s != St::Ok) return s;
    (parameter ? p_.parameterEntities : p_.entities).emplace(entityName, std::move(def));
    return St::Ok;
  }

  // AttlistDecl (XML 1.0 [52]-[60]): only the default values matter.
  St attlistDeclaration(size_t& j) {
    skipSpace(j);
    U16 element;
    if (!name(j, element)) return unexpectedAt(j);
    for (;;) {
      skipSpace(j);
      if (j >= t_.size()) return endOfSubset();
      if (t_[j] == '>') {
        ++j;
        return St::Ok;
      }
      AttDef def;
      if (!name(j, def.name)) return unexpectedAt(j);
      skipSpace(j);
      // AttType: a keyword (any name is accepted) or an enumeration; NOTATION adds one.
      U16 type;
      if (at(j) == '(') {
        size_t e = t_.find(')', j);
        if (e == U16::npos) return endOfSubset();
        j = e + 1;
      } else if (!name(j, type)) {
        return unexpectedAt(j);
      }
      skipSpace(j);
      if (type == u"NOTATION" && at(j) == '(') {
        size_t e = t_.find(')', j);
        if (e == U16::npos) return endOfSubset();
        j = e + 1;
        skipSpace(j);
      }
      if (j >= t_.size()) return endOfSubset();
      bool endsHere = false;
      // DefaultDecl: #REQUIRED, #IMPLIED, #FIXED "v" or "v". Anything else is skipped.
      if (t_[j] == '#') {
        U16 keyword;
        ++j;
        name(j, keyword);
        if (keyword == u"FIXED") {
          skipSpace(j);
          if (at(j) == '"' || at(j) == '\'') {
            U16 raw;
            St s = literal(j, raw);
            if (s != St::Ok) return s;
            def.value = expandAttributeDefault(raw);
            def.hasDefault = true;
          }
        }
      } else if (t_[j] == '"' || t_[j] == '\'') {
        U16 raw;
        St s = literal(j, raw);
        if (s != St::Ok) return s;
        def.value = expandAttributeDefault(raw);
        def.hasDefault = true;
      } else if (t_[j] != '>') {
        endsHere = true;  // an unrecognized default ends the declaration
      }
      std::vector<AttDef>& list = p_.attlists[element];
      bool known = false;
      for (const AttDef& d : list) known |= d.name == def.name;
      if (!known) list.push_back(std::move(def));
      if (endsHere) return skipToEnd(j);
    }
  }

  // Attribute value normalization (XML 1.0 §3.3.3) of a default value.
  U16 expandAttributeDefault(const U16& raw) {
    U16 out;
    for (size_t i = 0; i < raw.size();) {
      char16_t c = raw[i];
      if (c == '&') {
        size_t e = raw.find(';', i);
        if (e != U16::npos && e > i + 1) {
          U16 ref = raw.substr(i + 1, e - i - 1);
          if (ref[0] == '#') {
            bool hex = ref.size() > 1 && ref[1] == 'x';
            uint32_t v = 0;
            bool ok = ref.size() > (hex ? 2u : 1u);
            for (size_t k = hex ? 2 : 1; k < ref.size() && ok; ++k) {
              char16_t d = ref[k];
              int x = (d >= '0' && d <= '9') ? d - '0' : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10 : hex && d >= 'A' && d <= 'F' ? d - 'A' + 10 : -1;
              if (x < 0) ok = false;
              else v = std::min<uint32_t>(v * (hex ? 16 : 10) + x, 0x110000);
            }
            if (ok && isXMLChar(v)) {
              appendUtf16(out, v);
              i = e + 1;
              continue;
            }
          } else if (ref == u"amp" || ref == u"lt" || ref == u"gt" || ref == u"quot" || ref == u"apos") {
            out.push_back(ref == u"amp" ? '&' : ref == u"lt" ? '<' : ref == u"gt" ? '>' : ref == u"quot" ? '"' : '\'');
            i = e + 1;
            continue;
          } else {
            auto it = p_.entities.find(ref);
            if (it != p_.entities.end()) {
              if (!it->second.external) out += it->second.text;
              i = e + 1;
              continue;
            }
          }
        }
      }
      out.push_back(c == '\t' || c == '\n' ? u' ' : c);
      ++i;
    }
    return out;
  }
};

}  // namespace

const XMLDeclaration& xmlDeclaration(const dom::Document& document) {
  static const XMLDeclaration kNone;
  if (auto* holder = static_cast<DeclarationHolder*>(document.supplement(kDeclarationKey))) return holder->declaration;
  return kNone;
}

// XMLDecl (XML 1.0 [23]): the pseudo-attributes are parsed like attributes,
// in the order version, encoding, standalone.
St XMLDocumentParser::Impl::parseXMLDeclaration(size_t i) {
  size_t j = i + 5;
  XMLDeclaration decl;
  decl.present = true;
  auto spaces = [&]() {
    size_t s = j;
    while (j < buf.size() && isXMLWhitespace(buf[j])) ++j;
    return j > s;
  };
  // One pseudo-attribute: keyword Eq quoted-value; `closing` is the closing quote. The keyword is read
  // as a name first, like any attribute name.
  auto pseudoAttribute = [&](const char16_t* keyword, U16& value, size_t& closing) -> St {
    if (j >= buf.size()) return eofPlain();
    const size_t start = j;
    size_t n = 1;
    if (buf[j] != keyword[0]) return unexpectedChar(j, true);
    while (j < buf.size() && isNameChar(codePointAt(j, &n))) j += n;
    if (j >= buf.size()) return eofPlain();
    if (!isXMLWhitespace(buf[j]) && buf[j] != '=')
      return fail(U16(u"Unexpected token inside qualified name: ") + simpleTokenAt(j, true), j);
    // Chrome drops the first character of the name it reports.
    if (buf.compare(start, j - start, keyword) != 0)
      return fail(U16(u"Unexpected name inside XML declaration: ") + quirk(U16View(buf).substr(start + 1, j - start - 1)), j);
    if (isXMLWhitespace(buf[j])) {
      spaces();
      if (j >= buf.size()) return eofPlain();
      if (buf[j] != '=') return fail(U16(u"Unexpected token inside opening tag: ") + simpleTokenAt(j, true), j);
    }
    ++j;
    spaces();
    if (j >= buf.size()) return eofPlain();
    if (buf[j] != '"' && buf[j] != '\'') return unexpectedChar(j, true);
    return parseAttributeValue(j, value, closing, true);
  };
  spaces();
  U16 value;
  size_t closing = 0;
  if (j >= buf.size()) return eofPlain();
  if (buf[j] == 'e' || buf[j] == 's') return unexpectedChar(j, true);
  St s = pseudoAttribute(u"version", value, closing);
  if (s != St::Ok) return s;
  if (value != u"1.0" && value != u"1.1") return fail(U16(u"Invalid XML version: ") + value, closing);
  bool space = spaces();
  for (int stage = 0; stage < 2; ++stage) {
    if (j + 1 >= buf.size()) return eofPlain();
    if (buf[j] == '?' && buf[j + 1] == '>') break;
    if (!space) return unexpectedChar(j, true);
    const char16_t* keyword = stage == 0 && buf[j] == 'e' ? u"encoding" : buf[j] == 's' ? u"standalone" : nullptr;
    if (!keyword) return unexpectedChar(j, true);
    value.clear();
    s = pseudoAttribute(keyword, value, closing);
    if (s != St::Ok) return s;
    if (keyword[0] == 'e') {
      decl.encoding = String(StringView(value.data(), value.size()));
    } else {
      if (value != u"yes" && value != u"no") return fail(U16(u"Invalid standalone declaration value: ") + value, closing);
      decl.standalone = value == u"yes";
      stage = 1;
    }
    space = spaces();
  }
  if (j + 1 >= buf.size()) return eofPlain();
  if (!(buf[j] == '?' && buf[j + 1] == '>')) return unexpectedChar(j, true);
  auto holder = makeRef<DeclarationHolder>();
  holder->declaration = std::move(decl);
  doc->setSupplement(kDeclarationKey, holder);
  advanceTo(j + 2);
  return St::Ok;
}

// doctypedecl (XML 1.0 [28]): the external subset is not loaded.
St XMLDocumentParser::Impl::parseDoctype(size_t i) {
  size_t j = i + 9;
  auto spaces = [&]() {
    while (j < buf.size() && isXMLWhitespace(buf[j])) ++j;
  };
  // A quoted identifier literal. Public identifiers are restricted to PubidChar (XML 1.0 [13]), system
  // identifiers may not contain '&' or '<'; Chrome reports the first offending character.
  auto literal = [&](U16& out, bool pubid) -> St {
    if (j >= buf.size()) return eofPlain();
    char16_t q = buf[j];
    if (q != '"' && q != '\'') return unexpectedChar(j);
    size_t e = j + 1;
    for (; e < buf.size() && buf[e] != q; ++e) {
      char16_t c = buf[e];
      bool ok = pubid ? (c == 0x20 || c == 0xD || c == 0xA || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                         U16View(u"-'()+,./:=?;!*#@$_%\"").find(c) != U16View::npos)
                      : (c != '&' && c != '<' && c != '>');
      if (!ok) return unexpectedChar(e);
    }
    if (e >= buf.size()) return eofPlain();
    out = buf.substr(j + 1, e - j - 1);
    j = e + 1;
    return St::Ok;
  };
  spaces();
  if (j >= buf.size()) return eofPlain();
  size_t n = 1;
  if (!isNameStartChar(codePointAt(j, &n))) return unexpectedChar(j);
  size_t s0 = j;
  while (j < buf.size()) {
    if (!isNameChar(codePointAt(j, &n))) break;
    j += n;
  }
  U16 name = buf.substr(s0, j - s0);
  if (j >= buf.size()) return eofPlain();
  if (!isXMLWhitespace(buf[j]) && buf[j] != '>') return unexpectedChar(j);
  spaces();
  if (j >= buf.size()) return eofPlain();
  U16 publicId, systemId;
  St st = St::Ok;
  if (buf[j] != '>' && buf[j] != '[') {
    // The keyword (SYSTEM or PUBLIC) is matched character by character; whitespace or a quote ends it.
    const char16_t* keyword = buf[j] == 'S' ? u"SYSTEM" : buf[j] == 'P' ? u"PUBLIC" : nullptr;
    if (!keyword) return unexpectedChar(j);
    for (size_t i = 0; i < 6; ++i, ++j) {
      if (j >= buf.size()) return eofPlain();
      if (buf[j] != keyword[i]) return unexpectedChar(j);
    }
    if (j >= buf.size()) return eofPlain();
    if (!isXMLWhitespace(buf[j]) && buf[j] != '"' && buf[j] != '\'') return unexpectedChar(j);
    spaces();
    if ((st = literal(keyword[0] == 'S' ? systemId : publicId, keyword[0] == 'P')) != St::Ok) return st;
    if (keyword[0] == 'P') {
      spaces();
      if ((st = literal(systemId, false)) != St::Ok) return st;
    }
  }
  spaces();
  if (j >= buf.size()) return eofPlain();
  // The XHTML entity set first (its names win over later declarations), then the internal subset,
  // which ends at its own ']'.
  for (const char16_t* id : kXHTMLPublicIds)
    if (publicId == id) xhtmlEntities = true;
  if (buf[j] == '[') {
    SubsetParser parser(*this, buf, j + 1, true, 0);
    st = parser.run();
    if (st != St::Ok) return st;
    j = parser.closeIndex() + 1;
    spaces();
    if (j >= buf.size()) return eofPlain();
  }
  if (buf[j] != '>') return unexpectedChar(j);
  flushText();
  container->appendChildInternal(
      dom::DocumentType::create(*doc, String(StringView(name.data(), name.size())), String(StringView(publicId.data(), publicId.size())),
                                String(StringView(systemId.data(), systemId.size()))),
      true);
  seenDoctype = true;
  advanceTo(j + 1);
  return St::Ok;
}

}  // namespace web::html
