#!/usr/bin/env bash
# The language server runner, in fourteen parts, each driven by a client in
# compiler/tests/lsp written against the standard library alone. The cases
# run side by side, and the sweeps one after another beside them, each
# dealing its sources over JOBS worker processes with a server of its own,
# see shards.py. LSP_TIMES=1
# prints how long each part took.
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
# The completion: every place a cursor can sit and every kind of member
# read, buffers cut short and inside an open paren, both encodings over
# lines that are not ASCII, strings and comments, the label sets held to
# completion.json, see compcases.py. BLESS=1 rewrites it.
#
# The rename: every kind of name renamed under a temporary workspace root
# and back, the files that import it and were never opened included, each
# result checked by geas check and held byte for byte, the refusals, and
# the workspace scan's root, limits, and table, see rename.py.
#
# The signature help: an own pledge, a clause, a signal, a variant, an
# instance's pledge, Contract.sign over its vows, a pledge value, the
# builtins and the Store and Process operations, generic constructors, and
# record literals, calls nested in calls, commas in strings, brackets, and
# type argument lists, buffers cut short inside a call, both encodings, and
# the places that answer null, see sigcases.py.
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
# The completion sweeps: every tracked source that checks, cut right after
# every member read's dot and right before every use of a name, each
# completion in time and offering the name the source goes on with, warm
# with the clean source known to the server and cold with only the cut
# text, the shares printed, see compsweep.py.
#
# The signature sweep: every tracked source that checks, asked right after
# the paren of every call and after every comma of its own, whole and cut
# short right there, each answer in time, naming the callee, and on the
# parameter the commas count, the shares answered printed, see sigsweep.py.
#
# The rename sweep: a seeded sample of declarations of every tracked source
# that checks renamed and back in a mirror of the checkout, see
# renamesweep.py.
#
# The sanitizers: the protocol, navigation, completion, signature, rename,
# ranged, and input parts again over the ASan and UBSan build in
# target/bin-asan.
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

# Runs one python part under the deadline, its output in $WORK/NAME.log and
# its exit status in $WORK/NAME.status
run_part() {
    local name="$1" started=$EPOCHREALTIME status=0
    shift
    mkdir -p "$WORK/$name.d"
    timeout "$DEADLINE" python3 "$@" >"$WORK/$name.log" 2>&1 || status=$?
    echo "$status" >"$WORK/$name.status"
    if [ -n "${LSP_TIMES:-}" ]; then
        awk -v n="$name" -v a="$started" -v b="$EPOCHREALTIME" \
            'BEGIN { printf "[lsp] %s took %.1fs\n", n, b - a }' >&2
    fi
}

# Starts a part in the background. The cases run side by side, each a
# process or a few; the sweeps run one after another, each spread over
# JOBS workers, so the gate keeps about JOBS processes busy and no more
start_part() {
    parts+=("$1")
    run_part "$@" &
}

sweep_part() {
    parts+=("$1")
    run_part "$@"
}

# Waits for every part, echoes a failed part's FAIL lines, and keeps each
# part's last line in $WORK/NAME.tail
finish_parts() {
    wait
    local name
    for name in "${parts[@]}"; do
        if [ "$(cat "$WORK/$name.status" 2>/dev/null)" != 0 ]; then
            grep '^FAIL' "$WORK/$name.log" || tail -n 5 "$WORK/$name.log"
            fail=$((fail + 1))
        fi
        tail -n 1 "$WORK/$name.log" >"$WORK/$name.tail"
    done
}

parts=()
hasASan=0
if [ -x "$GEAS_ASAN" ] && [ "$("$GEAS_ASAN" version)" = "$("$GEAS" version)" ]; then
    hasASan=1
fi

# ---- the protocol, the input, the sweeps ----

start_part protocol "$HERE/protocol.py" "$GEAS" "$ROOT" "$WORK/protocol.d"
start_part navigate "$HERE/navigate.py" "$GEAS" "$ROOT"
start_part compcases "$HERE/compcases.py" "$GEAS" "$ROOT"
start_part sigcases "$HERE/sigcases.py" "$GEAS" "$ROOT"
start_part rename "$HERE/rename.py" "$GEAS" "$ROOT" "$WORK/rename.d"
start_part ranged "$HERE/ranged.py" "$GEAS" "$ROOT"
start_part robust "$HERE/robust.py" "$GEAS"

# ---- the sanitizers ----

# Under ASan the rename part holds its edits with the plain build's check,
# the same front end, so the sanitized binary is the server alone
if [ "$hasASan" = 1 ]; then
    start_part asan-protocol "$HERE/protocol.py" "$GEAS_ASAN" "$ROOT" "$WORK/asan-protocol.d"
    start_part asan-navigate "$HERE/navigate.py" "$GEAS_ASAN" "$ROOT"
    start_part asan-compcases "$HERE/compcases.py" "$GEAS_ASAN" "$ROOT"
    start_part asan-sigcases "$HERE/sigcases.py" "$GEAS_ASAN" "$ROOT"
    LSP_CHECKER="$GEAS" start_part asan-rename "$HERE/rename.py" "$GEAS_ASAN" "$ROOT" \
        "$WORK/asan-rename.d"
    start_part asan-ranged "$HERE/ranged.py" "$GEAS_ASAN" "$ROOT"
    start_part asan-robust "$HERE/robust.py" "$GEAS_ASAN"
fi

# ---- the sweeps, one after another beside the cases ----

sweep_part sweep "$HERE/sweep.py" "$GEAS" "$ROOT" "$JOBS"
sweep_part navsweep "$HERE/navsweep.py" "$GEAS" "$ROOT" "$JOBS"
sweep_part compsweep "$HERE/compsweep.py" "$GEAS" "$ROOT" "$JOBS"
sweep_part compcold "$HERE/compsweep.py" "$GEAS" "$ROOT" "$JOBS" cold
sweep_part sigsweep "$HERE/sigsweep.py" "$GEAS" "$ROOT" "$JOBS"
sweep_part renamesweep "$HERE/renamesweep.py" "$GEAS" "$ROOT" "$WORK/renamesweep.d" "$JOBS"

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

finish_parts
read -r protocol _ <"$WORK/protocol.tail"
read -r navigate _ <"$WORK/navigate.tail"
read -r ranged _ <"$WORK/ranged.tail"
read -r robust _ <"$WORK/robust.tail"
read -r sources faulted _ <"$WORK/sweep.tail"
read -r names resolved checked _ <"$WORK/navsweep.tail"
read -r compcases _ <"$WORK/compcases.tail"
read -r sigcases _ <"$WORK/sigcases.tail"
read -r positions answered cut_answered _ <"$WORK/sigsweep.tail"
read -r renames _ <"$WORK/rename.tail"
read -r members offered uses named _ <"$WORK/compsweep.tail"
read -r _ cold_offered _ cold_named _ <"$WORK/compcold.tail"
read -r tried trips refused _ <"$WORK/renamesweep.tail"
share() {
    awk -v r="${1:-0}" -v n="${2:-0}" 'BEGIN { printf "%.1f", n ? 100 * r / n : 0 }'
}
rate="$(share "$resolved" "$names")"
if [ "$hasASan" = 1 ]; then
    read -r asan_protocol _ <"$WORK/asan-protocol.tail"
    read -r asan_navigate _ <"$WORK/asan-navigate.tail"
    read -r asan_compcases _ <"$WORK/asan-compcases.tail"
    read -r asan_sigcases _ <"$WORK/asan-sigcases.tail"
    read -r asan_rename _ <"$WORK/asan-rename.tail"
    read -r asan_ranged _ <"$WORK/asan-ranged.tail"
    read -r asan_robust _ <"$WORK/asan-robust.tail"
    asan_total=$((asan_protocol + asan_navigate + asan_compcases + asan_sigcases + asan_rename +
        asan_ranged + asan_robust))
    asan="$asan_total checks under ASan and UBSan"
else
    echo "[lsp] skip: no ASan build of this version at $GEAS_ASAN, make compiler SANITIZE=ON builds it"
    asan="no ASan build"
fi

echo "[lsp] $protocol protocol checks, $navigate navigation checks, $compcases completion" \
    "checks, $sigcases signature checks, $renames rename checks, $ranged ranged change checks, $robust input checks," \
    "$sources sources swept ($faulted faulted) against geas check, $resolved of $names names in" \
    "$checked sources resolved ($rate%), completion offered $offered of $members members" \
    "($(share "$offered" "$members")%) and $named of $uses names ($(share "$named" "$uses")%)," \
    "cold $cold_offered members and $cold_named names ($(share "$cold_named" "$uses")%)," \
    "signature help answered $answered of $positions call positions" \
    "($(share "$answered" "$positions")%) and $cut_answered cut short there" \
    "($(share "$cut_answered" "$positions")%)," \
    "$trips of $tried sampled renames round tripped ($refused refused), $asan, $editor"
[ "$fail" -eq 0 ]
