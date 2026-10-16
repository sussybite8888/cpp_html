// CSS Values 4 §6 (lengths), §7 (other quantities): unit names, categories
// and canonical conversions (§6.2 absolute length ratios, §7.1 angles, ...).
// Owned later by css-values.
#include "css/values/units.h"

#include <array>

#include "base/string_utils.h"

namespace web::css {

namespace {

struct UnitInfo {
  Unit unit;
  std::string_view name;
  UnitCategory category;
  double toCanonical;  // 0 = not context-free
};

constexpr double kPxPerIn = 96.0;
constexpr double kPi = 3.14159265358979323846;

const UnitInfo kUnits[] = {
    {Unit::Number, "", UnitCategory::Number, 1},
    {Unit::Integer, "", UnitCategory::Number, 1},
    {Unit::Percentage, "%", UnitCategory::Percent, 0},
    {Unit::Px, "px", UnitCategory::Length, 1},
    {Unit::Cm, "cm", UnitCategory::Length, kPxPerIn / 2.54},
    {Unit::Mm, "mm", UnitCategory::Length, kPxPerIn / 25.4},
    {Unit::Q, "q", UnitCategory::Length, kPxPerIn / 101.6},
    {Unit::In, "in", UnitCategory::Length, kPxPerIn},
    {Unit::Pt, "pt", UnitCategory::Length, kPxPerIn / 72.0},
    {Unit::Pc, "pc", UnitCategory::Length, kPxPerIn / 6.0},
    {Unit::Em, "em", UnitCategory::Length, 0},
    {Unit::Rem, "rem", UnitCategory::Length, 0},
    {Unit::Ex, "ex", UnitCategory::Length, 0},
    {Unit::Rex, "rex", UnitCategory::Length, 0},
    {Unit::Cap, "cap", UnitCategory::Length, 0},
    {Unit::Rcap, "rcap", UnitCategory::Length, 0},
    {Unit::Ch, "ch", UnitCategory::Length, 0},
    {Unit::Rch, "rch", UnitCategory::Length, 0},
    {Unit::Ic, "ic", UnitCategory::Length, 0},
    {Unit::Ric, "ric", UnitCategory::Length, 0},
    {Unit::Lh, "lh", UnitCategory::Length, 0},
    {Unit::Rlh, "rlh", UnitCategory::Length, 0},
    {Unit::Vw, "vw", UnitCategory::Length, 0},
    {Unit::Vh, "vh", UnitCategory::Length, 0},
    {Unit::Vi, "vi", UnitCategory::Length, 0},
    {Unit::Vb, "vb", UnitCategory::Length, 0},
    {Unit::Vmin, "vmin", UnitCategory::Length, 0},
    {Unit::Vmax, "vmax", UnitCategory::Length, 0},
    {Unit::Svw, "svw", UnitCategory::Length, 0},
    {Unit::Svh, "svh", UnitCategory::Length, 0},
    {Unit::Svi, "svi", UnitCategory::Length, 0},
    {Unit::Svb, "svb", UnitCategory::Length, 0},
    {Unit::Svmin, "svmin", UnitCategory::Length, 0},
    {Unit::Svmax, "svmax", UnitCategory::Length, 0},
    {Unit::Lvw, "lvw", UnitCategory::Length, 0},
    {Unit::Lvh, "lvh", UnitCategory::Length, 0},
    {Unit::Lvi, "lvi", UnitCategory::Length, 0},
    {Unit::Lvb, "lvb", UnitCategory::Length, 0},
    {Unit::Lvmin, "lvmin", UnitCategory::Length, 0},
    {Unit::Lvmax, "lvmax", UnitCategory::Length, 0},
    {Unit::Dvw, "dvw", UnitCategory::Length, 0},
    {Unit::Dvh, "dvh", UnitCategory::Length, 0},
    {Unit::Dvi, "dvi", UnitCategory::Length, 0},
    {Unit::Dvb, "dvb", UnitCategory::Length, 0},
    {Unit::Dvmin, "dvmin", UnitCategory::Length, 0},
    {Unit::Dvmax, "dvmax", UnitCategory::Length, 0},
    {Unit::Cqw, "cqw", UnitCategory::Length, 0},
    {Unit::Cqh, "cqh", UnitCategory::Length, 0},
    {Unit::Cqi, "cqi", UnitCategory::Length, 0},
    {Unit::Cqb, "cqb", UnitCategory::Length, 0},
    {Unit::Cqmin, "cqmin", UnitCategory::Length, 0},
    {Unit::Cqmax, "cqmax", UnitCategory::Length, 0},
    {Unit::Deg, "deg", UnitCategory::Angle, 1},
    {Unit::Grad, "grad", UnitCategory::Angle, 0.9},
    {Unit::Rad, "rad", UnitCategory::Angle, 180.0 / kPi},
    {Unit::Turn, "turn", UnitCategory::Angle, 360.0},
    {Unit::S, "s", UnitCategory::Time, 1},
    {Unit::Ms, "ms", UnitCategory::Time, 0.001},
    {Unit::Hz, "hz", UnitCategory::Frequency, 1},
    {Unit::KHz, "khz", UnitCategory::Frequency, 1000},
    {Unit::Dpi, "dpi", UnitCategory::Resolution, 1.0 / kPxPerIn},
    {Unit::Dpcm, "dpcm", UnitCategory::Resolution, 2.54 / kPxPerIn},
    {Unit::Dppx, "dppx", UnitCategory::Resolution, 1},
    {Unit::X, "x", UnitCategory::Resolution, 1},
    {Unit::Fr, "fr", UnitCategory::Flex, 0},
    {Unit::QuirkyEm, "__qem", UnitCategory::Length, 0},
    {Unit::Unknown, "", UnitCategory::Other, 0},
};
static_assert(std::size(kUnits) == static_cast<size_t>(Unit::Unknown) + 1);

const UnitInfo& info(Unit u) {
  size_t i = static_cast<size_t>(u);
  return i < std::size(kUnits) ? kUnits[i] : kUnits[std::size(kUnits) - 1];
}

}  // namespace

std::optional<Unit> unitFromName(std::string_view name) {
  if (name.empty() || name.size() > 8) return std::nullopt;
  std::string lower = toASCIILowerString(name);
  for (size_t i = static_cast<size_t>(Unit::Px); i < static_cast<size_t>(Unit::Unknown); ++i)
    if (kUnits[i].name == lower) return kUnits[i].unit;
  return std::nullopt;
}

std::optional<Unit> unitFromName(StringView name) {
  if (name.empty() || name.size() > 8) return std::nullopt;
  std::string ascii;
  for (char16_t c : name) {
    if (c >= 0x80) return std::nullopt;
    ascii.push_back(static_cast<char>(c));
  }
  return unitFromName(std::string_view(ascii));
}

std::string_view unitName(Unit u) { return info(u).name; }
UnitCategory categoryOf(Unit u) { return info(u).category; }
bool isAbsolute(Unit u) { return info(u).toCanonical != 0; }
double toCanonical(double v, Unit u) {
  double f = info(u).toCanonical;
  return f == 0 ? v : v * f;
}

}  // namespace web::css
