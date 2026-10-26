// The insertion modes of HTML tree construction (HTML §13.2.6.4.1 -
// §13.2.6.4.23), as Chrome 156 ships them (current standard: the
// customizable-select parser changes, processing instruction tokens).
#include "base/string_utils.h"
#include "dom/document_type.h"
#include "generated/dom/attribute_names.h"
#include "html/parser/html_parser.h"
#include "html/parser/parser_hooks.h"
#include "html/parser/template_content.h"
#include "html/parser/tree_builder_impl.h"

namespace web::html {

using namespace html_names;
using Type = Token::Type;

namespace {

size_t leadingWhitespace(std::u16string_view s) {
  size_t i = 0;
  while (i < s.size() && isASCIIWhitespaceChar(s[i])) ++i;
  return i;
}

bool isOneOf(const AtomicString& n, std::initializer_list<const AtomicString*> names) {
  for (const AtomicString* x : names)
    if (n == *x) return true;
  return false;
}

// §13.2.6.4.1 quirks-mode DOCTYPE public identifier prefixes.
constexpr const char* kQuirksPublicPrefixes[] = {
    "+//silmaril//dtd html pro v0r11 19970101//", "-//as//dtd html 3.0 aswedit + extensions//",
    "-//advasoft ltd//dtd html 3.0 aswedit + extensions//", "-//ietf//dtd html 2.0 level 1//", "-//ietf//dtd html 2.0 level 2//",
    "-//ietf//dtd html 2.0 strict level 1//", "-//ietf//dtd html 2.0 strict level 2//", "-//ietf//dtd html 2.0 strict//",
    "-//ietf//dtd html 2.0//", "-//ietf//dtd html 2.1e//", "-//ietf//dtd html 3.0//", "-//ietf//dtd html 3.2 final//",
    "-//ietf//dtd html 3.2//", "-//ietf//dtd html 3//", "-//ietf//dtd html level 0//", "-//ietf//dtd html level 1//",
    "-//ietf//dtd html level 2//", "-//ietf//dtd html level 3//", "-//ietf//dtd html strict level 0//",
    "-//ietf//dtd html strict level 1//", "-//ietf//dtd html strict level 2//", "-//ietf//dtd html strict level 3//",
    "-//ietf//dtd html strict//", "-//ietf//dtd html//", "-//metrius//dtd metrius presentational//",
    "-//microsoft//dtd internet explorer 2.0 html strict//", "-//microsoft//dtd internet explorer 2.0 html//",
    "-//microsoft//dtd internet explorer 2.0 tables//", "-//microsoft//dtd internet explorer 3.0 html strict//",
    "-//microsoft//dtd internet explorer 3.0 html//", "-//microsoft//dtd internet explorer 3.0 tables//",
    "-//netscape comm. corp.//dtd html//", "-//netscape comm. corp.//dtd strict html//", "-//o'reilly and associates//dtd html 2.0//",
    "-//o'reilly and associates//dtd html extended 1.0//", "-//o'reilly and associates//dtd html extended relaxed 1.0//",
    "-//sq//dtd html 2.0 hotmetal + extensions//",
    "-//softquad software//dtd hotmetal pro 6.0::19990601::extensions to html 4.0//",
    "-//softquad//dtd hotmetal pro 4.0::19971010::extensions to html 4.0//", "-//spyglass//dtd html 2.0 extended//",
    "-//sun microsystems corp.//dtd hotjava html//", "-//sun microsystems corp.//dtd hotjava strict html//",
    "-//w3c//dtd html 3 1995-03-24//", "-//w3c//dtd html 3.2 draft//", "-//w3c//dtd html 3.2 final//", "-//w3c//dtd html 3.2//",
    "-//w3c//dtd html 3.2s draft//", "-//w3c//dtd html 4.0 frameset//", "-//w3c//dtd html 4.0 transitional//",
    "-//w3c//dtd html experimental 19960712//", "-//w3c//dtd html experimental 970421//", "-//w3c//dtd w3 html//",
    "-//w3o//dtd w3 html 3.0//", "-//webtechs//dtd mozilla html 2.0//", "-//webtechs//dtd mozilla html//"};

bool startsWithLower(const String& s, const char* lowerPrefix) { return s.startsWithIgnoringASCIICase(String(lowerPrefix).view()); }
bool equalsLower(const String& s, const char* lower) { return s.equalsIgnoringASCIICase(String(lower).view()); }

dom::DocumentMode modeForDoctype(const Token& t) {
  const String& pub = t.publicId;
  const String& sys = t.systemId;
  if (t.forceQuirks || t.name != "html") return dom::DocumentMode::Quirks;
  if (!t.publicIdMissing) {
    if (equalsLower(pub, "-//w3o//dtd w3 html strict 3.0//en//") || equalsLower(pub, "-/w3c/dtd html 4.0 transitional/en") ||
        equalsLower(pub, "html"))
      return dom::DocumentMode::Quirks;
    for (const char* prefix : kQuirksPublicPrefixes)
      if (startsWithLower(pub, prefix)) return dom::DocumentMode::Quirks;
    bool html401 = startsWithLower(pub, "-//w3c//dtd html 4.01 frameset//") || startsWithLower(pub, "-//w3c//dtd html 4.01 transitional//");
    if (t.systemIdMissing && html401) return dom::DocumentMode::Quirks;
    if (startsWithLower(pub, "-//w3c//dtd xhtml 1.0 frameset//") || startsWithLower(pub, "-//w3c//dtd xhtml 1.0 transitional//"))
      return dom::DocumentMode::LimitedQuirks;
    if (!t.systemIdMissing && html401) return dom::DocumentMode::LimitedQuirks;
  }
  if (!t.systemIdMissing && equalsLower(sys, "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd")) return dom::DocumentMode::Quirks;
  return dom::DocumentMode::NoQuirks;
}

}  // namespace

// --- dispatch helpers ---------------------------------------------------------------------------

void TreeBuilder::Impl::processToken(Token& t) { processUsing(b.mode_, t); }

void TreeBuilder::Impl::processUsing(InsertionMode m, Token& t) {
  if (t.type == Type::Character) {
    // "Process the token using the rules for ..." with a character run.
    std::u16string_view text = t.characters.view();
    while (!text.empty()) {
      size_t n = charactersInMode(m, text, t.hasNull);
      if (n == 0) {
        // The rules switched mode; continue through the dispatcher.
        processCharacters(text, t.hasNull);
        return;
      }
      text.remove_prefix(n);
    }
    return;
  }
  switch (m) {
    case InsertionMode::Initial: return initialMode(t);
    case InsertionMode::BeforeHtml: return beforeHtmlMode(t);
    case InsertionMode::BeforeHead: return beforeHeadMode(t);
    case InsertionMode::InHead: return inHeadMode(t);
    case InsertionMode::InHeadNoscript: return inHeadNoscriptMode(t);
    case InsertionMode::AfterHead: return afterHeadMode(t);
    case InsertionMode::InBody:
    case InsertionMode::InSelect:
    case InsertionMode::InSelectInTable: return inBodyMode(t);
    case InsertionMode::Text: return textMode(t);
    case InsertionMode::InTable: return inTableMode(t);
    case InsertionMode::InTableText: return inTableTextMode(t);
    case InsertionMode::InCaption: return inCaptionMode(t);
    case InsertionMode::InColumnGroup: return inColumnGroupMode(t);
    case InsertionMode::InTableBody: return inTableBodyMode(t);
    case InsertionMode::InRow: return inRowMode(t);
    case InsertionMode::InCell: return inCellMode(t);
    case InsertionMode::InTemplate: return inTemplateMode(t);
    case InsertionMode::AfterBody: return afterBodyMode(t);
    case InsertionMode::InFrameset: return inFramesetMode(t);
    case InsertionMode::AfterFrameset: return afterFramesetMode(t);
    case InsertionMode::AfterAfterBody: return afterAfterBodyMode(t);
    case InsertionMode::AfterAfterFrameset: return afterAfterFramesetMode(t);
  }
}

namespace {
// "Reprocess the token": back through the tree construction dispatcher.
}  // namespace

#define REPROCESS(t)                                  \
  do {                                                \
    if (processInForeignContentNow(t))                \
      foreignContent(t);                              \
    else                                              \
      processToken(t);                                \
  } while (0)

void TreeBuilder::Impl::stopParsing() { b.finished_ = true; }

// --- characters per insertion mode ----------------------------------------------------------------

size_t TreeBuilder::Impl::charactersInBody(std::u16string_view text, bool nul) {
  if (nul) {
    error("unexpected-null-character");
    return text.size();
  }
  reconstructFormatting();
  insertCharacters(text);
  if (framesetOk)
    for (char16_t c : text)
      if (!isASCIIWhitespaceChar(c)) {
        framesetOk = false;
        break;
      }
  return text.size();
}

size_t TreeBuilder::Impl::charactersInMode(InsertionMode m, std::u16string_view text, bool nul) {
  size_t ws = nul ? 0 : leadingWhitespace(text);
  switch (m) {
    case InsertionMode::Initial:  // §13.2.6.4.1
      if (ws) return ws;
      if (!opts.isSrcdoc) {
        error("expected-doctype-but-got-chars");
        doc.setMode(dom::DocumentMode::Quirks);
      }
      setMode(InsertionMode::BeforeHtml);
      return 0;
    case InsertionMode::BeforeHtml: {  // §13.2.6.4.2
      if (ws) return ws;
      Token t;
      t.type = Type::StartTag;
      t.name = kHtml.string();
      RefPtr<dom::Element> html = createElementForToken(t, kHtml, ns_names::kHTML, {}, &doc);
      insertNodeAt(InsertionLocation{&doc}, html, false);
      pushElement(html, nullptr);
      setMode(InsertionMode::BeforeHead);
      return 0;
    }
    case InsertionMode::BeforeHead:  // §13.2.6.4.3
      if (ws) return ws;
      headElement = insertHTMLElementNamed(kHead);
      setMode(InsertionMode::InHead);
      return 0;
    case InsertionMode::InHead:  // §13.2.6.4.4
      if (ws) {
        insertCharacters(text.substr(0, ws));
        return ws;
      }
      popCurrent();
      setMode(InsertionMode::AfterHead);
      return 0;
    case InsertionMode::InHeadNoscript:  // §13.2.6.4.5
      if (ws) {
        insertCharacters(text.substr(0, ws));
        return ws;
      }
      error("unexpected-char-in-noscript");
      popCurrent();
      setMode(InsertionMode::InHead);
      return 0;
    case InsertionMode::AfterHead:  // §13.2.6.4.6
      if (ws) {
        insertCharacters(text.substr(0, ws));
        return ws;
      }
      insertHTMLElementNamed(kBody);
      setMode(InsertionMode::InBody);
      return 0;
    case InsertionMode::InBody:
    case InsertionMode::InSelect:
    case InsertionMode::InSelectInTable:
    case InsertionMode::InCaption:
    case InsertionMode::InCell:
    case InsertionMode::InTemplate:
      return charactersInBody(text, nul);
    case InsertionMode::Text:  // §13.2.6.4.8
      if (nul) {
        insertCharacters(std::u16string(text.size(), 0xFFFD));
        return text.size();
      }
      insertCharacters(text);
      return text.size();
    case InsertionMode::InTable:
    case InsertionMode::InTableBody:
    case InsertionMode::InRow:  // §13.2.6.4.9 character tokens
      if (!stack.empty() && isOneOf(stack.top().isHTML() ? stack.top().name : AtomicString::null(),
                                     {&kTable, &kTbody, &kTemplate, &kTfoot, &kThead, &kTr})) {
        pendingTableText.clear();
        pendingTableNonSpace = false;
        originalMode = b.mode_;
        setMode(InsertionMode::InTableText);
        return 0;
      } else {
        error("unexpected-char-in-table");
        fosterParenting = true;
        size_t n = charactersInBody(text, nul);
        fosterParenting = false;
        return n;
      }
    case InsertionMode::InTableText:  // §13.2.6.4.10
      if (nul) {
        error("unexpected-null-character");
        return text.size();
      }
      pendingTableText.append(text);
      if (ws != text.size()) pendingTableNonSpace = true;
      return text.size();
    case InsertionMode::InColumnGroup:  // §13.2.6.4.12
      if (ws) {
        insertCharacters(text.substr(0, ws));
        return ws;
      }
      if (!currentIs(kColgroup)) {
        error("unexpected-char-in-colgroup");
        return 1;
      }
      popCurrent();
      setMode(InsertionMode::InTable);
      return 0;
    case InsertionMode::AfterBody:        // §13.2.6.4.19
    case InsertionMode::AfterAfterBody:  // §13.2.6.4.22
      if (ws) return charactersInBody(text.substr(0, ws), false);
      error("unexpected-char-after-body");
      setMode(InsertionMode::InBody);
      return 0;
    case InsertionMode::InFrameset:          // §13.2.6.4.20
    case InsertionMode::AfterFrameset:       // §13.2.6.4.21
    case InsertionMode::AfterAfterFrameset:  // §13.2.6.4.23
      if (ws) {
        if (m == InsertionMode::AfterAfterFrameset)
          charactersInBody(text.substr(0, ws), false);
        else
          insertCharacters(text.substr(0, ws));
        return ws;
      }
      error("unexpected-char-in-frameset");
      return 1;
  }
  return text.size();
}

void TreeBuilder::Impl::flushPendingTableText() {
  if (pendingTableText.empty()) return;
  std::u16string text;
  text.swap(pendingTableText);
  if (pendingTableNonSpace) {
    // "Reprocess the character tokens ... using the rules given in the
    // 'anything else' entry in the 'in table' insertion mode."
    error("unexpected-char-in-table");
    fosterParenting = true;
    charactersInBody(text, false);
    fosterParenting = false;
  } else {
    insertCharacters(text);
  }
  pendingTableNonSpace = false;
}

// --- §13.2.6.4.1 the "initial" insertion mode ------------------------------------------------------

void TreeBuilder::Impl::initialMode(Token& t) {
  switch (t.type) {
    case Type::Comment:
      insertComment(t, &doc);
      return;
    case Type::ProcessingInstruction:
      insertProcessingInstruction(t, &doc);
      return;
    case Type::DOCTYPE: {
      if (t.name != "html" || !t.publicIdMissing || (!t.systemIdMissing && t.systemId != "about:legacy-compat")) error("bad-doctype");
      RefPtr<dom::DocumentType> doctype =
          dom::DocumentType::create(doc, t.name.isNull() ? String::emptyString() : t.name, t.publicId.isNull() ? String::emptyString() : t.publicId,
                                    t.systemId.isNull() ? String::emptyString() : t.systemId);
      insertNodeAt(InsertionLocation{&doc}, doctype, false);
      if (!opts.isSrcdoc) doc.setMode(modeForDoctype(t));
      setMode(InsertionMode::BeforeHtml);
      return;
    }
    default:
      if (!opts.isSrcdoc) {
        error("expected-doctype-but-got-other");
        doc.setMode(dom::DocumentMode::Quirks);
      }
      setMode(InsertionMode::BeforeHtml);
      REPROCESS(t);
      return;
  }
}

// --- §13.2.6.4.2 "before html" ---------------------------------------------------------------------

void TreeBuilder::Impl::beforeHtmlMode(Token& t) {
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::Comment) return insertComment(t, &doc);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t, &doc);
  if (t.type == Type::StartTag && t.name == "html") {
    RefPtr<dom::Element> html = createElementForToken(t, kHtml, ns_names::kHTML, htmlAttributes(t), &doc);
    insertNodeAt(InsertionLocation{&doc}, html, false);
    pushElement(html, &t);
    setMode(InsertionMode::BeforeHead);
    return;
  }
  if (t.type == Type::EndTag) {
    AtomicString name(t.name);
    if (!isOneOf(name, {&kHead, &kBody, &kHtml, &kBr})) return error("unexpected-end-tag-before-html");
  }
  Token html;
  html.type = Type::StartTag;
  html.name = kHtml.string();
  RefPtr<dom::Element> element = createElementForToken(html, kHtml, ns_names::kHTML, {}, &doc);
  insertNodeAt(InsertionLocation{&doc}, element, false);
  pushElement(element, nullptr);
  setMode(InsertionMode::BeforeHead);
  REPROCESS(t);
}

// --- §13.2.6.4.3 "before head" ---------------------------------------------------------------------

void TreeBuilder::Impl::beforeHeadMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::StartTag) {
    AtomicString name(t.name);
    if (name == kHtml) return processUsing(InsertionMode::InBody, t);
    if (name == kHead) {
      headElement = insertHTMLElement(t);
      setMode(InsertionMode::InHead);
      return;
    }
  } else if (t.type == Type::EndTag) {
    AtomicString name(t.name);
    if (!isOneOf(name, {&kHead, &kBody, &kHtml, &kBr})) return error("end-tag-after-implied-root");
  }
  headElement = insertHTMLElementNamed(kHead);
  setMode(InsertionMode::InHead);
  REPROCESS(t);
}

// --- §13.2.6.4.4 "in head" ---------------------------------------------------------------------------

void TreeBuilder::Impl::genericTextElement(Token& t, TokenizerState state) {
  insertHTMLElement(t);
  b.tokenizer_->setState(state);
  originalMode = b.mode_;
  setMode(InsertionMode::Text);
}

// §13.2.6.4.4 "in head", start tag "meta" steps 1-2: a charset attribute
// that names an encoding, otherwise an http-equiv=content-type pragma.
void TreeBuilder::Impl::encodingFromMeta(dom::Element& meta) {
  if (!opts.client) return;
  const AtomicString& charset = meta.getAttribute(dom::QualifiedName::attribute(attr_names::kCharset));
  if (!charset.isNull()) {
    if (auto enc = encoding::encodingForLabel(charset.view())) {
      opts.client->encodingDeclared(*enc);
      return;
    }
  }
  const AtomicString& equiv = meta.getAttribute(dom::QualifiedName::attribute(attr_names::kHttpEquiv));
  const AtomicString& content = meta.getAttribute(dom::QualifiedName::attribute(attr_names::kContent));
  if (!equiv.isNull() && equiv.equalsIgnoringASCIICase(u"content-type") && !content.isNull()) {
    if (auto enc = extractEncodingFromMetaContent(content.view())) opts.client->encodingDeclared(*enc);
  }
}

void TreeBuilder::Impl::templateStartTag(Token& t) {
  // §13.2.6.4.4 "a start tag whose tag name is template", with declarative
  // shadow roots.
  insertMarker();
  framesetOk = false;
  setMode(InsertionMode::InTemplate);
  templateModes.push_back(InsertionMode::InTemplate);
  const String* modeAttr = t.attribute(u"shadowrootmode");
  bool open = modeAttr && modeAttr->equalsIgnoringASCIICase(u"open");
  bool closed = modeAttr && modeAttr->equalsIgnoringASCIICase(u"closed");
  RefPtr<dom::Element> host = stack.top().element;
  bool hostIsRoot = stack.size() == 1;
  // Deliberate deviation (robustness): past Blink's depth limit no
  // declarative shadow root is attached. Blink attaches one at any depth
  // (a DSD template has no parent, so its AttachLater limit never applies),
  // which lets hostile nesting build an unbounded shadow-including tree; as
  // an ordinary template the depth limit bounds it.
  bool tooDeep = stack.size() > kMaximumDOMTreeDepth;
  if (!(open || closed) || !opts.allowDeclarativeShadowRoots || hostIsRoot || tooDeep) {
    insertHTMLElement(t);
    return;
  }
  InsertionLocation location = appropriatePlace();
  RefPtr<dom::Element> templateElement = createElementForToken(t, kTemplate, ns_names::kHTML, htmlAttributes(t), location.parent);
  location = appropriatePlace();
  pushElement(templateElement, &t);
  if (host->authorShadowRoot()) {
    insertElementAt(location, *templateElement);
    return;
  }
  dom::ShadowRootInit init;
  init.mode = open ? dom::ShadowRootMode::Open : dom::ShadowRootMode::Closed;
  init.delegatesFocus = t.attribute(u"shadowrootdelegatesfocus") != nullptr;
  init.serializable = t.attribute(u"shadowrootserializable") != nullptr;
  init.clonable = t.attribute(u"shadowrootclonable") != nullptr;
  const String* slotAssignment = t.attribute(u"shadowrootslotassignment");
  init.slotAssignment = slotAssignment && slotAssignment->equalsIgnoringASCIICase(u"manual") ? dom::SlotAssignmentMode::Manual
                                                                                             : dom::SlotAssignmentMode::Named;
  ExceptionState es;
  RefPtr<dom::ShadowRoot> shadow = host->attachShadow(init, es);
  if (es.hadException() || !shadow) {
    insertElementAt(location, *templateElement);
    return;
  }
  shadow->setIsDeclarative(true);
  stack.top().contents = shadow.get();
}

void TreeBuilder::Impl::templateEndTag(Token&) {
  if (!hasTemplateOnStack()) return error("unexpected-end-tag");
  generateAllImpliedEndTagsThoroughly();
  if (!currentIs(kTemplate)) error("end-tag-too-early");
  popUntilHTML(kTemplate);
  clearFormattingToLastMarker();
  if (!templateModes.empty()) templateModes.pop_back();
  resetInsertionModeAppropriately();
}

void TreeBuilder::Impl::inHeadMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::StartTag) {
    AtomicString name(t.name);
    if (name == kHtml) return processUsing(InsertionMode::InBody, t);
    if (isOneOf(name, {&kBase, &kBasefont, &kBgsound, &kLink})) {
      insertHTMLElement(t);
      popCurrent();
      t.selfClosingAcknowledged = true;
      return;
    }
    if (name == kMeta) {
      RefPtr<dom::Element> meta = insertHTMLElement(t);
      popCurrent();
      t.selfClosingAcknowledged = true;
      encodingFromMeta(*meta);
      return;
    }
    if (name == kTitle) return genericTextElement(t, TokenizerState::RCDATA);
    if ((name == kNoscript && opts.scriptingEnabled) || name == kNoframes || name == kStyle)
      return genericTextElement(t, TokenizerState::RAWTEXT);
    if (name == kNoscript) {
      insertHTMLElement(t);
      setMode(InsertionMode::InHeadNoscript);
      return;
    }
    if (name == kScript) {
      InsertionLocation location = appropriatePlace();
      RefPtr<dom::Element> script = createElementForToken(t, kScript, ns_names::kHTML, htmlAttributes(t), location.parent);
      location = appropriatePlace();
      insertElementAt(location, *script);
      pushElement(script, &t);
      b.tokenizer_->setState(TokenizerState::ScriptData);
      originalMode = b.mode_;
      setMode(InsertionMode::Text);
      return;
    }
    if (name == kTemplate) return templateStartTag(t);
    if (name == kHead) return error("unexpected-start-tag");
  } else if (t.type == Type::EndTag) {
    AtomicString name(t.name);
    if (name == kHead) {
      popCurrent();
      setMode(InsertionMode::AfterHead);
      return;
    }
    if (name == kTemplate) return templateEndTag(t);
    if (!isOneOf(name, {&kBody, &kHtml, &kBr})) return error("unexpected-end-tag");
  }
  // Anything else.
  popCurrent();
  setMode(InsertionMode::AfterHead);
  REPROCESS(t);
}

// --- §13.2.6.4.5 "in head noscript" ----------------------------------------------------------------

void TreeBuilder::Impl::inHeadNoscriptMode(Token& t) {
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::Comment || t.type == Type::ProcessingInstruction) return processUsing(InsertionMode::InHead, t);
  if (t.type == Type::StartTag) {
    AtomicString name(t.name);
    if (name == kHtml) return processUsing(InsertionMode::InBody, t);
    if (isOneOf(name, {&kBasefont, &kBgsound, &kLink, &kMeta, &kNoframes, &kStyle})) return processUsing(InsertionMode::InHead, t);
    if (name == kHead || name == kNoscript) return error("unexpected-start-tag");
  } else if (t.type == Type::EndTag) {
    AtomicString name(t.name);
    if (name == kNoscript) {
      popCurrent();
      setMode(InsertionMode::InHead);
      return;
    }
    if (name != kBr) return error("unexpected-end-tag");
  }
  error("unexpected-token-in-noscript");
  popCurrent();
  setMode(InsertionMode::InHead);
  REPROCESS(t);
}

// --- §13.2.6.4.6 "after head" ----------------------------------------------------------------------

void TreeBuilder::Impl::afterHeadMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::StartTag) {
    AtomicString name(t.name);
    if (name == kHtml) return processUsing(InsertionMode::InBody, t);
    if (name == kBody) {
      insertHTMLElement(t);
      framesetOk = false;
      setMode(InsertionMode::InBody);
      return;
    }
    if (name == kFrameset) {
      insertHTMLElement(t);
      setMode(InsertionMode::InFrameset);
      return;
    }
    if (isOneOf(name, {&kBase, &kBasefont, &kBgsound, &kLink, &kMeta, &kNoframes, &kScript, &kStyle, &kTemplate, &kTitle})) {
      error("unexpected-start-tag-out-of-my-head");
      RefPtr<dom::Element> head = headElement;
      if (!head) return processUsing(InsertionMode::InHead, t);
      pushElement(head, nullptr);
      processUsing(InsertionMode::InHead, t);
      removeFromStack(head.get());
      return;
    }
    if (name == kHead) return error("unexpected-start-tag");
  } else if (t.type == Type::EndTag) {
    AtomicString name(t.name);
    if (name == kTemplate) return processUsing(InsertionMode::InHead, t);
    if (!isOneOf(name, {&kBody, &kHtml, &kBr})) return error("unexpected-end-tag");
  }
  insertHTMLElementNamed(kBody);
  setMode(InsertionMode::InBody);
  REPROCESS(t);
}

// --- §13.2.6.4.7 "in body" ---------------------------------------------------------------------------

void TreeBuilder::Impl::inBodyMode(Token& t) {
  switch (t.type) {
    case Type::Comment:
      return insertComment(t);
    case Type::ProcessingInstruction:
      return insertProcessingInstruction(t);
    case Type::DOCTYPE:
      return error("unexpected-doctype");
    case Type::StartTag:
      return inBodyStartTag(t);
    case Type::EndTag:
      return inBodyEndTag(t);
    case Type::EndOfFile:
      if (!templateModes.empty()) return inTemplateMode(t);
      if (opts.reportErrors) {
        for (size_t i = 0; i < stack.size(); ++i) {
          const StackItem& item = stack.at(i);
          if (!item.isHTML() || !isOneOf(item.name, {&kDd, &kDt, &kLi, &kOptgroup, &kOption, &kP, &kRb, &kRp, &kRt, &kRtc, &kTbody,
                                                      &kTd, &kTfoot, &kTh, &kThead, &kTr, &kBody, &kHtml})) {
            error("expected-closing-tag-but-got-eof");
            break;
          }
        }
      }
      return stopParsing();
    default:
      return;
  }
}

void TreeBuilder::Impl::inBodyStartTag(Token& t) {
  AtomicString name(t.name);
  if (name == kHtml) {
    error("non-html-root");
    if (hasTemplateOnStack()) return;
    return mergeAttributes(*stack.at(0).element, t);
  }
  if (isOneOf(name, {&kBase, &kBasefont, &kBgsound, &kLink, &kMeta, &kNoframes, &kScript, &kStyle, &kTemplate, &kTitle}))
    return processUsing(InsertionMode::InHead, t);
  if (name == kBody) {
    error("unexpected-start-tag");
    if (stack.size() == 1 || !stack.at(1).is(kBody) || hasTemplateOnStack()) return;
    framesetOk = false;
    return mergeAttributes(*stack.at(1).element, t);
  }
  if (name == kFrameset) {
    error("unexpected-start-tag");
    if (stack.size() == 1 || !stack.at(1).is(kBody) || !framesetOk) return;
    RefPtr<dom::Element> body = stack.at(1).element;
    if (dom::ContainerNode* parent = body->parentNode()) {
      flushPendingText();
      parent->removeChildInternal(*body, opts.fragment);
    }
    while (stack.size() > 1) popCurrent();
    insertHTMLElement(t);
    setMode(InsertionMode::InFrameset);
    return;
  }
  if (isOneOf(name, {&kAddress, &kArticle, &kAside, &kBlockquote, &kCenter, &kDetails, &kDialog, &kDir, &kDiv, &kDl, &kFieldset,
                     &kFigcaption, &kFigure, &kFooter, &kHeader, &kHgroup, &kMain, &kMenu, &kNav, &kOl, &kP, &kSearch, &kSection,
                     &kSummary, &kUl})) {
    if (stack.inScope(kP, Scope::Button)) closePElement();
    insertHTMLElement(t);
    return;
  }
  if (isOneOf(name, {&kH1, &kH2, &kH3, &kH4, &kH5, &kH6})) {
    if (stack.inScope(kP, Scope::Button)) closePElement();
    if (stack.top().isHTML() && isOneOf(stack.top().name, {&kH1, &kH2, &kH3, &kH4, &kH5, &kH6})) {
      error("unexpected-start-tag");
      popCurrent();
    }
    insertHTMLElement(t);
    return;
  }
  if (name == kPre || name == kListing) {
    if (stack.inScope(kP, Scope::Button)) closePElement();
    insertHTMLElement(t);
    skipNextNewline = true;
    framesetOk = false;
    return;
  }
  if (name == kForm) {
    bool templ = hasTemplateOnStack();
    if (formElement && !templ) return error("unexpected-start-tag");
    if (stack.inScope(kP, Scope::Button)) closePElement();
    dom::Element* form = insertHTMLElement(t);
    if (!templ) formElement = form;
    return;
  }
  if (name == kLi || name == kDd || name == kDt) {
    // The walk stops at the first li (dd/dt) or special element other than
    // address, div and p; li, dd and dt are themselves special.
    framesetOk = false;
    for (int i = static_cast<int>(stack.size()) - 1; i >= 0; --i) {
      const StackItem& node = stack.at(static_cast<size_t>(i));
      bool match = name == kLi ? node.is(kLi) : (node.is(kDd) || node.is(kDt));
      if (match) {
        AtomicString target = node.name;
        generateImpliedEndTags(&target);
        if (!currentIs(target)) error("unexpected-start-tag");
        popUntilHTML(target);
        break;
      }
      if ((node.flags & kSpecial) && !node.is(kAddress) && !node.is(kDiv) && !node.is(kP)) break;
    }
    if (stack.inScope(kP, Scope::Button)) closePElement();
    insertHTMLElement(t);
    return;
  }
  if (name == kPlaintext) {
    if (stack.inScope(kP, Scope::Button)) closePElement();
    insertHTMLElement(t);
    b.tokenizer_->setState(TokenizerState::PLAINTEXT);
    return;
  }
  if (name == kButton) {
    if (stack.inScope(kButton, Scope::Default)) {
      error("unexpected-start-tag");
      generateImpliedEndTags();
      popUntilHTML(kButton);
    }
    reconstructFormatting();
    insertHTMLElement(t);
    framesetOk = false;
    return;
  }
  if (name == kA) {
    for (int i = static_cast<int>(formatting.size()) - 1; i >= 0; --i) {
      const FormattingEntry& e = formatting[static_cast<size_t>(i)];
      if (e.isMarker()) break;
      if (e.name == kA) {
        error("unexpected-start-tag-implies-end-tag");
        RefPtr<dom::Element> a = e.element;
        if (!adoptionAgency(t)) anyOtherEndTagInBody(t);
        int fi = formattingIndexOf(a.get());
        if (fi >= 0) formatting.erase(formatting.begin() + fi);
        removeFromStack(a.get());
        break;
      }
    }
    reconstructFormatting();
    pushFormatting(insertHTMLElement(t), t);
    return;
  }
  if (isOneOf(name, {&kB, &kBig, &kCode, &kEm, &kFont, &kI, &kS, &kSmall, &kStrike, &kStrong, &kTt, &kU})) {
    reconstructFormatting();
    pushFormatting(insertHTMLElement(t), t);
    return;
  }
  if (name == kNobr) {
    reconstructFormatting();
    if (stack.inScope(kNobr, Scope::Default)) {
      error("unexpected-start-tag-implies-end-tag");
      if (!adoptionAgency(t)) anyOtherEndTagInBody(t);
      reconstructFormatting();
    }
    pushFormatting(insertHTMLElement(t), t);
    return;
  }
  if (name == kApplet || name == kMarquee || name == kObject) {
    reconstructFormatting();
    insertHTMLElement(t);
    insertMarker();
    framesetOk = false;
    return;
  }
  if (name == kTable) {
    if (doc.mode() != dom::DocumentMode::Quirks && stack.inScope(kP, Scope::Button)) closePElement();
    insertHTMLElement(t);
    framesetOk = false;
    setMode(InsertionMode::InTable);
    return;
  }
  if (isOneOf(name, {&kArea, &kBr, &kEmbed, &kImg, &kKeygen, &kWbr})) {
    reconstructFormatting();
    insertHTMLElement(t);
    popCurrent();
    t.selfClosingAcknowledged = true;
    framesetOk = false;
    return;
  }
  if (name == kInput) {
    // Customizable select: an input closes an open select. Chrome 156 does
    // not apply the standard's "fragment context is a select: ignore the
    // token" step (tests_innerHTML_1.dat #79 in tests/probes/html-parser/parser.chrome.json).
    if (stack.inScope(kSelect, Scope::Default)) {
      error("unexpected-input-in-select");
      popUntilHTML(kSelect);
    }
    reconstructFormatting();
    insertHTMLElement(t);
    popCurrent();
    t.selfClosingAcknowledged = true;
    const String* type = t.attribute(u"type");
    if (!type || !type->equalsIgnoringASCIICase(u"hidden")) framesetOk = false;
    return;
  }
  if (name == kParam || name == kSource || name == kTrack) {
    insertHTMLElement(t);
    popCurrent();
    t.selfClosingAcknowledged = true;
    return;
  }
  if (name == kHr) {
    if (stack.inScope(kP, Scope::Button)) closePElement();
    if (stack.inScope(kSelect, Scope::Default)) {
      generateImpliedEndTags();
      if (stack.inScope(kOption, Scope::Default) || stack.inScope(kOptgroup, Scope::Default)) error("unexpected-hr-in-select");
    }
    insertHTMLElement(t);
    popCurrent();
    t.selfClosingAcknowledged = true;
    framesetOk = false;
    return;
  }
  if (name == kImage) {
    error("unexpected-start-tag-treated-as");
    t.name = kImg.string();
    REPROCESS(t);
    return;
  }
  if (name == kTextarea) {
    insertHTMLElement(t);
    skipNextNewline = true;
    b.tokenizer_->setState(TokenizerState::RCDATA);
    originalMode = b.mode_;
    framesetOk = false;
    setMode(InsertionMode::Text);
    return;
  }
  if (name == kXmp) {
    if (stack.inScope(kP, Scope::Button)) closePElement();
    reconstructFormatting();
    framesetOk = false;
    return genericTextElement(t, TokenizerState::RAWTEXT);
  }
  if (name == kIframe) {
    framesetOk = false;
    return genericTextElement(t, TokenizerState::RAWTEXT);
  }
  if (name == kNoembed || (name == kNoscript && opts.scriptingEnabled)) return genericTextElement(t, TokenizerState::RAWTEXT);
  if (name == kSelect) {
    if (hasContext && context.is(kSelect)) return error("unexpected-select-in-select");
    if (stack.inScope(kSelect, Scope::Default)) {
      error("unexpected-select-in-select");
      popUntilHTML(kSelect);
      return;
    }
    reconstructFormatting();
    insertHTMLElement(t);
    framesetOk = false;
    return;
  }
  if (name == kOption || name == kOptgroup) {
    if (stack.inScope(kSelect, Scope::Default)) {
      if (name == kOption) {
        generateImpliedEndTags(&kOptgroup);
        if (stack.inScope(kOption, Scope::Default)) error("unexpected-start-tag");
      } else {
        generateImpliedEndTags();
        if (stack.inScope(kOption, Scope::Default) || stack.inScope(kOptgroup, Scope::Default)) error("unexpected-start-tag");
      }
    } else if (currentIs(kOption)) {
      popCurrent();
    }
    reconstructFormatting();
    insertHTMLElement(t);
    return;
  }
  if (name == kRb || name == kRtc) {
    if (stack.inScope(kRuby, Scope::Default)) {
      generateImpliedEndTags();
      if (!currentIs(kRuby)) error("unexpected-start-tag");
    }
    insertHTMLElement(t);
    return;
  }
  if (name == kRp || name == kRt) {
    if (stack.inScope(kRuby, Scope::Default)) {
      generateImpliedEndTags(&kRtc);
      if (!currentIs(kRtc) && !currentIs(kRuby)) error("unexpected-start-tag");
    }
    insertHTMLElement(t);
    return;
  }
  if (name == mathml_names::kMath || name == svg_names::kSvg) {
    reconstructFormatting();
    bool math = name == mathml_names::kMath;
    insertForeignElement(t, name, math ? ns_names::kMathML : ns_names::kSVG, false);
    if (t.selfClosing) {
      popCurrent();
      t.selfClosingAcknowledged = true;
    }
    return;
  }
  if (isOneOf(name, {&kCaption, &kCol, &kColgroup, &kFrame, &kHead, &kTbody, &kTd, &kTfoot, &kTh, &kThead, &kTr}))
    return error("unexpected-start-tag-ignored");
  // Any other start tag.
  reconstructFormatting();
  insertHTMLElement(t);
}

// "Any other end tag" in body: the topmost element with the token's name,
// unless a special element is above it (O(1) with the stack indexes).
void TreeBuilder::Impl::anyOtherEndTagInBody(const Token& t) {
  AtomicString name(t.name);
  int node = stack.topmostHTML(name);
  if (node < 0 || node < stack.topmostSpecial()) return error("unexpected-end-tag");
  generateImpliedEndTags(&name);
  if (static_cast<int>(stack.size()) - 1 != node) error("end-tag-too-early");
  while (static_cast<int>(stack.size()) > node) popCurrent();
}

void TreeBuilder::Impl::inBodyEndTag(Token& t) {
  AtomicString name(t.name);
  if (name == kTemplate) return processUsing(InsertionMode::InHead, t);
  if (name == kBody || name == kHtml) {
    if (!stack.inScope(kBody, Scope::Default)) return error("unexpected-end-tag");
    if (opts.reportErrors) {
      for (size_t i = 0; i < stack.size(); ++i) {
        const StackItem& item = stack.at(i);
        if (!item.isHTML() || !isOneOf(item.name, {&kDd, &kDt, &kLi, &kOptgroup, &kOption, &kP, &kRb, &kRp, &kRt, &kRtc, &kTbody, &kTd,
                                                    &kTfoot, &kTh, &kThead, &kTr, &kBody, &kHtml})) {
          error("expected-one-end-tag-but-got-another");
          break;
        }
      }
    }
    setMode(InsertionMode::AfterBody);
    if (name == kHtml) REPROCESS(t);
    return;
  }
  if (isOneOf(name, {&kAddress, &kArticle, &kAside, &kBlockquote, &kButton, &kCenter, &kDetails, &kDialog, &kDir, &kDiv, &kDl,
                     &kFieldset, &kFigcaption, &kFigure, &kFooter, &kHeader, &kHgroup, &kListing, &kMain, &kMenu, &kNav, &kOl, &kPre,
                     &kSearch, &kSection, &kSelect, &kSummary, &kUl})) {
    if (!stack.inScope(name, Scope::Default)) return error("end-tag-too-early");
    generateImpliedEndTags();
    if (!currentIs(name)) error("end-tag-too-early");
    popUntilHTML(name);
    return;
  }
  if (name == kForm) {
    if (!hasTemplateOnStack()) {
      RefPtr<dom::Element> node = formElement;
      formElement = nullptr;
      if (!node || !stack.elementInScope(node.get(), Scope::Default)) return error("unexpected-end-tag");
      generateImpliedEndTags();
      if (stack.top().element != node) error("end-tag-too-early-ignored");
      removeFromStack(node.get());
      return;
    }
    if (!stack.inScope(kForm, Scope::Default)) return error("unexpected-end-tag");
    generateImpliedEndTags();
    if (!currentIs(kForm)) error("end-tag-too-early-ignored");
    popUntilHTML(kForm);
    return;
  }
  if (name == kP) {
    if (!stack.inScope(kP, Scope::Button)) {
      error("unexpected-end-tag");
      insertHTMLElementNamed(kP);
    }
    closePElement();
    return;
  }
  if (name == kLi) {
    if (!stack.inScope(kLi, Scope::ListItem)) return error("unexpected-end-tag");
    generateImpliedEndTags(&kLi);
    if (!currentIs(kLi)) error("end-tag-too-early");
    popUntilHTML(kLi);
    return;
  }
  if (name == kDd || name == kDt) {
    if (!stack.inScope(name, Scope::Default)) return error("unexpected-end-tag");
    generateImpliedEndTags(&name);
    if (!currentIs(name)) error("end-tag-too-early");
    popUntilHTML(name);
    return;
  }
  if (isOneOf(name, {&kH1, &kH2, &kH3, &kH4, &kH5, &kH6})) {
    bool any = false;
    for (const AtomicString* h : {&kH1, &kH2, &kH3, &kH4, &kH5, &kH6}) any = any || stack.inScope(*h, Scope::Default);
    if (!any) return error("unexpected-end-tag");
    generateImpliedEndTags();
    if (!currentIs(name)) error("end-tag-too-early");
    popUntilOneOf({&kH1, &kH2, &kH3, &kH4, &kH5, &kH6});
    return;
  }
  if (isOneOf(name, {&kA, &kB, &kBig, &kCode, &kEm, &kFont, &kI, &kNobr, &kS, &kSmall, &kStrike, &kStrong, &kTt, &kU})) {
    if (!adoptionAgency(t)) anyOtherEndTagInBody(t);
    return;
  }
  if (name == kApplet || name == kMarquee || name == kObject) {
    if (!stack.inScope(name, Scope::Default)) return error("unexpected-end-tag");
    generateImpliedEndTags();
    if (!currentIs(name)) error("end-tag-too-early");
    popUntilHTML(name);
    clearFormattingToLastMarker();
    return;
  }
  if (name == kBr) {
    // "Drop the attributes from the token, and act as described in the next
    // entry; i.e. act as if this was a "br" start tag token with no attributes."
    error("unexpected-end-tag-treated-as");
    reconstructFormatting();
    insertHTMLElementNamed(kBr);
    popCurrent();
    framesetOk = false;
    return;
  }
  anyOtherEndTagInBody(t);
}

// --- §13.2.6.4.8 "text" -------------------------------------------------------------------------------

void TreeBuilder::Impl::textMode(Token& t) {
  if (t.type == Type::EndOfFile) {
    error("expected-named-closing-tag-but-got-eof");
    if (currentIs(kScript) && hasParserElementHooks())
      notifyParserElementEvent(*stack.top().element, ParserElementEvent::ScriptAbandonedAtEOF, {});
    popCurrent();
    setMode(originalMode);
    REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag && t.name == "script" && currentIs(kScript)) {
    if (opts.client && opts.executeScripts) opts.client->microtaskCheckpointIfIdle();
    StackItem& item = stack.top();
    RefPtr<dom::Element> script = item.element;
    int line = item.scriptLine, column = item.scriptColumn;
    popCurrent();
    setMode(originalMode);
    if (opts.executeScripts) {
      b.scriptToProcess_ = script;
      b.scriptIsSVG_ = false;
      b.scriptLine_ = line;
      b.scriptColumn_ = column;
    }
    return;
  }
  if (t.type == Type::EndTag) {
    popCurrent();
    setMode(originalMode);
  }
}

// --- §13.2.6.4.9 "in table" ---------------------------------------------------------------------------

void TreeBuilder::Impl::inTableMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::EndOfFile) return processUsing(InsertionMode::InBody, t);
  AtomicString name(t.name);
  if (t.type == Type::StartTag) {
    if (name == kCaption) {
      clearStackBackTo({&kTable, &kTemplate, &kHtml});
      insertMarker();
      insertHTMLElement(t);
      setMode(InsertionMode::InCaption);
      return;
    }
    if (name == kColgroup) {
      clearStackBackTo({&kTable, &kTemplate, &kHtml});
      insertHTMLElement(t);
      setMode(InsertionMode::InColumnGroup);
      return;
    }
    if (name == kCol) {
      clearStackBackTo({&kTable, &kTemplate, &kHtml});
      insertHTMLElementNamed(kColgroup);
      setMode(InsertionMode::InColumnGroup);
      REPROCESS(t);
      return;
    }
    if (name == kTbody || name == kTfoot || name == kThead) {
      clearStackBackTo({&kTable, &kTemplate, &kHtml});
      insertHTMLElement(t);
      setMode(InsertionMode::InTableBody);
      return;
    }
    if (name == kTd || name == kTh || name == kTr) {
      clearStackBackTo({&kTable, &kTemplate, &kHtml});
      insertHTMLElementNamed(kTbody);
      setMode(InsertionMode::InTableBody);
      REPROCESS(t);
      return;
    }
    if (name == kTable) {
      error("unexpected-start-tag-implies-end-tag");
      if (!stack.inScope(kTable, Scope::Table)) return;
      popUntilHTML(kTable);
      resetInsertionModeAppropriately();
      REPROCESS(t);
      return;
    }
    if (name == kStyle || name == kScript || name == kTemplate) return processUsing(InsertionMode::InHead, t);
    if (name == kInput) {
      const String* type = t.attribute(u"type");
      if (type && type->equalsIgnoringASCIICase(u"hidden")) {
        error("unexpected-hidden-input-in-table");
        insertHTMLElement(t);
        popCurrent();
        t.selfClosingAcknowledged = true;
        return;
      }
    } else if (name == kForm) {
      error("unexpected-form-in-table");
      if (hasTemplateOnStack() || formElement) return;
      formElement = insertHTMLElement(t);
      popCurrent();
      return;
    }
  } else if (t.type == Type::EndTag) {
    if (name == kTable) {
      if (!stack.inScope(kTable, Scope::Table)) return error("unexpected-end-tag");
      popUntilHTML(kTable);
      resetInsertionModeAppropriately();
      return;
    }
    if (isOneOf(name, {&kBody, &kCaption, &kCol, &kColgroup, &kHtml, &kTbody, &kTd, &kTfoot, &kTh, &kThead, &kTr}))
      return error("unexpected-end-tag");
    if (name == kTemplate) return processUsing(InsertionMode::InHead, t);
  }
  // Anything else.
  error("unexpected-token-in-table-implies-foster-parenting");
  fosterParenting = true;
  processUsing(InsertionMode::InBody, t);
  fosterParenting = false;
}

// --- §13.2.6.4.10 "in table text" ------------------------------------------------------------------

void TreeBuilder::Impl::inTableTextMode(Token& t) {
  flushPendingTableText();
  setMode(originalMode);
  REPROCESS(t);
}

// --- §13.2.6.4.11 "in caption" -----------------------------------------------------------------------

void TreeBuilder::Impl::inCaptionMode(Token& t) {
  AtomicString name(t.type == Type::StartTag || t.type == Type::EndTag ? AtomicString(t.name) : AtomicString());
  bool closes = (t.type == Type::EndTag && (name == kCaption || name == kTable)) ||
                (t.type == Type::StartTag && isOneOf(name, {&kCaption, &kCol, &kColgroup, &kTbody, &kTd, &kTfoot, &kTh, &kThead, &kTr}));
  if (closes) {
    if (!stack.inScope(kCaption, Scope::Table)) return error("unexpected-end-tag");
    generateImpliedEndTags();
    if (!currentIs(kCaption)) error("expected-one-end-tag-but-got-another");
    popUntilHTML(kCaption);
    clearFormattingToLastMarker();
    setMode(InsertionMode::InTable);
    if (!(t.type == Type::EndTag && name == kCaption)) REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag && isOneOf(name, {&kBody, &kCol, &kColgroup, &kHtml, &kTbody, &kTd, &kTfoot, &kTh, &kThead, &kTr}))
    return error("unexpected-end-tag");
  processUsing(InsertionMode::InBody, t);
}

// --- §13.2.6.4.12 "in column group" ----------------------------------------------------------------

void TreeBuilder::Impl::inColumnGroupMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::EndOfFile) return processUsing(InsertionMode::InBody, t);
  AtomicString name(t.name);
  if (t.type == Type::StartTag) {
    if (name == kHtml) return processUsing(InsertionMode::InBody, t);
    if (name == kCol) {
      insertHTMLElement(t);
      popCurrent();
      t.selfClosingAcknowledged = true;
      return;
    }
    if (name == kTemplate) return processUsing(InsertionMode::InHead, t);
  } else if (t.type == Type::EndTag) {
    if (name == kColgroup) {
      if (!currentIs(kColgroup)) return error("unexpected-end-tag");
      popCurrent();
      setMode(InsertionMode::InTable);
      return;
    }
    if (name == kCol) return error("unexpected-end-tag");
    if (name == kTemplate) return processUsing(InsertionMode::InHead, t);
  }
  if (!currentIs(kColgroup)) return error("unexpected-token-in-colgroup");
  popCurrent();
  setMode(InsertionMode::InTable);
  REPROCESS(t);
}

// --- §13.2.6.4.13 "in table body" ------------------------------------------------------------------

void TreeBuilder::Impl::inTableBodyMode(Token& t) {
  AtomicString name(t.type == Type::StartTag || t.type == Type::EndTag ? AtomicString(t.name) : AtomicString());
  if (t.type == Type::StartTag && name == kTr) {
    clearStackBackTo({&kTbody, &kTfoot, &kThead, &kTemplate, &kHtml});
    insertHTMLElement(t);
    setMode(InsertionMode::InRow);
    return;
  }
  if (t.type == Type::StartTag && (name == kTh || name == kTd)) {
    error("unexpected-cell-in-table-body");
    clearStackBackTo({&kTbody, &kTfoot, &kThead, &kTemplate, &kHtml});
    insertHTMLElementNamed(kTr);
    setMode(InsertionMode::InRow);
    REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag && (name == kTbody || name == kTfoot || name == kThead)) {
    if (!stack.inScope(name, Scope::Table)) return error("unexpected-end-tag");
    clearStackBackTo({&kTbody, &kTfoot, &kThead, &kTemplate, &kHtml});
    popCurrent();
    setMode(InsertionMode::InTable);
    return;
  }
  if ((t.type == Type::StartTag && isOneOf(name, {&kCaption, &kCol, &kColgroup, &kTbody, &kTfoot, &kThead})) ||
      (t.type == Type::EndTag && name == kTable)) {
    if (!stack.inScope(kTbody, Scope::Table) && !stack.inScope(kThead, Scope::Table) && !stack.inScope(kTfoot, Scope::Table))
      return error("unexpected-token");
    clearStackBackTo({&kTbody, &kTfoot, &kThead, &kTemplate, &kHtml});
    popCurrent();
    setMode(InsertionMode::InTable);
    REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag && isOneOf(name, {&kBody, &kCaption, &kCol, &kColgroup, &kHtml, &kTd, &kTh, &kTr}))
    return error("unexpected-end-tag");
  processUsing(InsertionMode::InTable, t);
}

// --- §13.2.6.4.14 "in row" -----------------------------------------------------------------------------

void TreeBuilder::Impl::inRowMode(Token& t) {
  AtomicString name(t.type == Type::StartTag || t.type == Type::EndTag ? AtomicString(t.name) : AtomicString());
  if (t.type == Type::StartTag && (name == kTh || name == kTd)) {
    clearStackBackTo({&kTr, &kTemplate, &kHtml});
    insertHTMLElement(t);
    setMode(InsertionMode::InCell);
    insertMarker();
    return;
  }
  if (t.type == Type::EndTag && name == kTr) {
    if (!stack.inScope(kTr, Scope::Table)) return error("unexpected-end-tag");
    clearStackBackTo({&kTr, &kTemplate, &kHtml});
    popCurrent();
    setMode(InsertionMode::InTableBody);
    return;
  }
  if ((t.type == Type::StartTag && isOneOf(name, {&kCaption, &kCol, &kColgroup, &kTbody, &kTfoot, &kThead, &kTr})) ||
      (t.type == Type::EndTag && name == kTable)) {
    if (!stack.inScope(kTr, Scope::Table)) return error("unexpected-token");
    clearStackBackTo({&kTr, &kTemplate, &kHtml});
    popCurrent();
    setMode(InsertionMode::InTableBody);
    REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag && (name == kTbody || name == kTfoot || name == kThead)) {
    if (!stack.inScope(name, Scope::Table)) return error("unexpected-end-tag");
    if (!stack.inScope(kTr, Scope::Table)) return;
    clearStackBackTo({&kTr, &kTemplate, &kHtml});
    popCurrent();
    setMode(InsertionMode::InTableBody);
    REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag && isOneOf(name, {&kBody, &kCaption, &kCol, &kColgroup, &kHtml, &kTd, &kTh}))
    return error("unexpected-end-tag");
  processUsing(InsertionMode::InTable, t);
}

// --- §13.2.6.4.15 "in cell" ----------------------------------------------------------------------------

void TreeBuilder::Impl::closeCell() {
  generateImpliedEndTags();
  if (!currentIs(kTd) && !currentIs(kTh)) error("unexpected-end-tag");
  popUntilOneOf({&kTd, &kTh});
  clearFormattingToLastMarker();
  setMode(InsertionMode::InRow);
}

void TreeBuilder::Impl::inCellMode(Token& t) {
  AtomicString name(t.type == Type::StartTag || t.type == Type::EndTag ? AtomicString(t.name) : AtomicString());
  if (t.type == Type::EndTag && (name == kTd || name == kTh)) {
    if (!stack.inScope(name, Scope::Table)) return error("unexpected-end-tag");
    generateImpliedEndTags();
    if (!currentIs(name)) error("unexpected-cell-end-tag");
    popUntilHTML(name);
    clearFormattingToLastMarker();
    setMode(InsertionMode::InRow);
    return;
  }
  if (t.type == Type::StartTag && isOneOf(name, {&kCaption, &kCol, &kColgroup, &kTbody, &kTd, &kTfoot, &kTh, &kThead, &kTr})) {
    if (!stack.inScope(kTd, Scope::Table) && !stack.inScope(kTh, Scope::Table)) return error("unexpected-start-tag");
    closeCell();
    REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag && isOneOf(name, {&kBody, &kCaption, &kCol, &kColgroup, &kHtml})) return error("unexpected-end-tag");
  if (t.type == Type::EndTag && isOneOf(name, {&kTable, &kTbody, &kTfoot, &kThead, &kTr})) {
    if (!stack.inScope(name, Scope::Table)) return error("unexpected-end-tag");
    closeCell();
    REPROCESS(t);
    return;
  }
  processUsing(InsertionMode::InBody, t);
}

// --- §13.2.6.4.18 "in template" --------------------------------------------------------------------

void TreeBuilder::Impl::inTemplateMode(Token& t) {
  if (t.type == Type::Comment || t.type == Type::ProcessingInstruction || t.type == Type::DOCTYPE)
    return processUsing(InsertionMode::InBody, t);
  if (t.type == Type::EndOfFile) {
    if (!hasTemplateOnStack()) return stopParsing();  // fragment case
    error("eof-in-template");
    popUntilHTML(kTemplate);
    clearFormattingToLastMarker();
    if (!templateModes.empty()) templateModes.pop_back();
    resetInsertionModeAppropriately();
    reprocessEndOfFile = true;  // "reprocess the token", from dispatch()'s loop
    return;
  }
  AtomicString name(t.name);
  if (t.type == Type::StartTag) {
    if (isOneOf(name, {&kBase, &kBasefont, &kBgsound, &kLink, &kMeta, &kNoframes, &kScript, &kStyle, &kTemplate, &kTitle}))
      return processUsing(InsertionMode::InHead, t);
    InsertionMode next = InsertionMode::InBody;
    if (isOneOf(name, {&kCaption, &kColgroup, &kTbody, &kTfoot, &kThead}))
      next = InsertionMode::InTable;
    else if (name == kCol)
      next = InsertionMode::InColumnGroup;
    else if (name == kTr)
      next = InsertionMode::InTableBody;
    else if (name == kTd || name == kTh)
      next = InsertionMode::InRow;
    if (!templateModes.empty()) templateModes.pop_back();
    templateModes.push_back(next);
    setMode(next);
    REPROCESS(t);
    return;
  }
  if (t.type == Type::EndTag) {
    if (name == kTemplate) return processUsing(InsertionMode::InHead, t);
    error("unexpected-end-tag");
  }
}

// --- §13.2.6.4.19 "after body" ---------------------------------------------------------------------

void TreeBuilder::Impl::afterBodyMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t, stack.at(0).contents);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t, stack.at(0).contents);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::StartTag && t.name == "html") return processUsing(InsertionMode::InBody, t);
  if (t.type == Type::EndTag && t.name == "html") {
    if (opts.fragment) return error("unexpected-end-tag");
    setMode(InsertionMode::AfterAfterBody);
    return;
  }
  if (t.type == Type::EndOfFile) return stopParsing();
  error("unexpected-token-after-body");
  setMode(InsertionMode::InBody);
  REPROCESS(t);
}

// --- §13.2.6.4.20 "in frameset" --------------------------------------------------------------------

void TreeBuilder::Impl::inFramesetMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::EndOfFile) {
    if (stack.size() != 1) error("eof-in-frameset");
    return stopParsing();
  }
  AtomicString name(t.name);
  if (t.type == Type::StartTag) {
    if (name == kHtml) return processUsing(InsertionMode::InBody, t);
    if (name == kFrameset) {
      insertHTMLElement(t);
      return;
    }
    if (name == kFrame) {
      insertHTMLElement(t);
      popCurrent();
      t.selfClosingAcknowledged = true;
      return;
    }
    if (name == kNoframes) return processUsing(InsertionMode::InHead, t);
  } else if (t.type == Type::EndTag && name == kFrameset) {
    if (stack.size() == 1) return error("unexpected-frameset-in-frameset-innerhtml");
    popCurrent();
    if (!opts.fragment && !currentIs(kFrameset)) setMode(InsertionMode::AfterFrameset);
    return;
  }
  error("unexpected-token-in-frameset");
}

// --- §13.2.6.4.21 "after frameset" -----------------------------------------------------------------

void TreeBuilder::Impl::afterFramesetMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t);
  if (t.type == Type::DOCTYPE) return error("unexpected-doctype");
  if (t.type == Type::EndOfFile) return stopParsing();
  if (t.type == Type::StartTag && t.name == "html") return processUsing(InsertionMode::InBody, t);
  if (t.type == Type::EndTag && t.name == "html") {
    setMode(InsertionMode::AfterAfterFrameset);
    return;
  }
  if (t.type == Type::StartTag && t.name == "noframes") return processUsing(InsertionMode::InHead, t);
  error("unexpected-token-after-frameset");
}

// --- §13.2.6.4.22 "after after body" -----------------------------------------------------------------

void TreeBuilder::Impl::afterAfterBodyMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t, &doc);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t, &doc);
  if (t.type == Type::DOCTYPE || (t.type == Type::StartTag && t.name == "html")) return processUsing(InsertionMode::InBody, t);
  if (t.type == Type::EndOfFile) return stopParsing();
  error("expected-eof-but-got-token");
  setMode(InsertionMode::InBody);
  REPROCESS(t);
}

// --- §13.2.6.4.23 "after after frameset" -----------------------------------------------------------

void TreeBuilder::Impl::afterAfterFramesetMode(Token& t) {
  if (t.type == Type::Comment) return insertComment(t, &doc);
  if (t.type == Type::ProcessingInstruction) return insertProcessingInstruction(t, &doc);
  if (t.type == Type::DOCTYPE || (t.type == Type::StartTag && t.name == "html")) return processUsing(InsertionMode::InBody, t);
  if (t.type == Type::EndOfFile) return stopParsing();
  if (t.type == Type::StartTag && t.name == "noframes") return processUsing(InsertionMode::InHead, t);
  error("expected-eof-but-got-token");
}

#undef REPROCESS

}  // namespace web::html
