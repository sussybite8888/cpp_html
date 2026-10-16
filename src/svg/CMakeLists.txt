# svg: SVG element interfaces, SVG DOM, SVG layout and painting (inline SVG,
# <img src=.svg>, CSS image sources).
cpp_html_add_module(svg DEPENDS base dom html css style layout paint gfx fonts loader)
