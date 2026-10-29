#include "html/elements/metadata/html_metadata_elements.h"

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/node_traversal.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/sections/core_support.h"

namespace web::html {

// --- title -----------------------------------------------------------------------------------------------------------------

String HTMLTitleElement::text() const { return core::childTextContent(*this); }

void HTMLTitleElement::setText(const String& value) {
  // HTML §4.2.2: "string replace all" with the value.
  replaceAllChildren(value.isEmpty() ? nullptr : RefPtr<dom::Node>(dom::Text::create(document(), value)));
}

void HTMLTitleElement::titleChanged() {
  if (dom::DocumentHost* host = document().host()) host->didChangeTitle(document().title());
}
void HTMLTitleElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (isConnected()) titleChanged();
}
void HTMLTitleElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  titleChanged();
}
void HTMLTitleElement::childrenChanged(const ChildrenChange& change) {
  HTMLElement::childrenChanged(change);
  if (isConnected()) titleChanged();
}

// --- base ------------------------------------------------------------------------------------------------------------------

void HTMLBaseElement::updateDocumentBaseURL(dom::Document& document) {
  url::URL base;
  for (dom::Element* e = dom::ElementTraversal::firstWithin(document); e; e = dom::ElementTraversal::next(*e)) {
    if (!e->isHTMLElement() || e->localName() != "base") continue;
    const AtomicString& href = e->getAttribute(CORE_ATTR("href"));
    if (href.isNull()) continue;
    // The frozen base URL: the href parsed against the fallback base URL (the document URL); a failure leaves the
    // fallback in effect. Only the first base element with an href counts.
    url::URL parsed = url::URL::parse(href.string().stripWhitespace().view(), document.url().isValid() ? &document.url() : nullptr);
    if (parsed.isValid()) base = parsed;
    break;
  }
  document.setBaseElementURL(base);
}

String HTMLBaseElement::href() const {
  const AtomicString& href = getAttribute(CORE_ATTR("href"));
  const url::URL& fallback = document().url();
  if (href.isNull()) return fallback.toString();
  url::URL parsed = url::URL::parse(href.string().stripWhitespace().view(), fallback.isValid() ? &fallback : nullptr);
  return parsed.isValid() ? parsed.toString() : href.string();
}
void HTMLBaseElement::setHref(const String& value) { setAttribute(CORE_ATTR("href"), AtomicString(value)); }

void HTMLBaseElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (isConnected()) updateDocumentBaseURL(document());
}
void HTMLBaseElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  updateDocumentBaseURL(document());
}
void HTMLBaseElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (isConnected() && mod.name.namespaceURI().isNull() && mod.name.localName() == "href") updateDocumentBaseURL(document());
}

// --- meta ------------------------------------------------------------------------------------------------------------------

std::optional<RefreshDirective> parseRefreshContent(StringView input, const url::URL& documentURL) {
  // HTML §4.2.5.3 "shared declarative refresh steps", steps 3-13.
  size_t pos = 0;
  auto skipWhitespace = [&]() {
    while (pos < input.size() && isASCIIWhitespace(input[pos])) ++pos;
  };
  skipWhitespace();
  size_t digitsStart = pos;
  while (pos < input.size() && isASCIIDigit(input[pos])) ++pos;
  RefreshDirective out;
  out.url = documentURL;
  if (pos == digitsStart) {
    if (pos >= input.size() || input[pos] != '.') return std::nullopt;  // no time
  } else {
    double seconds = 0;
    for (size_t i = digitsStart; i < pos && seconds < 4294967295.0; ++i) seconds = seconds * 10 + (input[i] - '0');
    out.seconds = std::min(seconds, 4294967295.0);
  }
  while (pos < input.size() && (isASCIIDigit(input[pos]) || input[pos] == '.')) ++pos;  // the fractional part is ignored
  if (pos >= input.size()) return out;
  if (input[pos] != ';' && input[pos] != ',' && !isASCIIWhitespace(input[pos])) return std::nullopt;
  skipWhitespace();
  if (pos < input.size() && (input[pos] == ';' || input[pos] == ',')) ++pos;
  skipWhitespace();
  if (pos >= input.size()) return out;
  StringView rest = input.substr(pos);
  // "url" (ASCII case-insensitive), optional whitespace, "=", optional whitespace, then an optionally quoted URL.
  if (rest.size() >= 3 && equalIgnoringASCIICase(rest.substr(0, 3), StringView(u"url"))) {
    size_t p = 3;
    while (p < rest.size() && isASCIIWhitespace(rest[p])) ++p;
    if (p < rest.size() && rest[p] == '=') {
      ++p;
      while (p < rest.size() && isASCIIWhitespace(rest[p])) ++p;
      rest = rest.substr(p);
    } else if (!(rest.size() > 3)) {
      return std::nullopt;
    }
  }
  if (!rest.empty() && (rest[0] == '"' || rest[0] == '\'')) {
    char16_t quote = rest[0];
    rest = rest.substr(1);
    size_t end = rest.find(quote);
    if (end != StringView::npos) rest = rest.substr(0, end);
  }
  url::URL target = url::URL::parse(String(rest).stripWhitespace().view(), documentURL.isValid() ? &documentURL : nullptr);
  if (!target.isValid()) return std::nullopt;
  out.url = target;
  return out;
}

namespace {
const void* metaStateKey() {
  static const char key = 0;
  return &key;
}
class MetaState final : public RefCounted<MetaState> {
 public:
  bool willRefresh = false;  // the document's "will declaratively refresh" flag
};
}  // namespace

std::vector<String> metaContentSecurityPolicies(const dom::Document& document) {
  std::vector<String> out;
  for (const dom::Element* e = dom::ElementTraversal::firstWithin(document); e; e = dom::ElementTraversal::next(*e)) {
    if (!e->isHTMLElement() || e->localName() != "meta") continue;
    if (!e->getAttribute(CORE_ATTR("http-equiv")).equalsIgnoringASCIICase(u"content-security-policy")) continue;
    const AtomicString& content = e->getAttribute(CORE_ATTR("content"));
    if (!content.isNull() && !content.isEmpty()) out.push_back(content.string());
  }
  return out;
}

void HTMLMetaElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (isConnected()) process();
}
void HTMLMetaElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  if (getAttribute(CORE_ATTR("http-equiv")).equalsIgnoringASCIICase(u"default-style")) document().setStyleSheetsDirty(true);
}
void HTMLMetaElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (isConnected() && mod.name.namespaceURI().isNull() && (mod.name.localName() == "http-equiv" || mod.name.localName() == "content")) process();
}

// HTML §4.2.5.3 pragma directives. content-type is handled by the parser's encoding sniffing; x-ua-compatible and
// set-cookie are ignored; content-security-policy is recorded (see metaContentSecurityPolicies) but not enforced.
void HTMLMetaElement::process() {
  const AtomicString& equiv = getAttribute(CORE_ATTR("http-equiv"));
  if (equiv.isNull()) return;
  dom::Document& doc = document();
  if (equiv.equalsIgnoringASCIICase(u"default-style")) {
    doc.setStyleSheetsDirty(true);  // the preferred style sheet set changed (style's collection reads the pragma)
  } else if (equiv.equalsIgnoringASCIICase(u"refresh")) {
    if (!doc.host() || doc.isTemplateDocument()) return;
    const AtomicString& content = getAttribute(CORE_ATTR("content"));
    if (content.isNull()) return;
    auto* state = static_cast<MetaState*>(doc.supplement(metaStateKey()));
    if (state && state->willRefresh) return;  // the first valid refresh wins
    std::optional<RefreshDirective> refresh = parseRefreshContent(content.view(), doc.url());
    if (!refresh) return;
    if (!state) {
      RefPtr<MetaState> created = makeRef<MetaState>();
      doc.setSupplement(metaStateKey(), created);
      state = created.get();
    }
    state->willRefresh = true;
    // "Navigate to the URL after the delay": a replacement navigation (Chrome replaces the entry for a refresh).
    RefPtr<dom::Document> keep(&doc);
    url::URL target = refresh->url;
    doc.eventLoop().postDelayedTask(
        TaskSource::DOMManipulation, refresh->seconds,
        [keep, target]() {
          if (keep->host()) keep->host()->navigate(target, String(), true);
        },
        &doc.taskGroup());
  }
}

}  // namespace web::html
