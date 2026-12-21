#!/usr/bin/env bash
# The dump-ir runner. geas dump-ir prints the contract IR every backend
# reads, and the goldens in compiler/tests/ir pin that listing for every
# skeleton program, the codegen programs of compiler/tests/codegen/src and
# the course and amends sources beside them, and a few courses and workflow
# programs of tests, so between them every language feature has a listing.
# Each golden is NAME.ir, the listing, beside NAME.log, the exit code over
# stderr. The listing is a tool and not a surface, its layout follows the IR
# and moves between versions, so a change to the IR reblesses these and
# nothing else.
#
# Every program is dumped twice and the two runs are held to each other,
# so the listing is a function of the source and nothing else; run it with
# GEAS set to the sanitizer build and the same holds under ASan and UBSan.
# BLESS=1 rewrites every golden from GEAS and does nothing else, read the
# diff before keeping it. JOBS programs run side by side, the machine's
# width when it is unset

set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

GEAS="${GEAS:-$ROOT/target/bin/geas}"
GOLDEN_DIR="$ROOT/compiler/tests/ir"
SOURCES="$(ls skeleton/*.geas)
$(ls compiler/tests/codegen/src/*.geas)
$(ls compiler/tests/codegen/course/src/*.geas compiler/tests/codegen/amends/src/*.geas)
$(printf 'tests/course/%s.geas ' straight_line while_head for_list if_match select_arms together questions fork \
    branch_wait)
$(printf 'tests/check/%s.geas ' remedy_ok signal_ok terms_ok foreign_ok term_attr_ok pledge_value amends_ok \
    course_branch_ok course_together_sub_ok course_branch_wait_ok)"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

if [ ! -x "$GEAS" ]; then
    echo "[ir] no geas binary at $GEAS, run make compiler first" >&2
    exit 1
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/geas-ir.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# The golden name of a source, its path with every slash as two underscores
golden_stem() {
    local src="${1%.geas}"
    echo "${src//\//__}"
}

# Dumps one program twice into $WORK/STEM.{1,2}.ir, each with its log
dump_twice() {
    local src="$1" stem="$2" run
    for run in 1 2; do
        GEAS_HOME="$ROOT/lib" "$GEAS" dump-ir "$src" >"$WORK/$stem.$run.ir" 2>"$WORK/$stem.$run.err"
        { echo "exit $?"; cat "$WORK/$stem.$run.err"; } >"$WORK/$stem.$run.log"
    done
}

running=0
for src in $SOURCES; do
    if [ "$running" -ge "$JOBS" ]; then
        wait -n
        running=$((running - 1))
    fi
    dump_twice "$src" "$(golden_stem "$src")" &
    running=$((running + 1))
done
wait

if [ "${BLESS:-0}" = "1" ]; then
    mkdir -p "$GOLDEN_DIR"
    find "$GOLDEN_DIR" -maxdepth 1 -type f -delete
    for src in $SOURCES; do
        stem="$(golden_stem "$src")"
        cp "$WORK/$stem.1.ir" "$GOLDEN_DIR/$stem.ir"
        cp "$WORK/$stem.1.log" "$GOLDEN_DIR/$stem.log"
    done
    echo "[ir] blessed $(echo $SOURCES | wc -w) programs"
    exit 0
fi

pass=0
fail=0
fail_case() {
    echo "FAIL $1: $2"
    fail=$((fail + 1))
}

for src in $SOURCES; do
    stem="$(golden_stem "$src")"
    if ! cmp -s "$WORK/$stem.1.ir" "$WORK/$stem.2.ir" || ! cmp -s "$WORK/$stem.1.log" "$WORK/$stem.2.log"; then
        fail_case "$src" "two runs of dump-ir disagree"
        continue
    fi
    if [ ! -f "$GOLDEN_DIR/$stem.ir" ]; then
        fail_case "$src" "no golden at compiler/tests/ir/$stem.ir"
        continue
    fi
    if ! diff -u "$GOLDEN_DIR/$stem.ir" "$WORK/$stem.1.ir" >"$WORK/$stem.diff"; then
        fail_case "$src" "the listing differs from its golden"
        head -n 20 "$WORK/$stem.diff"
        continue
    fi
    if ! diff -u "$GOLDEN_DIR/$stem.log" "$WORK/$stem.1.log" >"$WORK/$stem.diff"; then
        fail_case "$src" "the log differs from its golden"
        head -n 20 "$WORK/$stem.diff"
        continue
    fi
    pass=$((pass + 1))
done

echo "[ir] $pass passed, $fail failed"
[ "$fail" -eq 0 ]
