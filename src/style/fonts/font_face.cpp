#include "style/fonts/font_face.h"

#include <algorithm>
#include <cmath>

#include "base/event_loop.h"
#include "css/om/css_rule.h"
#include "css/om/css_style_sheet.h"
#include "dom/document.h"
#include "dom/execution_context.h"
#include "dom/promise_hooks.h"
#include "fonts/font_database.h"
#include "loader/resource_loader.h"

namespace web::style {

namespace {

constexpr double kBlockPeriod = 3.0;       // Fonts 4 §4.7: the long block period (auto, block) and the fallback swap period
constexpr double kShortBlockPeriod = 0.1;  // fallback and optional
constexpr size_t kMaxInstances = 32;       // variable-font instances kept per face

uint32_t be32(ByteSpan b, size_t at) {
  return at + 4 <= b.size() ? (uint32_t(b[at]) << 24) | (uint32_t(b[at + 1]) << 16) | (uint32_t(b[at + 2]) << 8) | b[at + 3] : 0;
}
uint32_t be16(ByteSpan b, size_t at) { return at + 2 <= b.size() ? (uint32_t(b[at]) << 8) | b[at + 1] : 0; }

// Chrome sanitizes every web font with OTS, which rejects an sfnt whose table directory reaches outside the file (a
// truncated download) and one whose last table lacks its padding. WOFF and WOFF2 are length-checked by their decoders.
bool sfntIsComplete(ByteSpan b) {
  if (b.size() < 12) return false;
  uint32_t tag = be32(b, 0);
  if (tag == 0x774F4646 || tag == 0x774F4632) return true;  // 'wOFF', 'wOF2'
  auto checkFont = [&](size_t base) {
    uint32_t tables = be16(b, base + 4);
    if (tables == 0 || base + 12 + size_t(16) * tables > b.size()) return false;
    size_t end = 0;
    for (uint32_t i = 0; i < tables; ++i) {
      size_t record = base + 12 + size_t(16) * i;
      uint64_t offset = be32(b, record + 8), length = be32(b, record + 12);
      if (offset + length > b.size()) return false;
      end = std::max<size_t>(end, static_cast<size_t>(offset + length));
    }
    return b.size() >= ((end + 3) & ~size_t(3));  // the padding of the final table
  };
  if (tag == 0x74746366) {  // 'ttcf'
    uint32_t fonts = be32(b, 8);
    if (fonts == 0 || fonts > 256 || 12 + size_t(4) * fonts > b.size()) return false;
    for (uint32_t i = 0; i < fonts; ++i)
      if (!checkFont(be32(b, 12 + size_t(4) * i))) return false;
    return true;
  }
  return checkFont(0);
}

RefPtr<fonts::FontData> decodeFontBytes(RefPtr<SharedBuffer> bytes) {
  if (!bytes || !sfntIsComplete(bytes->span())) return nullptr;
  return fonts::FontData::loadFromMemory(std::move(bytes));
}

}  // namespace

// The loader callbacks for the source being fetched.
class FontFace::FetchClient final : public loader::ResourceClient {
 public:
  explicit FetchClient(FontFace& owner) : owner_(&owner) {}
  void loadFinished(loader::Resource& r) override { owner_->sourceFetched(*this, RefPtr<loader::Resource>(&r), true); }
  void loadFailed(loader::Resource& r, loader::LoadError) override { owner_->sourceFetched(*this, RefPtr<loader::Resource>(&r), false); }
  FontFace* owner_;
  RefPtr<loader::Resource> resource;
};

FontFace::~FontFace() {
  if (fetch_ && fetch_->resource) {
    fetch_->resource->removeClient(fetch_.get());
    if (fetch_->resource->clientCount() == 0) fetch_->resource->cancel();
  }
  if (delayingLoadEvent_ && document_) document_->decrementLoadEventDelayCount();
}

// --- construction --------------------------------------------------------------------------------------------

bool FontFace::applyDescriptors(const FontFaceDescriptors& d) {
  bool ok = true;
  auto take = [&](std::string_view name, const String& text) {
    auto normalized = normalizeFaceDescriptor(name, text);
    if (!normalized) {
      ok = false;
      return;
    }
    assign(name, *normalized);
  };
  take("style", d.style);
  take("weight", d.weight);
  take("stretch", d.stretch);
  take("unicodeRange", d.unicodeRange);
  take("featureSettings", d.featureSettings);
  take("variationSettings", d.variationSettings);
  take("display", d.display);
  take("ascentOverride", d.ascentOverride);
  take("descentOverride", d.descentOverride);
  take("lineGapOverride", d.lineGapOverride);
  return ok;
}

// Stores one normalized descriptor and refreshes the numeric form matching reads.
void FontFace::assign(std::string_view name, const String& n) {
  if (name == "family") {
    family_ = n;  // a CSS-connected face: the rule's serialized font-family
    familyName_ = familyNameFromDescriptor(n);
  } else if (name == "style") {
    style_ = n;
    FontStyleCaps c = caps_;
    if (parseStyleCaps(n, c)) caps_.kind = c.kind, caps_.obliqueMin = c.obliqueMin, caps_.obliqueMax = c.obliqueMax;
  } else if (name == "weight") {
    weight_ = n;
    parseWeightRange(n, caps_.weightMin, caps_.weightMax);
  } else if (name == "stretch") {
    stretch_ = n;
    parseWidthRange(n, caps_.widthMin, caps_.widthMax);
  } else if (name == "unicodeRange") {
    unicodeRange_ = n;
    ranges_ = parseUnicodeRanges(n);
  } else if (name == "featureSettings") {
    featureSettings_ = n;
  } else if (name == "variationSettings") {
    variationSettings_ = n;
  } else if (name == "display") {
    display_ = n;
    fontDisplay_ = parseFontDisplay(n);
  } else if (name == "ascentOverride") {
    ascentOverride_ = n;
    ascent_ = parsePercentFraction(n);
  } else if (name == "descentOverride") {
    descentOverride_ = n;
    descent_ = parsePercentFraction(n);
  } else if (name == "lineGapOverride") {
    lineGapOverride_ = n;
    lineGap_ = parsePercentFraction(n);
  } else if (name == "sizeAdjust") {
    sizeAdjust_ = parsePercentFraction(n);
  }
}

bool FontFace::parseSource(const String& text) {
  auto normalized = normalizeFaceDescriptor("src", text);
  if (!normalized) return false;
  sources_ = parseSourceList(*normalized);
  return !sources_.empty();
}

void FontFace::failParse() {
  // §2.1 steps: "reject the font face's [[FontStatusPromise]] with a DOMException named SyntaxError, and set status to
  // error".
  setStatus(Status::Error, DOMExceptionCode::SyntaxError);
}

RefPtr<FontFace> FontFace::create(dom::ExecutionContext& context, const String& family, const Source& source,
                                  const FontFaceDescriptors& descriptors, ExceptionState&) {
  RefPtr<FontFace> face = adoptRef(new FontFace());
  face->loaded_ = Promise::create();
  face->document_ = RefPtr<dom::Document>(context.responsibleDocument());
  face->baseURL_ = context.baseURL();
  bool ok = true;
  face->setFamilyName(family);  // a literal name, never a parse error (Chrome)
  ok &= face->applyDescriptors(descriptors);
  if (const String* text = std::get_if<String>(&source)) {
    ok &= face->parseSource(*text);
    // Chrome drops sources whose format() or tech() it cannot use while parsing; none left is a parse error.
    bool usable = false;
    for (const FontFaceSourceEntry& e : face->sources_) usable |= e.supported();
    if (!ok || !usable) face->failParse();
    return face;
  }
  if (!ok) {
    face->failParse();
    return face;
  }
  // §2.1 BufferSource: the bytes are the font; invalid data is a SyntaxError. Valid data is loaded at once.
  const Bytes& bytes = std::get<Bytes>(source);
  RefPtr<fonts::FontData> data = decodeFontBytes(SharedBuffer::create(ByteSpan(bytes.data(), bytes.size())));
  if (!data) {
    face->setStatus(Status::Error, DOMExceptionCode::SyntaxError);
  } else {
    face->data_ = data;
    face->setStatus(Status::Loaded);
  }
  return face;
}

String FontFace::snapshotOf(const css::CSSFontFaceRule& rule, const dom::Document& document) {
  const css::CSSStyleSheet* sheet = rule.parentStyleSheet();
  const url::URL& base = sheet && sheet->baseURL().isValid() ? sheet->baseURL() : document.baseURL();
  return rule.descriptors().cssText() + String(" @") + base.toString();
}

RefPtr<FontFace> FontFace::createForRule(dom::Document& document, const css::CSSFontFaceRule& rule) {
  const css::CSSDescriptors& d = rule.descriptors();
  // Fonts 4 §4.1: an @font-face rule without a font-family and a src descriptor is invalid and ignored.
  String family = d.text("font-family"), src = d.text("src");
  if (family.isEmpty() || src.isEmpty()) return nullptr;
  RefPtr<FontFace> face = adoptRef(new FontFace());
  face->loaded_ = Promise::create();
  face->document_ = RefPtr<dom::Document>(&document);
  face->cssConnected_ = true;
  face->rule_ = &rule;
  const css::CSSStyleSheet* sheet = rule.parentStyleSheet();
  face->baseURL_ = sheet && sheet->baseURL().isValid() ? sheet->baseURL() : document.baseURL();
  face->ruleSnapshot_ = snapshotOf(rule, document);
  face->assign("family", family);
  static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
      {"style", "font-style"},           {"weight", "font-weight"},       {"stretch", "font-stretch"},
      {"unicodeRange", "unicode-range"}, {"featureSettings", "font-feature-settings"}, {"variationSettings", "font-variation-settings"},
      {"display", "font-display"},       {"ascentOverride", "ascent-override"}, {"descentOverride", "descent-override"},
      {"lineGapOverride", "line-gap-override"}, {"sizeAdjust", "size-adjust"}};
  for (const auto& [idl, css] : kNames) {
    String text = d.text(css);
    if (!text.isEmpty()) face->assign(idl, text);
  }
  if (!face->parseSource(src)) return nullptr;
  return face;
}

// --- descriptor setters -----------------------------------------------------------------------------------------

void FontFace::setDescriptor(std::string_view idlName, const String& text, ExceptionState& es) {
  auto normalized = normalizeFaceDescriptor(idlName, text);
  if (!normalized) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String("Failed to set the '") + String::fromLatin1(idlName) + "' property on 'FontFace': Failed to set '" + text +
                             "' as a property value.");
    return;
  }
  assign(idlName, *normalized);
  notifyChanged();
}

void FontFace::setFamily(const String& v, ExceptionState&) {
  setFamilyName(v);
  notifyChanged();
}

void FontFace::setFamilyName(const String& name) {
  familyName_ = name;
  family_ = serializeFaceFamilyName(name);
}
void FontFace::setStyle(const String& v, ExceptionState& es) { setDescriptor("style", v, es); }
void FontFace::setWeight(const String& v, ExceptionState& es) { setDescriptor("weight", v, es); }
void FontFace::setStretch(const String& v, ExceptionState& es) { setDescriptor("stretch", v, es); }
void FontFace::setUnicodeRange(const String& v, ExceptionState& es) { setDescriptor("unicodeRange", v, es); }
void FontFace::setFeatureSettings(const String& v, ExceptionState& es) { setDescriptor("featureSettings", v, es); }
void FontFace::setVariationSettings(const String& v, ExceptionState& es) { setDescriptor("variationSettings", v, es); }
void FontFace::setDisplay(const String& v, ExceptionState& es) { setDescriptor("display", v, es); }
void FontFace::setAscentOverride(const String& v, ExceptionState& es) { setDescriptor("ascentOverride", v, es); }
void FontFace::setDescentOverride(const String& v, ExceptionState& es) { setDescriptor("descentOverride", v, es); }
void FontFace::setLineGapOverride(const String& v, ExceptionState& es) { setDescriptor("lineGapOverride", v, es); }

std::optional<fonts::MetricsOverride> FontFace::metricsOverride() const {
  if (!ascent_ && !descent_ && !lineGap_ && !sizeAdjust_) return std::nullopt;
  // CSS Fonts 5 section 2.2-2.4: the overrides are fractions of the used font size, which size-adjust has already scaled
  // (Chrome: ascent-override 80% with size-adjust 120% at 24px gives 23.04px). fonts::Font applies the fractions to
  // that size-adjusted size, so the descriptor values go through as written.
  fonts::MetricsOverride o;
  o.sizeAdjust = sizeAdjust_ ? *sizeAdjust_ : 1.f;
  o.ascent = ascent_;
  o.descent = descent_;
  o.lineGap = lineGap_;
  return o;
}

// --- status and promises --------------------------------------------------------------------------------------

RefPtr<Promise> FontFace::loaded() {
  if (!loaded_) loaded_ = Promise::create();
  return loaded_;
}

RefPtr<Promise> FontFace::load() {
  startLoad();
  return loaded();
}

double FontFace::now() const { return document_ ? document_->eventLoop().now() : 0; }

void FontFace::setStatus(Status status, DOMExceptionCode error) {
  status_ = status;
  RefPtr<FontFace> keep(this);
  if (!loaded_) loaded_ = Promise::create();
  if (status == Status::Loaded) loaded_->resolve(WrappableRef::of(this));
  else if (status == Status::Error)
    loaded_->rejectWithDOMException(error == DOMExceptionCode::None ? DOMExceptionCode::NetworkError : error,
                                    error == DOMExceptionCode::SyntaxError ? String("A font face parse error occurred.")
                                                                           : String("A network error occurred."));
  // Fonts 4 section 2.4: Chrome marks the `loaded` promise of a failed face handled, so a script that only reads
  // `face.loaded` raises no unhandledrejection.
  if (status == Status::Error) dom::markPromiseHandled(*loaded_);
}

void FontFace::addClient(FontFaceClient* c) {
  if (std::find(clients_.begin(), clients_.end(), c) == clients_.end()) clients_.push_back(c);
}
void FontFace::removeClient(FontFaceClient* c) { clients_.erase(std::remove(clients_.begin(), clients_.end(), c), clients_.end()); }

void FontFace::notifyChanged() {
  instances_.clear();
  RefPtr<FontFace> keep(this);
  for (FontFaceClient* c : std::vector<FontFaceClient*>(clients_)) c->fontFaceChanged(*this);
}

void FontFace::whenSettled(std::function<void(FontFace&)> fn) {
  if (status_ == Status::Loaded || status_ == Status::Error) fn(*this);
  else settled_.push_back(std::move(fn));
}

// --- loading ---------------------------------------------------------------------------------------------------

// Fonts 4 §4.7 and Blink's RemoteFontFaceSource: the period a face is in, by time since the load began.
FontFace::Period FontFace::period() const {
  if (status_ != Status::Loading) return finishedIn_;
  double t = now() - loadStart_;
  switch (fontDisplay_) {
    case FontDisplay::Swap: return Period::Swap;
    case FontDisplay::Fallback: return t < kShortBlockPeriod ? Period::Block : t < kShortBlockPeriod + kBlockPeriod ? Period::Swap : Period::Failure;
    case FontDisplay::Optional: return t < kShortBlockPeriod ? Period::Block : Period::Failure;
    case FontDisplay::Auto:
    case FontDisplay::Block: return t < kBlockPeriod ? Period::Block : Period::Swap;
  }
  return Period::Swap;
}

void FontFace::schedulePeriodTimers() {
  if (!document_) return;
  std::vector<double> boundaries;
  switch (fontDisplay_) {
    case FontDisplay::Swap: break;
    case FontDisplay::Fallback: boundaries = {kShortBlockPeriod, kShortBlockPeriod + kBlockPeriod}; break;
    case FontDisplay::Optional: boundaries = {kShortBlockPeriod}; break;
    case FontDisplay::Auto:
    case FontDisplay::Block: boundaries = {kBlockPeriod}; break;
  }
  for (double at : boundaries) {
    RefPtr<FontFace> self(this);
    TimerId id = document_->eventLoop().postDelayedTask(
        TaskSource::Timer, at, [self] { if (self->status_ == Status::Loading) self->notifyChanged(); }, &document_->taskGroup());
    timers_.push_back(id);
  }
}

void FontFace::startLoad() {
  if (status_ != Status::Unloaded) return;
  selfRef_ = RefPtr<FontFace>(this);
  status_ = Status::Loading;
  loadStart_ = now();
  nextSource_ = 0;
  // Fonts requested before the load event delay it (Chrome), so headless dumps see loaded fonts.
  if (document_ && !document_->loadEventFinished()) {
    document_->incrementLoadEventDelayCount();
    delayingLoadEvent_ = true;
  }
  schedulePeriodTimers();
  for (FontFaceClient* c : std::vector<FontFaceClient*>(clients_)) c->fontFaceLoadStarted(*this);
  tryNextSource();
}

// local(): the installed face with that full or PostScript name (Fonts 4 §4.3.3); loaded synchronously.
bool FontFace::tryLocal(const FontFaceSourceEntry& source) {
  fonts::FontDatabase& db = fonts::FontDatabase::instance();
  const fonts::FaceRecord* rec = db.findByLocalName(source.value);
  if (!rec) return false;
  RefPtr<fonts::FontData> data = db.load(*rec);
  if (!data) return false;
  finish(data);
  return true;
}

// §2.4 "load a font face" step: try the sources in order until one yields a decodable font.
void FontFace::tryNextSource() {
  RefPtr<FontFace> keep(this);
  while (nextSource_ < sources_.size()) {
    const FontFaceSourceEntry source = sources_[nextSource_++];
    if (!source.supported()) continue;
    if (source.kind == FontFaceSourceEntry::Kind::Local) {
      if (tryLocal(source)) return;
      continue;
    }
    if (!document_) continue;  // no loader without a document (workers)
    url::URL url = url::URL::parse(source.value.view(), baseURL_.isValid() ? &baseURL_ : nullptr);
    if (!url.isValid()) continue;
    loader::ResourceRequest request;
    request.url = url;
    request.type = loader::ResourceType::Font;
    request.mode = loader::RequestMode::Cors;  // Fonts 4 §4.3: font fetches are CORS-enabled
    request.credentials = loader::CredentialsMode::SameOrigin;
    request.referrer = baseURL_.isValid() ? baseURL_ : document_->url();
    request.origin = document_->origin();
    request.priority = loader::Priority::High;
    fetch_ = std::make_unique<FetchClient>(*this);
    ++fetchCount_;
    RefPtr<loader::Resource> resource = document_->fetcher().fetch(request, fetch_.get());
    // A load that already finished delivered its callback synchronously and released fetch_.
    if (fetch_) fetch_->resource = resource;
    return;
  }
  fail(DOMExceptionCode::NetworkError);
}

void FontFace::sourceFetched(FetchClient& client, RefPtr<loader::Resource> resource, bool ok) {
  RefPtr<FontFace> keep(this);
  if (fetch_.get() != &client) return;
  std::unique_ptr<FetchClient> owned = std::move(fetch_);
  resource->removeClient(owned.get());
  RefPtr<fonts::FontData> data;
  if (ok) {
    const loader::ResourceResponse& response = resource->response();
    bool statusOk = response.status == 0 || (response.status >= 200 && response.status < 300);
    if (statusOk && resource->data() && resource->data()->size() > 0) data = decodeFontBytes(resource->data());
  }
  if (data) finish(data);
  else tryNextSource();
}

void FontFace::finish(RefPtr<fonts::FontData> data) {
  RefPtr<FontFace> keep(this);
  finishedIn_ = period();
  loadedInFailure_ = finishedIn_ == Period::Failure;
  data_ = std::move(data);
  instances_.clear();
  fetch_.reset();
  setStatus(Status::Loaded);
  for (TimerId t : timers_)
    if (document_) document_->eventLoop().cancelTimer(t);
  timers_.clear();
  for (FontFaceClient* c : std::vector<FontFaceClient*>(clients_)) c->fontFaceLoadFinished(*this);
  auto settled = std::move(settled_);
  settled_.clear();
  for (auto& fn : settled) fn(*this);
  if (delayingLoadEvent_) {
    delayingLoadEvent_ = false;
    document_->decrementLoadEventDelayCount();
  }
  selfRef_ = nullptr;
}

void FontFace::fail(DOMExceptionCode code) {
  RefPtr<FontFace> keep(this);
  finishedIn_ = period();
  fetch_.reset();
  setStatus(Status::Error, code);
  for (TimerId t : timers_)
    if (document_) document_->eventLoop().cancelTimer(t);
  timers_.clear();
  for (FontFaceClient* c : std::vector<FontFaceClient*>(clients_)) c->fontFaceLoadFinished(*this);
  auto settled = std::move(settled_);
  settled_.clear();
  for (auto& fn : settled) fn(*this);
  if (delayingLoadEvent_) {
    delayingLoadEvent_ = false;
    document_->decrementLoadEventDelayCount();
  }
  selfRef_ = nullptr;
}

// --- the font for a request ------------------------------------------------------------------------------------

// Fonts 4 §4.4-§4.6 and §7: a variable font is pinned to the face's descriptor ranges: the used weight, width and slant
// are the request clamped to the descriptor (so `font-weight: normal` pins wght to 400), and opsz follows
// font-optical-sizing. The author's font-variation-settings then win.
RefPtr<fonts::FontData> FontFace::fontDataFor(const fonts::FontDescription& desc) {
  if (!usable() || !data_) return nullptr;
  const auto& axes = data_->variationAxes();
  if (axes.empty()) return data_;
  constexpr uint32_t kWght = 0x77676874, kWdth = 0x77647468, kSlnt = 0x736C6E74, kItal = 0x6974616C, kOpsz = 0x6F70737A;
  std::vector<std::pair<uint32_t, float>> coords;
  bool hasItal = false;
  for (const auto& ax : axes) hasItal |= ax.tag == kItal;
  for (const auto& ax : axes) {
    float value = ax.defaultValue;
    bool set = true;
    switch (ax.tag) {
      case kWght: value = std::clamp(static_cast<float>(desc.weight), caps_.weightMin, caps_.weightMax); break;
      case kWdth: value = std::clamp(desc.width, caps_.widthMin, caps_.widthMax); break;
      case kSlnt:
        if (desc.style == fonts::FontStyle::Oblique && caps_.kind == FontStyleCaps::Kind::Oblique)
          value = -std::clamp(desc.obliqueAngle, caps_.obliqueMin, caps_.obliqueMax);
        else if (desc.style == fonts::FontStyle::Italic && !hasItal && caps_.kind != FontStyleCaps::Kind::Normal)
          value = -14.f;
        else value = 0;
        break;
      case kItal: value = desc.style == fonts::FontStyle::Italic && caps_.kind == FontStyleCaps::Kind::Italic ? 1.f : 0.f; break;
      case kOpsz: value = desc.opticalSizing == fonts::FontOpticalSizing::Auto ? desc.computedSize : ax.defaultValue; break;
      default: set = false;
    }
    for (const auto& v : desc.variations)
      if (v.first == ax.tag) {
        value = v.second;
        set = true;
      }
    if (set) coords.emplace_back(ax.tag, std::clamp(value, ax.minValue, ax.maxValue));
  }
  std::string key;
  for (const auto& c : coords) key += std::to_string(c.first) + "=" + std::to_string(c.second) + ";";
  auto it = instances_.find(key);
  if (it != instances_.end()) return it->second;
  RefPtr<fonts::FontData> instance = data_->instance(coords);
  if (instances_.size() >= kMaxInstances) instances_.clear();
  instances_[key] = instance;
  return instance;
}

}  // namespace web::style
