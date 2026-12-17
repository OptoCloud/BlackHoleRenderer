#!/usr/bin/env bash
# Layer rules for Source/: every folder sits on a layer (the table below, low to high), and a
# file includes only headers from its own folder or from folders on the same or a lower layer.
# Rules:
#   layer           #include "X/..." of a Source/X folder on a higher layer than the file's;
#   cpu-gpu         a folder marked cpu (no Vulkan) includes a folder marked gpu;
#   using-namespace a header (.h/.hpp/.cuh) has a `using namespace` directive;
#   anon-namespace  a header opens an anonymous namespace.
# A Source/ folder missing from the table always fails: give a new folder its layer here.
# Includes resolve only to tracked files (exact case), so "State/Scene.h" from Source/App/ or
# "Post/PostShared.hlsli" (Shaders/) are not cross-folder edges.
# Violations present when the check came in are listed in tools/layer-allowlist.txt
# (rule<TAB>file<TAB>included header, "-" for the namespace rules); the list may only shrink.
#
#   tools/check-layers.sh            check; prints FAIL lines and exits 1 on a violation
#   tools/check-layers.sh --list     print every current violation, allowed or not
#   tools/check-layers.sh --table    print the layer table
#   tools/check-layers.sh --update   drop allowlist entries that no longer break a rule
#                                    (never adds one)
#
# POSIX tools only (git, grep, awk, sort, comm), so it runs in Git Bash and on Linux CI.
set -euo pipefail
export LC_ALL=C

root=$(git rev-parse --show-toplevel)
cd "$root"
allowlist=tools/layer-allowlist.txt

mode=check
case "${1:-}" in
    "") ;;
    --list) mode=list ;;
    --table) mode=table ;;
    --update) mode=update ;;
    -h|--help) sed -n '2,21p' "$0"; exit 0 ;;
    *) echo "usage: $0 [--list|--table|--update]" >&2; exit 2 ;;
esac

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# folder<TAB>layer<TAB>kind. kind: cpu (no Vulkan, no window), gpu (Vulkan passes), - (either).
# Lower layers never include higher ones. The device layer (Renderer) sits under the CPU
# domain so that it can know neither cameras nor files; cpu-gpu keeps the domain off it.
cat > "$tmp/table" <<'EOF'
Utils	0	cpu
Platform	1	-
VR	1	-
Renderer	2	gpu
Physics	3	cpu
Sky	3	cpu
Atmosphere	3	cpu
Universe	3	cpu
View	3	cpu
BlackHole	3	cpu
PostProcessCore	3	cpu
Assets	4	cpu
PostProcessBackend	4	cpu
ParticleBackend	4	-
FlatSpace	5	gpu
PostProcessGpu	5	gpu
Trace	6	gpu
Progressive	7	gpu
UI	8	-
LabHost	8	-
App	9	-
Tools	9	-
PostProcessor	9	-
FlareLab	9	-
ParticleLab	9	-
EOF

if [ "$mode" = table ]; then
    awk -F'\t' '{ printf "%-2s %-4s %s\n", $2, $3, $1 }' "$tmp/table" | sort -n -s -k1,1
    exit 0
fi

if [ -f "$allowlist" ]; then
    awk -F'\t' '!/^[ \t]*#/ && NF >= 3 { print $1 "\t" $2 "\t" $3 }' "$allowlist" | sort -u > "$tmp/allow"
else
    : > "$tmp/allow"
fi

git ls-files -- 'Source/*' > "$tmp/tracked"
grep -E '\.(h|hpp|cpp|cu|cuh)$' "$tmp/tracked" > "$tmp/files" || true

# Unknown folders fail outright (no allowlist).
unknown=$(awk -F'\t' 'NR == FNR { known[$1] = 1; next }
    { split($0, p, "/"); if (!(p[2] in known)) print p[2] }' "$tmp/table" "$tmp/files" | sort -u)
if [ -n "$unknown" ]; then
    for u in $unknown; do echo "FAIL Source/$u/: folder not in the layer table of tools/check-layers.sh"; done
    exit 1
fi

# Every quoted include: file<TAB>included path (one grep over all files).
tr '\n' '\0' < "$tmp/files" | xargs -0 grep -HE '^[[:space:]]*#[[:space:]]*include[[:space:]]*"[^"]+"' \
    | sed -E 's/^([^:]+):[^"]*"([^"]+)".*$/\1\t\2/' > "$tmp/incs" || true

: > "$tmp/found"
awk -F'\t' '
    FILENAME == ARGV[1] { layer[$1] = $2; kind[$1] = $3; next }
    FILENAME == ARGV[2] { tracked[$0] = 1; next }
    {
        split($1, a, "/"); from = a[2]
        inc = $2
        n = index(inc, "/"); if (n == 0) next
        to = substr(inc, 1, n - 1)
        if (to == from || !(to in layer) || !(("Source/" inc) in tracked)) next
        if (layer[to] + 0 > layer[from] + 0) print "layer\t" $1 "\t" inc
        if (kind[from] == "cpu" && kind[to] == "gpu") print "cpu-gpu\t" $1 "\t" inc
    }' "$tmp/table" "$tmp/tracked" "$tmp/incs" >> "$tmp/found"

grep -E '\.(h|hpp|cuh)$' "$tmp/files" > "$tmp/headers" || true
if [ -s "$tmp/headers" ]; then
    tr '\n' '\0' < "$tmp/headers" | xargs -0 grep -lE '^[[:space:]]*using[[:space:]]+namespace[[:space:]]' \
        | awk '{ print "using-namespace\t" $0 "\t-" }' >> "$tmp/found" || true
    tr '\n' '\0' < "$tmp/headers" | xargs -0 grep -lE '(^|[^[:alnum:]_])namespace[[:space:]]*\{' \
        | awk '{ print "anon-namespace\t" $0 "\t-" }' >> "$tmp/found" || true
fi
sort -u "$tmp/found" -o "$tmp/found"

if [ "$mode" = list ]; then
    cat "$tmp/found"
    exit 0
fi

comm -23 "$tmp/found" "$tmp/allow" > "$tmp/new"
comm -13 "$tmp/found" "$tmp/allow" > "$tmp/stale"

if [ "$mode" = update ]; then
    {
        echo "# Includes and headers that break a rule of tools/check-layers.sh:"
        echo "# rule<TAB>file<TAB>included header (- for the namespace rules)."
        echo "# Entries only ever go away: fix the dependency, then run tools/check-layers.sh"
        echo "# --update. Do not add entries."
        comm -12 "$tmp/found" "$tmp/allow"
    } > "$tmp/newallow"
    mv "$tmp/newallow" "$allowlist"
    awk -F'\t' '{ print "dropped " $1 " " $2 " " $3 }' "$tmp/stale"
fi

status=0
if [ -s "$tmp/new" ]; then
    awk -F'\t' '{
        why = $1 == "layer" ? "includes " $3 " from a higher layer" :
              $1 == "cpu-gpu" ? "a cpu folder includes the gpu header " $3 :
              $1 == "using-namespace" ? "`using namespace` in a header" :
              "anonymous namespace in a header"
        print "FAIL " $2 ": " why
    }' "$tmp/new"
    status=1
fi
if [ "$mode" = check ]; then
    awk -F'\t' '{ print "stale: " $2 " no longer breaks " $1 " (" $3 "); run tools/check-layers.sh --update" }' "$tmp/stale"
fi
if [ "$status" -ne 0 ]; then
    echo "Move the code to the right layer or pass the dependency in from above (see docs/Architecture.md, Layers) rather than allowlisting it." >&2
fi
exit "$status"
