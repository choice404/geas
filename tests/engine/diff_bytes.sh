#!/bin/sh
# The differential walks held to their recorded bytes. Each section is one
# host run: diff_values over the value trees, the type tables, and the slot
# tables; diff_core over the host driven and store backed contracts;
# diff_store over the store and an instance's Store calls; diff_flow and
# diff_course under each of four seeds. Every section runs once per flavour,
# plain over the shared library in LIB_DIR, asan-ub and tsan with the
# runtime linked whole, all of them side by side, and every text must be
# the bytes the manifest records for that section, the same for every
# flavour. The counts below are part of what the manifest records, so they
# live here and nowhere else.
#
#   tests/engine/diff_bytes.sh BIN_DIR LIB_DIR WORK STORE_DIR FLAVOURS
set -eu
bin_dir=$1
lib_dir=$2
work=$3
store_dir=$4
flavours=$5
. "$(dirname "$0")/bytes_lib.sh"

VALUE_CASES=3000
CORE_ARGS="600 0"
STORE_ARGS="2000 instance"
FLOW_CASES=2000
FLOW_SEEDS="0 1 2 3"
COURSE_CASES=400
COURSE_SEEDS="0 1 2 3"

SECTIONS="values core store"
for seed in $FLOW_SEEDS; do SECTIONS="$SECTIONS flow.$seed"; done
for seed in $COURSE_SEEDS; do SECTIONS="$SECTIONS course.$seed"; done

# host FLAVOUR NAME ARGS...: one host of one flavour, the plain one over the
# shared library in LIB_DIR
host() {
    flavour=$1
    name=$2
    shift 2
    if [ "$flavour" = plain ]; then
        LD_LIBRARY_PATH=$lib_dir "$bin_dir/$name" "$@"
    else
        "$bin_dir/${name}_$flavour" "$@"
    fi
}

# section FLAVOUR NAME: one section's run into WORK/NAME.FLAVOUR.txt, each
# with a store of its own
section() {
    out=$work/$2.$1.txt
    place=$store_dir/$2.$1
    case $2 in
    values) host "$1" diff_values $VALUE_CASES > "$out" ;;
    core)
        rm -rf "$place" && mkdir -p "$place"
        host "$1" diff_core $CORE_ARGS "$place" > "$out"
        ;;
    store)
        rm -rf "$place" && mkdir -p "$place"
        host "$1" diff_store "$place" $STORE_ARGS > "$out"
        ;;
    flow.*)
        : > "$place.db"
        host "$1" diff_flow $FLOW_CASES "${2#flow.}" "$place.db" > "$out"
        ;;
    course.*)
        : > "$place.db"
        host "$1" diff_course $COURSE_CASES "${2#course.}" "$place.db" > "$out"
        ;;
    esac
}

mkdir -p "$work" "$store_dir"
pids=
for flavour in $flavours; do
    for name in $SECTIONS; do
        section "$flavour" "$name" & pids="$pids $!"
    done
done
failed=0
for pid in $pids; do
    wait "$pid" || failed=1
done
[ $failed = 0 ] || { echo "[engine-diff] a section run failed"; exit 1; }

for flavour in $flavours; do
    for name in $SECTIONS; do
        hold "$name" "$work/$name.$flavour.txt" || failed=1
    done
done
[ $failed = 0 ] || { echo "[engine-diff] a section differs from its recorded bytes"; exit 1; }
echo "[engine-diff] ok: $(echo $SECTIONS | wc -w) sections under $(echo $flavours | wc -w) flavours, the recorded bytes"
