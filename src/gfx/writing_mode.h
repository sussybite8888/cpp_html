// Writing mode, inline direction and text orientation: the single set of enums
// shared by fonts, dom, style and layout (ARCHITECTURE.md §3.5; created by
// w0-lower-modules, later owned by gfx-raster-core). The style generator's
// `enums` entries reference these with "externalType".
//
// CSS Writing Modes 4 §3.1 (writing-mode), §2.1 (direction) and §5.1
// (text-orientation).
#pragma once

#include <cstdint>

namespace web::gfx {

// CSS `writing-mode`. SidewaysRl/SidewaysLr are the `sideways-rl`/`sideways-lr`
// values; `vertical-rl` and `vertical-lr` use VerticalRl and VerticalLr.
enum class WritingMode : uint8_t { HorizontalTb, VerticalRl, VerticalLr, SidewaysRl, SidewaysLr };

// CSS `direction` (the inline base direction).
enum class TextDirection : uint8_t { Ltr, Rtl };

// CSS `text-orientation` for vertical writing modes.
enum class TextOrientation : uint8_t { Mixed, Upright, Sideways };

constexpr bool isHorizontal(WritingMode mode) { return mode == WritingMode::HorizontalTb; }
constexpr bool isVertical(WritingMode mode) { return mode != WritingMode::HorizontalTb; }

}  // namespace web::gfx
