"""The bodies behind DrainBreak, the contract the drain walk breaks while
its server is asked to stop.

open and seal answer at once and slow sleeps for as long as it is told.
undo, the remedy for open, keeps its pass running until the walk writes the
release file beside the instance's ledger, the way a compensation that
waits on another system behaves, so a Break is still inside its remedy pass
when a drain reaches its limit. A remedy reads the cancel flag as 0 on its
own pass, so nothing but the release file ends it, and an undo no release
ever reaches gives up after HOLD_LIMIT_S with Err(TimedOut), so a walk that
ends wrong fails instead of hanging. Under the mode vow "retry" undo
answers at once instead, and unseal, the remedy for seal, answers
Err(TimedOut) on every attempt, so the pass rests in unseal's retry delay
with undo still owed. undo, unseal, and slow each first append a line
naming themselves to the marks file beside the ledger, one line per run,
and undo writes one line to the ledger itself once it ends.

  bridge_server.py --module target/geas-out/libdrain_break.geas.so \\
      --handlers interop/grpc/handlers/drain_break.py
"""

import logging
import os
import time

from geas import Err, Ok, Variant

log = logging.getLogger("bridge_server")

TIMED_OUT = 1

# How long undo waits for the walk's release file before it gives up
HOLD_LIMIT_S = 30.0
POLL_S = 0.01


def _append(path, line):
    with open(path, "a", encoding="utf-8") as out:
        out.write(line + "\n")


def _mark(inst, what):
    """Appends one line to the marks file beside the instance's ledger, the
    walk's proof that a body has begun"""
    path = inst.vow("ledger")
    if path:
        _append(path + ".marks", what)


def open_(inst, args):
    return Ok(f"opened {args[0]}")


def slow(inst, args):
    _mark(inst, "slow")
    time.sleep(args[0] / 1000.0)
    return Ok(args[0])


def seal(inst, args):
    return Ok(f"sealed {args[0]}")


def undo(inst, args):
    """Holds the remedy pass open until the release file appears, or under
    the retry mode ends at once."""
    ledger = inst.vow("ledger")
    _mark(inst, "undo")
    log.info("undo began for %s", args[0])
    if inst.vow("mode") == "retry":
        _append(ledger, f"undo {args[0]}")
        log.info("undo ran for %s", args[0])
        return Ok(None)
    deadline = time.monotonic() + HOLD_LIMIT_S
    while not (ledger and os.path.exists(ledger + ".release")):
        if time.monotonic() > deadline:
            log.error("undo saw no release in %.0fs", HOLD_LIMIT_S)
            return Err(Variant(TIMED_OUT))
        time.sleep(POLL_S)
    _append(ledger, f"undo {args[0]}")
    log.info("undo ran for %s", args[0])
    return Ok(None)


def unseal(inst, args):
    """Answers TimedOut, so the pass waits out unseal's retry delay."""
    _mark(inst, "unseal")
    log.info("unseal began for %s and answers TimedOut", args[0])
    return Err(Variant(TIMED_OUT))


HANDLERS = {
    "DrainBreak.open": open_,
    "DrainBreak.slow": slow,
    "DrainBreak.seal": seal,
    "DrainBreak.undo": undo,
    "DrainBreak.unseal": unseal,
}
