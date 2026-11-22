"""demo_dispatch.py: first class pledge values from Python. The module
tests/runtime/test_dispatch.c drives in C, built from skeleton/dispatch.geas
by the C++ compiler, loaded here through the geas package with Python
closures bound over the three steps and a Python clock the runtime reads
instead of the wall, so a retry delay is a number this file logs.

Relay signs a Dispatch in its own body, takes its steps off that instance as
pledge values, and hands them to a clause that calls each one through its
value. That call is the call on the instance, so fetch answering Busy once is
tried again on its own retry term, every step latches on the Dispatch, and a
store that stays Busy past its one retry latches Broken there and ends the
walk with Err(Busy), which settle reads back off the Dispatch.

Exit status 0 means every check below held.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

from geas import GEAS_FULFILLED, Ok, Err, Runtime, Variant  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "target" / "geas-out"

# The variant tag of StepError.Busy, its declaration order
BUSY = 0

# The retry delay every step term names
STEP_DELAY_MS = 50

_failures = 0


def check(cond, what):
    global _failures
    if not cond:
        print(f"[demo_dispatch] FAIL: {what}", file=sys.stderr)
        _failures = 1


class Clock:
    """The fake clock: now is a number, and a sleep moves it and is logged."""

    def __init__(self):
        self.ms = 1000
        self.sleeps = []

    def now(self):
        return self.ms

    def sleep(self, ms):
        self.sleeps.append(ms)
        self.ms += ms


class Step:
    """One step: how it moves the job, the Busy answers it still owes, and
    the attempts it saw."""

    def __init__(self, times, add):
        self.times = times
        self.add = add
        self.busy_left = 0
        self.attempts = 0

    def __call__(self, inst, args):
        self.attempts += 1
        if self.busy_left > 0:
            self.busy_left -= 1
            return Err(Variant(BUSY))
        return Ok(args[0] * self.times + self.add)


def dispatch_runtime(clock, steps):
    rt = Runtime(OUT / "libgeasrt.so")
    rt.set_clock(clock.now, clock.sleep)
    rt.load(OUT / "libdispatch.geas.so")
    for name, step in steps.items():
        rt.bind(f"Dispatch.{name}", step)
    rt.freeze()
    return rt


def fresh_steps():
    return {"fetch": Step(1, 1), "shape": Step(2, 0), "store": Step(1, 3)}


def walk_forward():
    clock = Clock()
    steps = fresh_steps()
    steps["fetch"].busy_left = 1
    rt = dispatch_runtime(clock, steps)
    relay = rt.sign("Relay")
    out = relay.fulfill_sync("forward", 5)
    check(out == Ok(15), f"forward answers Ok(15), got {out}")
    check(steps["fetch"].attempts == 2, "fetch ran on its retry term")
    check(clock.sleeps == [STEP_DELAY_MS], f"one retry delay, got {clock.sleeps}")
    check("forward" in relay.partial().fulfilled, "forward latched")
    relay.break_()
    rt.shutdown()


def walk_exhausted():
    clock = Clock()
    steps = fresh_steps()
    steps["store"].busy_left = 5
    rt = dispatch_runtime(clock, steps)
    relay = rt.sign("Relay")
    out = relay.fulfill_sync("forward", 1)
    check(isinstance(out, Err), f"forward answers Err, got {out}")
    check(steps["store"].attempts == 2, "store ran once and once again")
    steps["store"].busy_left = 5
    settled = relay.fulfill_sync("settle", 1)
    check(isinstance(settled, Ok), f"settle answers Ok, got {settled}")
    if isinstance(settled, Ok):
        state, broken = settled.value
        check(state == "stopped", f"the walk stopped, got {state}")
        check(list(broken) == ["store"], f"store latched broken on the Dispatch, got {broken}")
    relay.break_()
    rt.shutdown()


def walk_settle():
    clock = Clock()
    steps = fresh_steps()
    rt = dispatch_runtime(clock, steps)
    relay = rt.sign("Relay")
    out = relay.fulfill_sync("forward", 1)
    check(out == Ok(7), f"forward answers Ok(7), got {out}")
    settled = relay.fulfill_sync("settle", 1)
    check(isinstance(settled, Ok) and settled.value[0] == "landed", f"the walk landed, got {settled}")
    check(relay.state() == GEAS_FULFILLED, "the relay is fulfilled")
    relay.break_()
    rt.shutdown()


def main():
    walk_forward()
    walk_exhausted()
    walk_settle()
    if _failures:
        return 1
    print("[demo_dispatch] ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
