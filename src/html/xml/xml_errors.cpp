// The public parser API and the <parsererror> document. Owner: xml-parser.
//
// On a well-formedness error Chrome keeps the tree built up to the error and
// inserts an error report (Blink's XMLErrors::InsertErrorMessageBlock) as the
// first child of the document element; without a document element the
// report sits in a new html/body, and an SVG document element is moved into
// the body of a new html document next to a style rule that sizes it.
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "html/xml/xml_impl.h"

namespace web::html {

using namespace xml;

namespace {

const char kReportStyle[] = "display: block; white-space: pre; border: 2px solid #c77; padding: 0 1em 0 1em; margin: 1em; background-color: #fdd; color: black";

RefPtr<dom::Element> htmlElement(dom::Document& document, const char* name) {
  return document.createElement(dom::QualifiedName::html(AtomicString(name)), false);
}

RefPtr<dom::Element> textElement(dom::Document& document, const char* name, const String& text) {
  RefPtr<dom::Element> element = htmlElement(document, name);
  element->appendChildInternal(dom::Text::create(document, text), true);
  return element;
}

}  // namespace

void XMLDocumentParser::Impl::insertErrorDocument() {
  dom::Document& d = *doc;
  String message = String("error on line ") + String::number(error.line) + " at column " + String::number(error.column) + ": " + error.message;

  RefPtr<dom::Element> report = htmlElement(d, "parsererror");
  report->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString(kReportStyle));
  report->appendChildInternal(textElement(d, "h3", "This page contains the following errors:"), true);
  RefPtr<dom::Element> detail = textElement(d, "div", message);
  detail->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("font-family:monospace;font-size:12px"));
  report->appendChildInternal(detail, true);
  report->appendChildInternal(textElement(d, "h3", "Below is a rendering of the page up to the first error."), true);

  dom::Element* root = d.documentElement();
  RefPtr<dom::Element> target;
  if (!root) {
    RefPtr<dom::Element> html = htmlElement(d, "html");
    target = htmlElement(d, "body");
    html->appendChildInternal(target, true);
    d.appendChildInternal(html, true);
  } else if (root->namespaceURI() == ns_names::kSVG) {
    RefPtr<dom::Element> svg(root);
    d.removeChildInternal(*root, true);
    RefPtr<dom::Element> html = htmlElement(d, "html");
    RefPtr<dom::Element> head = htmlElement(d, "head");
    head->appendChildInternal(textElement(d, "style", "html, body { height: 100% } parsererror + svg { width: 100%; height: 100% }"), true);
    target = htmlElement(d, "body");
    target->appendChildInternal(svg, true);
    html->appendChildInternal(head, true);
    html->appendChildInternal(target, true);
    d.appendChildInternal(html, true);
  } else {
    target = root;
  }
  target->insertBeforeInternal(report, target->firstChild(), true);
}

// --- XMLDocumentParser ---------------------------------------------------------------------

XMLDocumentParser::XMLDocumentParser(dom::Document& document, const Options& options)
    : impl_(std::make_unique<Impl>(document, options)), document_(&document) {
  document.setParsing(true);
}

XMLDocumentParser::~XMLDocumentParser() = default;

void XMLDocumentParser::appendBytes(ByteSpan bytes) { impl_->appendBytes(bytes); }
void XMLDocumentParser::append(StringView text) { impl_->appendText(text); }

void XMLDocumentParser::finish() {
  if (impl_->finished) return;
  impl_->finish();
  document_->finishedParsing();
}

bool XMLDocumentParser::isFinished() const { return impl_->finished; }
bool XMLDocumentParser::hadError() const { return impl_->failed; }
const XMLParseError& XMLDocumentParser::error() const { return impl_->error; }

bool parseXMLDocument(dom::Document& document, StringView source, XMLParseError* error) {
  XMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  XMLDocumentParser parser(document, options);
  parser.append(source);
  parser.finish();
  document.setReadyState(dom::DocumentReadyState::Complete);
  if (error) *error = parser.error();
  return !parser.hadError();
}

}  // namespace web::html
