// Ruby box fixup (CSS Ruby 1 §2.2 anonymous ruby containers, bases and annotations), called by the layout tree
// builder. Declared by w0-layout; owned by layout-ruby.
#pragma once

namespace web::layout {

class LayoutBox;
class LayoutTreeBuilder;

void fixupRubyChildren(LayoutTreeBuilder&, LayoutBox& parent);

}  // namespace web::layout
