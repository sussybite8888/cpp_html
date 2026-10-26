// html5lib-tests serializer suite (tests/data/html5lib-tests/serializer/*.test) against the DOM serializer.
//
//   html5lib_serializer_runner <dir> [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr]
//
// The suite serializes token streams with the html5lib serializer and its options. The engine serializes DOM
// trees (HTML §13.3), so each test is replayed as follows:
//   * the tokens build a tree (StartTag pushes, EndTag pops, EmptyTag and void StartTags append without pushing,
//     Characters become text, Doctype a document type node); elements still open at the end are closed, and the
//     closing tags are appended to every expected string, because a DOM serialization always writes them;
//   * the tree is serialized with serializeFragment();
//   * every expected string ("expected" and "xhtml" alternatives) is canonicalized before the comparison, because
//     attribute quoting, minimized boolean attributes (disabled -> disabled=""), the single-quote option and the
//     trailing solidus on void elements are style choices of the html5lib serializer, not DOM-visible
//     differences: attributes become name="value" with & " < > and no-break space escaped, "<br />" becomes "<br>".
// Skipped, with the reason counted in the report (the documented skip list):
//   * optionaltags.test (all 181 tests): omit_optional_tags (the suite's default) leaves out start and end tags;
//     a DOM serialization writes every tag, and the suite's token streams (an end tag without its start tag, a
//     start tag with no end) do not describe a tree. The token streams that are trees are covered by core.test.
//   * whitespace.test: strip_whitespace collapses whitespace in text; no DOM serialization does.
//   * injectmeta.test: inject_meta_charset adds a <meta charset>; not part of serialization.
//   * escape_rcdata (options.test): escapes the text of script and style; HTML serialization writes raw text
//     elements verbatim (HTML §13.3.1), which is what the DOM serializer does.
//   * doctype identifiers: HTML serialization of a doctype writes only "<!DOCTYPE name>" (HTML §13.3.1).
//   * a stream that is not a tree (an end tag with no open start tag).
// Prints "serializer: <pass>/<run> (<pct>%)" and the skip counts; exits 1 below the floor ("serializer" key of
// --min-pass-file, tests/conformance/html5lib_serializer/threshold.txt) or --min-pass.
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "base/utf.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "framework/threshold.h"
#include "html/serializer.h"

using namespace web;

namespace {

bool isVoid(const std::string& n) {
  static const char* kVoid[] = {"area", "base", "basefont", "bgsound", "br", "col", "embed", "frame", "hr", "img", "input", "keygen", "link", "meta", "param", "source", "track", "wbr"};
  for (const char* v : kVoid)
    if (n == v) return true;
  return false;
}

String u(const std::string& s) { return String::fromUtf8(s); }
AtomicString atom(const JsonValue& v) { return v.isString() ? AtomicString(u(v.asString())) : AtomicString::null(); }

// Decodes the character references that html5lib's serializer writes in attribute values.
std::u16string decodeAttr(const std::u16string& v) {
  static const std::pair<const char16_t*, char16_t> kRefs[] = {{u"&amp;", u'&'}, {u"&quot;", u'"'}, {u"&#39;", u'\''}, {u"&lt;", u'<'}, {u"&gt;", u'>'}, {u"&nbsp;", 0xA0}};
  std::u16string out;
  for (size_t i = 0; i < v.size();) {
    bool done = false;
    if (v[i] == '&')
      for (const auto& r : kRefs) {
        size_t n = std::char_traits<char16_t>::length(r.first);
        if (v.compare(i, n, r.first) == 0) {
          out += r.second;
          i += n;
          done = true;
          break;
        }
      }
    if (!done) out += v[i++];
  }
  return out;
}

bool isSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

// Canonical form of an expected serialization: attributes as name="value", no trailing solidus.
std::u16string canonicalize(const std::u16string& s) {
  std::u16string out;
  size_t i = 0;
  while (i < s.size()) {
    if (s[i] != '<' || i + 1 >= s.size() || !((s[i + 1] >= 'a' && s[i + 1] <= 'z') || (s[i + 1] >= 'A' && s[i + 1] <= 'Z'))) {
      out += s[i++];
      continue;
    }
    size_t j = i + 1;
    while (j < s.size() && !isSpace(s[j]) && s[j] != '>' && s[j] != '/') ++j;
    out += s.substr(i, j - i);
    while (j < s.size()) {
      while (j < s.size() && (isSpace(s[j]) || s[j] == '/')) ++j;
      if (j >= s.size()) break;
      if (s[j] == '>') {
        out += u'>';
        ++j;
        break;
      }
      size_t ns = j;
      while (j < s.size() && !isSpace(s[j]) && s[j] != '=' && s[j] != '>') ++j;
      std::u16string name = s.substr(ns, j - ns), value;
      size_t k = j;
      while (k < s.size() && isSpace(s[k])) ++k;
      if (k < s.size() && s[k] == '=') {
        ++k;
        while (k < s.size() && isSpace(s[k])) ++k;
        if (k < s.size() && (s[k] == '"' || s[k] == '\'')) {
          char16_t q = s[k++];
          size_t e = s.find(q, k);
          if (e == std::u16string::npos) e = s.size();
          value = s.substr(k, e - k);
          j = e < s.size() ? e + 1 : e;
        } else {
          size_t e = k;
          while (e < s.size() && !isSpace(s[e]) && s[e] != '>') ++e;
          value = s.substr(k, e - k);
          j = e;
        }
      }
      out += u' ';
      out += name;
      out += u"=\"";
      out += html::escapeString(decodeAttr(value), true).view();
      out += u'"';
    }
    i = j;
  }
  return out;
}

struct Built {
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  RefPtr<dom::DocumentFragment> root;
  std::vector<RefPtr<dom::Element>> open;
  bool ok = true;
  const char* skip = nullptr;
  std::u16string closers;
};

dom::ContainerNode& current(Built& b) { return b.open.empty() ? static_cast<dom::ContainerNode&>(*b.root) : static_cast<dom::ContainerNode&>(*b.open.back()); }

void applyAttrs(dom::Element& el, const JsonValue& attrs, ExceptionState& es) {
  if (!attrs.isArray()) return;  // an empty dict
  for (const JsonValue& a : attrs.asArray()) el.setAttributeNS(atom(a.get("namespace")), AtomicString(u(a.get("name").asString())), AtomicString(u(a.get("value").asString())), es);
}

Built build(const JsonValue& input) {
  Built b;
  ExceptionState es;
  b.root = b.doc->createDocumentFragment();
  for (const JsonValue& tok : input.asArray()) {
    const std::string& type = tok[0].asString();
    if (type == "StartTag" || type == "EmptyTag") {
      bool empty = type == "EmptyTag";
      std::string ns = empty ? "http://www.w3.org/1999/xhtml" : tok[1].asString();
      const std::string& name = tok[empty ? 1 : 2].asString();
      RefPtr<dom::Element> el = b.doc->createElementNS(AtomicString(u(ns)), AtomicString(u(name)), es);
      applyAttrs(*el, tok[empty ? 2 : 3], es);
      current(b).appendChild(el, es);
      if (!empty && !(ns == "http://www.w3.org/1999/xhtml" && isVoid(name))) b.open.push_back(el);
    } else if (type == "EndTag") {
      const std::string& name = tok[2].asString();
      if (isVoid(name)) continue;  // the suite writes </br> for void end tags only in omission tests
      if (b.open.empty() || b.open.back()->localName().toUtf8() != name) {
        b.ok = false;
        b.skip = "stream is not a tree";
        return b;
      }
      b.open.pop_back();
    } else if (type == "Characters" || type == "SpaceCharacters") {
      current(b).appendChild(b.doc->createTextNode(u(tok[1].asString())), es);
    } else if (type == "Comment") {
      current(b).appendChild(b.doc->createComment(u(tok[1].asString())), es);
    } else if (type == "Doctype") {
      if (tok.size() > 2 && (!tok[2].isString() || !tok[2].asString().empty() || (tok.size() > 3 && !tok[3].asString().empty()))) {
        b.ok = false;
        b.skip = "doctype identifiers";
        return b;
      }
      current(b).appendChildInternal(dom::DocumentType::create(*b.doc, u(tok[1].asString()), String(), String()));
    } else {
      b.ok = false;
      b.skip = "unknown token";
      return b;
    }
  }
  for (size_t i = b.open.size(); i-- > 0;) {
    b.closers += u"</";
    b.closers += b.open[i]->localName().view();
    b.closers += u'>';
  }
  return b;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: html5lib_serializer_runner <dir> [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr]\n");
    return 2;
  }
  std::string dir = argv[1], minPassFile, filter;
  double minPass = -1;
  bool verbose = false;
  for (int i = 2; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--min-pass") && i + 1 < argc) minPass = std::atof(argv[++i]);
    else if (!std::strcmp(argv[i], "--min-pass-file") && i + 1 < argc) minPassFile = argv[++i];
    else if (!std::strcmp(argv[i], "--verbose")) verbose = true;
    else if (!std::strcmp(argv[i], "--filter") && i + 1 < argc) filter = argv[++i];
    else {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  if (!minPassFile.empty()) {
    auto floor = testing::readThreshold(minPassFile, "serializer");
    if (!floor) {
      std::fprintf(stderr, "%s: no \"serializer >= N\" line\n", minPassFile.c_str());
      return 2;
    }
    if (*floor > minPass) minPass = *floor;
  }
  static const char* kFiles[] = {"core.test", "options.test", "optionaltags.test", "whitespace.test", "injectmeta.test"};
  int run = 0, pass = 0;
  std::map<std::string, int> skipped;
  for (const char* file : kFiles) {
    auto text = readTextFile(dir + "/" + file);
    auto json = text ? JsonValue::parse(*text) : std::nullopt;
    if (!json || !json->get("tests").isArray()) {
      std::fprintf(stderr, "cannot read %s/%s\n", dir.c_str(), file);
      return 2;
    }
    std::string f = file;
    for (const JsonValue& test : json->get("tests").asArray()) {
      std::string desc = f + ": " + test.get("description").asString();
      if (!filter.empty() && desc.find(filter) == std::string::npos) continue;
      const char* skip = f == "optionaltags.test" ? "optionaltags.test (omit_optional_tags)" : f == "whitespace.test" ? "whitespace.test (strip_whitespace)" : f == "injectmeta.test" ? "injectmeta.test (inject_meta_charset)" : nullptr;
      if (!skip && test.get("options").has("escape_rcdata")) skip = "escape_rcdata (options.test)";
      Built b;
      if (!skip) {
        b = build(test.get("input"));
        if (!b.ok) skip = b.skip;
      }
      if (skip) {
        ++skipped[skip];
        continue;
      }
      ++run;
      String got = html::serializeFragment(*b.root);
      std::vector<std::u16string> candidates;
      for (const char* key : {"expected", "xhtml"})
        if (test.get(key).isArray())
          for (const JsonValue& e : test.get(key).asArray()) candidates.push_back(canonicalize(utf8ToUtf16(e.asString())) + b.closers);
      bool ok = false;
      for (const auto& c : candidates) ok |= std::u16string(got.view()) == c;
      pass += ok;
      if (!ok && verbose) {
        std::printf("FAIL %s\n  got  %s\n", desc.c_str(), got.toUtf8().c_str());
        for (const auto& c : candidates) std::printf("  want %s\n", utf16ToUtf8(c).c_str());
      }
    }
  }
  double pct = run ? 100.0 * pass / run : 0;
  std::printf("serializer: %d/%d (%.2f%%)\n", pass, run, pct);
  for (const auto& [why, n] : skipped) std::printf("  skipped %3d: %s\n", n, why.c_str());
  if (run == 0) return 1;
  if (pct < minPass) {
    std::printf("below the floor of %.2f%%\n", minPass);
    return 1;
  }
  return 0;
}
