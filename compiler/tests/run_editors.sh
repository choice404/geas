#!/usr/bin/env bash
# The editor support runner, in four parts.
#
# The words: geas dump-keywords prints every hard keyword the lexer reads and
# every builtin word the parser and checker read by spelling, and the vim
# syntax file and the TextMate grammar must hold every hard keyword as a
# keyword, no keyword the compiler does not read, and every builtin word,
# see compiler/tests/editors/vocabulary.py.
#
# The files: the TextMate grammar, package.json, and
# language-configuration.json must each parse as JSON.
#
# The pipe: geas fmt - must print for every fmt golden input what
# geas fmt --stdout prints for the file, must print nothing on stdout and
# the very faults geas parse prints, named <stdin>, for an input that does
# not parse, and --check - must print <stdin> and exit 1 for a file that is
# not canonical and stay silent for one that is.
#
# The editors: with vim or nvim on PATH, every tracked source that is
# already canonical has its indents stripped and is reindented with gg=G
# through editors/vim, and must come back as it was, every fmt golden input
# fmt folds nothing in must come out of gg=G with its golden's indents,
# compiler/tests/editors/indents.py, the output of
# geas check on a faulted file must read into the quickfix list through the
# errorformat of editors/vim/compiler/geas.vim, and gggqG through the
# formatexpr must give each fmt golden input its golden and leave an input
# that does not parse as it was, its faults in the location list. Without
# either editor the part prints one skip line. JOBS editor processes run
# side by side

set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

GEAS="${GEAS:-$ROOT/target/bin/geas}"
HERE="$ROOT/compiler/tests/editors"
CASES="$ROOT/compiler/tests/fmt"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
VSCODE="$ROOT/editors/vscode"

if [ ! -x "$GEAS" ]; then
    echo "[editors] no geas binary at $GEAS, run make compiler first" >&2
    exit 1
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/geas-editors.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

fail=0
fail_case() {
    echo "FAIL $1: $2"
    fail=$((fail + 1))
}

# ---- the words ----

"$GEAS" dump-keywords >"$WORK/dump" || fail_case "dump-keywords" "exited nonzero"
if ! python3 "$HERE/vocabulary.py" "$WORK/dump" "$ROOT/editors/vim/syntax/geas.vim" \
    "$VSCODE/syntaxes/geas.tmLanguage.json" >"$WORK/words"; then
    grep '^FAIL' "$WORK/words"
    fail=$((fail + 1))
fi
read -r keywords builtins < <(tail -n 1 "$WORK/words")

# ---- the files ----

json=0
for file in "$VSCODE/package.json" "$VSCODE/language-configuration.json" \
    "$VSCODE/syntaxes/geas.tmLanguage.json"; do
    if python3 -m json.tool "$file" >/dev/null 2>"$WORK/json.err"; then
        json=$((json + 1))
    else
        fail_case "$(basename "$file")" "not JSON: $(head -n 1 "$WORK/json.err")"
    fi
done

# ---- the pipe ----

piped=0
for src in "$CASES"/*.geas; do
    name="$(basename "$src" .geas)"
    if [ -f "${src%.geas}.err" ]; then
        if "$GEAS" fmt - <"$src" >"$WORK/$name.out" 2>"$WORK/$name.err"; then
            fail_case "$name" "fmt - accepted an input that does not parse"
            continue
        fi
        "$GEAS" parse "$src" 2>&1 >/dev/null | sed "s|^$src: |<stdin>: |" >"$WORK/$name.parse"
        if [ -s "$WORK/$name.out" ]; then
            fail_case "$name" "fmt - printed on stdout for an input that does not parse"
        elif ! cmp -s "$WORK/$name.err" "$WORK/$name.parse"; then
            fail_case "$name" "fmt - printed other faults than geas parse"
        else
            piped=$((piped + 1))
        fi
        continue
    fi
    "$GEAS" fmt --stdout "$src" >"$WORK/$name.want"
    if ! "$GEAS" fmt - <"$src" >"$WORK/$name.out" || ! cmp -s "$WORK/$name.want" "$WORK/$name.out"; then
        fail_case "$name" "fmt - differs from fmt --stdout"
        continue
    fi
    listed="$("$GEAS" fmt --check - <"$src")"
    status=$?
    if cmp -s "$src" "$WORK/$name.want"; then
        [ "$status" -eq 0 ] && [ -z "$listed" ] || fail_case "$name" "--check - flagged a canonical input"
    else
        [ "$status" -eq 1 ] && [ "$listed" = "<stdin>" ] ||
            fail_case "$name" "--check - did not list an input that is not canonical"
    fi
    piped=$((piped + 1))
done

# ---- the editors ----

# Strips every canonical tracked source into its own numbered file, the
# canonical text beside it
mkdir -p "$WORK/indent"
git -C "$ROOT" ls-files '*.geas' >"$WORK/tracked" 2>/dev/null
"$GEAS" fmt --check $(cat "$WORK/tracked") >"$WORK/uncanonical" 2>/dev/null
count=0
while IFS= read -r path; do
    grep -qxF -- "$path" "$WORK/uncanonical" && continue
    "$GEAS" parse "$path" >/dev/null 2>&1 || continue
    count=$((count + 1))
    cp "$path" "$WORK/indent/$count.want"
    echo "$count $path" >>"$WORK/indent/names"
done <"$WORK/tracked"
python3 "$HERE/strip_indent.py" "$WORK/indent/names" "$WORK/indent"

# Runs one editor over every stripped file, JOBS processes side by side, then
# holds each reindented file and the quickfix list
run_editor() {
    local editor="$1" dir="$WORK/$1" chunk number path reindented=0
    mkdir -p "$dir"
    ls "$WORK/indent"/*.geas | split -n "r/$JOBS" - "$dir/chunk."
    for chunk in "$dir"/chunk.*; do
        [ -s "$chunk" ] || continue
        mkdir -p "$chunk.d"
        while IFS= read -r path; do cp "$path" "$chunk.d/"; done <"$chunk"
        edit_files "$editor" -S "$HERE/reindent.vim" "$chunk.d"/*.geas &
    done
    wait
    while IFS=' ' read -r number path; do
        if cmp -s "$WORK/indent/$number.want" "$dir"/chunk.*.d/"$number.geas.vim"; then
            reindented=$((reindented + 1))
        else
            fail_case "$editor $path" "gg=G moved an indent of the canonical text"
        fi
    done <"$WORK/indent/names"
    check_goldens "$editor"
    check_quickfix "$editor"
    check_format "$editor"
    echo "$reindented $(tail -n 1 "$dir/goldens/log" | cut -d' ' -f1)"
}

edit_files() {
    local editor="$1"
    shift
    if [ "$editor" = vim ]; then
        vim -N -u NONE -i NONE -es "$@" >/dev/null 2>&1
    else
        nvim --headless -u NONE -i NONE "$@" >/dev/null 2>&1
    fi
}

check_quickfix() {
    local editor="$1"
    printf 'contract Faulted {\n    pledge go() -> Int {\n        return "x"\n    }\n}\n' \
        >"$WORK/faulted.geas"
    "$GEAS" check "$WORK/faulted.geas" 2>"$WORK/check.out"
    edit_files "$editor" -S "$HERE/quickfix.vim" "$WORK/check.out" "$WORK/$editor.qf"
    if ! grep -qx '2:5:e:.*' "$WORK/$editor.qf" || ! grep -qx '3:16:e:.*' "$WORK/$editor.qf" ||
        [ "$(wc -l <"$WORK/$editor.qf")" -ne 2 ]; then
        fail_case "$editor quickfix" "the errorformat did not read the faults of geas check"
    fi
}

# gg=G over the fmt golden inputs as they are, indents out of place, must
# give each line the indent of its golden wherever fmt folded nothing
check_goldens() {
    local editor="$1" dir="$WORK/$1/goldens" src name
    mkdir -p "$dir"
    : >"$dir/names"
    for src in "$CASES"/*.geas; do
        [ -f "${src%.geas}.fmt" ] || continue
        name="$(basename "$src")"
        cp "$src" "$dir/$name"
        echo "$dir/$name ${src%.geas}.fmt" >>"$dir/names"
    done
    edit_files "$editor" -S "$HERE/reindent.vim" "$dir"/*.geas
    python3 "$HERE/indents.py" "$dir/names" >"$dir/log" || grep '^FAIL' "$dir/log"
}

# gggqG through the formatexpr: an fmt golden input comes back as its golden,
# and an input that does not parse stays as it was with its faults listed
check_format() {
    local editor="$1" dir="$WORK/$1/format" src name
    mkdir -p "$dir"
    cp "$CASES"/*.geas "$dir/"
    GEAS_BIN="$(dirname "$GEAS")" edit_files "$editor" -S "$HERE/format.vim" "$dir"/*.geas
    for src in "$CASES"/*.geas; do
        name="$(basename "$src" .geas)"
        if [ -f "${src%.geas}.err" ]; then
            cmp -s "$src" "$dir/$name.geas.gq" && [ "$(cat "$dir/$name.geas.loc")" -gt 0 ] ||
                fail_case "$editor gq $name" "a range that does not parse was not left as it was"
        elif ! cmp -s "${src%.geas}.fmt" "$dir/$name.geas.gq"; then
            fail_case "$editor gq $name" "gggqG differs from geas fmt"
        fi
    done
}

editors=""
for editor in vim nvim; do
    command -v "$editor" >/dev/null || continue
    run_editor "$editor" >"$WORK/$editor.log"
    grep '^FAIL' "$WORK/$editor.log" && fail=$((fail + 1))
    read -r reindented goldens < <(tail -n 1 "$WORK/$editor.log")
    editors="${editors:+$editors and }$editor"
done
if [ -z "$editors" ]; then
    echo "[editors] skip: neither vim nor nvim on PATH, the indent, quickfix, and gq checks did not run"
    summary="no editor ran"
else
    summary="$editors reindented $reindented of $count canonical sources and $goldens fmt inputs"
fi

echo "[editors] $keywords keywords matched, $builtins builtin words present, $json JSON files," \
    "$piped fmt - cases, $summary"
[ "$fail" -eq 0 ]
