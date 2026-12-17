#!/usr/bin/env bash
# Text rule: no em-dash (U+2014) and no emoji in code, docs or tools. Plain ASCII is preferred.
# Scans the tracked text files under Source/, Shaders/, Tests/, docs/ and tools/ for
#   em-dash      U+2014
#   emoji        pictographs (U+1F000..1FAFF), the miscellaneous symbols and dingbats blocks
#                (U+2600..27BF), the star U+2B50 and U+2B55, and the emoji variation selector U+FE0F.
# There is no baseline: any hit fails.
#
#   tools/check-ascii.sh        check; prints file:line for each hit and exits 1 on a violation
#
# POSIX tools only (git, grep), so it runs in Git Bash and on Linux CI.
set -euo pipefail
export LC_ALL=C

root=$(git rev-parse --show-toplevel)
cd "$root"

case "${1:-}" in
    "") ;;
    -h|--help) sed -n '2,11p' "$0"; exit 0 ;;
    *) echo "usage: $0" >&2; exit 2 ;;
esac

pattern='\xe2\x80\x94|\xf0\x9f[\x80-\xbf][\x80-\xbf]|\xe2[\x98-\x9e][\x80-\xbf]|\xe2\xad[\x90\x95]|\xef\xb8\x8f'
status=0
while IFS= read -r f; do
    [ -f "$f" ] || continue
    if hits=$(grep -nIP "$pattern" -- "$f"); then
        while IFS= read -r line; do
            printf 'FAIL ascii: %s:%s\n' "$f" "${line%%:*}"
        done <<< "$hits"
        status=1
    fi
done < <(git ls-files -- 'Source/*' 'Shaders/*' 'Tests/*' 'docs/*' 'tools/*')
if [ "$status" -ne 0 ]; then
    echo "ascii check failed: replace the em-dash or emoji with plain ASCII (hyphen, comma, colon)." >&2
fi
exit "$status"
