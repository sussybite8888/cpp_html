// HTML §7.5 "loading a document", Chrome's choice of document for a response's MIME type, and the markup of the documents Chrome
// synthesizes around text, JSON, images and media. Owner: browser-navigation.
#pragma once

#include <string>

#include "base/string.h"
#include "url/url.h"

namespace web::browser {

enum class DocumentKind : uint8_t { HTML, XML, Text, JSON, Image, Media, None };

// What a navigation to a response of this MIME type shows; None: nothing (Chrome downloads it), the navigation ends.
DocumentKind documentKindForMIMEType(const std::string& mimeType);

// The markup before the response's text (the characters themselves are appended escaped).
String textDocumentPrefix(DocumentKind);
String textDocumentSuffix(DocumentKind);
String escapeTextForMarkup(StringView);
// Whole documents: an <img> or a <video>/<audio> pointing at the URL, as Blink's ImageDocument and MediaDocument build them. A
// main-frame image gets the dark backdrop; one in a frame does not.
String imageDocumentMarkup(const url::URL&, bool topLevel);
String mediaDocumentMarkup(const url::URL&, const std::string& mimeType);
// Blink's ImageTitle: "name.png (800×600)".
String imageDocumentTitle(const url::URL&, unsigned width, unsigned height);

}  // namespace web::browser
