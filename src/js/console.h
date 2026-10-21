// Console output sink (public, QuickJS-free): html_render and browser
// forward the wave-0 bootstrap console (and, later, browser-core's) to
// PageClient::consoleMessage. `level`: 0 log/info/debug, 1 warn, 2 error;
// `text` is one formatted line including the group indentation. Null
// restores stderr. With JavaScript compiled out nothing is ever printed.
#pragma once

#include <string>

namespace web::js {

using ConsoleSink = void (*)(int level, const std::string& text, void* data);
void setConsoleSink(ConsoleSink sink, void* data);

}  // namespace web::js
