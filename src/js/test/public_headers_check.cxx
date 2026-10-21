// Compiled by the js_public_headers_check object library with only the
// engine's include roots (src/ and the generated directory): every public js
// header must build without the quickjs include directory (docs/design/js.md
// §1 "header split", ARCHITECTURE.md §6.7). The .cxx extension keeps it out
// of the web_js and test_js globs.
#if __has_include("quickjs.h")
#error "the quickjs include directory must not be visible to this translation unit"
#endif

#include "js/async_iterator.h"
#include "js/console.h"
#include "js/promise_bridge.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "js/structured_clone.h"
#include "js/value.h"

#if defined(JS_TAG_OBJECT) || defined(JS_UNDEFINED)
#error "a public js header pulled in QuickJS"
#endif

namespace web::js::header_check {
// Touch a few declarations so the headers are not only preprocessed.
[[maybe_unused]] static bool check(const ScriptValue& v) { return v.isUndefined() || Runtime::current() != nullptr; }
}  // namespace web::js::header_check
