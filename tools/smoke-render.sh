#!/usr/bin/env bash
# Headless smoke render: a 320x180 draft still through the whole app (Vulkan device, shaders,
# tile renderer, EXR writer). Passes when the renderer exits 0 and the EXR it wrote is larger
# than 1 KB. It needs a GPU; do not run it while a long render owns the GPU.
#
#   tools/smoke-render.sh                 the renderer in build/bin/Release/ (Visual Studio)
#                                         or build/bin/ (single-config generators)
#   tools/smoke-render.sh path/to/exe     another build
#
# The renderer runs from its own directory (it loads Shaders/ relative to the working
# directory). The EXR and the log go to a temporary folder, removed on success and kept
# (path printed) on failure. Exit code 0 = pass. Runs in Git Bash and on Linux.
set -uo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)

exe=${1:-}
if [ -z "$exe" ]; then
    for c in "$root/build/bin/Release/BlackHoleRenderer.exe" "$root/build/bin/BlackHoleRenderer.exe" \
             "$root/build/bin/Release/BlackHoleRenderer" "$root/build/bin/BlackHoleRenderer"; do
        if [ -x "$c" ]; then exe=$c; break; fi
    done
fi
if [ -z "$exe" ] || [ ! -x "$exe" ]; then
    echo "smoke-render: no renderer found (build it, or pass its path)" >&2
    exit 2
fi
exe=$(cd "$(dirname "$exe")" && pwd)/$(basename "$exe")

out=$(mktemp -d)
exr="$out/smoke.exr"
log="$out/smoke.log"
# The renderer is a Windows program under Git Bash: give it a Windows path for the EXR.
exrArg=$exr
if command -v cygpath > /dev/null 2>&1; then exrArg=$(cygpath -m "$exr"); fi

echo "smoke-render: $exe"
(cd "$(dirname "$exe")" && "$exe" --no-startup --render-still "$exrArg" --size 320x180 --draft) > "$log" 2>&1
code=$?

fail() {
    echo "smoke-render: FAIL: $1 (log and output kept in $out)" >&2
    tail -n 20 "$log" >&2
    exit 1
}

[ "$code" -eq 0 ] || fail "the renderer exited with code $code"
[ -f "$exr" ] || fail "no EXR was written"
size=$(wc -c < "$exr" | tr -d ' ')
[ "$size" -gt 1024 ] || fail "the EXR is only $size bytes"

echo "smoke-render: PASS ($size bytes)"
rm -rf "$out"
exit 0
