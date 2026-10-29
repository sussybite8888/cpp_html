// HTMLScriptElement (HTML §4.12.1): the IDL interface, the element's internal state of HTML §4.12.1.1 ("already
// started", "parser document", "preparation-time document", "force async", "from an external file", "ready to be
// parser-executed", "the script's type", "the script's result", "steps to run when the result is ready", "delaying
// the load event") and the triggers that run "prepare the script element" (post-connection steps, children changed
// steps, src attribute change steps). The processing model itself lives in html::ScriptRunner
// (script_runner.{h,cpp}).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include "dom/collections.h"
#include "dom/document.h"
#include "html/elements/html_element.h"
#include "url/url.h"

namespace web::html {

class ScriptRunner;
class ScriptFetch;
class PendingScript;

// HTML §4.12.1.1 "the script's type".
enum class ScriptType : uint8_t { None, Classic, Module, ImportMap, SpeculationRules };

// HTML §4.12.1.1 "the script's result": uninitialized, null (a failed fetch), or a script / import map parse
// result. A classic script keeps what "run a classic script" needs (HTML §8.1.4.2 "create a classic script").
struct ScriptResult {
  enum class Kind : uint8_t { Uninitialized, Null, Classic, Module, ImportMap, SpeculationRules } kind = Kind::Uninitialized;
  String source;          // classic source text, or the import map / speculation rules JSON text
  url::URL url;           // classic: the script's URL for stack traces; import map: the base URL
  int startLine = 1;      // classic inline scripts: the line of the first character
  bool mutedErrors = false;
  RefPtr<dom::ModuleScript> module;
};

class HTMLScriptElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLScriptElement(dom::Document& document, const dom::QualifiedName& name, bool createdByParser);
  ~HTMLScriptElement() override;

  // --- IDL (the [Reflect] members type, noModule, defer, integrity, charset, event, htmlFor are generated) -------
  String src() const;  // the src attribute parsed as a URL (HTML §2.6.1 "reflect" for USVString URL attributes)
  void setSrc(const String& value);
  bool async() const;  // HTML §4.12.1: true when force async is true or the async attribute is present
  void setAsync(bool value);
  String crossOrigin() const;  // CORS settings attribute, limited to known values; null when absent
  void setCrossOrigin(const String& value);
  String referrerPolicy() const;
  void setReferrerPolicy(const String& value);
  String fetchPriority() const;
  void setFetchPriority(const String& value);
  String text() const;  // the child text content
  void setText(const String& value);
  dom::DOMTokenList* blocking();
  // HTML §4.12.1: HTMLScriptElement.supports(type).
  static bool supports(const String& type);

  // --- HTML §4.12.1.1 internal state ---------------------------------------------------------------------------
  bool alreadyStarted() const { return alreadyStarted_; }
  // DOM Parsing §2.2 createContextualFragment step 6 and the parser hooks set these.
  void setAlreadyStarted(bool value) { alreadyStarted_ = value; }
  // "parser-inserted": the parser document is non-null.
  bool isParserInserted() const { return parserInserted_; }
  // The parser document, or null when none or when the element moved to another document since the parser created
  // it (then it can never equal the preparation-time document, HTML §4.12.1.1 step 13).
  dom::Document* parserDocument() const { return parserDocument_; }
  void setParserDocument(dom::Document* document) {
    parserDocument_ = document;
    parserInserted_ = document != nullptr;
  }
  // createContextualFragment unmarks parser-inserted (DOM Parsing §2.2 step 6).
  void setParserInserted(bool value) { setParserDocument(value ? &document() : nullptr); }
  bool forceAsync() const { return forceAsync_; }
  void setForceAsync(bool value) { forceAsync_ = value; }
  bool fromExternalFile() const { return fromExternalFile_; }
  bool readyToBeParserExecuted() const { return readyToBeParserExecuted_; }
  ScriptType scriptType() const { return type_; }
  const ScriptResult& result() const { return result_; }
  bool isScriptElement() const override { return true; }
  // Whether the element is "potentially render-blocking" (HTML §4.12.1.1, §2.5.8 "blocking attributes").
  bool isPotentiallyRenderBlocking() const;

  // --- dom hooks -----------------------------------------------------------------------------------------------
  void didFinishInsertingIntoDocument() override;  // the script post-connection steps
  void childrenChanged(const ChildrenChange& change) override;  // the script children changed steps
  void attributeChanged(const dom::AttributeModification& mod) override;  // src attribute change steps
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void cloningSteps(dom::Node& copy, bool subtree) const override;  // "already started" is copied (HTML §4.12.1.1)
  void didMoveToNewDocument(dom::Document& oldDocument) override;

 private:
  friend class ScriptRunner;
  friend class ScriptFetch;
  bool alreadyStarted_ = false;
  bool parserInserted_ = false;
  bool forceAsync_ = true;
  bool fromExternalFile_ = false;
  bool readyToBeParserExecuted_ = false;
  bool delayingLoadEvent_ = false;
  bool renderBlocking_ = false;
  ScriptType type_ = ScriptType::None;
  ScriptResult result_;
  dom::Document* parserDocument_ = nullptr;  // cleared when the element changes documents
  // "steps to run when the result is ready" and the list the script waits in.
  enum class Steps : uint8_t { None, Asap, InOrder, Deferred, ParsingBlocking } steps_ = Steps::None;
  RefPtr<PendingScript> pending_;
  std::unique_ptr<ScriptFetch> fetch_;
  RefPtr<dom::DOMTokenList> blocking_;
};

}  // namespace web::html
