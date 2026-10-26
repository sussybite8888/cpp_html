"""WebIDL front end for tools/gen/gen_bindings.py (docs/design/js.md section 6).

  parser.py    tokenizer and recursive-descent parser for the WebIDL grammar (WebIDL section 2 and the
               grammar appendix "IDL grammar"), producing the AST of ast.py
  model.py     merges partial definitions, mixins and includes statements, resolves typedefs and
               inheritance, computes exposure sets (WebIDL sections 2.2-2.5, 3.3.7)
  manifest.py  manifest loading and validation (ownership, claims, member overrides)
  types.py     IDL type -> C++ type and conversion code
  emit.py      per-interface files, per-module conversions, registry

Standard library only (python3 -I).
"""
