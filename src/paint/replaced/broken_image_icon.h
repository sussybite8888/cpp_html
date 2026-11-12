// The broken-image icon Blink draws for an <img> that failed to load (Blink's `IDR_BROKENIMAGE`, 16x16), as a bitmap. HTML
// §15.4.1 "Images": the user agent's rendering of an image that is not available. Painted by ReplacedPainter.
#pragma once

#include "base/ref_counted.h"
#include "gfx/image.h"

namespace web::paint::replaced {

inline constexpr int kBrokenImageIconSize = 16;
// The icon image, built once.
RefPtr<const gfx::Image> brokenImageIcon();

}  // namespace web::paint::replaced
