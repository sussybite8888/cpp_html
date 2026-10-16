// Value types of the font/text property group. Created by w0-style; owned by props-fonts-text.
#pragma once

#include "fonts/font_database.h"

namespace web::style {

// The initial font (CSS Fonts 4 §3.1 initial `font-family` is UA-dependent; Chrome's standard family on macOS is
// Times, ARCHITECTURE.md §15) at medium = 16 px. Defined in font_builder.cpp.
fonts::FontDescription initialFontDescription();

}  // namespace web::style
