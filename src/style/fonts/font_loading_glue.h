// Binding glue for the CSS Font Loading API (css-font-loading.idl): Document.fonts. Owned by style-fontfaceset.
#pragma once

#include "style/fonts/font_face_set.h"

namespace web::style {

// FontFaceSource.fonts (Font Loading §4.5): the document's set. A document with a style engine uses the engine's set,
// which is also the web-font provider of its styles; an inert document gets a standalone set kept until the document
// goes away.
FontFaceSet* documentFonts(dom::Document&);
// Called by a standalone set when its document is destroyed.
void forgetStandaloneFontFaceSet(FontFaceSet&);

}  // namespace web::style
