// Element (DOM §4.9) and attributes.
//
// Attributes are stored inline as a vector of (QualifiedName, value); Attr
// node objects are created lazily when scripts ask for them and kept in
// sync. Changing an attribute runs: attributeChanged() (virtual hook used
// by html/svg element classes for reflection and side effects),
// id/class/slot/name bookkeeping, style invalidation hints, mutation
// records, and custom element attributeChangedCallback reactions.
//
// Element also carries per-element rendering data that the style and layout
// modules own logically but store here for O(1) access: pseudo-element
// styles, animation state and the shadow root.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "dom/node.h"
#include "gfx/writing_mode.h"

namespace web::dom {

class Attr;
class DOMStringMap;
class DOMTokenList;
class NamedNodeMap;
class ShadowRoot;
class CustomElementDefinition;
class CustomStateSet;
class ElementInternals;
class ElementRareData;
struct CustomElementReactionQueueData;

struct Attribute {
  QualifiedName name;
  AtomicString value;
  bool matches(const QualifiedName& q) const { return name == q; }
};

// Dynamic pseudo-class states reported through
// RenderingHost::pseudoStateChanged (ARCHITECTURE.md §8.2). Style owns the
// meaning; dom and html only say which state of which element changed.
enum class PseudoState : uint16_t {
  Hover,
  Active,
  Focus,
  FocusVisible,
  FocusWithin,
  Target,
  TargetCurrent,
  Defined,
  Checked,
  Indeterminate,
  Default,
  Disabled,
  Enabled,
  Valid,
  Invalid,
  UserValid,
  UserInvalid,
  InRange,
  OutOfRange,
  Required,
  Optional,
  ReadOnly,
  ReadWrite,
  PlaceholderShown,
  Autofill,
  Open,
  PopoverOpen,
  Modal,
  Fullscreen,
  PictureInPicture,
  Playing,
  Paused,
  Seeking,
  Buffering,
  Stalled,
  Muted,
  VolumeLocked,
  Link,
  Visited,
  CustomState,  // :state(ident), ElementInternals.states
  Dir,          // :dir() (directionality changed)
  Lang,         // :lang() (inherited language changed)
  HasSlotted,
  ActiveViewTransition,
  Count
};

// Pseudo-element ids (CSS Pseudo 4 and the Chrome additions).
enum class PseudoId : uint8_t {
  None,
  Before,
  After,
  Marker,
  FirstLetter,
  FirstLine,
  Backdrop,
  Placeholder,
  Selection,
  FileSelectorButton,
  Highlight,
  TargetText,
  SpellingError,
  GrammarError,
  ViewTransition,
  ScrollMarker,
  DetailsContent,
  Picker,
  PickerIcon,
  Checkmark,
  Column,
  ScrollMarkerGroup,
  ScrollButton,
  Cue,
  Part,
  ViewTransitionGroup,
  ViewTransitionImagePair,
  ViewTransitionOld,
  ViewTransitionNew,
  // Chrome's scrollbar and find-in-page pseudo-elements (getComputedStyle reports the values of their rules).
  WebkitScrollbar,
  WebkitScrollbarThumb,
  WebkitScrollbarTrack,
  WebkitScrollbarTrackPiece,
  WebkitScrollbarButton,
  WebkitScrollbarCorner,
  WebkitResizer,
  SearchText,
  Count
};

// Identifies one pseudo-element of an element: the id, its argument
// (`::highlight(name)`, `::view-transition-*(name)`, `::part(name)`,
// `::scroll-button(dir)`), and for nested pseudos the outer pseudo
// (`::column::scroll-marker`, `::after::marker`). `parent` is borrowed: it
// must outlive the key (Element copies the chain when storing).
struct PseudoKey {
  PseudoId id = PseudoId::None;
  AtomicString argument;
  const PseudoKey* parent = nullptr;

  PseudoKey() = default;
  PseudoKey(PseudoId pseudoId) : id(pseudoId) {}  // NOLINT: implicit from an id
  PseudoKey(PseudoId pseudoId, AtomicString arg, const PseudoKey* outer = nullptr)
      : id(pseudoId), argument(std::move(arg)), parent(outer) {}
  bool isNone() const { return id == PseudoId::None && !parent; }
  // Deep comparison (argument and the whole parent chain).
  bool operator==(const PseudoKey& other) const;
  bool operator!=(const PseudoKey& other) const { return !(*this == other); }
};

enum class ShadowRootMode : uint8_t { Open, Closed };
enum class SlotAssignmentMode : uint8_t { Named, Manual };

struct ShadowRootInit {
  ShadowRootMode mode = ShadowRootMode::Open;
  bool delegatesFocus = false;
  SlotAssignmentMode slotAssignment = SlotAssignmentMode::Named;
  bool clonable = false;
  bool serializable = false;
};

// Which attribute changed and how (for style invalidation).
struct AttributeModification {
  const QualifiedName& name;
  const AtomicString& oldValue;
  const AtomicString& newValue;
  enum class Reason : uint8_t { Directly, ByParser, ByCloning } reason;
};

class Element : public ContainerNode {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~Element() override;

  // --- names -----------------------------------------------------------------
  const QualifiedName& tagQName() const { return tagName_; }
  const AtomicString& localName() const { return tagName_.localName(); }
  const AtomicString& namespaceURI() const { return tagName_.namespaceURI(); }
  const AtomicString& prefix() const { return tagName_.prefix(); }
  // DOM "HTML-uppercased qualified name" for HTML elements in HTML documents.
  String tagName() const;
  String nodeName() const override { return tagName(); }
  bool hasTagName(const QualifiedName& q) const { return tagName_ == q; }
  bool hasLocalName(const AtomicString& name) const { return localName() == name; }
  // True for HTML elements in the HTML namespace (fast check for the parser).
  bool isHTMLElement() const override { return tagName_.isHTML(); }

  // --- attributes --------------------------------------------------------------
  bool hasAttributes() const { return !attributes_.empty(); }
  const std::vector<Attribute>& attributes() const { return attributes_; }
  size_t attributeCount() const { return attributes_.size(); }
  const Attribute& attributeAt(size_t i) const { return attributes_[i]; }
  bool hasAttribute(const QualifiedName& name) const { return findAttribute(name) != nullptr; }
  bool hasAttribute(const AtomicString& qualifiedName) const;  // DOM semantics (lowercases for HTML)
  const AtomicString& getAttribute(const QualifiedName& name) const;  // null AtomicString if absent
  const AtomicString& getAttribute(const AtomicString& qualifiedName) const;
  const AtomicString& getAttributeNS(const AtomicString& namespaceURI, const AtomicString& localName) const;
  // Fast accessors for common attributes.
  const AtomicString& idAttribute() const { return id_; }
  const AtomicString& classAttribute() const;
  const AtomicString& slotAttribute() const;
  bool hasID() const { return !id_.isEmpty(); }
  bool hasClass() const;
  const std::vector<AtomicString>& classNames() const;  // split, cached
  void setAttribute(const QualifiedName& name, const AtomicString& value);
  void setAttribute(const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es);
  void setAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es);
  void removeAttribute(const QualifiedName& name);
  void removeAttribute(const AtomicString& qualifiedName);
  void removeAttributeNS(const AtomicString& namespaceURI, const AtomicString& localName);
  bool toggleAttribute(const AtomicString& qualifiedName, std::optional<bool> force, ExceptionState& es);
  std::vector<String> getAttributeNames() const;
  // Attr node API.
  Attr* getAttributeNode(const AtomicString& qualifiedName);
  Attr* getAttributeNodeNS(const AtomicString& namespaceURI, const AtomicString& localName);
  Attr* attrNodeFor(const QualifiedName& name);  // the Attr of an existing attribute (created lazily)
  RefPtr<Attr> setAttributeNode(Attr& attr, ExceptionState& es);
  RefPtr<Attr> removeAttributeNode(Attr& attr, ExceptionState& es);
  NamedNodeMap* attributesMap();  // live NamedNodeMap wrapper (lazy)
  // Boolean/integer/float reflection helpers used by generated/handwritten
  // element code (HTML §2.6.1 reflecting content attributes).
  bool booleanAttribute(const QualifiedName& name) const { return hasAttribute(name); }
  void setBooleanAttribute(const QualifiedName& name, bool value);
  int integerAttribute(const QualifiedName& name, int defaultValue) const;
  unsigned unsignedIntegerAttribute(const QualifiedName& name, unsigned defaultValue) const;
  void setIntegerAttribute(const QualifiedName& name, int value);
  String urlAttribute(const QualifiedName& name) const;  // resolved against base URL
  // Parser entry: sets attributes without side effects beyond bookkeeping.
  void parserSetAttributes(std::vector<Attribute> attributes);
  // DOM "set an attribute" (setAttributeNode/setNamedItem without the IDL wrapper).
  RefPtr<Attr> setAttributeNodeInternal(Attr& attr, ExceptionState& es);
  // Virtual hooks.
  virtual void attributeChanged(const AttributeModification& mod);
  // Presentational hints (HTML §15.3): element classes override to map
  // attributes like width/bgcolor/align to CSS declarations collected by the
  // style module through this callback.
  virtual bool isPresentationAttribute(const QualifiedName& name) const { return false; }
  virtual void collectPresentationalHints(class PresentationalHintCollector& out) const {}

  // --- DOM API -------------------------------------------------------------------
  const AtomicString& id() const { return id_; }
  void setId(const AtomicString& id);
  String className() const;
  void setClassName(const String& v);
  DOMTokenList* classList();
  DOMTokenList* part();
  String slot() const;
  void setSlot(const String& v);
  bool matches(const String& selectors, ExceptionState& es);
  Element* closest(const String& selectors, ExceptionState& es);
  bool webkitMatchesSelector(const String& selectors, ExceptionState& es) { return matches(selectors, es); }
  Element* previousElementSibling() const;
  Element* nextElementSibling() const;
  // insertAdjacentElement/Text/HTML (HTML is in html module via markup hooks).
  Element* insertAdjacentElement(const String& where, Element& element, ExceptionState& es);
  void insertAdjacentText(const String& where, const String& data, ExceptionState& es);

  // --- shadow DOM ----------------------------------------------------------------
  RefPtr<ShadowRoot> attachShadow(const ShadowRootInit& init, ExceptionState& es);
  // DOM §4.9 "attach a shadow root" (the parser passes declarative = true for
  // <template shadowrootmode>); returns the root (existing declarative root
  // reused) or null with es set.
  ShadowRoot* attachShadowRoot(const ShadowRootInit& init, bool declarative, ExceptionState& es);
  // The shadow root slottables of this host are assigned in: the author root,
  // else the UA root.
  ShadowRoot* shadowRootForSlotting() const;
  ShadowRoot* shadowRoot() const;          // open roots only (IDL); null for closed
  ShadowRoot* authorShadowRoot() const;    // any author root
  ShadowRoot* userAgentShadowRoot() const; // UA root for form controls etc.
  // The user agent shadow root (closed); `mode` is its slot assignment mode (<details> needs Manual, as Blink).
  ShadowRoot& ensureUserAgentShadowRoot(SlotAssignmentMode mode = SlotAssignmentMode::Named);
  bool isShadowHost() const { return authorShadowRoot() || userAgentShadowRoot(); }
  // A slot (DOM §4.2.2.1) is an HTML `slot` element; HTMLSlotElement may
  // override. Slot state lives here so dom implements assignment.
  virtual bool isSlotElement() const;
  const AtomicString& slotName() const;  // the slot's name ("" when absent)
  // Slot's assigned nodes (DOM "assigned nodes"), maintained eagerly.
  const std::vector<Node*>& assignedNodesInternal() const;
  void setAssignedNodesInternal(std::vector<Node*> nodes);
  std::vector<Node*>& assignedNodesForUpdate();  // in-place edits by the slot algorithms
  // HTMLSlotElement.assignedNodes/assignedElements({flatten}) and assign().
  std::vector<Node*> assignedNodes(bool flatten) const;
  std::vector<Element*> assignedElements(bool flatten) const;
  void assign(const std::vector<RefPtr<Node>>& nodes);
  const std::vector<Node*>& manuallyAssignedNodes() const;
  virtual bool isValidShadowHost() const;  // DOM §4.9 attachShadow element list

  // --- custom elements ---------------------------------------------------------
  // Opaque slot for the element's custom element definition (js::toJS asks
  // it for the definition's prototype, ARCHITECTURE.md §6.2).
  CustomElementDefinition* customElementDefinition() const;
  void setCustomElementDefinition(CustomElementDefinition* def);
  const AtomicString& isValue() const;  // the `is` attribute value captured at creation
  void setIsValue(const AtomicString& v);
  bool isDefined() const;  // :defined
  // Sets the state and reports :defined changes to the rendering host.
  void setCustomElementStateAndNotify(uint8_t state);
  // HTML §4.13.5: the element's custom element reaction queue.
  CustomElementReactionQueueData* customElementReactions() const;
  CustomElementReactionQueueData& ensureCustomElementReactions();
  // HTML §4.13.7.1 attachInternals() and the element's attached internals.
  RefPtr<ElementInternals> attachInternals(ExceptionState& es);
  ElementInternals* elementInternals() const;
  // :state(ident) (CustomStateSet of the attached internals).
  bool hasCustomState(const AtomicString& state) const;
  // Element definition state: Undefined, Failed, Uncustomized, Precustomized, Custom.
  enum CustomElementState : uint8_t { kUncustomized = 0, kUndefined = 1, kFailed = 2, kPrecustomized = 3, kCustom = 4 };

  // --- pseudo-elements & style data (owned logically by style/) --------------
  using PseudoId = dom::PseudoId;
  // Pseudo styles and layout objects live in a small map in ElementRareData
  // keyed by PseudoKey (deep equality), so `::highlight(a)` and
  // `::highlight(b)` are distinct entries. Setting both to null removes the
  // entry.
  const std::shared_ptr<const style::ComputedStyle>& pseudoElementStyle(const PseudoKey& key) const;
  void setPseudoElementStyle(const PseudoKey& key, std::shared_ptr<const style::ComputedStyle> style);
  layout::LayoutObject* pseudoElementLayoutObject(const PseudoKey& key) const;
  void setPseudoElementLayoutObject(const PseudoKey& key, layout::LayoutObject* o);
  // Visits every stored pseudo entry (the key is valid during the call).
  void forEachPseudoElementData(
      const std::function<void(const PseudoKey&, const std::shared_ptr<const style::ComputedStyle>&, layout::LayoutObject*)>& fn) const;
  void clearPseudoElementData();
  // Opaque bit set that dom stores and style owns (`:has()` invalidation
  // flags, docs/design/style.md §7.1); present without a computed style.
  uint32_t styleAffectedFlags() const { return styleAffectedFlags_; }
  void setStyleAffectedFlags(uint32_t flags) { styleAffectedFlags_ = flags; }
  // Opaque per-element data the animation system (style/animation) owns.
  RefCountedBase* animationData() const;
  void setAnimationData(RefPtr<RefCountedBase> data);
  // style="" attribute declaration block, owned by css module (opaque here).
  RefCountedBase* inlineStyleData() const;
  void setInlineStyleData(RefPtr<RefCountedBase> data);
  // CSSOM section 6.6.1: a change of the `style` attribute reaches an existing inline declaration block (css::InlineStyle,
  // which dom cannot name) even in a document with no rendering host. Installed by css/om.
  using InlineStyleAttributeHook = void (*)(Element& element, const AtomicString& newValue);
  static void setInlineStyleAttributeHook(InlineStyleAttributeHook hook);
  // Cached `lang` for :lang() and font selection (nearest ancestor lang/xml:lang).
  AtomicString computeInheritedLanguage() const;
  // Directionality (HTML §3.2.6.4 "the directionality"): ltr/rtl/auto resolution.
  virtual gfx::TextDirection directionality() const;

  // --- focus & interaction (HTML §6.6; implemented by html/browser) -----------
  virtual bool supportsFocus() const { return hasAttribute(QualifiedName::attribute(AtomicString("tabindex"))); }
  virtual bool isFocusable() const;  // supportsFocus && rendered && not inert/disabled
  virtual bool isKeyboardFocusable() const { return isFocusable() && tabIndex() >= 0; }
  virtual int tabIndex() const;
  virtual bool isDisabledFormControl() const { return false; }
  virtual bool isFormControl() const { return false; }
  virtual bool isLabelable() const { return false; }
  virtual bool isInteractiveContent() const { return false; }
  virtual bool matchesReadWritePseudo() const { return false; }
  virtual bool matchesValidityPseudo(bool valid) const { return false; }
  virtual bool isLink() const { return false; }  // :link/:visited candidates
  virtual bool isInert() const;
  // HTML §6.3 "blocked by a modal dialog" is html's: it installs this hook, which isInert() consults after the `inert`
  // attribute, so focus and hit testing skip the rest of the document while a modal dialog is open.
  using InertHook = bool (*)(const Element&);
  static void setInertHook(InertHook hook);

  // --- geometry entry points: implemented by layout (free functions in
  // layout/cssom_view.h) and mapped by the bindings manifest; nothing here.

  // --- misc --------------------------------------------------------------------
  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  void cloningSteps(Node& copy, bool subtree) const override;
  // Called when cloning to copy element-specific state (e.g. input value).
  virtual void cloneNonAttributePropertiesFrom(const Element& source) {}
  // Element is a flat-tree participant: style/layout call these.
  virtual bool layoutObjectIsNeeded() const { return true; }
  virtual bool isReplacedElement() const { return false; }  // img, video, canvas, iframe, input...
  void traceJS(JSTracer& tracer) const override;
  gfx::TextDirection directionalityForContent() const;

 protected:
  Element(Document& document, const QualifiedName& tagName);
  const Attribute* findAttribute(const QualifiedName& name) const;
  Attribute* findAttribute(const QualifiedName& name);
  const Attribute* findAttributeByQualifiedName(const AtomicString& qualifiedName) const;
  ElementRareData& ensureRareData();
  ElementRareData* rareData() const { return rareData_.get(); }
  void setAttributeInternal(size_t index, const AtomicString& value, AttributeModification::Reason reason);
  void appendAttributeInternal(const QualifiedName& name, const AtomicString& value, AttributeModification::Reason reason);
  void removeAttributeInternal(size_t index, AttributeModification::Reason reason);
  size_t attributeIndexByQualifiedName(const AtomicString& qualifiedName) const;  // npos when absent
  size_t attributeIndex(const QualifiedName& name) const;
  // DOM "attribute change steps" for slot/slottable names (DOM §4.2.2.1).
  void slotNameAttributeChanged(const AtomicString& oldValue, const AtomicString& newValue, bool isSlotAttribute);
  void didModifyAttribute(const QualifiedName& name, const AtomicString& oldValue, const AtomicString& newValue,
                          AttributeModification::Reason reason);

 private:
  friend class Document;  // "create an element" sets the prefix of a constructed element
  QualifiedName tagName_;
  std::vector<Attribute> attributes_;
  AtomicString id_;
  uint32_t styleAffectedFlags_ = 0;
  std::unique_ptr<ElementRareData> rareData_;
};

// Collects "presentational hints" declarations (name/value strings parsed
// by the style module).
class PresentationalHintCollector {
 public:
  virtual ~PresentationalHintCollector() = default;
  // `property` is a CSS property name, `value` CSS text, e.g. ("width", "50%").
  virtual void add(const char* property, const String& value) = 0;
  // Convenience for HTML dimension attributes (width="50" -> 50px, "50%" -> 50%).
  void addDimension(const char* property, const AtomicString& attrValue);
  void addColor(const char* property, const AtomicString& attrValue);
};

}  // namespace web::dom
