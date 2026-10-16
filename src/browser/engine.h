// Engine initialisation (docs/design/browser.md §1): call once on the engine thread before the first Page.
// Owner after wave 0: browser-core.
#pragma once

namespace web::browser {

// Well-known names, the full Unicode case mappers, the element factories (HTML, MathML, SVG), the canvas context
// factories, the SVG module's layout/paint/image registrations and the view-transition hooks. Idempotent.
// Applications with JavaScript also call web::bindings::initialize() (the bindings library is theirs to link).
void initializeEngine();
bool isEngineInitialized();

}  // namespace web::browser
