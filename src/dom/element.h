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

namespace web::dom {

class Attr;
class DOMStringMap;
class DOMTokenList;
class NamedNodeMap;
class ShadowRoot;
class CustomElementDefinition;
class ElementRareData;

struct Attribute {
  QualifiedName name;
  AtomicString value;
  bool matches(const QualifiedName& q) const { return name == q; }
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
  ShadowRoot* shadowRoot() const;          // open roots only (IDL); null for closed
  ShadowRoot* authorShadowRoot() const;    // any author root
  ShadowRoot* userAgentShadowRoot() const; // UA root for form controls etc.
  ShadowRoot& ensureUserAgentShadowRoot();
  bool isShadowHost() const { return authorShadowRoot() || userAgentShadowRoot(); }
  // Slotting: HTMLSlotElement overrides.
  virtual bool isSlotElement() const { return false; }
  virtual bool isValidShadowHost() const;  // DOM §4.9 attachShadow element list

  // --- custom elements ---------------------------------------------------------
  CustomElementDefinition* customElementDefinition() const;
  void setCustomElementDefinition(CustomElementDefinition* def);
  const AtomicString& isValue() const;  // the `is` attribute value captured at creation
  void setIsValue(const AtomicString& v);
  bool isDefined() const;  // :defined
  // Element definition state: Undefined, Failed, Uncustomized, Precustomized, Custom.
  enum CustomElementState : uint8_t { kUncustomized = 0, kUndefined = 1, kFailed = 2, kPrecustomized = 3, kCustom = 4 };

  // --- pseudo-elements & style data (owned logically by style/) --------------
  enum class PseudoId : uint8_t {
    None, Before, After, Marker, FirstLetter, FirstLine, Backdrop, Placeholder, Selection, FileSelectorButton,
    Highlight, TargetText, SpellingError, GrammarError, ViewTransition, ScrollMarker, DetailsContent, Count
  };
  const std::shared_ptr<const style::ComputedStyle>& pseudoElementStyle(PseudoId id) const;
  void setPseudoElementStyle(PseudoId id, std::shared_ptr<const style::ComputedStyle> style);
  layout::LayoutObject* pseudoElementLayoutObject(PseudoId id) const;
  void setPseudoElementLayoutObject(PseudoId id, layout::LayoutObject* o);
  // Opaque per-element data the animation system (style/animation) owns.
  RefCountedBase* animationData() const;
  void setAnimationData(RefPtr<RefCountedBase> data);
  // style="" attribute declaration block, owned by css module (opaque here).
  RefCountedBase* inlineStyleData() const;
  void setInlineStyleData(RefPtr<RefCountedBase> data);
  // Cached `lang` for :lang() and font selection (nearest ancestor lang/xml:lang).
  AtomicString computeInheritedLanguage() const;
  // Directionality (HTML §3.2.6.4 "the directionality"): ltr/rtl/auto resolution.
  enum class TextDirection : uint8_t { Ltr, Rtl };
  virtual TextDirection directionality() const;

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

  // --- geometry entry points: implemented by layout (free functions in
  // layout/cssom_view.h) and mapped by the bindings manifest; nothing here.

  // --- misc --------------------------------------------------------------------
  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  // Called when cloning to copy element-specific state (e.g. input value).
  virtual void cloneNonAttributePropertiesFrom(const Element& source) {}
  // Element is a flat-tree participant: style/layout call these.
  virtual bool layoutObjectIsNeeded() const { return true; }
  virtual bool isReplacedElement() const { return false; }  // img, video, canvas, iframe, input...
  void traceJS(JSTracer& tracer) const override;
  TextDirection directionalityForContent() const;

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
  void didModifyAttribute(const QualifiedName& name, const AtomicString& oldValue, const AtomicString& newValue,
                          AttributeModification::Reason reason);

 private:
  QualifiedName tagName_;
  std::vector<Attribute> attributes_;
  AtomicString id_;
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
