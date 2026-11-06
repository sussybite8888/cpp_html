// FontFace (CSS Font Loading 3 §2): a face from an @font-face rule (CSS-connected, §2.2) or from `new FontFace()`.
// Holds the parsed descriptors, the `src` list, the load state machine (unloaded -> loading -> loaded | error), the
// `loaded` promise, the fetch through the document's loader (CORS for cross-origin URLs), decoding through
// fonts::FontData, and the font-display periods (CSS Fonts 4 §4.7). FontFaceSet owns the matching.
// A FontFace is an ActiveScriptWrappable while it is loading (ARCHITECTURE.md §6.5).
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

#include "base/bytes.h"
#include "base/event_loop.h"
#include "base/exception_state.h"
#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "fonts/font.h"
#include "fonts/font_data.h"
#include "style/fonts/font_face_descriptors.h"
#include "url/url.h"

namespace web::css {
class CSSFontFaceRule;
}
namespace web::loader {
class Resource;
}
namespace web::dom {
class Document;
class ExecutionContext;
}  // namespace web::dom

namespace web::style {

class FontFace;

// FontFaceSetLoadEvent-less observer of a face: the sets that contain it.
class FontFaceClient {
 public:
  virtual ~FontFaceClient() = default;
  virtual void fontFaceLoadStarted(FontFace&) {}
  virtual void fontFaceLoadFinished(FontFace&) {}  // status became loaded or error
  virtual void fontFaceChanged(FontFace&) {}       // a descriptor changed, or the font-display period moved on
};

// FontFaceDescriptors dictionary (css-font-loading.idl): the CSSOMString defaults are the descriptors' initial values.
struct FontFaceDescriptors {
  String style = "normal", weight = "normal", stretch = "normal", unicodeRange = "U+0-10FFFF", featureSettings = "normal",
         variationSettings = "normal", display = "auto", ascentOverride = "normal", descentOverride = "normal",
         lineGapOverride = "normal";
};

class FontFace final : public RefCounted<FontFace>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Status : uint8_t { Unloaded, Loading, Loaded, Error };
  using Source = std::variant<String, Bytes>;
  // The font-display timeline of a face being loaded (Fonts 4 §4.7): invisible fallback, visible fallback, none.
  enum class Period : uint8_t { Block, Swap, Failure };

  // new FontFace(family, source, descriptors) (§2.1). A source or descriptor that does not parse leaves the face in
  // the error state with `loaded` rejected (SyntaxError); it never throws.
  static RefPtr<FontFace> create(dom::ExecutionContext&, const String& family, const Source& source, const FontFaceDescriptors&,
                                 ExceptionState&);
  // A CSS-connected face (§2.2) for an @font-face rule; null when the rule lacks a valid font-family or src.
  static RefPtr<FontFace> createForRule(dom::Document&, const css::CSSFontFaceRule&);
  // The text that identifies a rule's current content and base URL (ruleSnapshot() of a face made from it).
  static String snapshotOf(const css::CSSFontFaceRule&, const dom::Document&);
  ~FontFace() override;

  // --- IDL attributes: the serialized descriptors; a setter throws SyntaxError for text outside the grammar ---
  const String& family() const { return family_; }
  const String& style() const { return style_; }
  const String& weight() const { return weight_; }
  const String& stretch() const { return stretch_; }
  const String& unicodeRange() const { return unicodeRange_; }
  const String& featureSettings() const { return featureSettings_; }
  const String& variationSettings() const { return variationSettings_; }
  const String& display() const { return display_; }
  const String& ascentOverride() const { return ascentOverride_; }
  const String& descentOverride() const { return descentOverride_; }
  const String& lineGapOverride() const { return lineGapOverride_; }
  void setFamily(const String&, ExceptionState&);
  void setStyle(const String&, ExceptionState&);
  void setWeight(const String&, ExceptionState&);
  void setStretch(const String&, ExceptionState&);
  void setUnicodeRange(const String&, ExceptionState&);
  void setFeatureSettings(const String&, ExceptionState&);
  void setVariationSettings(const String&, ExceptionState&);
  void setDisplay(const String&, ExceptionState&);
  void setAscentOverride(const String&, ExceptionState&);
  void setDescentOverride(const String&, ExceptionState&);
  void setLineGapOverride(const String&, ExceptionState&);
  Status status() const { return status_; }
  // §2.4 load(): starts loading an unloaded face and returns the `loaded` promise.
  RefPtr<Promise> load();
  RefPtr<Promise> loaded();

  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return status_ == Status::Loading; }

  // --- the engine side ---
  bool isCSSConnected() const { return cssConnected_; }
  const css::CSSFontFaceRule* rule() const { return rule_; }
  // The rule's descriptor text when the face was made (rebuildFromRules reuses the face while it is unchanged).
  const String& ruleSnapshot() const { return ruleSnapshot_; }
  const url::URL& baseURL() const { return baseURL_; }
  const String& familyName() const { return familyName_; }  // unquoted
  const FontStyleCaps& caps() const { return caps_; }
  const std::vector<UnicodeRange>& unicodeRanges() const { return ranges_; }
  FontDisplay fontDisplay() const { return fontDisplay_; }
  std::optional<fonts::MetricsOverride> metricsOverride() const;
  // The loaded font for a request, with variable axes set from the description and this face's descriptor ranges
  // (CSS Fonts 4 §4.4-§4.6); null before the face is loaded or when it cannot be used (failure period).
  RefPtr<fonts::FontData> fontDataFor(const fonts::FontDescription&);
  const RefPtr<fonts::FontData>& rawData() const { return data_; }
  // Starts the load of an unloaded face (the §2.4 "load a font face" steps); no-op in any other status.
  void startLoad();
  // The font-display period of a loading face (a loaded one reports where it finished).
  Period period() const;
  // True when text may be drawn with this face: loaded, and not finished after its swap period ended.
  bool usable() const { return status_ == Status::Loaded && !loadedInFailure_; }
  // Runs `fn` once the face is loaded or failed (now, when it already is).
  void whenSettled(std::function<void(FontFace&)> fn);
  void addClient(FontFaceClient*);
  void removeClient(FontFaceClient*);
  // The face's `local()`/`url()` source list after parsing (tests).
  const std::vector<FontFaceSourceEntry>& sources() const { return sources_; }
  // Number of fetches this face has started (tests: lazy loading means no fetch before the face is needed).
  int fetchCount() const { return fetchCount_; }

 private:
  class FetchClient;
  FontFace() = default;
  bool applyDescriptors(const FontFaceDescriptors&);
  bool parseSource(const String& text);
  void assign(std::string_view idlName, const String& normalized);
  void setFamilyName(const String& literalName);
  void setDescriptor(std::string_view idlName, const String& text, ExceptionState&);
  void failParse();
  void setStatus(Status, DOMExceptionCode error = DOMExceptionCode::None);
  void tryNextSource();
  bool tryLocal(const FontFaceSourceEntry&);
  void sourceFetched(FetchClient&, RefPtr<loader::Resource>, bool ok);
  void finish(RefPtr<fonts::FontData>);
  void fail(DOMExceptionCode);
  void schedulePeriodTimers();
  void notifyChanged();
  double now() const;

  String family_ = "", style_ = "normal", weight_ = "normal", stretch_ = "normal", unicodeRange_ = "U+0-10FFFF",
         featureSettings_ = "normal", variationSettings_ = "normal", display_ = "auto", ascentOverride_ = "normal",
         descentOverride_ = "normal", lineGapOverride_ = "normal";
  String familyName_;
  FontStyleCaps caps_;
  std::vector<UnicodeRange> ranges_{UnicodeRange{}};
  FontDisplay fontDisplay_ = FontDisplay::Auto;
  std::optional<float> ascent_, descent_, lineGap_, sizeAdjust_;

  RefPtr<dom::Document> document_;
  url::URL baseURL_;
  std::vector<FontFaceSourceEntry> sources_;
  size_t nextSource_ = 0;
  Status status_ = Status::Unloaded;
  bool cssConnected_ = false;
  const css::CSSFontFaceRule* rule_ = nullptr;
  String ruleSnapshot_;
  RefPtr<fonts::FontData> data_;
  std::map<std::string, RefPtr<fonts::FontData>> instances_;  // variable-font instances by coordinates
  RefPtr<Promise> loaded_;
  std::vector<FontFaceClient*> clients_;
  std::vector<std::function<void(FontFace&)>> settled_;
  std::vector<TimerId> timers_;
  std::unique_ptr<FetchClient> fetch_;
  RefPtr<FontFace> selfRef_;  // keeps a loading face alive while the loader or a timer can still call back
  double loadStart_ = 0;
  Period finishedIn_ = Period::Block;
  bool loadedInFailure_ = false;
  bool delayingLoadEvent_ = false;
  int fetchCount_ = 0;
};

}  // namespace web::style
