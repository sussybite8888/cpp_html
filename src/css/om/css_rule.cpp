// CSSRule tree bookkeeping and CSSOM §6.4 "serialize a CSS rule" for every
// rule type (Chrome's formatting: nested blocks one rule per line, two-space
// indentation of child rules).
#include "css/om/css_rule.h"

#include <algorithm>

#include "css/om/css_style_declaration.h"
#include "css/om/css_style_sheet.h"
#include "css/om/media_list.h"
#include "css/om/serialize.h"
#include "css/parser/tokenizer.h"
#include "css/selectors/selector_parser.h"

namespace web::css {

// --- descriptors -------------------------------------------------------------------------

const CSSValue* CSSDescriptors::find(std::string_view name) const {
  for (const CSSDescriptor& d : items)
    if (d.name.equalsIgnoringASCIICase(String::fromLatin1(name))) return d.value.get();
  return nullptr;
}

String CSSDescriptors::text(std::string_view name) const {
  const CSSValue* v = find(name);
  return v ? v->cssText() : String::emptyString();
}

void CSSDescriptors::set(CSSDescriptor d) {
  for (size_t i = 0; i < items.size(); ++i)
    if (items[i].name == d.name) {
      items.erase(items.begin() + i);
      break;
    }
  items.push_back(std::move(d));
}

void CSSDescriptors::sortBy(std::span<const std::string_view> order) {
  if (order.empty()) return;
  auto rank = [&](const CSSDescriptor& d) {
    for (size_t i = 0; i < order.size(); ++i)
      if (d.name == String::fromLatin1(order[i])) return i;
    return order.size();
  };
  std::stable_sort(items.begin(), items.end(), [&](const CSSDescriptor& a, const CSSDescriptor& b) { return rank(a) < rank(b); });
}

String CSSDescriptors::cssText() const {
  StringBuilder b;
  for (const CSSDescriptor& d : items) {
    if (!b.isEmpty()) b.append(u' ');
    b.append(d.name.string());
    b.append(": ");
    if (d.value) b.append(d.value->cssText());
    if (d.important) b.append(" !important");
    b.append(u';');
  }
  return b.releaseString();
}

namespace {

// "prefix { decls }" with Chrome's empty-block spelling "prefix { }".
String block(const String& prefix, const String& decls) {
  StringBuilder b;
  b.append(prefix);
  b.append(" {");
  if (!decls.isEmpty()) {
    b.append(u' ');
    b.append(decls);
  }
  b.append(" }");
  return b.releaseString();
}

// Child rules indented by two spaces, one per line.
String indented(const std::vector<RefPtr<CSSRule>>& rules, const String& leading) {
  StringBuilder b;
  b.append(" {\n");
  if (!leading.isEmpty()) {
    b.append("  ");
    b.append(leading);
    b.append(u'\n');
  }
  // Blink does not re-indent a child's own lines: only its first line carries the two spaces.
  for (const RefPtr<CSSRule>& r : rules) {
    b.append("  ");
    b.append(r->cssText());
    b.append(u'\n');
  }
  b.append(u'}');
  return b.releaseString();
}

}  // namespace

// --- CSSRule -----------------------------------------------------------------------------

const ScriptWrappable* CSSRule::wrapperOwner() const { return parentSheet_; }

void CSSRule::setParent(CSSRule* parentRule, CSSStyleSheet* sheet) {
  parentRule_ = parentRule;
  parentSheet_ = sheet;
}

void CSSRule::didMutate() const {
  if (parentSheet_) parentSheet_->didMutate();
}

CSSGroupingRule::~CSSGroupingRule() {
  if (list_) list_->detach();
  for (RefPtr<CSSRule>& c : children_) c->setParent(nullptr, nullptr);
}

CSSStyleRule::~CSSStyleRule() {
  if (style_) style_->clearOwner();
}
CSSDeclarationsRule::~CSSDeclarationsRule() {
  if (style_) style_->clearOwner();
}
CSSPageRule::~CSSPageRule() {
  if (style_) style_->clearOwner();
}
CSSImportRule::~CSSImportRule() {
  if (mediaList_) mediaList_->detach();
}
CSSMediaRule::~CSSMediaRule() {
  if (mediaList_) mediaList_->detach();
}
CSSKeyframesRule::~CSSKeyframesRule() {
  if (list_) list_->detach();
  for (RefPtr<CSSRule>& k : keyframes_) k->setParent(nullptr, nullptr);
}

CSSRuleList* CSSGroupingRule::cssRules() {
  if (!list_) list_ = makeRef<CSSRuleList>(&children_, parentStyleSheet());
  return list_.get();
}

void CSSGroupingRule::appendChild(RefPtr<CSSRule> rule) {
  rule->setParent(this, parentStyleSheet());
  children_.push_back(std::move(rule));
}

void CSSGroupingRule::setParent(CSSRule* parentRule, CSSStyleSheet* sheet) {
  CSSRule::setParent(parentRule, sheet);
  for (RefPtr<CSSRule>& c : children_) c->setParent(this, sheet);
}

// CSSOM §6.4.3 "insert a CSS rule" into a grouping rule.
unsigned CSSGroupingRule::insertRule(const String& text, unsigned index, ExceptionState& es) {
  if (index > children_.size()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index is larger than the number of rules.");
    return 0;
  }
  RefPtr<CSSRule> rule = parseRuleText(text, parentStyleSheet(), this, es);
  if (!rule) return 0;
  if (rule->type() == Type::Import || rule->type() == Type::Namespace) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This rule cannot be nested here.");
    return 0;
  }
  rule->setParent(this, parentStyleSheet());
  children_.insert(children_.begin() + index, std::move(rule));
  didMutate();
  return index;
}

void CSSGroupingRule::deleteRule(unsigned index, ExceptionState& es) {
  if (index >= children_.size()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index is out of range.");
    return;
  }
  children_[index]->setParent(nullptr, nullptr);
  children_.erase(children_.begin() + index);
  didMutate();
}

String CSSGroupingRule::childrenText() const { return indented(children_, String()); }

// --- style and declaration rules ---------------------------------------------------------

RefPtr<CSSStyleRule> CSSStyleRule::create(RefPtr<const SelectorList> s, RefPtr<CSSPropertyValueSet> p) {
  RefPtr<CSSStyleRule> r = adoptRef(new CSSStyleRule());
  r->selectors_ = std::move(s);
  r->properties_ = std::move(p);
  return r;
}

// `list` serialized without the `& ` the parser put before a leading combinator (`& > .c` -> `> .c`).
static String serializeWrittenRelative(const SelectorList& list) {
  String text = list.serialize();
  StringView v = text.view();
  StringBuilder b;
  int depth = 0;
  bool itemStart = true;
  for (size_t i = 0; i < v.length(); ++i) {
    char16_t c = v[i];
    if (itemStart && c == u'&' && i + 2 < v.length() && v[i + 1] == u' ' && (v[i + 2] == u'>' || v[i + 2] == u'+' || v[i + 2] == u'~')) {
      ++i;
      itemStart = false;
      continue;
    }
    if (c == u'(') ++depth;
    if (c == u')' && depth) --depth;
    itemStart = depth == 0 && (c == u',' || (itemStart && c == u' '));
    b.append(c);
  }
  return b.releaseString();
}

String CSSStyleRule::selectorText() const { return writtenRelative_ ? serializeWrittenRelative(*selectors_) : selectors_->serialize(); }

void CSSStyleRule::setSelectorText(const String& text) {
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text.view());
  CSSStyleSheet* sheet = parentStyleSheet();
  SelectorParserContext ctx{sheet ? sheet->mode() : ParserMode::Standards, sheet ? &sheet->namespaces() : nullptr,
                            parentRule() && parentRule()->type() == Type::Style, false, false, true};
  if (auto list = parseSelectorList(tokens->range(), ctx)) {
    selectors_ = std::move(list);
    writtenRelative_ = false;
    didMutate();
  }
}

CSSStyleDeclaration* CSSStyleRule::style() {
  if (!style_) style_ = PropertySetCSSStyleDeclaration::forRule(*properties_, *this);
  return style_.get();
}

// CSSOM §6.4.4 + CSS Nesting 1 §3.3: declarations first, then nested rules.
String CSSStyleRule::cssText() const {
  if (children_.empty()) return block(selectorText(), properties_->cssText());
  StringBuilder b;
  b.append(selectorText());
  b.append(indented(children_, properties_->cssText()));
  return b.releaseString();
}

CSSStyleDeclaration* CSSDeclarationsRule::style() {
  if (!style_) style_ = PropertySetCSSStyleDeclaration::forRule(*properties_, *this);
  return style_.get();
}

String CSSKeyframeRule::keyText() const {
  StringBuilder b;
  for (size_t i = 0; i < offsets_.size(); ++i) {
    if (i) b.append(", ");
    if (!offsets_[i].rangeName.isNull()) {
      b.append(offsets_[i].rangeName.string());
      b.append(u' ');
    }
    b.append(serializeNumber(offsets_[i].percent));
    b.append(u'%');
  }
  return b.releaseString();
}

// CSS Animations 1 §3: <keyframe-selector># = from | to | <percentage [0,100]> | <timeline-range-name> <percentage>.
std::optional<std::vector<CSSKeyframeRule::Offset>> CSSKeyframeRule::parseKeyText(TokenRange r) {
  std::vector<Offset> out;
  r = r.trimmed();
  while (true) {
    r.consumeWhitespace();
    const Token& t = r.consumeIncludingWhitespace();
    Offset o;
    if (t.type == TokenType::Ident && identEquals(t.value, "from")) {
      o.percent = 0;
    } else if (t.type == TokenType::Ident && identEquals(t.value, "to")) {
      o.percent = 100;
    } else if (t.type == TokenType::Ident && r.peek().type == TokenType::Percentage &&
               (identEquals(t.value, "cover") || identEquals(t.value, "contain") || identEquals(t.value, "entry") ||
                identEquals(t.value, "exit") || identEquals(t.value, "entry-crossing") || identEquals(t.value, "exit-crossing"))) {
      o.rangeName = AtomicString(String(t.value).toLowerASCII());
      o.percent = r.consumeIncludingWhitespace().number;
    } else if (t.type == TokenType::Percentage && t.number >= 0 && t.number <= 100) {
      o.percent = t.number;
    } else {
      return std::nullopt;
    }
    out.push_back(std::move(o));
    if (r.atEnd()) return out;
    if (r.consume().type != TokenType::Comma) return std::nullopt;
  }
}

void CSSKeyframeRule::setKeyText(const String& text, ExceptionState& es) {
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text.view());
  auto offsets = parseKeyText(tokens->range());
  if (!offsets) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The key text is not a valid keyframe selector list.");
    return;
  }
  offsets_ = std::move(*offsets);
  didMutate();
}

String CSSKeyframeRule::cssText() const { return block(keyText(), properties_->cssText()); }

CSSRuleList* CSSKeyframesRule::cssRules() {
  if (!list_) list_ = makeRef<CSSRuleList>(&keyframes_, parentStyleSheet());
  return list_.get();
}

CSSKeyframeRule* CSSKeyframesRule::findRule(const String& keyText) const {
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(keyText.view());
  auto offsets = CSSKeyframeRule::parseKeyText(tokens->range());
  if (!offsets) return nullptr;
  String wanted = CSSKeyframeRule(*offsets, nullptr).keyText();
  for (size_t i = keyframes_.size(); i-- > 0;) {   // CSS Animations 1 §6.2: the last matching keyframe
    auto* k = static_cast<CSSKeyframeRule*>(keyframes_[i].get());
    if (k->keyText() == wanted) return k;
  }
  return nullptr;
}

void CSSKeyframesRule::appendRule(const String& text) {
  ExceptionState es;
  RefPtr<CSSRule> rule = parseRuleText(text, parentStyleSheet(), this, es);
  if (rule && rule->type() == Type::Keyframe) {
    appendKeyframe(RefPtr<CSSKeyframeRule>(static_cast<CSSKeyframeRule*>(rule.get())));
    didMutate();
  }
}

void CSSKeyframesRule::deleteRule(const String& keyText) {
  CSSKeyframeRule* k = findRule(keyText);
  if (!k) return;
  for (size_t i = 0; i < keyframes_.size(); ++i) {
    if (keyframes_[i].get() == k) {
      keyframes_[i]->setParent(nullptr, nullptr);
      keyframes_.erase(keyframes_.begin() + i);
      didMutate();
      return;
    }
  }
}

void CSSKeyframesRule::appendKeyframe(RefPtr<CSSKeyframeRule> k) {
  k->setParent(this, parentStyleSheet());
  keyframes_.push_back(std::move(k));
}

void CSSKeyframesRule::setParent(CSSRule* parentRule, CSSStyleSheet* sheet) {
  CSSRule::setParent(parentRule, sheet);
  for (RefPtr<CSSRule>& k : keyframes_) k->setParent(this, sheet);
}

String CSSKeyframesRule::cssText() const {
  StringBuilder b;
  b.append(prefixed_ ? "@-webkit-keyframes " : "@keyframes ");
  b.append(serializeIdentifier(name_.view()));
  b.append(" { \n");   // Blink's spelling: a space before the newline
  for (const RefPtr<CSSRule>& k : keyframes_) {
    b.append("  ");
    b.append(k->cssText());
    b.append(u'\n');
  }
  b.append(u'}');
  return b.releaseString();
}

String CSSMarginRule::cssText() const { return block("@" + name_.string(), properties_->cssText()); }

bool isChromePageSelector(const String& text) {
  size_t colon = text.find(u':');
  if (colon == StringView::npos) return true;
  StringView pseudo = text.view().substr(colon);
  return pseudo == u":first" || pseudo == u":left" || pseudo == u":right";
}

void CSSPageRule::setSelectorText(const String& text) {
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text.view());
  TokenRange r = tokens->range().trimmed();
  if (r.atEnd()) {   // "" is the empty page selector list (no restriction)
    selectors_ = nullptr;
    didMutate();
  } else if (auto list = parsePageSelectors(r); list && list->size() == 1 && isChromePageSelector(list->serialize())) {
    selectors_ = std::move(list);
    didMutate();
  }
}

CSSStyleDeclaration* CSSPageRule::style() {
  if (!style_) style_ = PropertySetCSSStyleDeclaration::forRule(*properties_, *this);
  return style_.get();
}

// One-line "prefix { part part }" with the parts (declarations, then child rules) separated by a space.
static String inlineBlock(const String& prefix, const std::vector<String>& parts) {
  StringBuilder b;
  b.append(prefix);
  b.append(" {");
  for (const String& p : parts) {
    if (p.isEmpty()) continue;
    b.append(u' ');
    b.append(p);
  }
  b.append(" }");
  return b.releaseString();
}

String CSSPageRule::cssText() const {
  String prefix = selectorText().isEmpty() ? String("@page") : "@page " + selectorText();
  std::vector<String> parts{properties_->cssText(), descriptors_.cssText()};
  for (const RefPtr<CSSRule>& c : children_) parts.push_back(c->cssText());
  return inlineBlock(prefix, parts);
}

String CSSPositionTryRule::cssText() const { return block("@position-try " + name_.string(), properties_->cssText()); }

// --- at-rules ------------------------------------------------------------------------------

MediaList* CSSImportRule::media() {
  if (!mediaList_)
    mediaList_ = makeRef<MediaList>([this] { return media_; },
                                    [this](RefPtr<const MediaQuerySet> m) { media_ = std::move(m); didMutate(); },
                                    parentStyleSheet());
  return mediaList_.get();
}

void CSSImportRule::setStyleSheet(RefPtr<CSSStyleSheet> sheet) {
  sheet_ = std::move(sheet);
  didMutate();
}

String CSSImportRule::cssText() const {
  StringBuilder b;
  b.append("@import ");
  b.append(serializeURL(href_.view()));
  if (layer_) {
    b.append(layer_->isEmpty() ? String(" layer") : " layer(" + layer_->string() + ")");
  }
  if (!supportsText_.isNull()) {
    b.append(" supports(");
    b.append(supportsText_);
    b.append(u')');
  }
  String media = media_->serialize();
  if (!media.isEmpty()) {
    b.append(u' ');
    b.append(media);
  }
  b.append(u';');
  return b.releaseString();
}

MediaList* CSSMediaRule::media() {
  if (!mediaList_)
    mediaList_ = makeRef<MediaList>([this] { return media_; }, [this](RefPtr<const MediaQuerySet> m) { setMediaQueries(std::move(m)); },
                                    parentStyleSheet());
  return mediaList_.get();
}

String CSSMediaRule::cssText() const { return "@media " + conditionText() + childrenText(); }
String CSSSupportsRule::cssText() const { return "@supports " + condition_ + childrenText(); }

String CSSContainerRule::containerName() const {
  StringBuilder b;
  for (size_t i = 0; i < query_->names().size(); ++i) {
    if (i) b.append(", ");
    b.append(query_->names()[i].string());
  }
  return b.releaseString();
}

String CSSContainerRule::containerQuery() const {
  String all = query_->serialize(), name = containerName();
  if (name.isEmpty()) return all;
  return all.length() > name.length() ? all.substring(name.length() + 1) : String::emptyString();
}

String CSSContainerRule::cssText() const { return "@container " + conditionText() + childrenText(); }

String CSSLayerBlockRule::cssText() const {
  return (name_.isEmpty() ? String("@layer") : "@layer " + name_.string()) + childrenText();
}

String CSSLayerStatementRule::cssText() const {
  StringBuilder b;
  b.append("@layer ");
  for (size_t i = 0; i < names_.size(); ++i) {
    if (i) b.append(", ");
    b.append(names_[i].string());
  }
  b.append(u';');
  return b.releaseString();
}

String CSSScopeRule::cssText() const {
  StringBuilder b;
  b.append("@scope");
  if (start_) {
    b.append(" (");
    b.append(startRelative_ ? serializeWrittenRelative(*start_) : start_->serialize());
    b.append(u')');
  }
  if (end_) {
    b.append(" to (");
    b.append(endRelative_ ? serializeWrittenRelative(*end_) : end_->serialize());
    b.append(u')');
  }
  b.append(childrenText());
  return b.releaseString();
}

String CSSStartingStyleRule::cssText() const { return "@starting-style" + childrenText(); }

CSSFontFaceRule::~CSSFontFaceRule() {
  if (style_) style_->clearOwner();
}

CSSStyleDeclaration* CSSFontFaceRule::style() {
  if (!style_) style_ = makeRef<DescriptorStyleDeclaration>(descriptors_, *this, "font-face");
  return style_.get();
}

String CSSFontFaceRule::cssText() const { return block("@font-face", descriptors_.cssText()); }

String CSSNamespaceRule::cssText() const {
  StringBuilder b;
  b.append("@namespace ");
  if (!prefix_.isEmpty()) {
    b.append(serializeIdentifier(prefix_.view()));
    b.append(u' ');
  }
  b.append(serializeURL(uri_.view()));
  b.append(u';');
  return b.releaseString();
}

String CSSDescriptorRule::cssText() const {
  const char* at = type() == Type::CounterStyle ? "@counter-style " : type() == Type::Property ? "@property "
                   : type() == Type::FontPaletteValues ? "@font-palette-values " : "@view-transition";
  String prefix = String(at) + name_.string();
  return block(prefix, descriptors_.cssText());
}

String CSSPropertyRule::syntax() const {
  const CSSValue* v = descriptors_.find("syntax");
  return v && v->kind() == CSSValue::Kind::String ? v->to<CSSStringValue>().value() : String::emptyString();
}

bool CSSPropertyRule::inherits() const { return descriptors_.text("inherits") == "true"; }

String CSSPropertyRule::initialValue() const {
  const CSSValue* v = descriptors_.find("initial-value");
  return v ? v->cssText() : String();
}

std::vector<String> CSSViewTransitionRule::types() const {
  String t = descriptors_.text("types");
  return t.isEmpty() || t == "none" ? std::vector<String>() : t.splitOnWhitespace();
}

String CSSFontFeatureValuesRule::cssText() const {
  std::vector<String> parts;
  for (const Block& blk : blocks_) parts.push_back("@" + blk.featureType.string() + " { " + blk.values.cssText() + " }");
  return inlineBlock("@font-feature-values " + families_, parts);
}

String CSSFunctionDeclarations::cssText() const {
  String locals = properties_->cssText(), desc = descriptors_.cssText();
  return locals.isEmpty() || desc.isEmpty() ? locals + desc : locals + " " + desc;
}

String CSSFunctionRule::cssText() const {
  StringBuilder b;
  b.append("@function ");
  b.append(name_.string());
  b.append(u'(');
  for (size_t i = 0; i < params_.size(); ++i) {
    if (i) b.append(", ");
    b.append(params_[i].name.string());
    if (params_[i].syntax != "*") {
      b.append(u' ');
      b.append(params_[i].syntax);
    }
    if (!params_[i].defaultValue.isNull()) {
      b.append(": ");
      b.append(params_[i].defaultValue);
    }
  }
  b.append(u')');
  if (returnType_ != "*") {
    b.append(" returns ");
    b.append(returnType_);
  }
  std::vector<String> parts;
  for (const RefPtr<CSSRule>& c : children_) parts.push_back(c->cssText());
  return inlineBlock(b.releaseString(), parts);
}

}  // namespace web::css
