#!/usr/bin/env bash
# Source file size limits. Every tracked file under Source/ (.cpp .h .cu .cuh) and Shaders/
# (.hlsl .hlsli) may have at most 600 lines, under Tests/ (.cpp .h) at most 1000. A file
# that was over its limit when the check came in is listed in tools/file-size-baseline.txt
# (path<TAB>max lines) and may not grow past that number; split it to get it off the list.
# A file can opt out with a `bhr-size-exempt: <reason>` comment in its first 5 lines.
#
#   tools/check-file-size.sh            check; prints FAIL lines and exits 1 on a violation
#   tools/check-file-size.sh --list     print every file over its limit with its size
#   tools/check-file-size.sh --update   lower baseline entries to the current sizes and
#                                       drop stale ones (never raises or adds an entry)
#
# POSIX tools only (git, awk, wc, head, grep), so it runs in Git Bash and on Linux CI.
set -euo pipefail
export LC_ALL=C

root=$(git rev-parse --show-toplevel)
cd "$root"
baseline=tools/file-size-baseline.txt

mode=check
case "${1:-}" in
    "") ;;
    --list) mode=list ;;
    --update) mode=update ;;
    -h|--help) sed -n '2,13p' "$0"; exit 0 ;;
    *) echo "usage: $0 [--list|--update]" >&2; exit 2 ;;
esac

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Baseline without comments and blank lines: path<TAB>max.
if [ -f "$baseline" ]; then
    awk -F'\t' '!/^[ \t]*#/ && NF >= 2 { print $1 "\t" $2 }' "$baseline" > "$tmp/base"
else
    : > "$tmp/base"
fi

# Every file over its limit: path<TAB>lines<TAB>limit.
: > "$tmp/over"
git ls-files -- 'Source/*' 'Shaders/*' 'Tests/*' > "$tmp/files"
while IFS= read -r f; do
    limit=
    case "$f" in
        Source/*.cpp|Source/*.h|Source/*.cu|Source/*.cuh) limit=600 ;;
        Shaders/*.hlsl|Shaders/*.hlsli) limit=600 ;;
        Tests/*.cpp|Tests/*.h) limit=1000 ;;
    esac
    [ -n "$limit" ] || continue
    [ -f "$f" ] || continue
    n=$(wc -l < "$f" | tr -d ' ')
    [ "$n" -gt "$limit" ] || continue
    if head -n 5 "$f" | grep -q 'bhr-size-exempt:'; then
        continue
    fi
    printf '%s\t%s\t%s\n' "$f" "$n" "$limit" >> "$tmp/over"
done < "$tmp/files"

if [ "$mode" = list ]; then
    sort -t "$(printf '\t')" -k2,2nr "$tmp/over" | awk -F'\t' '{ printf "%6d  %s (max %d)\n", $2, $1, $3 }'
    exit 0
fi

# Join the offenders with the baseline. Output lines:
#   FAIL path: N lines (max M)       over the limit and over (or missing from) the baseline
#   SHRINK path N                    under its baseline entry (--update lowers it)
#   KEEP path max                    at its baseline entry (or over it, alongside a FAIL)
#   STALE path                      baseline entry for a file no longer over its limit
awk -F'\t' '
    FNR == NR { base[$1] = $2; next }
    {
        seen[$1] = 1
        if (!($1 in base)) { printf "FAIL %s: %d lines (max %d)\n", $1, $2, $3; next }
        if ($2 + 0 > base[$1] + 0) { printf "FAIL %s: %d lines (max %d)\n", $1, $2, base[$1]; print "KEEP\t" $1 "\t" base[$1]; next }
        if ($2 + 0 < base[$1] + 0) { print "SHRINK\t" $1 "\t" $2; next }
        print "KEEP\t" $1 "\t" base[$1]
    }
    END { for (p in base) if (!(p in seen)) print "STALE\t" p }
' "$tmp/base" "$tmp/over" > "$tmp/result"

if [ "$mode" = update ]; then
    {
        echo "# Files over the size limit of tools/check-file-size.sh: path<TAB>max lines."
        echo "# Entries only ever shrink: split a file to lower or remove its entry, then run"
        echo "# tools/check-file-size.sh --update. Do not add or raise entries."
        awk -F'\t' '$1 == "KEEP" || $1 == "SHRINK" { print $2 "\t" $3 }' "$tmp/result" | sort
    } > "$tmp/newbase"
    mv "$tmp/newbase" "$baseline"
    awk -F'\t' '$1 == "SHRINK" { print "lowered " $2 " to " $3 } $1 == "STALE" { print "dropped " $2 }' "$tmp/result"
    if grep -q '^FAIL ' "$tmp/result"; then
        grep '^FAIL ' "$tmp/result"
        exit 1
    fi
    exit 0
fi

status=0
if grep -q '^FAIL ' "$tmp/result"; then
    grep '^FAIL ' "$tmp/result"
    status=1
fi
awk -F'\t' '
    $1 == "SHRINK" { print "note: " $2 " is down to " $3 " lines; run tools/check-file-size.sh --update" }
    $1 == "STALE" { print "stale: " $2 " is within its limit now; run tools/check-file-size.sh --update" }
' "$tmp/result"
if [ "$status" -ne 0 ]; then
    echo "Split the file (see AGENTS.md, file size limits) rather than raising the baseline." >&2
fi
exit "$status"
