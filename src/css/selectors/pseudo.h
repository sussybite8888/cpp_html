// Pseudo-class and pseudo-element names (Selectors 4/5, CSS Pseudo 4, CSS
// Scoping, CSS Overflow 5, CSS View Transitions 1/2, Blink's -webkit-/-internal-
// extensions), with the set Chrome 156 accepts in author style sheets.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "base/string.h"
#include "css/parser/parser_context.h"

namespace web::css {

// X(Enum, "name", functional, availability): 0 = every sheet; 1 = UA sheets only (Blink's UA-only -internal-*);
// 2 = @page selectors only; 3 = specified but not shipped in Chrome 156 (behind a runtime flag): author sheets
// reject it, as Chrome does (tests/probes/css-selectors/selectors.chrome.json), UA sheets accept it because the
// Blink UA sheets use several of them (:filtered, :active-option, :overscroll-open). The parser implements the
// argument grammar of every entry, so enabling one is a table edit.
#define WEB_CSS_PSEUDO_CLASSES(X)                                                                          \
  /* tree-structural */                                                                                    \
  X(Root, "root", 0, 0) X(Empty, "empty", 0, 0) X(FirstChild, "first-child", 0, 0)                         \
  X(LastChild, "last-child", 0, 0) X(OnlyChild, "only-child", 0, 0) X(FirstOfType, "first-of-type", 0, 0)  \
  X(LastOfType, "last-of-type", 0, 0) X(OnlyOfType, "only-of-type", 0, 0) X(NthChild, "nth-child", 1, 0)   \
  X(NthLastChild, "nth-last-child", 1, 0) X(NthOfType, "nth-of-type", 1, 0)                                \
  X(NthLastOfType, "nth-last-of-type", 1, 0)                                                               \
  /* logical */                                                                                            \
  X(Is, "is", 1, 0) X(Where, "where", 1, 0) X(Not, "not", 1, 0) X(Has, "has", 1, 0)                        \
  X(WebkitAny, "-webkit-any", 1, 0)                                                                        \
  /* linguistic */                                                                                         \
  X(Dir, "dir", 1, 0) X(Lang, "lang", 1, 0)                                                                \
  /* location */                                                                                           \
  X(AnyLink, "any-link", 0, 0) X(WebkitAnyLink, "-webkit-any-link", 0, 0) X(Link, "link", 0, 0)            \
  X(Visited, "visited", 0, 0) X(LocalLink, "local-link", 0, 3) X(Target, "target", 0, 0)                   \
  X(TargetWithin, "target-within", 0, 3) X(Scope, "scope", 0, 0)                                           \
  /* user action */                                                                                        \
  X(Hover, "hover", 0, 0) X(Active, "active", 0, 0) X(Focus, "focus", 0, 0)                                \
  X(FocusVisible, "focus-visible", 0, 0) X(FocusWithin, "focus-within", 0, 0) X(WebkitDrag, "-webkit-drag", 0, 0) \
  /* input */                                                                                              \
  X(Enabled, "enabled", 0, 0) X(Disabled, "disabled", 0, 0) X(ReadOnly, "read-only", 0, 0)                 \
  X(ReadWrite, "read-write", 0, 0) X(PlaceholderShown, "placeholder-shown", 0, 0)                          \
  X(Autofill, "autofill", 0, 0) X(WebkitAutofill, "-webkit-autofill", 0, 0) X(Default, "default", 0, 0)    \
  X(Checked, "checked", 0, 0) X(Indeterminate, "indeterminate", 0, 0) X(Valid, "valid", 0, 0)              \
  X(Invalid, "invalid", 0, 0) X(InRange, "in-range", 0, 0) X(OutOfRange, "out-of-range", 0, 0)             \
  X(Required, "required", 0, 0) X(Optional, "optional", 0, 0) X(UserValid, "user-valid", 0, 0)             \
  X(UserInvalid, "user-invalid", 0, 0) X(Blank, "blank", 0, 3) X(Filtered, "filtered", 0, 3)               \
  X(ActiveOption, "active-option", 0, 3)                                                                   \
  /* display state */                                                                                      \
  X(Open, "open", 0, 0) X(Closed, "closed", 0, 3) X(Modal, "modal", 0, 0) X(Fullscreen, "fullscreen", 0, 0) \
  X(WebkitFullScreen, "-webkit-full-screen", 0, 0) X(WebkitFullScreenAncestor, "-webkit-full-screen-ancestor", 0, 0) \
  X(WebkitFullScreenDocument, "-webkit-full-screen-document", 0, 3)                                        \
  X(WebkitFullPageMedia, "-webkit-full-page-media", 0, 0) X(PictureInPicture, "picture-in-picture", 0, 0)  \
  X(PopoverOpen, "popover-open", 0, 0) X(Unbounded, "unbounded", 0, 0) X(OverscrollOpen, "overscroll-open", 0, 3) \
  X(Granted, "granted", 0, 0) X(TargetCurrent, "target-current", 0, 0)                                     \
  X(TargetBefore, "target-before", 0, 0) X(TargetAfter, "target-after", 0, 0)                             \
  X(InterestSource, "interest-source", 0, 0) X(InterestTarget, "interest-target", 0, 0)                   \
  X(XrOverlay, "xr-overlay", 0, 0)                                                                        \
  /* media */                                                                                              \
  X(Playing, "playing", 0, 3) X(Paused, "paused", 0, 3) X(Seeking, "seeking", 0, 3)                        \
  X(Buffering, "buffering", 0, 3) X(Stalled, "stalled", 0, 3) X(Muted, "muted", 0, 3)                      \
  X(VolumeLocked, "volume-locked", 0, 3)                                                                   \
  /* WebVTT cue time (::cue(:past)) and find-in-page (::search-text:current) */                           \
  X(Current, "current", 0, 0) X(Past, "past", 0, 0) X(Future, "future", 0, 0)                              \
  /* custom elements, shadow DOM, view transitions */                                                      \
  X(Defined, "defined", 0, 0) X(State, "state", 1, 0) X(Host, "host", 0, 0) X(HostFunction, "host", 1, 0)  \
  X(HostContext, "host-context", 1, 0) X(HasSlotted, "has-slotted", 0, 3)                                 \
  X(Heading, "heading", 0, 3) X(HeadingFunction, "heading", 1, 3)                                         \
  X(ActiveViewTransition, "active-view-transition", 0, 0)                                                  \
  X(ActiveViewTransitionType, "active-view-transition-type", 1, 0)                                         \
  /* scrollbar state (::-webkit-scrollbar*) */                                                             \
  X(Horizontal, "horizontal", 0, 0) X(Vertical, "vertical", 0, 0) X(Decrement, "decrement", 0, 0)          \
  X(Increment, "increment", 0, 0) X(Start, "start", 0, 0) X(End, "end", 0, 0)                              \
  X(DoubleButton, "double-button", 0, 0) X(SingleButton, "single-button", 0, 0) X(NoButton, "no-button", 0, 0) \
  X(CornerPresent, "corner-present", 0, 0) X(WindowInactive, "window-inactive", 0, 0)                      \
  /* -internal-*: UA-only, except the ones Chrome 156 also accepts in author sheets (flag 0, probed) */     \
  X(InternalIsHtml, "-internal-is-html", 0, 1) X(InternalListBox, "-internal-list-box", 0, 1)              \
  X(InternalAutofillPreviewed, "-internal-autofill-previewed", 0, 0)                                       \
  X(InternalAutofillSelected, "-internal-autofill-selected", 0, 0)                                         \
  X(InternalShadowHostHasNonAutoAppearance, "-internal-shadow-host-has-non-auto-appearance", 0, 1)         \
  X(InternalSelectHasSlottedButton, "-internal-select-has-slotted-button", 0, 0)                           \
  X(InternalSelectContainsInput, "-internal-select-contains-input", 0, 1)                                  \
  X(InternalDialogInTopLayer, "-internal-dialog-in-top-layer", 0, 0)                                       \
  X(InternalPopoverInTopLayer, "-internal-popover-in-top-layer", 0, 0)                                     \
  X(InternalTextField, "-internal-text-field", 0, 0)                                                       \
  X(InternalSpatialNavigationFocus, "-internal-spatial-navigation-focus", 0, 1)                            \
  X(InternalMultiSelectFocus, "-internal-multi-select-focus", 0, 1)                                        \
  X(InternalMenulistPopoverWithMenulistAnchor, "-internal-menulist-popover-with-menulist-anchor", 0, 0)    \
  X(InternalMenulistPopoverWithMenubarAnchor, "-internal-menulist-popover-with-menubar-anchor", 0, 1)      \
  X(InternalHasOpenMenuitem, "-internal-has-open-menuitem", 0, 1)                                          \
  X(InternalHasDatalist, "-internal-has-datalist", 0, 1)                                                   \
  X(InternalHtmlDocument, "-internal-html-document", 0, 1)                                        \
  /* @page selectors only (parsePageSelectors; flag 2 = never a selector pseudo-class) */               \
  X(PageFirst, "first", 0, 2) X(PageLeft, "left", 0, 2) X(PageRight, "right", 0, 2) X(PageBlank, "blank", 0, 2)

// X(Enum, "name", functional, availability as above). UA shadow parts not
// listed by name (any ::-webkit-* name, ::-internal-* in UA sheets) are
// WebkitCustom / InternalCustom with the lowercased name in SimpleSelector::value.
#define WEB_CSS_PSEUDO_ELEMENTS(X)                                                                         \
  X(Before, "before", 0, 0) X(After, "after", 0, 0) X(Marker, "marker", 0, 0)                              \
  X(FirstLine, "first-line", 0, 0) X(FirstLetter, "first-letter", 0, 0) X(Selection, "selection", 0, 0)    \
  X(Placeholder, "placeholder", 0, 0) X(Backdrop, "backdrop", 0, 0)                                        \
  X(FileSelectorButton, "file-selector-button", 0, 0) X(Highlight, "highlight", 1, 0)                      \
  X(TargetText, "target-text", 0, 0) X(SpellingError, "spelling-error", 0, 0)                              \
  X(GrammarError, "grammar-error", 0, 0) X(Part, "part", 1, 0) X(Slotted, "slotted", 1, 0)                 \
  X(Cue, "cue", 0, 0) X(CueFunction, "cue", 1, 0) X(DetailsContent, "details-content", 0, 0)               \
  X(ViewTransition, "view-transition", 0, 0) X(ViewTransitionGroup, "view-transition-group", 1, 0)         \
  X(ViewTransitionImagePair, "view-transition-image-pair", 1, 0)                                           \
  X(ViewTransitionOld, "view-transition-old", 1, 0) X(ViewTransitionNew, "view-transition-new", 1, 0)      \
  X(ViewTransitionGroupChildren, "view-transition-group-children", 1, 0)                                   \
  X(ScrollMarker, "scroll-marker", 0, 0) X(ScrollMarkerGroup, "scroll-marker-group", 0, 0)                 \
  X(ScrollButton, "scroll-button", 1, 0) X(Column, "column", 0, 0) X(Picker, "picker", 1, 0)               \
  X(PickerIcon, "picker-icon", 0, 0) X(Checkmark, "checkmark", 0, 0) X(InterestButton, "interest-button", 0, 0) \
  X(ExpandIcon, "expand-icon", 0, 3) X(OverscrollBackdrop, "overscroll-backdrop", 0, 3)                    \
  X(PermissionIcon, "permission-icon", 0, 0) X(SliderTrack, "slider-track", 0, 3)                          \
  X(SliderFill, "slider-fill", 0, 3) X(SliderThumb, "slider-thumb", 0, 3) X(SearchText, "search-text", 0, 0) \
  X(WebkitScrollbar, "-webkit-scrollbar", 0, 0) X(WebkitScrollbarButton, "-webkit-scrollbar-button", 0, 0) \
  X(WebkitScrollbarCorner, "-webkit-scrollbar-corner", 0, 0)                                               \
  X(WebkitScrollbarThumb, "-webkit-scrollbar-thumb", 0, 0)                                                 \
  X(WebkitScrollbarTrack, "-webkit-scrollbar-track", 0, 0)                                                 \
  X(WebkitScrollbarTrackPiece, "-webkit-scrollbar-track-piece", 0, 0)                                      \
  X(WebkitResizer, "-webkit-resizer", 0, 0) X(WebkitInputPlaceholder, "-webkit-input-placeholder", 0, 0)   \
  X(WebkitFileUploadButton, "-webkit-file-upload-button", 0, 0)                                            \
  X(WebkitCustom, "-webkit-", 0, 0) X(InternalCustom, "-internal-", 0, 1)

enum class PseudoClass : uint16_t {
#define WEB_CSS_PSEUDO_ENUM(id, name, fn, ua) id,
  WEB_CSS_PSEUDO_CLASSES(WEB_CSS_PSEUDO_ENUM)
#undef WEB_CSS_PSEUDO_ENUM
  Unknown
};

enum class PseudoElement : uint8_t {
#define WEB_CSS_PSEUDO_ENUM(id, name, fn, ua) id,
  WEB_CSS_PSEUDO_ELEMENTS(WEB_CSS_PSEUDO_ENUM)
#undef WEB_CSS_PSEUDO_ENUM
  Unknown
};

// Names are matched ASCII case-insensitively; `function` selects the
// functional form ("host" vs "host("). UA-only names need ParserMode::UserAgent.
std::optional<PseudoClass> pseudoClassFromName(StringView lowercase, bool function, ParserMode);
std::optional<PseudoElement> pseudoElementFromName(StringView lowercase, bool function, ParserMode);
std::string_view pseudoClassName(PseudoClass);
std::string_view pseudoElementName(PseudoElement);   // WebkitCustom / InternalCustom: the prefix only
bool isPseudoClassFunctional(PseudoClass);
bool isPseudoElementFunctional(PseudoElement);
// CSS Pseudo 4: the legacy single-colon pseudo-elements (:before, :after, :first-line, :first-letter).
bool isLegacyPseudoElementName(StringView lowercase);

// Pseudo-elements that are real elements in a shadow tree (UA shadow parts, ::part(), ::slotted(), ::placeholder,
// ::file-selector-button, ::details-content, ...). The parser splits their compound there: the pseudo-element and
// what follows it is joined by Combinator::ShadowPseudo to the part before it (Blink's implicit shadow-crossing
// combinator; an implicit universal stands in when nothing precedes the pseudo-element).
bool isShadowCrossingPseudoElement(PseudoElement);
// Selectors 4 §11 user action pseudo-classes as Blink groups them for "valid after a pseudo-element".
bool isUserActionPseudoClass(PseudoClass);
// Tree-structural (Selectors 4 §14), :has() and the shadow-host pseudo-classes: invalid after ::part()
// (CSS Shadow Parts 1 §4.2).
bool isStructuralPseudoClass(PseudoClass);

}  // namespace web::css
