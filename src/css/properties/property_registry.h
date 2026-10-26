// The CSS property and keyword registry over the generated tables
// (generated/css/property_ids.h, keyword_ids.h; ARCHITECTURE.md §7).
#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "base/string.h"
#include "generated/css/keyword_ids.h"
#include "generated/css/property_ids.h"

namespace web::css {

// Declared in property_ids.h / keyword_ids.h and defined in property_registry.cpp:
//   propertyMeta, propertyName, propertyIdFromName (aliases included, Variable for --*),
//   keywordName, keywordFromName.

bool isShorthand(PropertyId);
std::span<const PropertyId> longhandsOf(PropertyId);           // empty for longhands
std::span<const PropertyId> shorthandsContaining(PropertyId);  // shorthands listing the longhand, by id order
bool isInherited(PropertyId);
// The logical property group (CSS Logical 1 §4) a property belongs to, named
// by its physical shorthand stem ("margin", "inset", "border-width", ...).
struct LogicalGroup { std::string_view name; bool logical; };
std::optional<LogicalGroup> logicalGroupOf(PropertyId);
bool isInternal(PropertyId);   // -internal-* (UA sheets only)
// True iff Chrome ships the property under its name or a legacy alias (PropertyMeta::enabled from
// src/css/properties/chrome_properties.json, captured with Chrome 156; see css.md §6).
bool isEnabled(PropertyId);
// A name accepted in author style: known, enabled, and not -internal-* (unless UA).
PropertyId parsablePropertyId(StringView name, bool userAgent);

}  // namespace web::css
