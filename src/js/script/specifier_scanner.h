// A small ECMAScript tokenizer used before QuickJS sees a module (docs/design/
// js.md §7): it extracts the module requests of static `import` / `export ...
// from` declarations (ECMA-262 §16.2.1.3 ModuleRequests) with their import
// attributes, plus `import("literal")` calls, so the graph can be prefetched
// asynchronously. It also checks that an event handler body cannot close the
// wrapper function it is compiled in. Pure C++.
//
// The scanner is a prefetch heuristic, not a parser: it understands comments,
// string and template literals (with nested substitutions), regular
// expression literals (by the previous significant token, ECMA-262 §12
// goal-symbol rules) and HTML-like comments, so specifier-looking text inside
// them is never reported. A request it misses is still served by the
// synchronous loader's fetchSync fallback; one it invents is fetched and
// never used.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace web::js {

struct ScannedModuleRequest {
  std::string specifier;  // the decoded string literal (UTF-8)
  std::string type;       // the "type" import attribute; empty when absent
  bool hasType = false;
  bool dynamic = false;          // import("literal") rather than a declaration
  bool otherAttributes = false;  // an attribute key other than "type"
};

// At most `limit` requests (hostile input stays bounded).
std::vector<ScannedModuleRequest> scanModuleRequests(std::string_view utf8Source, size_t limit = 4096);

// True when `utf8Body` tokenizes completely (no unterminated comment, string,
// template or regular expression) and its (), [] and {} are balanced without
// ever closing a bracket it did not open: compiled between a wrapper's braces
// it then stays inside the wrapper (HTML §8.1.8.1: the body must parse as a
// FunctionBody on its own).
bool isSelfContainedFunctionBody(std::string_view utf8Body);

}  // namespace web::js
