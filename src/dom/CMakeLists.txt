# dom: the DOM Standard core (nodes, mutation algorithms, events, shadow DOM,
# custom elements, observers, ranges, traversal) plus host interfaces.
cpp_html_add_module(dom DEPENDS base unicode url loader gfx)
