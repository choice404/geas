#!/bin/sh
# Records the bytes the engine gates hold the runtime to. The manifest in
# tests/engine/golden was recorded from the C build of 1.21.0, and so were
# the fixture stores in tests/engine/fixtures, the rows the C build wrote,
# so every later runtime prints the same text and writes and reads the same
# rows. Record again only when a change means to move those bytes, a new
# section, a new row version, a wrong answer put right, and read the diff of
# the manifest and of golden/text as the review of that change; never record
# to quiet a gate that fails for a reason no one chose. A recording writes
# the fixtures too, so a change that moves the rows keeps the 1.21.0 stores
# aside as stores the runtime must still read before it records. make
# record-bytes runs it on the runtime in target/geas-out; check-bytes never
# does.
#
# It runs the differential sections once over the shared library and the
# cross runs, the same scripts the gates run, writes golden/manifest, keeps
# the whole text of every section up to TEXT_KEEP bytes in golden/text,
# compressed, writes each fixture store to fixtures compressed, and writes
# golden/exports.txt from the library's dynamic symbols. A section that
# prints two different texts across the runs is refused.
#
#   tests/engine/record.sh BIN_DIR LIB_DIR WORK STORE_DIR
#   RECORD_FROM names what was recorded in the manifest's head
set -eu
bin_dir=$1
lib_dir=$2
work=$3
store_dir=$4
here=$(cd "$(dirname "$0")" && pwd)
golden=$here/golden
fixtures=$here/fixtures
from=${RECORD_FROM:-the runtime in target/geas-out}
TEXT_KEEP=1000000

fail() {
    echo "[record] $*"
    exit 1
}

command -v xz > /dev/null || fail "xz is needed to write the fixtures"
rm -rf "$work"
mkdir -p "$work/texts" "$work/fixtures"
export BYTES_RECORD="$work/manifest.raw"
export BYTES_TEXTS="$work/texts"
export BYTES_FIXTURES_OUT="$work/fixtures"
: > "$BYTES_RECORD"

"$here/diff_bytes.sh" "$bin_dir" "$lib_dir" "$work/diff" "$store_dir/diff" plain ||
    fail "the differential sections"
"$here/cross_bytes.sh" "$bin_dir/cross_flow" "$lib_dir" "$store_dir/cross" ||
    fail "the cross runs"

# One digest a name: a text run twice must print the same bytes
sort -u "$BYTES_RECORD" > "$work/manifest.lines"
twice=$(awk '{print $1}' "$work/manifest.lines" | uniq -d)
[ -z "$twice" ] || fail "printed two different texts: $twice"

mkdir -p "$golden"
{
    echo "# The bytes the engine gates hold the runtime to, recorded by"
    echo "# tests/engine/record.sh from $from: one text a line, its"
    echo "# name, its line count, and its sha256"
    cat "$work/manifest.lines"
} > "$golden/manifest"

rm -rf "$golden/text" "$fixtures"
mkdir -p "$golden/text" "$fixtures"
for text in "$work"/texts/*.txt; do
    [ "$(wc -c < "$text")" -le $TEXT_KEEP ] || continue
    xz -9e -c "$text" > "$golden/text/$(basename "$text").xz"
done
for store in "$work"/fixtures/*.db; do
    xz -9e -c "$store" > "$fixtures/$(basename "$store").xz"
done

nm -D --defined-only "$lib_dir/libgeasrt.so.0" | awk '{print $3}' |
    grep -E '^(geas_|sqlite3_)' | LC_ALL=C sort > "$golden/exports.txt"

echo "[record] $(grep -vc '^#' "$golden/manifest") texts," \
    "$(ls "$golden/text" | wc -l) kept whole, $(ls "$fixtures" | wc -l) fixture stores," \
    "$(grep -c '^geas_' "$golden/exports.txt") geas and $(grep -c '^sqlite3_' "$golden/exports.txt")" \
    "sqlite3 exports, from $from"
