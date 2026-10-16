// CSS Values 4 units (§5-§7) and value ranges.
#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

#include "base/string.h"

namespace web::css {

enum class Unit : uint8_t { Number, Integer, Percentage,
  Px, Cm, Mm, Q, In, Pt, Pc,                                   // absolute
  Em, Rem, Ex, Rex, Cap, Rcap, Ch, Rch, Ic, Ric, Lh, Rlh,      // font-relative
  Vw, Vh, Vi, Vb, Vmin, Vmax, Svw, Svh, Svi, Svb, Svmin, Svmax, Lvw, Lvh, Lvi, Lvb, Lvmin, Lvmax,
  Dvw, Dvh, Dvi, Dvb, Dvmin, Dvmax,                           // viewport (small = large = dynamic in this engine)
  Cqw, Cqh, Cqi, Cqb, Cqmin, Cqmax,                           // container
  Deg, Grad, Rad, Turn, S, Ms, Hz, KHz, Dpi, Dpcm, Dppx, X, Fr,
  QuirkyEm,   // "__qem" (UA sheets only, `0__qem` margins): computes like em; style::Length::isQuirky() is set and
              // MarginStrut::append(margin, isQuirky) treats it as a quirky margin (quirks mode collapsing rules)
  Unknown };
enum class UnitCategory : uint8_t { Number, Percent, Length, Angle, Time, Frequency, Resolution, Flex, Other };

std::optional<Unit> unitFromName(StringView);   // ASCII case-insensitive ("__qem" included; callers gate it on UA mode)
std::optional<Unit> unitFromName(std::string_view);
std::string_view unitName(Unit);                // canonical lowercase spelling ("" for Number/Integer, "%" for Percentage)
UnitCategory categoryOf(Unit);
bool isAbsolute(Unit);                          // canonicalizable without context (px, deg, s, Hz, dppx families)
double toCanonical(double v, Unit u);           // px, deg, s, Hz, dppx; other units are returned unchanged

struct ValueRange { double min = -INFINITY, max = INFINITY; bool integer = false; };

}  // namespace web::css
