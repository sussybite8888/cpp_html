// Owner: unicode-bidi-norm. UAX #15 normalization stub. Moved verbatim from unicode_stubs.cpp by w0-lower-modules;
// the owning package replaces this file with the real algorithm (identity normalization until then).
#include "unicode/normalize.h"

namespace web::unicode {

String normalize(const String& s, NormalizationForm) { return s; }
bool isNormalized(const String&, NormalizationForm) { return true; }
void decompose(uint32_t cp, bool, std::u16string& out) { appendUtf16(out, cp); }
uint32_t composePair(uint32_t, uint32_t) { return 0; }

}  // namespace web::unicode
