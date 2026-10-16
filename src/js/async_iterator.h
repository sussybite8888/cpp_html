// The C++ contract for IDL `async iterable` declarations (docs/design/js.md
// §5, WebIDL §3.7.10). Public header: no QuickJS types, so webapi
// (ReadableStream) implements it in both the JS-on and JS-off builds.
//
// The generated `[Symbol.asyncIterator]()` / `values()` call the interface's
// `RefPtr<AsyncIteratorSource> createAsyncIterator(args...)`; each `next()`
// of the JS iterator awaits next(), whose promise resolves to the iteration
// result value (undefined promise value = done) and `return(value)` awaits
// returnSteps(value).
#pragma once

#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"

namespace web::js {

class AsyncIteratorSource : public RefCounted<AsyncIteratorSource> {
 public:
  ~AsyncIteratorSource() override = default;
  // Resolves with the next value, or rejects; resolving with PromiseNull
  // signals the end of iteration.
  virtual RefPtr<Promise> next() = 0;
  // The asynchronous iterator return steps (WebIDL §3.7.10.2).
  virtual RefPtr<Promise> returnSteps(JSValueSlot value) = 0;
};

}  // namespace web::js
