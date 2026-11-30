#!/usr/bin/env bash
# The geas fmt runner, in two parts.
#
# The goldens in compiler/tests/fmt pin the canonical layout. Each case is
# NAME.geas, an input, beside NAME.fmt, the text geas fmt must make of it,
# or beside NAME.err, the lines a rejected input must print. An accepted
# case is formatted to stdout and held to its golden byte for byte, the
# golden is formatted again and must come back unchanged, a copy of the
# input is rewritten in place and must equal the golden, and --check must
# list the copy before that rewrite and stay silent after it. A rejected
# case must exit nonzero, print the very stderr geas parse prints for it,
# carry every line of its .err, and leave its file as it was. The whole
# directory is then checked through a directory argument.
#
# The repo gate then holds every tracked .geas file to the properties a
# format promises. fmt-verify formats each file that parses twice: the
# second pass changes nothing, and each pass already lexes and parses its
# result again and holds the tokens, the comments, and the tree to the
# source's. The tracked sources and recorded shapes are then copied into
# two trees and one of them formatted in place through a directory
# argument; every program that checks in the first tree must check in the
# second and emit the same module C, its line directives aside, and the
# same shapes, shape hashes, and mangled names. Nothing in the repo itself
# is rewritten.
#
# BLESS=1 rewrites every .fmt golden from GEAS and does nothing else, read
# the diff before keeping it. JOBS programs run side by side, the machine's
# width when it is unset; set GEAS to the sanitizer build to run the same
# gate under ASan and UBSan

set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

GEAS="${GEAS:-$ROOT/target/bin/geas}"
CASES="$ROOT/compiler/tests/fmt"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

if [ ! -x "$GEAS" ]; then
    echo "[fmt] no geas binary at $GEAS, run make compiler first" >&2
    exit 1
fi
# The repo gate runs the binary from inside its two trees
GEAS="$(cd "$(dirname "$GEAS")" && pwd)/$(basename "$GEAS")"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/geas-fmt.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

if [ "${BLESS:-0}" = "1" ]; then
    count=0
    for src in "$CASES"/*.geas; do
        stem="${src%.geas}"
        [ -f "$stem.err" ] && continue
        "$GEAS" fmt --stdout "$src" >"$stem.fmt"
        count=$((count + 1))
    done
    echo "[fmt] blessed $count goldens"
    exit 0
fi

pass=0
fail=0
fail_case() {
    echo "FAIL $1: $2"
    fail=$((fail + 1))
}

# An accepted case: the golden, the fixed point, the rewrite, and --check
check_accepted() {
    local src="$1" golden="$2" name copy
    name="$(basename "$src" .geas)"
    if ! "$GEAS" fmt --stdout "$src" >"$WORK/$name.out" 2>"$WORK/$name.log"; then
        fail_case "$name" "fmt refused it: $(head -n 3 "$WORK/$name.log")"
        return
    fi
    if ! diff -u "$golden" "$WORK/$name.out" >"$WORK/$name.diff"; then
        fail_case "$name" "the output differs from its golden"
        head -n 20 "$WORK/$name.diff"
        return
    fi
    if ! "$GEAS" fmt --stdout "$golden" | cmp -s - "$golden"; then
        fail_case "$name" "the golden is not a fixed point"
        return
    fi
    copy="$WORK/$name.geas"
    cp "$src" "$copy"
    if ! cmp -s "$src" "$golden"; then
        if [ "$("$GEAS" fmt --check "$copy")" != "$copy" ]; then
            fail_case "$name" "--check did not list a file that is not canonical"
            return
        fi
    fi
    if ! "$GEAS" fmt "$copy" || ! cmp -s "$copy" "$golden"; then
        fail_case "$name" "the rewrite in place differs from its golden"
        return
    fi
    if ! "$GEAS" fmt --check "$copy" >"$WORK/$name.check" || [ -s "$WORK/$name.check" ]; then
        fail_case "$name" "--check flagged a canonical file"
        return
    fi
    pass=$((pass + 1))
}

# A rejected case: nonzero, the stderr of geas parse, every .err line, and
# the file untouched
check_rejected() {
    local src="$1" expected="$2" name copy line
    name="$(basename "$src" .geas)"
    copy="$WORK/$name.geas"
    cp "$src" "$copy"
    if "$GEAS" fmt "$copy" 2>"$WORK/$name.fmt.err"; then
        fail_case "$name" "fmt accepted an input that does not parse"
        return
    fi
    "$GEAS" parse "$copy" >/dev/null 2>"$WORK/$name.parse.err"
    if ! cmp -s "$WORK/$name.fmt.err" "$WORK/$name.parse.err"; then
        fail_case "$name" "the faults differ from the ones geas parse prints"
        return
    fi
    while IFS= read -r line; do
        if ! grep -qF -- "$line" "$WORK/$name.fmt.err"; then
            fail_case "$name" "missing from stderr: $line"
            return
        fi
    done <"$expected"
    if ! cmp -s "$src" "$copy"; then
        fail_case "$name" "a rejected file was rewritten"
        return
    fi
    pass=$((pass + 1))
}

for src in "$CASES"/*.geas; do
    stem="${src%.geas}"
    if [ -f "$stem.err" ]; then
        check_rejected "$src" "$stem.err"
    elif [ -f "$stem.fmt" ]; then
        check_accepted "$src" "$stem.fmt"
    else
        fail_case "$(basename "$src")" "no golden beside it, a .fmt or a .err"
    fi
done

# The directory form: every golden as a .geas file, already canonical
mkdir -p "$WORK/dir/nested" "$WORK/dir/.hidden"
for golden in "$CASES"/*.fmt; do
    cp "$golden" "$WORK/dir/nested/$(basename "$golden" .fmt).geas"
done
printf 'contract  Hidden{}\n' >"$WORK/dir/.hidden/skipped.geas"
if "$GEAS" fmt --check "$WORK/dir" >"$WORK/dir.check" && [ ! -s "$WORK/dir.check" ]; then
    pass=$((pass + 1))
else
    fail_case "directory" "--check over a directory of canonical files was not silent"
fi

echo "[fmt] goldens: $pass passed, $fail failed"

# ---- the repo gate ----

if command -v git >/dev/null && git -C "$ROOT" rev-parse --git-dir >/dev/null 2>&1; then
    git -C "$ROOT" ls-files '*.geas' '*.shape' >"$WORK/tracked"
else
    find . -path ./target -prune -o -path '*/node_modules' -prune -o -path '*/.*' -prune -o \
        \( -name '*.geas' -o -name '*.shape' \) -type f -print | sed 's|^\./||' >"$WORK/tracked"
fi
grep '\.geas$' "$WORK/tracked" >"$WORK/sources"

if ! "$GEAS" fmt-verify $(cat "$WORK/sources") >"$WORK/verify.log"; then
    grep '^FAIL' "$WORK/verify.log" | head -n 20
    fail=$((fail + 1))
fi
verified="$(grep -c '^ok ' "$WORK/verify.log")"
skipped="$(grep -c '^skip ' "$WORK/verify.log")"

for tree in orig fmt; do
    while IFS= read -r path; do
        mkdir -p "$WORK/$tree/$(dirname "$path")"
        cp "$path" "$WORK/$tree/$path"
    done <"$WORK/tracked"
done
"$GEAS" fmt "$WORK/fmt" 2>/dev/null

# Holds one program's check, module C, and shapes across the two trees. A
# program that checks but that codegen refuses, a fault golden of
# compiler/tests/codegen, is held to its exit codes alone, since its faults
# name lines the format may move
hold_program() {
    local src="$1" verdict="$2" tree
    for tree in orig fmt; do
        (
            cd "$WORK/$tree" || exit 1
            export GEAS_HOME="$WORK/$tree/lib"
            "$GEAS" check "$src" >/dev/null 2>&1
            echo "check $?"
            "$GEAS" dump-c "$src" 2>/dev/null | sed '/^#line /d'
            echo "emit ${PIPESTATUS[0]}"
            "$GEAS" dump-shape "$src" 2>/dev/null
        ) >"$verdict.$tree"
    done
    if ! cmp -s "$verdict.orig" "$verdict.fmt"; then
        echo "FAIL $src: the formatted tree builds it differently" >"$verdict"
    elif grep -qx 'emit 0' "$verdict.orig"; then
        echo "built" >"$verdict"
    else
        echo "unbuilt" >"$verdict"
    fi
}

mkdir -p "$WORK/verdicts"
running=0
index=0
while IFS= read -r src; do
    if [ "$running" -ge "$JOBS" ]; then
        wait -n
        running=$((running - 1))
    fi
    index=$((index + 1))
    hold_program "$src" "$WORK/verdicts/$index" &
    running=$((running + 1))
done <"$WORK/sources"
wait

cat "$WORK/verdicts"/* | grep '^FAIL' && fail=$((fail + 1))
built="$(cat "$WORK/verdicts"/* | grep -c '^built$')"
if [ "$built" -eq 0 ]; then
    echo "FAIL repo: no program built in either tree"
    fail=$((fail + 1))
fi
# The inputs of the goldens above are not canonical on purpose
changed="$(diff -rq "$WORK/orig" "$WORK/fmt" | grep -vc 'compiler/tests/fmt/')"

echo "[fmt] repo: $verified formatted and verified, $skipped do not parse, $built built alike," \
    "$changed would change"
[ "$fail" -eq 0 ]
