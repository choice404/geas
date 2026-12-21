#!/usr/bin/env bash
# The geas doc runner, in three parts.
#
# The goldens in compiler/tests/doc pin both forms for a set of sources
# that between them carry a course, an amends block, subcontracts, a
# transactional one with a schema, remedies, signals, terms, declared
# attributes, provisional clause sets, and foreign symbols. Each case NAME
# below documents one source, its Markdown held to NAME.md and its JSON to
# NAME.json byte for byte; with an ASan build of the same version beside
# it, the goldens are held again under ASan and UBSan.
#
# The sweep, sweep.py: every tracked source documented twice in each form,
# the JSON parsed, the two runs held to each other, every hash, mangled
# name, and descriptor held to geas dump-shape and geas dump-course, and
# every source that does not check held to geas check's faults.
#
# The command: several files under --out, the stem of each naming its
# document, a run that goes on past a file that does not check, two files
# whose documents would share a name, and every usage fault.
#
# BLESS=1 rewrites every golden from GEAS and does nothing else, read the
# diff before keeping it. JOBS sources run side by side, the machine's
# width when it is unset

set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

GEAS="${GEAS:-$ROOT/target/bin/geas}"
GEAS_ASAN="${GEAS_ASAN:-$ROOT/target/bin-asan/geas}"
CASES="$ROOT/compiler/tests/doc"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

if [ ! -x "$GEAS" ]; then
    echo "[doc] no geas binary at $GEAS, run make compiler first" >&2
    exit 1
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/geas-doc.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Each golden name and the source it documents
GOLDENS=(
    "order_course skeleton/order_course.geas"
    "order_course_v2 skeleton/order_course_v2.geas"
    "payment skeleton/payment.geas"
    "saga skeleton/saga.geas"
    "ledger skeleton/ledger.geas"
    "jobattrs skeleton/jobattrs.geas"
    "jobstep skeleton/jobstep.geas"
    "incorporate tests/check/incorporate.geas"
    "foreign tests/runtime/foreign.geas"
    "course_ok tests/check/course_ok.geas"
    "course_branch_ok tests/check/course_branch_ok.geas"
    "course_branch_wait_ok tests/check/course_branch_wait_ok.geas"
)

if [ "${BLESS:-0}" = "1" ]; then
    for entry in "${GOLDENS[@]}"; do
        read -r name src <<<"$entry"
        "$GEAS" doc "$src" >"$CASES/$name.md"
        "$GEAS" doc --format json "$src" >"$CASES/$name.json"
    done
    echo "[doc] blessed ${#GOLDENS[@]} goldens in each form"
    exit 0
fi

pass=0
fail=0
fail_case() {
    echo "FAIL $1: $2"
    fail=$((fail + 1))
}

# Holds one golden in both forms against a binary
hold_golden() {
    local geas="$1" name="$2" src="$3" form
    for form in md json; do
        if ! "$geas" doc --format "$form" "$src" >"$WORK/$name.$form" 2>"$WORK/$name.log"; then
            fail_case "$name.$form" "doc refused it: $(head -n 3 "$WORK/$name.log")"
        elif ! diff -u "$CASES/$name.$form" "$WORK/$name.$form" >"$WORK/$name.diff"; then
            fail_case "$name.$form" "the output differs from its golden"
            head -n 20 "$WORK/$name.diff"
        else
            pass=$((pass + 1))
        fi
    done
}

asan="no ASan build"
hasASan=0
if [ -x "$GEAS_ASAN" ] && [ "$("$GEAS_ASAN" version)" = "$("$GEAS" version)" ]; then
    hasASan=1
fi

# The sweep runs beside the goldens and the command cases
python3 "$CASES/sweep.py" "$GEAS" "$ROOT" "$JOBS" >"$WORK/sweep.log" 2>&1 &
sweep_pid=$!

for entry in "${GOLDENS[@]}"; do
    read -r name src <<<"$entry"
    hold_golden "$GEAS" "$name" "$src"
    if [ "$hasASan" = 1 ]; then
        hold_golden "$GEAS_ASAN" "$name" "$src"
    fi
done
[ "$hasASan" = 1 ] && asan="the goldens again under ASan and UBSan"

# ---- the command ----

expect_usage() {
    local what="$1" line="$2"
    shift 2
    if "$GEAS" doc "$@" >"$WORK/usage.out" 2>"$WORK/usage.err"; then
        fail_case "usage" "$what was accepted"
    elif [ -s "$WORK/usage.out" ] || ! grep -qF -- "$line" "$WORK/usage.err"; then
        fail_case "usage" "$what did not print: $line"
    else
        pass=$((pass + 1))
    fi
}

expect_usage "no file" "geas: doc needs a file argument"
expect_usage "two files with no --out" "geas: doc writes several files only with --out DIR" \
    skeleton/hello.geas skeleton/saga.geas
expect_usage "two files to --stdout" "geas: doc writes several files only with --out DIR" \
    --stdout skeleton/hello.geas skeleton/saga.geas
expect_usage "--out beside --stdout" "geas: doc takes one of --out and --stdout" \
    --out "$WORK/x" --stdout skeleton/hello.geas
expect_usage "an unknown format" "geas: doc --format takes md or json" --format html \
    skeleton/hello.geas
expect_usage "--out with no value" "geas: doc --out needs a value" skeleton/hello.geas --out
expect_usage "--format twice" "geas: doc takes --format once" --format md --format json \
    skeleton/hello.geas
mkdir -p "$WORK/twin"
cp skeleton/hello.geas "$WORK/twin/hello.geas"
expect_usage "two stems alike" "for both skeleton/hello.geas and $WORK/twin/hello.geas" \
    --out "$WORK/twins" skeleton/hello.geas "$WORK/twin/hello.geas"
if [ -e "$WORK/twins" ]; then
    fail_case "usage" "a refused --out run made its directory"
fi

# --stdout and the default both print the one document
if "$GEAS" doc --stdout skeleton/hello.geas | cmp -s - <("$GEAS" doc skeleton/hello.geas); then
    pass=$((pass + 1))
else
    fail_case "stdout" "--stdout differs from the default"
fi

# Several files under --out, one that does not check among them
printf 'contract Broken {\n    pledge go() -> Int {\n        return "x"\n    }\n}\n' \
    >"$WORK/broken.geas"
"$GEAS" check "$WORK/broken.geas" 2>"$WORK/broken.check"
if "$GEAS" doc --format json --out "$WORK/out" skeleton/hello.geas "$WORK/broken.geas" \
    skeleton/saga.geas >"$WORK/out.stdout" 2>"$WORK/out.err"; then
    fail_case "out" "a run with a file that does not check passed"
fi
for stem in hello saga; do
    if ! cmp -s "$WORK/out/$stem.json" <("$GEAS" doc --format json "skeleton/$stem.geas"); then
        fail_case "out" "$stem.json differs from the --stdout form"
    else
        pass=$((pass + 1))
    fi
done
if [ -e "$WORK/out/broken.json" ] || [ -s "$WORK/out.stdout" ]; then
    fail_case "out" "a file that does not check got a document or printed on stdout"
elif ! grep -v '^\[geas\] wrote ' "$WORK/out.err" | cmp -s - "$WORK/broken.check"; then
    fail_case "out" "the faults of the file that does not check are not geas check's"
else
    pass=$((pass + 1))
fi

wait "$sweep_pid"
sweep_status=$?
if [ "$sweep_status" != 0 ]; then
    grep '^FAIL' "$WORK/sweep.log" | head -n 20 || tail -n 5 "$WORK/sweep.log"
    fail=$((fail + 1))
fi
read -r documented faulted matched _ < <(tail -n 1 "$WORK/sweep.log")

echo "[doc] $pass checks passed, $fail failed, $documented sources documented in both forms" \
    "($faulted faulted held to geas check), $matched hashes and names matched, $asan"
[ "$fail" -eq 0 ]
