"""WebIDL parser robustness sweep (WORKPLAN rule 8: untrusted input never crashes).

Every third_party/webref/idl file must parse; then truncations and byte corruptions of a deterministic
sample of files must either parse or raise webidl.parser.IDLError, never another exception, and the
model built from any parsed result must merge without raising. Bounded work: about 20 k parses.
"""

import argparse
import glob
import os
import random
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source-dir", required=True)
    args = ap.parse_args()
    sys.path.insert(0, os.path.join(args.source_dir, "tools", "gen"))
    from webidl import model, parser

    files = sorted(glob.glob(os.path.join(args.source_dir, "third_party", "webref", "idl", "*.idl")))
    texts = {}
    for f in files:
        with open(f, encoding="utf-8") as fh:
            texts[f] = fh.read()
        parser.parse(texts[f], os.path.basename(f))  # every file parses
    rng = random.Random(1234)
    sample = rng.sample(files, min(40, len(files)))
    alphabet = list("{}()[]<>;:,=?.\"/*-_ aZ09\n") + ["...", "or", "optional", "async", "iterable", "é", "\x00"]
    cases = 0
    errors = 0
    for f in sample:
        text = texts[f]
        n = len(text)
        cuts = sorted({rng.randrange(n + 1) for _ in range(120)} | {0, 1, n - 1})
        variants = [text[:c] for c in cuts]
        for _ in range(120):
            pos = rng.randrange(max(1, n))
            choice = rng.random()
            if choice < 0.4:
                variants.append(text[:pos] + rng.choice(alphabet) + text[pos + 1:])
            elif choice < 0.7:
                variants.append(text[:pos] + text[pos + rng.randrange(1, 40):])
            else:
                variants.append(text[:pos] + rng.choice(alphabet) + text[pos:])
        for v in variants:
            cases += 1
            try:
                defs = parser.parse(v, "fuzz.idl")
            except parser.IDLError:
                errors += 1
                continue
            m = model.Model()
            for d in defs:
                m._add(d)
            m.finish()  # semantic problems are recorded in m.errors, never raised
    # Pathological nesting stays bounded by the recursion limit and is a clean error.
    for deep in ("typedef " + "sequence<" * 500 + "long" + ">" * 500 + " T;",
                 "typedef " + "(" * 500 + "long or short" + ")" * 500 + " T;",
                 "interface A { attribute " + "Promise<" * 500 + "long" + ">" * 500 + " a; };",
                 "[A(" * 300 + "long x" + ")]" * 300 + " interface B {};"):
        try:
            parser.parse(deep, "deep.idl")
            raise SystemExit("parser_fuzz: a 500-deep type was accepted")
        except parser.IDLError:
            cases += 1
            errors += 1
    print("parser_fuzz: %d webref files parse; %d mutated inputs (%d rejected with IDLError), no crash"
          % (len(files), cases, errors))
    generator_sweep(args.source_dir, rng)


def generator_sweep(source_dir, rng):
    """Corrupted manifests and IDL run through the whole generator (load, validate, emit): every failure must
    be a ManifestError, GenError, ModelError, IDLError or SystemExit diagnostic, never another exception."""
    import copy
    import json
    import tempfile
    from webidl import emit, manifest, model, parser

    here = os.path.join(source_dir, "tests", "bindings", "generator")
    idl_files = sorted(glob.glob(os.path.join(here, "idl", "*.idl")))
    idl_texts = {}
    for f in idl_files:
        with open(f, encoding="utf-8") as fh:
            idl_texts[os.path.basename(f)] = fh.read()
    manifests = {}
    for f in sorted(glob.glob(os.path.join(here, "manifests", "*.json"))):
        with open(f, encoding="utf-8") as fh:
            manifests[os.path.basename(f)] = json.load(fh)
    junk = [None, 0, 7, -1, "", "x", "web::nope", [], ["test.idl"], {}, {"x": 1}, True, 2.5, ["nope.idl"]]
    clean = (manifest.ManifestError, emit.GenError, model.ModelError, parser.IDLError, SystemExit)

    def mutate(value, depth=0):
        if isinstance(value, dict) and value and depth < 6:
            k = rng.choice(sorted(value))
            r = rng.random()
            if r < 0.25:
                del value[k]
            elif r < 0.5:
                value[k] = copy.deepcopy(rng.choice(junk))
            elif r < 0.6:
                value[rng.choice(["idl", "members", "class", "header", "get", "legacyCaller", "bufferMode",
                                  "unimplemented", "fields", "values", "custom", "strict"])] = copy.deepcopy(rng.choice(junk))
            else:
                mutate(value[k], depth + 1)
        elif isinstance(value, list) and value and depth < 6:
            i = rng.randrange(len(value))
            value[i] = copy.deepcopy(rng.choice(junk))

    def run(idl, mans):
        m = model.Model()
        for name, text in sorted(idl.items()):
            for d in parser.parse(text, name):
                m._add(d)
            m.files[name] = parser.parse(text, name)
        m.finish()
        with tempfile.TemporaryDirectory() as tmp:
            paths = []
            for name, data in mans.items():
                path = os.path.join(tmp, name)
                with open(path, "w", encoding="utf-8") as fh:
                    json.dump(data, fh)
                paths.append(path)
            mf = manifest.load(paths, tmp)
            assignment = manifest.validate(m, mf)
            emit.Generator(m, mf, assignment, "bindings_test").run()

    run(idl_texts, manifests)  # the unmodified test set generates
    # "strict": false is only for the wave-0 seeds and test manifests: a module manifest under src/ is refused.
    with tempfile.TemporaryDirectory() as tmp:
        for rel, data, ok in (("src/demo/manifests/demo.json", {"strict": False}, False),
                              ("src/demo/manifests/demo.json", {"partials": {"P": {"idl": ["p.idl"], "header": "p.h", "strict": False}}}, False),
                              ("src/demo/manifests/demo.json", {"partials": {"P": {"idl": ["p.idl"], "header": "p.h"}}}, True),
                              ("src/demo/manifests/demo.json", {"strict": True}, True),
                              (sorted(manifest.LENIENT_SEEDS)[0], {"strict": False}, True),
                              ("tests/x.json", {"strict": False}, True)):
            path = os.path.join(tmp, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8") as fh:
                json.dump(data, fh)
            try:
                manifest.load([path], tmp)
                refused = False
            except manifest.ManifestError:
                refused = True
            os.remove(path)
            if refused == ok:
                raise SystemExit("parser_fuzz: %s %s was %s" % (rel, data, "refused" if refused else "accepted"))
    cases = rejected = 0
    for _ in range(300):
        mans = copy.deepcopy(manifests)
        for _ in range(rng.randrange(1, 4)):
            mutate(mans[rng.choice(sorted(mans))])
        cases += 1
        try:
            run(idl_texts, mans)
        except clean:
            rejected += 1
    for _ in range(150):
        name = rng.choice(sorted(idl_texts))
        text = idl_texts[name]
        pos = rng.randrange(len(text))
        idl = dict(idl_texts)
        idl[name] = text[:pos] + text[pos + rng.randrange(1, 60):]
        cases += 1
        try:
            run(idl, manifests)
        except clean:
            rejected += 1
    print("parser_fuzz: %d corrupted manifest / IDL generator runs (%d rejected with a diagnostic), no crash"
          % (cases, rejected))


if __name__ == "__main__":
    main()
