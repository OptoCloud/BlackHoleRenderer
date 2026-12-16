#!/usr/bin/env bash
# Include rules that keep the heavy headers out of the files that do not need them:
#   app-header  App/Application.h is included only by .cpp files under Source/App/
#               (never by a header, never from outside the app);
#   json-header <nlohmann/json.hpp> only in .cpp files; headers use <nlohmann/json_fwd.hpp>;
#   imgui       <imgui.h> / <imgui_internal.h> only under Source/UI/, Source/App/Ui/ and the
#               labs (Source/FlareLab/, Source/ParticleLab/).
# Files that broke a rule when the check came in are listed in tools/include-allowlist.txt
# (rule<TAB>path); the list may only shrink. A file can leave it by no longer breaking the
# rule, after which --update drops its entry.
#
#   tools/check-includes.sh            check; prints FAIL lines and exits 1 on a violation
#   tools/check-includes.sh --list     print every current violation, allowed or not
#   tools/check-includes.sh --update   drop allowlist entries that no longer break a rule
#                                      (never adds one)
#
# POSIX tools only (git, grep, awk, sort), so it runs in Git Bash and on Linux CI.
set -euo pipefail
export LC_ALL=C

root=$(git rev-parse --show-toplevel)
cd "$root"
allowlist=tools/include-allowlist.txt

mode=check
case "${1:-}" in
    "") ;;
    --list) mode=list ;;
    --update) mode=update ;;
    -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
    *) echo "usage: $0 [--list|--update]" >&2; exit 2 ;;
esac

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

if [ -f "$allowlist" ]; then
    awk -F'\t' '!/^[ \t]*#/ && NF >= 2 { print $1 "\t" $2 }' "$allowlist" | sort -u > "$tmp/allow"
else
    : > "$tmp/allow"
fi

# Every violation: rule<TAB>path.
: > "$tmp/found"
git ls-files -- 'Source/*' 'Tests/*' 'Shaders/*' > "$tmp/files"
while IFS= read -r f; do
    [ -f "$f" ] || continue
    case "$f" in
        *.h|*.hpp|*.cuh|*.hlsli) header=1 ;;
        *.cpp|*.cu|*.hlsl) header=0 ;;
        *) continue ;;
    esac
    if grep -Eq '^[[:space:]]*#[[:space:]]*include[[:space:]]*"(\.\./)*(App/)?Application\.h"' "$f"; then
        case "$f" in
            Source/App/*) [ "$header" -eq 1 ] && printf 'app-header\t%s\n' "$f" >> "$tmp/found" ;;
            *) printf 'app-header\t%s\n' "$f" >> "$tmp/found" ;;
        esac
    fi
    if [ "$header" -eq 1 ] && grep -Eq '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]nlohmann/json\.hpp[>"]' "$f"; then
        printf 'json-header\t%s\n' "$f" >> "$tmp/found"
    fi
    if grep -Eq '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]imgui(_internal)?\.h[>"]' "$f"; then
        case "$f" in
            Source/UI/*|Source/App/Ui/*|Source/FlareLab/*|Source/ParticleLab/*) ;;
            *) printf 'imgui\t%s\n' "$f" >> "$tmp/found" ;;
        esac
    fi
done < "$tmp/files"
sort -u "$tmp/found" -o "$tmp/found"

if [ "$mode" = list ]; then
    cat "$tmp/found"
    exit 0
fi

# New violations (not allowed) and stale allowlist entries (no longer a violation).
comm -23 "$tmp/found" "$tmp/allow" > "$tmp/new"
comm -13 "$tmp/found" "$tmp/allow" > "$tmp/stale"

if [ "$mode" = update ]; then
    {
        echo "# Files that break a rule of tools/check-includes.sh: rule<TAB>path."
        echo "# Entries only ever go away: fix the include, then run tools/check-includes.sh"
        echo "# --update. Do not add entries."
        comm -12 "$tmp/found" "$tmp/allow"
    } > "$tmp/newallow"
    mv "$tmp/newallow" "$allowlist"
    awk -F'\t' '{ print "dropped " $1 " " $2 }' "$tmp/stale"
fi

status=0
if [ -s "$tmp/new" ]; then
    awk -F'\t' '{
        why = $1 == "app-header" ? "App/Application.h only from .cpp files under Source/App/" :
              $1 == "json-header" ? "headers use <nlohmann/json_fwd.hpp>, json.hpp only in .cpp files" :
              "<imgui.h> only under Source/UI/, Source/App/Ui/ and the labs"
        print "FAIL " $2 ": " why
    }' "$tmp/new"
    status=1
fi
if [ "$mode" = check ]; then
    awk -F'\t' '{ print "stale: " $2 " no longer breaks " $1 "; run tools/check-includes.sh --update" }' "$tmp/stale"
fi
if [ "$status" -ne 0 ]; then
    echo "Keep the heavy include out of that file (see AGENTS.md, include rules) rather than allowlisting it." >&2
fi
exit "$status"
