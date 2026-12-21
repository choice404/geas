#!/bin/sh
# The runtime's shared library, written in C++23, against the C build's: no
# reference to the C++ library or its runtime support, nothing needed past
# libc and the loader, the one soname, and the same exported geas_* and
# sqlite3_* sets.
#
#   tests/engine/check_link.sh C_LIB CXX_LIB WORK_DIR
set -eu
c_lib=$1
cxx_lib=$2
work=$3
fail() {
    echo "[engine-link] $*"
    exit 1
}

# crtbegin's weak __cxa_finalize is in every shared library, the C one too
cxx_refs=$(nm -u "$cxx_lib" | awk '{print $2}' | grep -E '^(_Z|__cxa_|__gxx_)' |
    grep -v '^__cxa_finalize' || true)
[ -z "$cxx_refs" ] || fail "references C++ runtime symbols: $cxx_refs"

needed=$(readelf -d "$cxx_lib" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort | tr '\n' ' ')
for lib in $needed; do
    case $lib in
    libc.so.6 | ld-linux-x86-64.so.2) ;;
    *) fail "needs $lib" ;;
    esac
done

readelf -d "$cxx_lib" | grep -q '(SONAME).*\[libgeasrt\.so\.0\]' || fail "soname is not libgeasrt.so.0"

exported() {
    nm -D --defined-only "$1" | awk '{print $3}' | grep -E '^(geas_|sqlite3_)' | sort
}
mkdir -p "$work"
exported "$c_lib" > "$work/exports.c.txt"
exported "$cxx_lib" > "$work/exports.cxx.txt"
diff "$work/exports.c.txt" "$work/exports.cxx.txt" > "$work/exports.diff" ||
    fail "exports differ: $(cat "$work/exports.diff")"
echo "[engine-link] ok: $(grep -c '^geas_' "$work/exports.cxx.txt") geas and" \
    "$(grep -c '^sqlite3_' "$work/exports.cxx.txt") sqlite3 symbols, needs $needed"
