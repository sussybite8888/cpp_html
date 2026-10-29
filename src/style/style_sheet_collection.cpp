// StyleSheetCollection (CSSOM §6.2, HTML §4.2.6 "update a style block", §4.2.7 style sheet sets, SVG 2 §6.2).
// Created by w0-style; owned by style-cascade.
#include "style/style_sheet_collection.h"

#include <algorithm>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/tree_scope.h"
#include "html/elements/html_element.h"
#include "html/elements/metadata/style_sheet_owner.h"

namespace web::style {

namespace {

const AtomicString& svgNamespace() {
  static const AtomicString ns("http://www.w3.org/2000/svg");
  return ns;
}

// HTML <link> and <style> elements own their sheet (fetched, @import-processed, disabled by script): the collection
// takes it from html::sheetOwnerState instead of building a second one.
bool isHTMLSheetOwner(const dom::Element& e) {
  if (!e.isHTMLElement()) return false;
  const auto& html = static_cast<const html::HTMLElement&>(e);
  return html.isLinkElement() || html.isStyleElement();  // a plain HTMLElement named style (classes not registered) is built below
}

bool isStyleElement(const dom::Element& e) {
  if (!(e.localName() == "style")) return false;
  return e.isHTMLElement() || e.namespaceURI() == svgNamespace();
}

// HTML §4.2.6 step 4 (and SVG 2 §6.2): a type other than "" or text/css (ASCII case-insensitive) is not CSS.
bool hasCSSType(const dom::Element& e) {
  const AtomicString& type = e.getAttribute(dom::QualifiedName::attribute("type"));
  if (type.isNull() || type.isEmpty()) return true;
  String t = type.string().stripWhitespace();
  return t.equalsIgnoringASCIICase(u"text/css");
}

// "Child text content": the data of the element's Text children, in tree order.
String childTextContent(const dom::Element& e) {
  StringBuilder b;
  for (const dom::Node* c = e.firstChild(); c; c = c->nextSibling()) {
    if (c->isTextNode()) b.append(static_cast<const dom::CharacterData*>(c)->data());
  }
  return b.releaseString();
}

// HTML §4.2.5.3 "default style" pragma: the first meta http-equiv=default-style with content names the preferred
// CSS style sheet set.
String defaultStylePragma(const dom::TreeScope& scope) {
  if (!scope.isDocumentScope()) return String();
  for (const dom::Element* e = dom::ElementTraversal::firstWithin(scope.rootNode()); e;
       e = dom::ElementTraversal::next(*e, &scope.rootNode())) {
    if (!e->isHTMLElement() || !(e->localName() == "meta")) continue;
    const AtomicString& equiv = e->getAttribute(dom::QualifiedName::attribute("http-equiv"));
    if (equiv.isNull() || !equiv.string().equalsIgnoringASCIICase(u"default-style")) continue;
    const AtomicString& content = e->getAttribute(dom::QualifiedName::attribute("content"));
    if (!content.isNull() && !content.isEmpty()) return content.string();
  }
  return String();
}

void mergeFlags(css::MediaQueryResultFlags& into, const css::MediaQueryResultFlags& f) {
  into.viewport |= f.viewport;
  into.device |= f.device;
  into.preferences |= f.preferences;
}

}  // namespace

StyleSheetCollection::StyleSheetCollection(dom::TreeScope& scope) : scope_(scope) {}
StyleSheetCollection::~StyleSheetCollection() = default;

bool StyleSheetCollection::update(const css::MediaEnvironment& env) {
  dom::Document& document = scope_.scopeDocument();
  std::vector<OwnedSheet> owned;
  std::vector<RefPtr<css::CSSStyleSheet>> all;
  std::vector<const css::CSSStyleSheet*> inactiveAlternates;  // alternate sheets script has not explicitly enabled
  // HTML §4.2.6 "update a style block": every connected style element of this tree (not inside a shadow tree of
  // it: those are their own scopes) whose type is CSS gets a sheet of its child text content.
  dom::ContainerNode& root = scope_.rootNode();
  for (dom::Element* e = dom::ElementTraversal::firstWithin(root); e; e = dom::ElementTraversal::next(*e, &root)) {
    if (isHTMLSheetOwner(*e)) {
      html::SheetOwnerState state = html::sheetOwnerState(*e);
      if (!state.sheet) continue;
      RefPtr<css::CSSStyleSheet> sheet(state.sheet);
      if (state.alternate && !state.enabledViaScript) inactiveAlternates.push_back(sheet.get());
      all.push_back(sheet);
      continue;
    }
    if (!isStyleElement(*e) || !hasCSSType(*e)) continue;
    String text = childTextContent(*e);
    AtomicString media = e->getAttribute(dom::QualifiedName::attribute("media"));
    AtomicString title = e->isHTMLElement() ? e->getAttribute(dom::QualifiedName::attribute("title")) : AtomicString();
    RefPtr<css::CSSStyleSheet> sheet;
    for (const auto& o : owned_) {
      if (o.owner == e && o.text == text && o.sheet && o.sheet->ownerNode() == e) {
        sheet = o.sheet;
        break;
      }
    }
    if (!sheet) {
      css::ParserContext ctx;
      ctx.mode = document.inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards;
      ctx.baseURL = document.baseURL();
      sheet = css::CSSStyleSheet::createInline(*e, text.view(), ctx);
      if (!sheet) continue;
      sheet->setMediaQueries(css::MediaQuerySet::parse(media.isNull() ? StringView() : media.view()));
      sheet->setTitle(title.isNull() ? String() : title.string());
    } else {
      bool sameMedia = false, sameTitle = false;
      for (const auto& o : owned_) {
        if (o.sheet == sheet) {
          sameMedia = o.media == media;
          sameTitle = o.title == title;
        }
      }
      // The media and title attributes are reflected into the sheet when they change (HTML §4.2.6 steps 5-6).
      if (!sameMedia) sheet->setMediaQueries(css::MediaQuerySet::parse(media.isNull() ? StringView() : media.view()));
      if (!sameTitle) sheet->setTitle(title.isNull() ? String() : title.string());
    }
    owned.push_back({e, text, media, title, sheet});
    all.push_back(sheet);
  }
  owned_ = std::move(owned);
  all_ = all;

  // CSSOM §6.3 style sheet sets: the preferred set is the default-style pragma, else the first titled sheet's title;
  // titled sheets outside the preferred set do not apply.
  String preferred = defaultStylePragma(scope_);
  if (preferred.isNull()) {
    for (const auto& s : all) {
      bool alternate = std::find(inactiveAlternates.begin(), inactiveAlternates.end(), s.get()) != inactiveAlternates.end();
      if (!alternate && !s->title().isEmpty()) {
        preferred = s->title();
        break;
      }
    }
  }
  css::MediaQueryResultFlags flags;
  std::vector<RefPtr<css::CSSStyleSheet>> active;
  auto consider = [&](const RefPtr<css::CSSStyleSheet>& sheet, bool titled) {
    if (!sheet || sheet->disabled()) return;
    // HTML §4.6.7: an alternate sheet is inactive unless it belongs to the preferred style sheet set.
    if (std::find(inactiveAlternates.begin(), inactiveAlternates.end(), sheet.get()) != inactiveAlternates.end() &&
        (sheet->title().isEmpty() || !(sheet->title() == preferred)))
      return;
    if (titled && !sheet->title().isEmpty() && !(sheet->title() == preferred)) return;
    css::MediaQueryResultFlags f;
    bool matches = sheet->mediaQueries().empty() || sheet->mediaQueries().evaluate(env, &f);
    mergeFlags(flags, f);
    if (matches) active.push_back(sheet);
  };
  for (const auto& s : all) consider(s, true);
  // CSSOM §6.2 "final CSS style sheets": the adopted sheets follow, in array order.
  if (auto* adopted = static_cast<const css::AdoptedStyleSheets*>(scope_.adoptedStyleSheetsData())) {
    for (const auto& s : adopted->sheets()) consider(s, false);
  }
  mediaFlags_ = flags;

  std::vector<uint64_t> versions;
  versions.reserve(active.size());
  for (const auto& s : active) versions.push_back(s->version());
  bool changed = active != active_ || versions != activeVersions_;
  active_ = std::move(active);
  activeVersions_ = std::move(versions);
  if (list_) list_->setSheets(all_);
  return changed;
}

css::StyleSheetList& StyleSheetCollection::styleSheetList() {
  if (!list_) {
    list_ = makeRef<css::StyleSheetList>();
    list_->setSheets(all_);
  }
  return *list_;
}

}  // namespace web::style
