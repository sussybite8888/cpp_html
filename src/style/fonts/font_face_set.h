// FontFaceSet: document.fonts and the web-font provider for FontCache (CSS Font Loading 3 §4, CSS Fonts 4 §4-§5).
// Declared by w0-style; owned by style-fontfaceset.
//
// One set per document (the StyleEngine owns it). It holds the CSS-connected faces built from the document's
// @font-face rules (in rule order) and the faces scripts add, groups them by family, picks the face for a
// FontDescription with CSS Fonts 4 §5.2 style matching, starts loads lazily when a face is first needed, runs the
// loading/loadingdone/loadingerror events and the `ready` promise, and tells the style system when a web font became
// usable (generation bump + restyle) or its font-display block period ended.
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "base/exception_state.h"
#include "base/promise.h"
#include "dom/event.h"
#include "dom/event_target.h"
#include "dom/execution_context.h"
#include "fonts/font.h"
#include "fonts/font_database.h"
#include "html/event_handlers.h"
#include "style/fonts/font_face.h"

namespace web::dom {
class Document;
}
namespace web::css {
class CSSFontFaceRule;
}

namespace web::style {

// FontFaceSetLoadEvent (§4.2) with the FontFaceSetLoadEventInit dictionary.
struct FontFaceSetLoadEventInit : dom::EventInit {
  std::vector<RefPtr<FontFace>> fontfaces;
};

class FontFaceSetLoadEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using Init = FontFaceSetLoadEventInit;
  FontFaceSetLoadEvent(const AtomicString& type, const FontFaceSetLoadEventInit& init) : Event(type, init), fontfaces_(init.fontfaces) {}
  // new FontFaceSetLoadEvent(type, init): script-made events are untrusted.
  static RefPtr<FontFaceSetLoadEvent> create(const String& type, const FontFaceSetLoadEventInit& init) {
    RefPtr<FontFaceSetLoadEvent> event = makeRef<FontFaceSetLoadEvent>(AtomicString(type), init);
    event->setTrusted(false);
    return event;
  }
  const char* interfaceName() const override { return "FontFaceSetLoadEvent"; }
  const std::vector<RefPtr<FontFace>>& fontfaces() const { return fontfaces_; }

 private:
  std::vector<RefPtr<FontFace>> fontfaces_;
};

class FontFaceSet final : public dom::EventTarget,
                          public fonts::WebFontProvider,
                          public FontFaceClient,
                          public dom::ContextDestroyedObserver {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class LoadStatus : uint8_t { Loading, Loaded };

  explicit FontFaceSet(dom::Document&);
  ~FontFaceSet() override;
  // StyleEngine on sheet changes: CSS-connected faces for `rules` (document order); faces for unchanged rules are kept.
  void rebuildFromRules(const std::vector<const css::CSSFontFaceRule*>&);

  // fonts::WebFontProvider (CSS Fonts 4 §5.2): the loaded face for the description, starting its load on first need.
  RefPtr<fonts::FontData> matchWebFont(const fonts::FontDescription&, const String& family, bool& stillLoading) override;
  std::optional<fonts::MetricsOverride> metricsOverrideFor(const fonts::FontDescription&, const String& family) override;
  // Every style-matched face of the family with its unicode-range, last declared first; FontList picks per cluster
  // and asks for the load of a face the first time text in its range needs it (CSS Fonts 4 section 5.2).
  std::vector<fonts::WebFontSegment> matchWebFonts(const fonts::FontDescription&, const String& family) override;
  // The face matchWebFont would use (tests, FontList); null when the family has no usable face.
  FontFace* selectFace(const fonts::FontDescription&, const String& family);
  // Every face of the family that style matching keeps for the request, split by unicode-range (CSS Fonts 4 §5.2).
  // A contract change request asks FontList to take all of them (see the report).
  std::vector<FontFace*> matchedFaces(const fonts::FontDescription&, const String& family);

  // --- CSS Font Loading API (§4): setlike<FontFace>, add/delete/clear, events, load/check/ready/status ---
  RefPtr<FontFaceSet> add(RefPtr<FontFace> face, ExceptionState&);
  bool deleteFace(RefPtr<FontFace> face);
  void clear();
  bool has(const FontFace& face) const;
  size_t size() const {
    syncRules();
    return cssFaces_.size() + faces_.size();
  }
  // Set entries: CSS-connected faces first (rule order), then the script-added ones in insertion order.
  std::vector<RefPtr<FontFace>> faces() const;
  std::vector<RefPtr<FontFace>> setlikeEntries() const { return faces(); }
  bool setlikeHas(const RefPtr<FontFace>& face) const { return face && has(*face); }
  void setlikeAdd(RefPtr<FontFace> face);
  bool setlikeDelete(const RefPtr<FontFace>& face) { return deleteFace(face); }
  void setlikeClear() { clear(); }
  // §4.3 load(font, text): starts the matching faces' loads; resolves with them, or rejects with NetworkError.
  RefPtr<Promise> load(const String& font, const String& text, ExceptionState&);
  // §4.4 check(font, text): true when no matching face is still unloaded or loading (never starts a load).
  bool check(const String& font, const String& text, ExceptionState&);
  RefPtr<Promise> ready();
  LoadStatus status() const { return loading_ ? LoadStatus::Loading : LoadStatus::Loaded; }

  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(loading)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(loadingdone)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(loadingerror)
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }

  // Bumped whenever a web font became usable, a face set or descriptor changed, or a font-display period ended: the
  // style system restyles and FontCache drops its FontLists (ARCHITECTURE.md §8.2 "Web font loaded").
  uint32_t generation() const { return generation_; }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return loading_ || pendingEvents_ > 0; }
  void traceJS(JSTracer&) const override;

  // FontFaceClient
  void fontFaceLoadStarted(FontFace&) override;
  void fontFaceLoadFinished(FontFace&) override;
  void fontFaceChanged(FontFace&) override;
  // dom::ContextDestroyedObserver
  void contextDestroyed(dom::ExecutionContext&) override;

 private:
  struct ParsedFont;
  bool parseFont(const String& font, ParsedFont& out) const;
  std::vector<FontFace*> facesFor(const ParsedFont&, const String& text);
  std::vector<FontFace*> candidates(const String& family);
  void buildIndex();
  void adopt(FontFace&);
  void release(FontFace&);
  void invalidate(const String& family = String());
  void switchToLoading();
  void scheduleDone();
  void queueEvent(const char* type, std::vector<RefPtr<FontFace>> faces);
  void maybeResolveReady();
  void scheduleReadyCheck();
  void syncRules() const;
  bool contains(const FontFace&) const;

  fonts::WebFontSegment segmentFor(FontFace&, const fonts::FontDescription&);

  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);  // segment load requests outlive the set inside FontLists
  dom::Document* document_;
  std::vector<RefPtr<FontFace>> faces_;     // FontFaceSet.add() faces
  std::vector<RefPtr<FontFace>> cssFaces_;  // CSS-connected faces from @font-face rules
  std::unordered_map<String, std::vector<FontFace*>> byFamily_;  // folded family name -> faces in set order
  bool indexDirty_ = true;
  std::vector<RefPtr<FontFace>> loadingFonts_, loadedFonts_, failedFonts_;
  RefPtr<Promise> ready_;
  RefPtr<dom::EventListener> readyStateListener_;
  html::EventHandlerMap handlers_;
  uint32_t generation_ = 0;
  int pendingEvents_ = 0;
  bool loading_ = false;
  bool doneScheduled_ = false;
  bool readyCheckScheduled_ = false;
  bool matchCalled_ = false;
  mutable bool inSync_ = false;
  bool inMatch_ = false;  // a face finished loading synchronously inside matchWebFont (a local() source)
};

}  // namespace web::style
