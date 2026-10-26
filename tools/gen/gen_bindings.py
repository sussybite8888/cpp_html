"""WebIDL -> QuickJS bindings generator (contract: docs/design/js.md sections 4-6).

Inputs: every third_party/webref/idl/*.idl, parsed by the WebIDL front end in tools/gen/webidl/
(parser.py, model.py), and every src/*/manifests/*.json (manifest.py documents the format and the
ownership rules). Outputs, under <out-dir>/<subdir>/ (subdir "bindings"):

  <module>/<Interface>.cpp      one file per claimed interface or namespace: member functions, function
                                lists, overload dispatch, exotic methods, constructor, WrapperTypeInfo
  <module>/conversions.{h,cpp}  the module's dictionaries, enumerations and callbacks
  wrapper_types.h               extern WrapperTypeInfo of every interface
  registry.{h,cpp}              registerWrapperTypes() (fills every WrapperTypeKey::info) and installAll()
  unclaimed.txt                 unclaimed interfaces and members, blocked members of lenient manifests

Usage:
  gen_bindings.py --source-dir <repo> --out-dir <build>/generated         (build time)
  gen_bindings.py ... --emit-source-list <path>                            (configure time: sources.cmake)
  gen_bindings.py --check                                                  (parse every IDL file, validate
                                                                            the manifests, generate in memory)
  --idl-dir, --manifests and --subdir select another input set (tests/bindings/generator).
"""

import argparse
import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import write_if_changed  # noqa: E402
from webidl import emit, manifest, model, parser  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def parse_args(argv=None):
    p = argparse.ArgumentParser(description="Generate the WebIDL bindings (docs/design/js.md section 6)")
    p.add_argument("--source-dir", default=REPO)
    p.add_argument("--out-dir")
    p.add_argument("--emit-source-list", metavar="PATH", help="write only the configure-time source list")
    p.add_argument("--check", action="store_true", help="parse and validate everything; write nothing")
    p.add_argument("--idl-dir", help="IDL directory (default third_party/webref/idl)")
    p.add_argument("--manifests", nargs="*", help="manifest globs, relative to --source-dir")
    p.add_argument("--subdir", default="bindings", help="output subdirectory and include prefix")
    args = p.parse_args(argv)
    if not args.check and not args.out_dir and not args.emit_source_list:
        p.error("--out-dir is required (or --check)")
    return args


def load(args):
    idl_dir = args.idl_dir or os.path.join("third_party", "webref", "idl")
    if not os.path.isabs(idl_dir):
        idl_dir = os.path.join(args.source_dir, idl_dir)
    files = sorted(glob.glob(os.path.join(idl_dir, "*.idl")))
    try:
        m = model.load(idl_dir, files)
    except parser.IDLError as e:
        raise SystemExit("gen_bindings: %s" % e)
    pats = args.manifests if args.manifests is not None else None
    paths = manifest.find_manifests(args.source_dir, pats)
    try:
        mf = manifest.load(paths, args.source_dir)
        assignment = manifest.validate(m, mf)
    except manifest.ManifestError as e:
        raise SystemExit("gen_bindings: %s" % e)
    classes = {}
    for name, c in mf.interfaces.items():  # one WrapperTypeKey per C++ class (ARCHITECTURE.md 6.2)
        if c.cls and m.interfaces[name].kind == "interface":
            if c.cls in classes:
                raise SystemExit("gen_bindings: %s: interfaces %s and %s both map to C++ class %s"
                                 % (c.file, classes[c.cls], name, c.cls))
            classes[c.cls] = name
    return m, mf, assignment, files


def main(argv=None):
    args = parse_args(argv)
    m, mf, assignment, files = load(args)
    gen = emit.Generator(m, mf, assignment, args.subdir)
    if args.emit_source_list:
        lines = ["# GENERATED FILE - DO NOT EDIT. Produced by tools/gen/gen_bindings.py --emit-source-list.",
                 "set(CPP_HTML_BINDINGS_GENERATED_SOURCES"]
        lines += ['  "%s"' % s for s in gen.source_list()]
        lines.append(")")
        write_if_changed(args.emit_source_list, "\n".join(lines) + "\n")
        return 0
    try:
        out = gen.run()
    except (emit.GenError, model.ModelError) as e:
        raise SystemExit("gen_bindings: %s" % e)
    if args.check:
        problems = list(m.errors)
        for p in problems:
            print("warning: %s" % p)
        print("gen_bindings --check: parsed %d IDL files (%d interfaces, %d mixins, %d dictionaries, %d enums, "
              "%d callbacks, %d typedefs); %d manifests, %d claimed interfaces, %d generated files, %d unclaimed "
              "members, %d blocked members"
              % (len(files), len(m.interfaces), len(m.mixins), len(m.dictionaries), len(m.enums), len(m.callbacks),
                 len(m.typedefs), len(mf.files), len(assignment.exposed), len(out), len(assignment.unclaimed),
                 len(gen.blocked)))
        return 0
    for rel, content in sorted(out.items()):
        write_if_changed(os.path.join(args.out_dir, rel), content)
    return 0


if __name__ == "__main__":
    sys.exit(main())
