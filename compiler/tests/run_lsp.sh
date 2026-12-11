#!/usr/bin/env bash
# The language server runner, in eight parts, each driven by a client in
# compiler/tests/lsp written against the standard library alone.
#
# The protocol: the handshake and both position encodings, diagnostics held
# to geas check fault for fault, line, column, and message, on a clean
# file, a faulted one, one whose faults follow characters outside ASCII and
# the Basic Multilingual Plane, and the change that clears them, an import
# read from an open buffer and from disk, formatting held to the fmt
# goldens, document symbols held to the goldens in compiler/tests/lsp, and
# the error codes, see protocol.py. BLESS=1 rewrites the symbol goldens.
#
# The navigation: go to definition, hover, and find references on every
# kind of name, in both encodings, across an import, through unsaved
# buffers, on builtin words, whitespace, and comments, and on buffers that
# do not check, hovers held to the *.hover.json goldens, see navigate.py.
# BLESS=1 rewrites the hover goldens too.
#
# The ranged changes: a seeded run of edits applied by the server and by
# the client, held to each other through formatting, in both encodings,
# see ranged.py.
#
# The input: frames with no length, a malformed one, or one past the limit,
# input that ends inside a frame, JSON nested past the limit, strings that
# are not UTF-8, and a seeded run of mutated messages, each server under a
# deadline, see robust.py.
#
# The sweep: every tracked source geas parse accepts, opened alone, must
# publish as many diagnostics as geas check prints faults for it, see
# sweep.py. JOBS servers run side by side.
#
# The name sweep: every tracked source geas check accepts, asked for the
# definition and the hover of every name token, each answer sound and in
# time, and how many names land somewhere counted, see navsweep.py.
#
# The sanitizers: the protocol, navigation, ranged, and input parts again
# over the ASan and UBSan build in target/bin-asan.
#
# The editor: with neovim 0.11 or later on PATH, a headless neovim with
# editors/vim and editors/nvim on its runtimepath opens a faulted file and
# must show the faults geas check prints, at their lines and columns.
# Without it the part prints one skip line

set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

GEAS="${GEAS:-$ROOT/target/bin/geas}"
GEAS_ASAN="${GEAS_ASAN:-$ROOT/target/bin-asan/geas}"
HERE="$ROOT/compiler/tests/lsp"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
DEADLINE="${LSP_DEADLINE:-600}"

if [ ! -x "$GEAS" ]; then
    echo "[lsp] no geas binary at $GEAS, run make compiler first" >&2
    exit 1
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/geas-lsp.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

fail=0

# Runs one python part under the deadline, its FAIL lines echoed, its last
# line kept in $WORK/NAME.tail
run_part() {
    local name="$1"
    shift
    mkdir -p "$WORK/$name.d"
    if ! timeout "$DEADLINE" python3 "$@" >"$WORK/$name.log" 2>&1; then
        grep '^FAIL' "$WORK/$name.log" || tail -n 5 "$WORK/$name.log"
        fail=$((fail + 1))
    fi
    tail -n 1 "$WORK/$name.log" >"$WORK/$name.tail"
}

# ---- the protocol, the input, the sweep ----

run_part protocol "$HERE/protocol.py" "$GEAS" "$ROOT" "$WORK/protocol.d"
run_part navigate "$HERE/navigate.py" "$GEAS" "$ROOT"
run_part ranged "$HERE/ranged.py" "$GEAS" "$ROOT"
run_part robust "$HERE/robust.py" "$GEAS"
run_part sweep "$HERE/sweep.py" "$GEAS" "$ROOT" "$JOBS"
run_part navsweep "$HERE/navsweep.py" "$GEAS" "$ROOT" "$JOBS"
read -r protocol _ <"$WORK/protocol.tail"
read -r navigate _ <"$WORK/navigate.tail"
read -r ranged _ <"$WORK/ranged.tail"
read -r robust _ <"$WORK/robust.tail"
read -r sources faulted _ <"$WORK/sweep.tail"
read -r names resolved checked _ <"$WORK/navsweep.tail"
rate="$(awk -v r="${resolved:-0}" -v n="${names:-0}" 'BEGIN { printf "%.1f", n ? 100 * r / n : 0 }')"

# ---- the sanitizers ----

if [ -x "$GEAS_ASAN" ] && [ "$("$GEAS_ASAN" version)" = "$("$GEAS" version)" ]; then
    run_part asan-protocol "$HERE/protocol.py" "$GEAS_ASAN" "$ROOT" "$WORK/asan-protocol.d"
    run_part asan-navigate "$HERE/navigate.py" "$GEAS_ASAN" "$ROOT"
    run_part asan-ranged "$HERE/ranged.py" "$GEAS_ASAN" "$ROOT"
    run_part asan-robust "$HERE/robust.py" "$GEAS_ASAN"
    read -r asan_protocol _ <"$WORK/asan-protocol.tail"
    read -r asan_navigate _ <"$WORK/asan-navigate.tail"
    read -r asan_ranged _ <"$WORK/asan-ranged.tail"
    read -r asan_robust _ <"$WORK/asan-robust.tail"
    asan="$((asan_protocol + asan_navigate + asan_ranged + asan_robust)) checks under ASan and UBSan"
else
    echo "[lsp] skip: no ASan build of this version at $GEAS_ASAN, make compiler SANITIZE=ON builds it"
    asan="no ASan build"
fi

# ---- the editor ----

nvim_faults() {
    local file="$WORK/faulted.geas"
    printf 'contract Faulted {\n    pledge go() -> Int {\n' >"$file"
    printf '        let s = "\xc3\xa9\xf0\x9f\x98\x80"; return "x"\n    }\n}\n' >>"$file"
    "$GEAS" check "$file" 2>&1 | sed -n "s|^$file: \([0-9]*\):\([0-9]*\): error: .*|\1:\2|p" \
        | LC_ALL=C sort >"$WORK/nvim.places"
    { wc -l <"$WORK/nvim.places"; cat "$WORK/nvim.places"; } >"$WORK/nvim.want"
    PATH="$(dirname "$GEAS"):$PATH" LSP_NVIM_OUT="$WORK/nvim.got" timeout 60 \
        nvim --headless -u NONE -i NONE \
        --cmd "set rtp^=$ROOT/editors/vim,$ROOT/editors/nvim" --cmd "filetype on" \
        --cmd "lua vim.lsp.enable('geas')" -c "luafile $HERE/nvim_diagnostics.lua" "$file" \
        >/dev/null 2>&1
    if ! cmp -s "$WORK/nvim.want" "$WORK/nvim.got"; then
        echo "FAIL nvim: the diagnostics neovim shows differ from geas check"
        fail=$((fail + 1))
        return
    fi
    editor="neovim showed $(head -n 1 "$WORK/nvim.want") faults"
}

editor="no editor ran"
if command -v nvim >/dev/null &&
    [ "$(nvim --headless -u NONE -i NONE -c 'lua io.stdout:write(vim.fn.has("nvim-0.11"))' \
        -c 'qa!' 2>/dev/null)" = 1 ]; then
    nvim_faults
else
    echo "[lsp] skip: no neovim 0.11 or later on PATH, the editor check did not run"
fi

echo "[lsp] $protocol protocol checks, $navigate navigation checks, $ranged ranged change" \
    "checks, $robust input checks, $sources sources swept ($faulted faulted) against geas check," \
    "$resolved of $names names in $checked sources resolved ($rate%), $asan, $editor"
[ "$fail" -eq 0 ]
