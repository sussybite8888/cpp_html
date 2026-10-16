// Value types of the layout property group (lists, counters, content, flex, grid, ...).
// Created by w0-style with the seed list-style-type field; owned by props-layout.
#pragma once

#include "base/atomic_string.h"
#include "base/string.h"

namespace web::style {

// Computed `list-style-type` (CSS Lists 3 §3.1): `none`, a counter style name, or a string.
struct ListStyleType {
  enum class Kind : uint8_t { None, CounterStyle, String };
  Kind kind = Kind::None;
  AtomicString name;  // counter style name (CounterStyle)
  String string;      // marker string (String)
  static ListStyleType none() { return {}; }
  static ListStyleType counterStyle(const AtomicString& n) { return {Kind::CounterStyle, n, String()}; }
  static ListStyleType fromString(const String& s) { return {Kind::String, AtomicString(), s}; }
  bool operator==(const ListStyleType& o) const {
    return kind == o.kind && name == o.name && string == o.string;
  }
};

}  // namespace web::style
