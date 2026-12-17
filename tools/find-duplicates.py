#!/usr/bin/env python3
"""Find copied blocks or similar arithmetic in tracked C++, CUDA and shader code.

    python tools/find-duplicates.py
    python tools/find-duplicates.py --math --cross-file Source Shaders
    python tools/find-duplicates.py --lines 6 --limit 50 Tests

Candidates for review only. Keep independent test oracles, ABI mirrors and
precision variants separate unless they really have the same contract.
"""
import argparse
from collections import defaultdict
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
EXTENSIONS = {".cpp", ".cc", ".cxx", ".h", ".hpp", ".inl", ".cu", ".cuh", ".hlsl", ".hlsli"}
TOKEN = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|'
    r'[A-Za-z_]\w*|0[xX][\da-fA-F]+[uUlL]*|(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?[fFuUlL]*|'
    r'::|->|<<|>>|==|!=|<=|>=|&&|\|\||\+\+|--|\S', re.S)


def rows(path):
    """Tokenize before removing comments so quoted comment markers survive."""
    source = (ROOT / path).read_text(encoding="utf-8-sig", errors="replace")
    line, pos = 1, 0
    by_line = defaultdict(list)
    for match in TOKEN.finditer(source):
        line += source.count("\n", pos, match.start())
        pos = match.start()
        token = match.group()
        if not token.startswith(("//", "/*")):
            by_line[line].append(token)
    return [(line, tuple(tokens)) for line, tokens in by_line.items()
            if tokens[0] != "#" and any(t not in "{}();" for t in tokens)]


def formulas(lines):
    # Only complete RHS expressions. Preserve function names, member selectors,
    # operand reuse, signs and order. This is lexical, not algebraic equality.
    start, statement = None, []
    for line, tokens in lines:
        for token in tokens:
            if token in ("=", "return", "{", "}"):
                statement = []
                start = line if token in ("=", "return") else None
            elif token != ";":
                statement.append(token)
            else:
                if (len(statement) >= 9 and sum(t in {"+", "-", "*", "/"} for t in statement) >= 3
                        and start is not None):
                    names = {}
                    key = []
                    for i, t in enumerate(statement):
                        if (t.isidentifier() and statement[i+1:i+2] != ["("]
                                and (not i or statement[i-1] not in (".", "->", "::"))):
                            t = names.setdefault(t, "$" + str(len(names)))
                        key.append(t)
                    yield tuple(key), start, " ".join(statement)
                start, statement = None, []


def scan(paths, width, math):
    groups = defaultdict(list)
    files = {}
    for path in paths:
        lines = rows(path)
        if math:
            for key, line, sample in formulas(lines):
                groups[key].append((path, line, sample))
        else:
            files[path] = lines
            for i in range(len(lines) - width + 1):
                groups[tuple(t for _, t in lines[i:i+width])].append((path, i))

    for key, hits in groups.items():
        if len(hits) < 2:
            continue
        if math:
            yield len(key), hits
            continue
        # Merge adjacent matching windows with the same occurrences.
        if all(i for p, i in hits) and len({files[p][i-1][1] for p, i in hits}) == 1:
            continue
        n = width
        while (all(i+n < len(files[p]) for p, i in hits)
               and len({files[p][i+n][1] for p, i in hits}) == 1):
            n += 1
        yield n, [(p, files[p][i][0], " ".join(files[p][i][1])) for p, i in hits]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("paths", nargs="*", default=["Source", "Shaders", "Tests"])
    parser.add_argument("--math", action="store_true", help="match arithmetic with renamed operands")
    parser.add_argument("--cross-file", action="store_true", help="hide repeats confined to a single file")
    parser.add_argument("--lines", type=int, default=8, help="minimum matching nontrivial lines")
    parser.add_argument("--limit", type=int, default=15)
    args = parser.parse_args()
    if args.lines < 1 or args.limit < 1:
        parser.error("--lines and --limit must be positive")
    raw = subprocess.check_output(["git", "ls-files", "-z", "--", *args.paths], cwd=ROOT)
    paths = [p for p in raw.decode().split("\0") if Path(p).suffix.lower() in EXTENSIONS]
    groups = scan(paths, args.lines, args.math)
    if args.cross_file:
        groups = (item for item in groups if len({hit[0] for hit in item[1]}) > 1)
    matches = sorted(groups, key=lambda item: -item[0])
    print(f"{len(paths)} files, {len(matches)} candidate groups (may overlap)")
    for size, hits in matches[:args.limit]:
        print(f"{size} {'tokens' if args.math else 'lines'} x {len(hits)}  {hits[0][2][:110]}")
        # Show one location per file first so large local groups do not hide other files.
        first = {}
        for p, line, _ in hits:
            first.setdefault(p, line)
        sites = list(first.items()) + [(p, line) for p, line, _ in hits if line != first[p]]
        print("  " + "  ".join(f"{p}:{line}" for p, line in sites[:6]))


if __name__ == "__main__":
    main()
