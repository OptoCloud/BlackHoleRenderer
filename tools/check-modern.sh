#!/usr/bin/env bash
# Ratchet on C-style code in Source/ (.h .hpp .cpp; CUDA .cu/.cuh and Tests/ are not counted).
# Comments, string and character literals are stripped first. Categories:
#   c-cast          (float)x, (uint32_t)(...), (void*)p: a C-style cast to a built-in or
#                   fixed-width type (not sizeof(T), not a parameter list such as f(int),
#                   not the discard (void)x);
#   new-delete      a raw `new T` / `delete p` (not `= delete`);
#   printf-family   sprintf / snprintf / vsnprintf (fmt::format, or FormatTo from Utils/Format.h, instead);
#   c-array         a C array declared as a member or local, `T x[N];` / `T x[] = {...}`;
#   define          a #define that is not an include guard;
#   plain-enum      `enum E` rather than `enum class E`;
#   typedef         `typedef` rather than `using`;
#   create-destroy  a void Destroy*/Shutdown* declared in a header that also declares a
#                   Create*/Init* (an explicit release instead of RAII).
# tools/modern-baseline.txt holds the count per category; a count may only go down. Some
# hits are meant to stay (GPU-mirrored structs and the HLSL-shared headers keep C arrays,
# library switches stay #defines); the baseline counts them too.
#
#   tools/check-modern.sh               check; prints the categories whose count changed,
#                                       exits 1 when one rose
#   tools/check-modern.sh --counts      check, printing every category
#   tools/check-modern.sh --list [cat]  print file<TAB>count per category (or for one)
#   tools/check-modern.sh --update      lower the baseline to the current counts (never raises)
#
# POSIX tools only (git, awk, sort), so it runs in Git Bash and on Linux CI.
set -euo pipefail
export LC_ALL=C

root=$(git rev-parse --show-toplevel)
cd "$root"
baseline=tools/modern-baseline.txt
cats="c-cast new-delete printf-family c-array define plain-enum typedef create-destroy"

mode=check
only=
case "${1:-}" in
    "") ;;
    --counts) mode=counts ;;
    --list) mode=list; only=${2:-} ;;
    --update) mode=update ;;
    -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
    *) echo "usage: $0 [--counts|--list [category]|--update]" >&2; exit 2 ;;
esac

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

git ls-files -- 'Source/*' | grep -E '\.(h|hpp|cpp)$' > "$tmp/files" || true

# Strip comments and literals, then count: one "category<TAB>file" line per hit.
tr '\n' '\0' < "$tmp/files" | xargs -0 awk '
function strip(line,    out, i, n, c, d, p) {
    out = ""; n = length(line); i = 1
    while (i <= n) {
        c = substr(line, i, 1); d = substr(line, i, 2)
        if (inblock) {
            if (d == "*/") { inblock = 0; i += 2; out = out " " } else i++
            continue
        }
        if (d == "//") break
        if (d == "/*") { inblock = 1; i += 2; continue }
        if (c == "\"" || c == "\047") {
            # A quote after an alphanumeric that is followed by one is a digit separator.
            p = substr(line, i - 1, 1)
            if (c == "\047" && p ~ /[0-9A-Fa-f]/ && substr(line, i + 1, 1) ~ /[0-9A-Fa-f]/) { i++; continue }
            out = out c c; i++
            while (i <= n) {
                if (substr(line, i, 1) == "\\") { i += 2; continue }
                if (substr(line, i, 1) == c) break
                i++
            }
            i++
            continue
        }
        out = out c; i++
    }
    return out
}
# Count matches of re in s whose preceding character is not in the class notbefore.
function hits(s, re, notbefore,    k, rest, pre, m, tail) {
    k = 0; rest = s; pre = ""
    while (match(rest, re)) {
        m = substr(rest, RSTART, RLENGTH)
        before = RSTART > 1 ? substr(rest, RSTART - 1, 1) : substr(pre, length(pre), 1)
        if (notbefore == "" || before !~ notbefore) {
            k++
            lastmatch = m; lastafter = substr(rest, RSTART + RLENGTH)
        }
        pre = pre substr(rest, 1, RSTART + RLENGTH - 1)
        rest = substr(rest, RSTART + RLENGTH)
    }
    return k
}
FNR == 1 {
    inblock = 0
    header = FILENAME ~ /\.(h|hpp)$/
}
{
    s = strip($0)
    if (s ~ /^[ \t]*$/) next

    # c-cast: (type) or (type*) followed by an operand; not after an identifier, ">" or ")"
    # (sizeof(int), f(float), Fn<void(int)>), not before a qualifier (f(int) const).
    rest = s
    while (match(rest, /\((const[ \t]+)?(float|double|int|unsigned|unsigned[ \t]+(int|char|long)|signed|char|bool|long|short|size_t|u?int(8|16|32|64)_t|VkDeviceSize|ImU32|ImTextureID|void)[ \t]*\**[ \t]*\)[ \t]*[-A-Za-z0-9_(&*~!]/)) {
        before = RSTART > 1 ? substr(rest, RSTART - 1, 1) : " "
        after = substr(rest, RSTART + RLENGTH - 1)
        cast = substr(rest, RSTART, RLENGTH)
        if (before !~ /[A-Za-z0-9_>)\]]/ && after !~ /^(const|override|noexcept|final|volatile)([^A-Za-z0-9_]|$)/ \
            && cast !~ /^\([ \t]*void[ \t]*\)/)
            print "c-cast\t" FILENAME
        rest = substr(rest, RSTART + RLENGTH - 1)
    }

    n = hits(s, "new[ \t]+[A-Za-z_:(]", "[A-Za-z0-9_.>:]")
    n += hits(s, "delete([ \t]*\\[[ \t]*\\][ \t]*|[ \t]+)[A-Za-z_(*]", "[A-Za-z0-9_]")
    for (i = 0; i < n; i++) print "new-delete\t" FILENAME

    n = hits(s, "v?sn?printf(_s)?[ \t]*\\(", "[A-Za-z0-9_]")
    for (i = 0; i < n; i++) print "printf-family\t" FILENAME

    # c-array: Type name[N] followed by ; = { (a declaration), Type not a keyword.
    rest = s
    while (match(rest, /[A-Za-z_][A-Za-z0-9_:<>,]*[*&]*[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*\[[^]]*\]([ \t]*\[[^]]*\])*[ \t]*(=|;|\{)/)) {
        m = substr(rest, RSTART, RLENGTH)
        before = RSTART > 1 ? substr(rest, RSTART - 1, 1) : " "
        split(m, w, /[ \t]+/)
        if (before !~ /[A-Za-z0-9_.>:]/ && w[1] !~ /^(return|delete|case|else|throw|goto|new|co_return|co_yield|sizeof|operator)$/ \
            && w[1] !~ /:$/ && w[2] !~ /^auto/)
            print "c-array\t" FILENAME
        rest = substr(rest, RSTART + RLENGTH)
    }

    if (s ~ /^[ \t]*#[ \t]*define[ \t]+/ && s !~ /^[ \t]*#[ \t]*define[ \t]+[A-Za-z0-9_]*_(H|HPP|H_|INCLUDED)([ \t]|$)/)
        print "define\t" FILENAME

    n = hits(s, "enum([ \t]+[A-Za-z_]|[ \t]*[{:])", "[A-Za-z0-9_]")
    n -= hits(s, "enum[ \t]+(class|struct)[^A-Za-z0-9_]", "[A-Za-z0-9_]")
    for (i = 0; i < n; i++) print "plain-enum\t" FILENAME

    n = hits(s, "typedef[ \t]", "[A-Za-z0-9_]")
    for (i = 0; i < n; i++) print "typedef\t" FILENAME

    if (header) {
        n = hits(s, "void[ \t]+(Destroy|Shutdown)[A-Za-z0-9_]*[ \t]*\\(", "[A-Za-z0-9_:]")
        for (i = 0; i < n; i++) print "release\t" FILENAME
        if (hits(s, "(Create|Init)[A-Za-z0-9_]*[ \t]*\\(", "[A-Za-z0-9_.>:]") > 0 && s ~ /^[ \t]*(static[ \t]+|virtual[ \t]+|\[\[nodiscard\]\][ \t]+)*(void|bool|VkResult|[A-Za-z_][A-Za-z0-9_:<>]*)[ \t*&]+(Create|Init)[A-Za-z0-9_]*[ \t]*\(/)
            print "acquire\t" FILENAME
    }
}' > "$tmp/raw"

# create-destroy: the release functions of headers that also declare an acquire.
awk -F'\t' '$1 == "acquire" { acq[$2] = 1 } $1 == "release" { rel[$2]++ }
    END { for (f in rel) if (f in acq) for (i = 0; i < rel[f]; i++) print "create-destroy\t" f }' "$tmp/raw" > "$tmp/cd"
grep -v -E '^(acquire|release)	' "$tmp/raw" > "$tmp/hits" || true
cat "$tmp/cd" >> "$tmp/hits"

if [ "$mode" = list ]; then
    awk -F'\t' -v only="$only" 'only == "" || $1 == only { n[$1 "\t" $2]++ }
        END { for (k in n) print k "\t" n[k] }' "$tmp/hits" | sort
    exit 0
fi

for c in $cats; do
    printf '%s\t%s\n' "$c" "$(awk -F'\t' -v c="$c" '$1 == c { n++ } END { print n + 0 }' "$tmp/hits")"
done > "$tmp/now"

if [ -f "$baseline" ]; then
    awk -F'\t' '!/^[ \t]*#/ && NF >= 2 { print $1 "\t" $2 }' "$baseline" > "$tmp/base"
else
    : > "$tmp/base"
fi

# category<TAB>baseline<TAB>now (a category missing from the baseline starts at its count).
awk -F'\t' 'FILENAME == ARGV[1] { b[$1] = $2; next } { print $1 "\t" ($1 in b ? b[$1] : $2) "\t" $2 }' \
    "$tmp/base" "$tmp/now" > "$tmp/cmp"

status=0
all=0
[ "$mode" = check ] || all=1
[ "$all" -eq 1 ] && printf '%-16s %8s %8s\n' category baseline now
while IFS="$(printf '\t')" read -r c b n; do
    flag=
    if [ "$n" -gt "$b" ]; then flag="  FAIL: rose by $((n - b))"; status=1
    elif [ "$n" -lt "$b" ]; then flag="  lower: run tools/check-modern.sh --update"; fi
    if [ "$all" -eq 1 ] || [ -n "$flag" ]; then printf '%-16s %8s %8s%s\n' "$c" "$b" "$n" "$flag"; fi
done < "$tmp/cmp"

if [ "$mode" = update ]; then
    {
        echo "# Counts of tools/check-modern.sh: category<TAB>count. Counts only ever go down:"
        echo "# modernise, then run tools/check-modern.sh --update. Do not raise them."
        awk -F'\t' '{ print $1 "\t" ($3 < $2 ? $3 : $2) }' "$tmp/cmp"
    } > "$tmp/newbase"
    mv "$tmp/newbase" "$baseline"
fi

if [ "$status" -ne 0 ]; then
    echo "A count rose: write the modern form (static_cast, std::array, fmt instead of sprintf, enum class, using, RAII); tools/check-modern.sh --list <category> shows the files." >&2
fi
exit "$status"
