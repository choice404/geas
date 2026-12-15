"""The GEAS_RUNTIME_LIB seam: a Runtime opens the library the variable names
in place of the path its caller passed, and the bridge's default follows it.

    python3 tests/engine/runtime_lib.py EXPECTED_LIB MODULE

EXPECTED_LIB is the library the process must have mapped, MODULE a compiled
module to load through it, so the module's own libgeasrt.so.0 dependency is
seen binding to that same mapped copy."""

import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "interop" / "python"))
sys.path.insert(0, str(ROOT / "interop" / "grpc"))

from geas import Runtime  # noqa: E402


def mapped_runtimes() -> set[str]:
    """Every libgeasrt the process has mapped, by its real path."""
    found = set()
    with open("/proc/self/maps") as maps:
        for line in maps:
            path = line.split()[-1]
            if "libgeasrt" in path:
                found.add(os.path.realpath(path))
    return found


def main() -> int:
    expected = os.path.realpath(sys.argv[1])
    module = sys.argv[2]
    with Runtime(ROOT / "target" / "geas-out" / "libgeasrt.so", max_threads=1) as rt:
        rt.load(module)
        nnames = rt.iname_count()
        mapped = mapped_runtimes()
    if mapped != {expected}:
        print(f"[runtime-lib] mapped {sorted(mapped)}, wanted {expected}")
        return 1
    if nnames == 0:
        print("[runtime-lib] the module registered nothing")
        return 1
    if not bridge_default_ok():
        return 1
    print(f"[runtime-lib] ok: {os.path.relpath(expected, ROOT)} with {nnames} iname entries")
    return 0


def bridge_default_ok() -> bool:
    """The bridge's default runtime follows the variable; the bridge needs
    grpcio, so a Python without it skips this half"""
    try:
        from bridge.cli import DEFAULT_RUNTIME
    except ImportError:
        print("[runtime-lib] no grpcio here, bridge default not checked")
        return True
    want = os.environ.get("GEAS_RUNTIME_LIB") or str(ROOT / "target" / "geas-out" / "libgeasrt.so")
    if str(DEFAULT_RUNTIME) == want:
        return True
    print(f"[runtime-lib] bridge default {DEFAULT_RUNTIME}, wanted {want}")
    return False


if __name__ == "__main__":
    sys.exit(main())
