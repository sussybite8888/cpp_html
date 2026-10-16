// Hand-written parsers for the backgrounds property group (css.md §6). Wave 0
// registers none: every property uses the generic path in property_parser.cpp.
// The owning props-* package (WORKPLAN.md §1.2) fills this registration.
#include "css/properties/property_parser.h"

namespace web::css {

void registerBackgroundBorderParsers(PropertyParserRegistry&) {}

}  // namespace web::css
