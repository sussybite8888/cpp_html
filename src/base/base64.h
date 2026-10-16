// Base64 (RFC 4648) and the "forgiving-base64 decode" algorithm from the
// WHATWG Infra standard (used by atob and data: URLs).
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "base/bytes.h"

namespace web {

std::string base64Encode(ByteSpan data);
std::optional<Bytes> base64Decode(std::string_view text);           // strict
std::optional<Bytes> forgivingBase64Decode(std::string_view text);  // Infra
std::string base64UrlEncode(ByteSpan data, bool pad = false);

}  // namespace web
