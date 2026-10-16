// Assertions and fatal errors.
//
// CHECK(x)    always on; aborts with file:line and the condition text.
// DCHECK(x)   on in debug builds (CPP_HTML_DCHECK=1 or !NDEBUG), compiled to
//             nothing otherwise. Use for invariants that are cheap to test.
// NOTREACHED() marks code that must never execute; always aborts.
// UNREACHABLE() like NOTREACHED but also tells the optimizer.
//
// Parsers never assert on bad input: untrusted data is handled by returning
// errors. Assertions are for programmer errors only.
#pragma once

#include <cstdio>
#include <cstdlib>

namespace web {

[[noreturn]] void fatalError(const char* file, int line, const char* message);

}  // namespace web

#define CHECK(cond)                                                      \
  do {                                                                   \
    if (!(cond)) ::web::fatalError(__FILE__, __LINE__, "CHECK(" #cond ")"); \
  } while (0)

#define CHECK_MSG(cond, msg)                                 \
  do {                                                       \
    if (!(cond)) ::web::fatalError(__FILE__, __LINE__, msg); \
  } while (0)

#define NOTREACHED() ::web::fatalError(__FILE__, __LINE__, "NOTREACHED")
#define UNREACHABLE() __builtin_unreachable()

#if defined(CPP_HTML_DCHECK) || !defined(NDEBUG)
#define DCHECK_IS_ON() 1
#define DCHECK(cond) CHECK(cond)
#else
#define DCHECK_IS_ON() 0
#define DCHECK(cond) \
  do {               \
  } while (0)
#endif
