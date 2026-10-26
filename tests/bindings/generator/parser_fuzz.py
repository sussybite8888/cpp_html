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


if __name__ == "__main__":
    main()
