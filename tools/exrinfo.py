#!/usr/bin/env python3
"""Print what an EXR file holds: parts in file order, header attributes, and per channel the
stored type and min / max / mean (docs/Image-Export.md).

  python -I tools/exrinfo.py FILE.exr [FILE.exr ...]
      [--comments]        print the JSON in the "comments" attribute in full (indented)
      [--part NAME]       only this part
      [--attrs-only]      skip the pixel statistics (fast on large files)

Needs the OpenEXR Python bindings (pip install OpenEXR numpy). Exit code 1 if a file
cannot be read.
"""
import argparse
import json
import sys

try:
    import numpy as np
    import OpenEXR
except ImportError as e:  # pragma: no cover
    sys.exit("exrinfo needs numpy and OpenEXR (pip install OpenEXR numpy): %s" % e)

MAGIC = b"\x76\x2f\x31\x01"


def short(v, limit=200):
    s = " ".join(str(v).split())
    return s if len(s) <= limit else s[:limit] + " ..."


def stats(a):
    f = np.asarray(a, dtype=np.float64)
    fin = np.isfinite(f)
    n_bad = int((~fin).sum())
    if not fin.any():
        return "all non-finite (%d)" % n_bad
    v = f[fin]
    return "min %-12.6g max %-12.6g mean %-12.6g nonfinite %d" % (v.min(), v.max(), v.mean(), n_bad)


def show(path, args):
    print("=== %s" % path)
    with open(path, "rb") as fh:
        if fh.read(4) != MAGIC:
            print("  not an OpenEXR file")
            return False
    f = OpenEXR.File(path, separate_channels=True)
    parts = list(f.parts)
    print("  parts: %d" % len(parts))
    for index, part in enumerate(parts):
        name = part.name() if callable(getattr(part, "name", None)) else getattr(part, "name", "")
        if args.part and name != args.part:
            continue
        h = part.header
        print("  part %d '%s'" % (index, name or ""))
        for key in sorted(h.keys()):
            if key == "channels":
                continue
            if key == "comments" and args.comments:
                try:
                    text = json.dumps(json.loads(h[key]), indent=2)
                except (ValueError, TypeError):
                    text = str(h[key])
                print("    comments =")
                for line in text.splitlines():
                    print("      " + line)
                continue
            print("    %-28s %s" % (key, short(h[key])))
        for cname, ch in part.channels.items():
            px = ch.pixels
            line = "    ch %-18s %-8s %s" % (cname, px.dtype, "x".join(str(d) for d in px.shape))
            if not args.attrs_only:
                line += "  " + stats(px)
            print(line)
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+")
    ap.add_argument("--comments", action="store_true")
    ap.add_argument("--part")
    ap.add_argument("--attrs-only", action="store_true")
    a = ap.parse_args()
    ok = True
    for p in a.files:
        try:
            ok = show(p, a) and ok
        except Exception as e:  # report and go on with the next file
            print("  ERROR %r" % (e,))
            ok = False
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
