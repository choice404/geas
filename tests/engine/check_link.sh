#!/bin/sh
# The runtime's shared library, written in C++23, held to the link a C
# library has: no reference to the C++ library or its runtime support,
# nothing needed past libc and the loader, the one soname, and exactly the
# exported geas_* and sqlite3_* names of golden/exports.txt, recorded from
# the C build of 1.21.0.
#
#   tests/engine/check_link.sh EXPORTS LIB WORK_DIR
set -eu
exports=$1
lib=$2
work=$3
fail() {
    echo "[engine-link] $*"
    exit 1
}

# crtbegin's weak __cxa_finalize is in every shared library, a C one too
cxx_refs=$(nm -u "$lib" | awk '{print $2}' | grep -E '^(_Z|__cxa_|__gxx_)' |
    grep -v '^__cxa_finalize' || true)
[ -z "$cxx_refs" ] || fail "references C++ runtime symbols: $cxx_refs"

needed=$(readelf -d "$lib" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort | tr '\n' ' ')
for need in $needed; do
    case $need in
    libc.so.6 | ld-linux-x86-64.so.2) ;;
    *) fail "needs $need" ;;
    esac
done

readelf -d "$lib" | grep -q '(SONAME).*\[libgeasrt\.so\.0\]' || fail "soname is not libgeasrt.so.0"

mkdir -p "$work"
nm -D --defined-only "$lib" | awk '{print $3}' | grep -E '^(geas_|sqlite3_)' | LC_ALL=C sort \
    > "$work/exports.txt"
diff "$exports" "$work/exports.txt" > "$work/exports.diff" ||
    fail "exports differ from $exports: $(cat "$work/exports.diff")"
echo "[engine-link] ok: $(grep -c '^geas_' "$work/exports.txt") geas and" \
    "$(grep -c '^sqlite3_' "$work/exports.txt") sqlite3 symbols, needs $needed"
