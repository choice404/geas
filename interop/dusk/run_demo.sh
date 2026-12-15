#!/usr/bin/env bash
# Builds the runtime, the compiler, the two saga modules, the host driven
# one and the engine driven one, and the cart module with its composite
# vows, builds the four dusk demos against libgeasrt by its SONAME, the
# fourth a store backend written in dusk that the cart parks into, and
# runs them. Exits 0 with a skip line when dusk is not on
# PATH, so a machine without dusk still passes the gate.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/target/geas-out"

if ! command -v dusk >/dev/null 2>&1; then
    echo "[demo_saga_dusk] dusk not found on PATH, skipping"
    echo "[demo_course_dusk] dusk not found on PATH, skipping"
    echo "[demo_cart_dusk] dusk not found on PATH, skipping"
    echo "[demo_store_dusk] dusk not found on PATH, skipping"
    exit 0
fi

cd "$ROOT"

# make test-dusk builds the runtime and both modules through their own rules
# and sets GEAS_PREBUILT, so the gate never rebuilds a module another gate
# beside it is loading
if [ "${GEAS_PREBUILT:-0}" != "1" ]; then
    make compiler runtime
    target/bin/geas build skeleton/saga.geas
    target/bin/geas build skeleton/order_course.geas
    target/bin/geas build skeleton/cart.geas
fi

# The link resolves -l:libgeasrt.so.0 through LIBRARY_PATH and the loader
# finds the same file through LD_LIBRARY_PATH. GEAS_LIB_DIR names the
# directory of the engine to link, target/geas-out unless make test-dusk
# sets it, target/geas-out/cxx under ENGINE=cxx
LIB_DIR="${GEAS_LIB_DIR:-$OUT}"
export LIBRARY_PATH="$LIB_DIR${LIBRARY_PATH:+:$LIBRARY_PATH}"
export LD_LIBRARY_PATH="$LIB_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export GEAS_OUT="$OUT"

dusk build interop/dusk/demo_saga.dusk
./target/dusk-out/demo_saga

dusk build interop/dusk/demo_course.dusk
./target/dusk-out/demo_course

dusk build interop/dusk/demo_cart.dusk
./target/dusk-out/demo_cart

dusk build interop/dusk/demo_store.dusk
./target/dusk-out/demo_store
