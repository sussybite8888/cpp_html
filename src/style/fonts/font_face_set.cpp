// FontFaceSet (CSS Font Loading 3 §4, CSS Fonts 4 §4-§5).
#include "style/fonts/font_face_set.h"

#include <algorithm>

#include "base/event_loop.h"
#include "css/om/css_rule.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "style/fonts/font_loading_glue.h"
#include "style/matched_properties_cache.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

uint32_t gGeneration = 0;  // shared by every set: FontCache has one global web-font generation

std::vector<uint32_t> codePointsOf(const String& text) {
  std::vector<uint32_t> out;
  StringView v = text.view();
  for (size_t i = 0; i < v.size(); ++i) {
    uint32_t c = v[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < v.size() && v[i + 1] >= 0xDC00 && v[i + 1] <= 0xDFFF) {
      c = 0x10000 + ((c - 0xD800) << 10) + (v[i + 1] - 0xDC00);
      ++i;
    }
    out.push_back(c);
  }
  return out;
}

String foldFamily(const String& name) { return fonts::FontDatabase::foldName(name); }

}  // namespace

struct FontFaceSet::ParsedFont {
  std::vector<String> families;  // unquoted, generic keywords dropped (they never name a web font)
  FontStyleRequest request;
};

FontFaceSet::FontFaceSet(dom::Document& document) : document_(&document) {
  ready_ = Promise::create();
  document.addContextDestroyedObserver(this);
  // `ready` also waits for the document to finish parsing: a listener schedules the check.
  readyStateListener_ = makeRef<dom::NativeEventListener>([this](dom::Event&) { scheduleReadyCheck(); });
  document.addEventListener(AtomicString("readystatechange"), readyStateListener_, false);
}

FontFaceSet::~FontFaceSet() {
  *alive_ = false;
  for (auto& f : faces_) f->removeClient(this);
  for (auto& f : cssFaces_) f->removeClient(this);
  if (document_) {
    document_->removeContextDestroyedObserver(this);
    document_->removeEventListener(AtomicString("readystatechange"), *readyStateListener_, false);
  }
}

void FontFaceSet::contextDestroyed(dom::ExecutionContext&) {
  document_ = nullptr;
  forgetStandaloneFontFaceSet(*this);
}

void FontFaceSet::traceJS(JSTracer& tracer) const {
  dom::EventTarget::traceJS(tracer);
  handlers_.trace(tracer);
}

void FontFaceSet::adopt(FontFace& face) { face.addClient(this); }
void FontFaceSet::release(FontFace& face) { face.removeClient(this); }

// --- CSS-connected faces -----------------------------------------------------------------------------------------

// CSS Fonts 4 §4.1 / Font Loading §2.2: each valid @font-face rule has a CSS-connected FontFace, in rule order.
// A rule that is still present and unchanged keeps its face (and its loaded state).
void FontFaceSet::rebuildFromRules(const std::vector<const css::CSSFontFaceRule*>& rules) {
  std::vector<RefPtr<FontFace>> next;
  bool changed = false;
  for (const css::CSSFontFaceRule* rule : rules) {
    if (!rule || !document_) continue;
    RefPtr<FontFace> reuse;
    String snapshot = FontFace::snapshotOf(*rule, *document_);
    for (auto& old : cssFaces_)
      if (old->rule() == rule && old->ruleSnapshot() == snapshot) {
        reuse = old;
        break;
      }
    if (!reuse) {
      reuse = FontFace::createForRule(*document_, *rule);
      if (!reuse) continue;
      adopt(*reuse);
      changed = true;
    }
    next.push_back(std::move(reuse));
  }
  if (next.size() != cssFaces_.size()) changed = true;
  for (auto& old : cssFaces_)
    if (std::find(next.begin(), next.end(), old) == next.end()) {
      release(*old);
      loadingFonts_.erase(std::remove(loadingFonts_.begin(), loadingFonts_.end(), old), loadingFonts_.end());
    }
  cssFaces_ = std::move(next);
  indexDirty_ = true;
  if (loading_ && loadingFonts_.empty()) scheduleDone();
  if (changed) invalidate();
}

// Blink's CSSConnectedFontFaceList(): reading the set brings the @font-face rules up to date first.
void FontFaceSet::syncRules() const {
  if (!document_ || inSync_ || !document_->renderingHost()) return;
  StyleEngine& engine = StyleEngine::from(*document_);
  if (!engine.needsStyleRecalc()) return;
  inSync_ = true;
  engine.recalcStyle();  // updates the active sheets (and so rebuildFromRules) like Blink's UpdateActiveStyle()
  inSync_ = false;
}

std::vector<RefPtr<FontFace>> FontFaceSet::faces() const {
  syncRules();
  std::vector<RefPtr<FontFace>> all = cssFaces_;
  all.insert(all.end(), faces_.begin(), faces_.end());
  return all;
}

bool FontFaceSet::has(const FontFace& face) const {
  syncRules();
  return contains(face);
}

bool FontFaceSet::contains(const FontFace& face) const {
  auto same = [&](const RefPtr<FontFace>& f) { return f.get() == &face; };
  return std::any_of(cssFaces_.begin(), cssFaces_.end(), same) || std::any_of(faces_.begin(), faces_.end(), same);
}

// §4.1 add(): a face already in the set is skipped; a CSS-connected one cannot be added (InvalidModificationError);
// a loading face starts a loading episode.
RefPtr<FontFaceSet> FontFaceSet::add(RefPtr<FontFace> face, ExceptionState& es) {
  RefPtr<FontFaceSet> self(this);
  if (!face || has(*face)) return self;
  if (face->isCSSConnected()) {
    es.throwDOMException(DOMExceptionCode::InvalidModificationError, "Cannot add a CSS-connected FontFace to a FontFaceSet.");
    return self;
  }
  faces_.push_back(face);
  adopt(*face);
  indexDirty_ = true;
  if (face->status() == FontFace::Status::Loading) {
    loadingFonts_.push_back(face);
    if (!loading_) switchToLoading();
  }
  invalidate();
  return self;
}

void FontFaceSet::setlikeAdd(RefPtr<FontFace> face) {
  ExceptionState ignored;  // the setlike mutator cannot throw: a CSS-connected face is silently not added
  add(std::move(face), ignored);
}

// §4.1 delete(): CSS-connected faces are not removable; a face leaving the loading list may end the episode.
bool FontFaceSet::deleteFace(RefPtr<FontFace> face) {
  if (!face || face->isCSSConnected()) return false;
  auto it = std::find(faces_.begin(), faces_.end(), face);
  if (it == faces_.end()) return false;
  RefPtr<FontFace> keep = *it;
  faces_.erase(it);
  release(*keep);
  indexDirty_ = true;
  for (auto* list : {&loadingFonts_, &loadedFonts_, &failedFonts_}) list->erase(std::remove(list->begin(), list->end(), keep), list->end());
  if (loading_ && loadingFonts_.empty()) scheduleDone();
  invalidate();
  return true;
}

void FontFaceSet::clear() {
  if (faces_.empty()) return;
  std::vector<RefPtr<FontFace>> all = faces_;
  for (auto& f : all) deleteFace(f);
}

// --- indexing and matching ----------------------------------------------------------------------------------------

void FontFaceSet::buildIndex() {
  if (!indexDirty_) return;
  indexDirty_ = false;
  byFamily_.clear();
  for (auto* list : {&cssFaces_, &faces_})
    for (auto& f : *list) byFamily_[foldFamily(f->familyName())].push_back(f.get());
}

std::vector<FontFace*> FontFaceSet::candidates(const String& family) {
  buildIndex();
  auto it = byFamily_.find(foldFamily(family));
  return it == byFamily_.end() ? std::vector<FontFace*>() : it->second;
}

namespace {

FontStyleRequest requestFor(const fonts::FontDescription& d) {
  FontStyleRequest r;
  r.weight = static_cast<float>(d.weight);
  r.width = d.width;
  r.kind = d.style == fonts::FontStyle::Italic ? FontStyleCaps::Kind::Italic
           : d.style == fonts::FontStyle::Oblique ? FontStyleCaps::Kind::Oblique
                                                  : FontStyleCaps::Kind::Normal;
  r.oblique = d.obliqueAngle;
  return r;
}

// The face of a style-matched group a request uses. Faces of one group differ in unicode-range (CSS Fonts 4 §5.2:
// "later @font-face rules win for a character both cover"). FontList asks for one face per family, so this picks the
// one that serves the text most pages are made of: the last-declared face whose range covers Basic Latin, else the
// last-declared one.
FontFace* pickFromGroup(const std::vector<FontFace*>& group) {
  FontFace* latin = nullptr;
  for (FontFace* f : group)
    if (rangesContainAny(f->unicodeRanges(), 0x20, 0x7E)) latin = f;
  return latin ? latin : group.empty() ? nullptr : group.back();
}

}  // namespace

std::vector<FontFace*> FontFaceSet::matchedFaces(const fonts::FontDescription& desc, const String& family) {
  std::vector<FontFace*> usable;
  for (FontFace* f : candidates(family))
    if (f->status() != FontFace::Status::Error) usable.push_back(f);
  std::vector<FontStyleCaps> caps;
  for (FontFace* f : usable) caps.push_back(f->caps());
  std::vector<FontFace*> out;
  for (size_t i : matchFontStyle(caps, requestFor(desc))) out.push_back(usable[i]);
  return out;
}

FontFace* FontFaceSet::selectFace(const fonts::FontDescription& desc, const String& family) {
  return pickFromGroup(matchedFaces(desc, family));
}

// CSS Fonts 4 §5.2 + §4.7. The face is picked by style, its load starts the first time it is needed (the FontList of a
// style that uses the family), and `stillLoading` is true while the face is in its block period: the FontList then
// stands in an invisible fallback with the fallback's metrics.
RefPtr<fonts::FontData> FontFaceSet::matchWebFont(const fonts::FontDescription& desc, const String& family, bool& stillLoading) {
  stillLoading = false;
  matchCalled_ = true;
  scheduleReadyCheck();
  FontFace* face = selectFace(desc, family);
  if (!face) return nullptr;
  RefPtr<FontFace> keep(face);
  if (face->status() == FontFace::Status::Unloaded) {
    struct Guard {
      bool& flag;
      ~Guard() { flag = false; }
    } guard{inMatch_};
    inMatch_ = true;
    face->startLoad();
  }
  switch (face->status()) {
    case FontFace::Status::Loading: stillLoading = face->period() == FontFace::Period::Block; return nullptr;
    case FontFace::Status::Loaded: return face->fontDataFor(desc);
    default: return nullptr;
  }
}

namespace {
constexpr uint32_t kMaxCodePoint = 0x10FFFF;
}  // namespace

// One face as a segment: its state for the request, descriptors and unicode-range. An unloaded face carries the
// request that starts its load (with the same synchronous-completion guard as matchWebFont).
fonts::WebFontSegment FontFaceSet::segmentFor(FontFace& face, const fonts::FontDescription& desc) {
  fonts::WebFontSegment seg;
  for (const UnicodeRange& r : face.unicodeRanges()) seg.ranges.emplace_back(r.first, r.last);
  if (seg.ranges.size() == 1 && seg.ranges[0].first == 0 && seg.ranges[0].second >= kMaxCodePoint) seg.ranges.clear();
  seg.metricsOverride = face.metricsOverride();
  seg.faceStyle = fonts::WebFontSegment::FaceStyle{face.caps().weightMax, face.caps().kind != FontStyleCaps::Kind::Normal};
  switch (face.status()) {
    case FontFace::Status::Loaded:
      if (RefPtr<fonts::FontData> data = face.fontDataFor(desc)) {
        seg.state = fonts::WebFontSegment::State::Loaded;
        seg.data = std::move(data);
      }
      break;
    case FontFace::Status::Loading:
      seg.state = face.period() == FontFace::Period::Block ? fonts::WebFontSegment::State::Blocking : fonts::WebFontSegment::State::Fallback;
      break;
    case FontFace::Status::Unloaded:
      seg.state = fonts::WebFontSegment::State::Unloaded;
      seg.request = [this, alive = alive_, ref = RefPtr<FontFace>(&face), desc]() -> fonts::WebFontSegment {
        if (!*alive) return fonts::WebFontSegment();
        struct Guard {
          bool& flag;
          ~Guard() { flag = false; }
        } guard{inMatch_};
        inMatch_ = true;
        matchCalled_ = true;
        ref->startLoad();
        fonts::WebFontSegment after = segmentFor(*ref, desc);
        if (after.state == fonts::WebFontSegment::State::Unloaded) after.state = fonts::WebFontSegment::State::Fallback;
        after.request = nullptr;
        return after;
      };
      break;
    default: break;
  }
  return seg;
}

std::vector<fonts::WebFontSegment> FontFaceSet::matchWebFonts(const fonts::FontDescription& desc, const String& family) {
  matchCalled_ = true;
  scheduleReadyCheck();
  std::vector<FontFace*> group = matchedFaces(desc, family);
  std::vector<fonts::WebFontSegment> out;
  for (size_t i = group.size(); i-- > 0;) out.push_back(segmentFor(*group[i], desc));  // later @font-face rules win
  return out;
}

std::optional<fonts::MetricsOverride> FontFaceSet::metricsOverrideFor(const fonts::FontDescription& desc, const String& family) {
  FontFace* face = selectFace(desc, family);
  return face ? face->metricsOverride() : std::nullopt;
}

// --- load() and check() ----------------------------------------------------------------------------------------

// §4.3 "find the matching font faces": parse `font` as the `font` shorthand (Fonts 4 §6.? syntax; a system font, a
// missing size or family fails), keep its families (generic keywords never name a web font).
bool FontFaceSet::parseFont(const String& font, ParsedFont& out) const {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(font.view());
  if (!tokens || tokens->range().atEnd()) return false;
  // A CSS-wide keyword is no font (Chrome: SyntaxError for `inherit`, `initial`, ...).
  if (tokens->range().size() == 1 && tokens->range().peek().type == css::TokenType::Ident) {
    String word = String(tokens->range().peek().value).toLowerASCII();
    if (word == "inherit" || word == "initial" || word == "unset" || word == "revert" || word == "revert-layer") return false;
  }
  css::ParserContext ctx;
  std::vector<css::CSSPropertyValue> values;
  if (!css::parseDeclarationValue(css::PropertyId::Font, AtomicString(), tokens->range(), false, ctx, values)) return false;
  bool sawFamily = false;
  FontStyleCaps style;
  for (const css::CSSPropertyValue& v : values) {
    if (!v.value) continue;
    String text = v.value->cssText();
    switch (v.id) {
      case css::PropertyId::FontFamily:
        sawFamily = true;
        for (const String& item : splitTopLevelList(text)) {
          String name = familyNameFromDescriptor(item);
          bool quoted = item.length() >= 2 && (item[0] == '"' || item[0] == '\'');
          if (!quoted && fonts::FontDatabase::isGenericKeyword(name)) continue;
          if (!name.isEmpty()) out.families.push_back(name);
        }
        break;
      case css::PropertyId::FontWeight: {
        float lo = 400, hi = 400;
        if (parseWeightRange(text, lo, hi)) out.request.weight = lo;
        else if (text == "bolder") out.request.weight = 700;
        else if (text == "lighter") out.request.weight = 300;
        break;
      }
      case css::PropertyId::FontStyle:
        if (parseStyleCaps(text, style)) {
          out.request.kind = style.kind;
          out.request.oblique = style.obliqueMin;
        }
        break;
      case css::PropertyId::FontWidth: {
        float lo = 100, hi = 100;
        if (parseWidthRange(text, lo, hi)) out.request.width = lo;
        break;
      }
      default: break;
    }
  }
  return sawFamily;
}

std::vector<FontFace*> FontFaceSet::facesFor(const ParsedFont& font, const String& text) {
  std::vector<uint32_t> cps = codePointsOf(text);
  std::vector<FontFace*> out;
  for (const String& family : font.families) {
    std::vector<FontFace*> group = candidates(family);
    std::vector<FontStyleCaps> caps;
    for (FontFace* f : group) caps.push_back(f->caps());
    for (size_t i : matchFontStyle(caps, font.request)) {
      FontFace* f = group[i];
      if (!cps.empty() && !rangesIntersect(f->unicodeRanges(), cps)) continue;
      if (std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
    }
  }
  return out;
}

RefPtr<Promise> FontFaceSet::load(const String& font, const String& text, ExceptionState& es) {
  syncRules();
  ParsedFont parsed;
  if (!parseFont(font, parsed)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("Could not resolve '") + font + "' as a font.");
    return Promise::rejected(PromiseRejection::from(es));
  }
  std::vector<FontFace*> matching = facesFor(parsed, text);
  RefPtr<Promise> result = Promise::create();
  struct Shared {
    size_t remaining = 0;
    bool failed = false;
    std::vector<RefPtr<FontFace>> faces;
  };
  auto shared = std::make_shared<Shared>();
  for (FontFace* f : matching) shared->faces.push_back(f);
  shared->remaining = shared->faces.size();
  if (shared->faces.empty()) {
    result->resolve(std::vector<WrappableRef>());
    return result;
  }
  for (const RefPtr<FontFace>& face : std::vector<RefPtr<FontFace>>(shared->faces)) {
    face->startLoad();
    face->whenSettled([shared, result](FontFace& f) {
      shared->failed |= f.status() == FontFace::Status::Error;
      if (--shared->remaining > 0) return;
      if (shared->failed) {
        result->rejectWithDOMException(DOMExceptionCode::NetworkError, "A font face failed to load.");
        return;
      }
      std::vector<WrappableRef> refs;
      for (auto& face : shared->faces) refs.push_back(WrappableRef::of(face.get()));
      result->resolve(std::move(refs));
    });
  }
  return result;
}

bool FontFaceSet::check(const String& font, const String& text, ExceptionState& es) {
  syncRules();
  ParsedFont parsed;
  if (!parseFont(font, parsed)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("Could not resolve '") + font + "' as a font.");
    return false;
  }
  for (FontFace* f : facesFor(parsed, text))
    if (f->status() != FontFace::Status::Loaded) return false;
  return true;
}

// --- loading episodes, events, ready ---------------------------------------------------------------------------

void FontFaceSet::fontFaceLoadStarted(FontFace& face) {
  if (!contains(face)) return;
  RefPtr<FontFace> ref(&face);
  if (std::find(loadingFonts_.begin(), loadingFonts_.end(), ref) == loadingFonts_.end()) loadingFonts_.push_back(ref);
  if (!loading_) switchToLoading();
}

// §4.2 "switch the FontFaceSet to loading": status = loading, a fresh pending `ready` promise, a `loading` event.
void FontFaceSet::switchToLoading() {
  loading_ = true;
  loadedFonts_.clear();
  failedFonts_.clear();
  if (ready_ && !ready_->isPending()) ready_ = Promise::create();
  queueEvent("loading", {});
}

void FontFaceSet::fontFaceLoadFinished(FontFace& face) {
  RefPtr<FontFace> ref(&face);
  auto it = std::find(loadingFonts_.begin(), loadingFonts_.end(), ref);
  bool wasLoading = it != loadingFonts_.end();
  if (wasLoading) {
    loadingFonts_.erase(it);
    (face.status() == FontFace::Status::Loaded ? loadedFonts_ : failedFonts_).push_back(ref);
  }
  // A face that became usable (or failed) changes text that may already have been laid out with the fallback or an
  // invisible stand-in.
  if (!inMatch_) invalidate(face.familyName());
  if (wasLoading && loadingFonts_.empty()) scheduleDone();
}

void FontFaceSet::fontFaceChanged(FontFace& face) {
  indexDirty_ = true;  // a family or descriptor may have changed; also covers a display period ending
  invalidate(face.familyName());
}

void FontFaceSet::queueEvent(const char* type, std::vector<RefPtr<FontFace>> faces) {
  if (!document_) return;
  ++pendingEvents_;
  RefPtr<FontFaceSet> self(this);
  document_->eventLoop().postTask(
      TaskSource::DOMManipulation,
      [self, type = AtomicString(type), faces = std::move(faces)]() mutable {
        --self->pendingEvents_;
        FontFaceSetLoadEventInit init;
        init.fontfaces = std::move(faces);
        RefPtr<FontFaceSetLoadEvent> event = makeRef<FontFaceSetLoadEvent>(type, init);
        event->setTrusted(true);
        self->dispatchEvent(*event);
      },
      &document_->taskGroup());
}

// §4.2 "switch the FontFaceSet to loaded": from a task, `loadingdone` with the faces that loaded and, when some failed,
// `loadingerror` with those; then the `ready` promise resolves.
void FontFaceSet::scheduleDone() {
  if (doneScheduled_ || !document_) return;
  doneScheduled_ = true;
  ++pendingEvents_;
  RefPtr<FontFaceSet> self(this);
  document_->eventLoop().postTask(
      TaskSource::DOMManipulation,
      [self] {
        --self->pendingEvents_;
        self->doneScheduled_ = false;
        if (!self->loading_ || !self->loadingFonts_.empty()) return;  // a new load began meanwhile
        self->loading_ = false;
        std::vector<RefPtr<FontFace>> loaded = std::move(self->loadedFonts_), failed = std::move(self->failedFonts_);
        self->loadedFonts_.clear();
        self->failedFonts_.clear();
        auto fire = [&](const char* type, std::vector<RefPtr<FontFace>> faces) {
          FontFaceSetLoadEventInit init;
          init.fontfaces = std::move(faces);
          RefPtr<FontFaceSetLoadEvent> event = makeRef<FontFaceSetLoadEvent>(AtomicString(type), init);
          event->setTrusted(true);
          self->dispatchEvent(*event);
        };
        fire("loadingdone", std::move(loaded));
        if (!failed.empty()) fire("loadingerror", std::move(failed));
        self->maybeResolveReady();
      },
      &document_->taskGroup());
}

RefPtr<Promise> FontFaceSet::ready() {
  scheduleReadyCheck();
  return ready_;
}

// `ready` (§4.? "async notification that font loading and layout operations are done"): resolved once nothing is
// loading and the document has been parsed and laid out at least once (a FontList was resolved), or has completed.
void FontFaceSet::maybeResolveReady() {
  if (!ready_ || !ready_->isPending() || loading_ || !loadingFonts_.empty() || !document_) return;
  dom::DocumentReadyState state = document_->readyState();
  if (state == dom::DocumentReadyState::Loading) return;
  if (!matchCalled_ && state != dom::DocumentReadyState::Complete) return;
  ready_->resolve(WrappableRef::of(this));
}

void FontFaceSet::scheduleReadyCheck() {
  if (readyCheckScheduled_ || !document_ || !ready_ || !ready_->isPending()) return;
  readyCheckScheduled_ = true;
  RefPtr<FontFaceSet> self(this);
  document_->eventLoop().postTask(
      TaskSource::DOMManipulation,
      [self] {
        self->readyCheckScheduled_ = false;
        self->maybeResolveReady();
      },
      &document_->taskGroup());
}

// --- style invalidation ------------------------------------------------------------------------------------------

// ARCHITECTURE.md §8.2 "Web font loaded": a new generation drops FontCache's FontLists; the matched-properties cache
// is cleared (it holds styles with their lists); and the elements whose font-family list names `family` (every element
// when it is empty) are restyled. StyleResolverState records the generation in ComputedStyle::fontGeneration, so the
// recalculated style differs from the old one by a layout change and the layout tree reshapes the text (no reattach).
// For a family, StyleEngine::scheduleFontRefresh gives those elements and their descendants the new generation
// without the cascade where no value depends on the font's metrics.
void FontFaceSet::invalidate(const String& family) {
  generation_ = ++gGeneration;
  fonts::FontCache::instance().setWebFontGeneration(generation_);
  if (!document_) return;
  dom::Element* root = document_->documentElement();
  if (!root) return;
  if (document_->renderingHost()) StyleEngine::from(*document_).resolver().cache().clear();
  if (family.isEmpty()) {
    root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
    return;
  }
  String wanted = fonts::FontDatabase::foldName(family);
  std::vector<dom::Node*> stack{root};
  size_t visited = 0;
  while (!stack.empty() && visited < 2000000) {
    dom::Node* node = stack.back();
    stack.pop_back();
    ++visited;
    if (node->isElementNode()) {
      auto* element = static_cast<dom::Element*>(node);
      if (auto style = element->computedStyle()) {
        for (const String& name : style->fontDescription().families)
          if (fonts::FontDatabase::foldName(name) == wanted) {
            if (document_->renderingHost()) StyleEngine::from(*document_).scheduleFontRefresh(*element);
            else element->setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
            break;
          }
      }
    }
    for (dom::Node* child = dom::FlatTreeTraversal::firstChild(*node); child; child = dom::FlatTreeTraversal::nextSibling(*child)) stack.push_back(child);
  }
}

}  // namespace web::style
