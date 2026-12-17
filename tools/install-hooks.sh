#!/usr/bin/env bash
# Installs a pre-commit hook that runs tools/check-file-size.sh, tools/check-includes.sh,
# tools/check-layers.sh, tools/check-modern.sh and tools/check-ascii.sh, and then every executable
# file in the hooks folder's pre-commit.d/ (in name order). A pre-commit hook that is
# already there and was not written by this script is kept: it moves to
# pre-commit.d/50-previous and keeps running after the size check. Safe to rerun.
set -euo pipefail

root=$(git rev-parse --show-toplevel)
cd "$root"
hooks=$(git rev-parse --git-path hooks)
marker='bhr-hook-dispatcher'
mkdir -p "$hooks/pre-commit.d"

if [ -f "$hooks/pre-commit" ] && ! grep -q "$marker" "$hooks/pre-commit"; then
    keep=1
    for h in "$hooks"/pre-commit.d/*; do
        if [ -f "$h" ] && cmp -s "$h" "$hooks/pre-commit"; then keep=0; fi
    done
    if [ "$keep" -eq 1 ]; then
        dest="$hooks/pre-commit.d/50-previous"
        i=1
        while [ -e "$dest" ]; do dest="$hooks/pre-commit.d/50-previous-$i"; i=$((i + 1)); done
        mv "$hooks/pre-commit" "$dest"
        chmod +x "$dest"
        echo "kept the existing pre-commit hook as $dest"
    else
        rm "$hooks/pre-commit"
    fi
fi

cat > "$hooks/pre-commit" <<'EOF'
#!/usr/bin/env bash
# bhr-hook-dispatcher: written by tools/install-hooks.sh. Runs the file size, include,
# layer, C-style count and ASCII checks, then every executable in pre-commit.d/ next to this file. Rerun tools/install-hooks.sh if
# another tool replaces this file.
set -euo pipefail
top=$(git rev-parse --show-toplevel)
"$top/tools/check-file-size.sh"
"$top/tools/check-includes.sh"
"$top/tools/check-layers.sh"
"$top/tools/check-modern.sh"
"$top/tools/check-ascii.sh"
dir="$(dirname "$0")/pre-commit.d"
for h in "$dir"/*; do
    if [ -f "$h" ] && [ -x "$h" ]; then
        "$h" "$@"
    fi
done
EOF
chmod +x "$hooks/pre-commit"
echo "installed $hooks/pre-commit"
