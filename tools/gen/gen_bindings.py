"""WebIDL -> QuickJS bindings generator (contract: docs/design/js.md section 6).

STATUS: wave-0 skeleton. It reads every src/*/manifests/*.json, rejects a second
claim of an interface or partial fragment, and emits the output layout the
build expects. The WebIDL parser (tools/gen/webidl/) and the per-interface
emitter are the "bindings-generator" package; until then nothing is bound and
the js bootstrap globals (src/js/bootstrap/) stand in.

  gen_bindings.py --source-dir <repo> --out-dir <build>/generated
      build time: <out-dir>/bindings/registry.{h,cpp} (registerWrapperTypes()
      fills every bound class's WrapperTypeKey::info; installAll(js::Realm&) is
      the js::InterfaceInstaller), wrapper_types.h (extern WrapperTypeInfos),
      unclaimed.txt (IDL names no manifest claims) and, from bindings-generator
      on, <module>/<Interface>.cpp and <module>/conversions.{h,cpp}.
  ... --emit-source-list <path>
      configure time: writes only <path> (bindings/sources.cmake), setting
      CPP_HTML_BINDINGS_GENERATED_SOURCES to the per-interface outputs relative
      to <out-dir>; src/bindings/CMakeLists.txt includes it.
"""

import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import header, parse_args, read_json, read_text, write_if_changed

SOURCE_DESC = "third_party/webref/idl/*.idl and src/*/manifests/*.json"


def load_manifests(source_dir):
    """Returns (interfaces, partials): name -> info with "_file" and "_module"."""
    interfaces, partials = {}, {}
    for path in sorted(glob.glob(os.path.join(source_dir, "src", "*", "manifests", "*.json"))):
        rel = os.path.relpath(path, source_dir)
        module = rel.split(os.sep)[1]
        data = read_json(path)
        for name, info in data.get("interfaces", {}).items():
            if name in interfaces:
                raise SystemExit("gen_bindings: interface %s claimed by both %s and %s"
                                 % (name, interfaces[name]["_file"], rel))
            interfaces[name] = dict(info, _file=rel, _module=module)
        # Exactly one manifest claims each (interface, IDL fragment) pair (js.md section 6).
        for name, info in data.get("partials", {}).items():
            for fragment in info.get("idl", []) or ["<members>"]:
                key = (name, fragment, tuple(sorted(info.get("members", {}))))
                if key in partials:
                    raise SystemExit("gen_bindings: partial %s (%s) claimed by both %s and %s"
                                     % (name, fragment, partials[key]["_file"], rel))
                partials[key] = dict(info, _file=rel, _module=module)
    return interfaces, partials


_IDL_INTERFACE = re.compile(r"^\s*(?:\[[^\]]*\]\s*)?(partial\s+)?(interface|namespace)\s+(mixin\s+)?(\w+)", re.M)


def idl_interfaces(source_dir):
    """Interface, mixin and namespace names per IDL file (a light scan, not a parser)."""
    found = {}
    for path in sorted(glob.glob(os.path.join(source_dir, "third_party", "webref", "idl", "*.idl"))):
        text = re.sub(r"//[^\n]*|/\*.*?\*/", "", read_text(path), flags=re.S)
        for m in _IDL_INTERFACE.finditer(text):
            found.setdefault(m.group(4), set()).add(os.path.basename(path))
    return found


def interface_sources(interfaces):
    """Per-interface outputs, relative to the generated root. The wave-0 skeleton
    binds nothing, so the list is empty; bindings-generator returns
    bindings/<module>/<Interface>.cpp for every claimed, non-custom interface plus
    bindings/<module>/conversions.{h,cpp} per module."""
    return []


def emit_source_list(path, interfaces):
    lines = ["# " + header("gen_bindings.py", SOURCE_DESC).strip().lstrip("/ "),
             "set(CPP_HTML_BINDINGS_GENERATED_SOURCES"]
    lines += ["  \"%s\"" % s for s in interface_sources(interfaces)]
    lines.append(")")
    write_if_changed(path, "\n".join(lines) + "\n")


def emit_outputs(out_dir, interfaces, partials, idl):
    bdir = os.path.join(out_dir, "bindings")
    names = sorted(interfaces)

    h = [header("gen_bindings.py", SOURCE_DESC), "#pragma once", "",
         "namespace web::js {", "class Realm;", "}  // namespace web::js", "",
         "namespace web::bindings {", "",
         "// Fills WrapperTypeKey::info of every bound C++ class with its generated",
         "// js::WrapperTypeInfo (ARCHITECTURE.md 6.2). Idempotent.",
         "void registerWrapperTypes();",
         "// Defines every exposed interface object on the realm's global, eagerly",
         "// (docs/design/js.md 2 step 3). The js::InterfaceInstaller target.",
         "void installAll(js::Realm& realm);",
         "// Interfaces claimed by manifests.",
         "constexpr unsigned kClaimedInterfaceCount = %d;" % len(names),
         "", "}  // namespace web::bindings"]
    write_if_changed(os.path.join(bdir, "registry.h"), "\n".join(h) + "\n")

    c = [header("gen_bindings.py", SOURCE_DESC), '#include "generated/bindings/registry.h"', "",
         '#include "generated/bindings/wrapper_types.h"', "", "namespace web::bindings {", "",
         "// Claimed interfaces (wave-0 skeleton: no per-interface code is emitted yet):"]
    c += ["//   %s  (%s)" % (n, interfaces[n]["_file"]) for n in names]
    c += ["", "void registerWrapperTypes() {", "  static bool done = false;", "  if (done) return;",
          "  done = true;", "}", "",
          "void installAll(js::Realm& realm) {", "  registerWrapperTypes();", "  (void)realm;", "}", "",
          "}  // namespace web::bindings"]
    write_if_changed(os.path.join(bdir, "registry.cpp"), "\n".join(c) + "\n")

    w = [header("gen_bindings.py", SOURCE_DESC), "#pragma once", "",
         "// extern const web::js::WrapperTypeInfo k<Interface>WrapperTypeInfo; for every",
         "// generated interface (none in the wave-0 skeleton).", "",
         "namespace web::js {", "struct WrapperTypeInfo;", "}  // namespace web::js"]
    write_if_changed(os.path.join(bdir, "wrapper_types.h"), "\n".join(w) + "\n")

    claimed = set(names) | {key[0] for key in partials}
    u = ["# " + header("gen_bindings.py", SOURCE_DESC).strip().lstrip("/ "),
         "# IDL interfaces, mixins and namespaces that no manifest claims (not exposed).",
         "# Members of claimed interfaces missing from their claimed fragments are listed",
         "# once the WebIDL parser lands (bindings-generator)."]
    for name in sorted(idl):
        if name not in claimed:
            u.append("%s\t%s" % (name, ",".join(sorted(idl[name]))))
    write_if_changed(os.path.join(bdir, "unclaimed.txt"), "\n".join(u) + "\n")


def main():
    def extra(parser):
        parser.add_argument("--emit-source-list", metavar="PATH",
                            help="write only the configure-time source list (sources.cmake)")

    args = parse_args("Generate WebIDL bindings (wave-0 skeleton)", extra)
    interfaces, partials = load_manifests(args.source_dir)
    if args.emit_source_list:
        emit_source_list(args.emit_source_list, interfaces)
        return
    emit_outputs(args.out_dir, interfaces, partials, idl_interfaces(args.source_dir))


if __name__ == "__main__":
    main()
