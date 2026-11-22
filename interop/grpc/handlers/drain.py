"""The bodies behind Drain and DrainCourse, the contracts the drain walk
hands from one bridge server to the next.

slow and prepare sleep for as long as they are told and never read the
cancel flag, the way a host call that cannot be interrupted behaves, so a
drain has to wait them out. flaky answers Busy on the first attempt an
instance makes and lands on the retry. patient answers Busy for a count
below one every time, so its ten second retry wait is still under way at
a drain's limit. fail answers Refused for a count below one. The two
remedies append one line to the ledger file their contract's vow names,
and undo takes a moment over it, so a server can be asked to stop while
its pass runs. slow, prepare, undo, and the Busy answers of flaky and
patient each first append a line naming themselves to the marks file
beside the ledger, so a walk sends its signal once the body it means to
meet is under way rather than after a fixed pause.

  bridge_server.py --module target/geas-out/libdrain.geas.so \\
      --module target/geas-out/libdrain_course.geas.so \\
      --handlers interop/grpc/handlers/drain.py
"""

import logging
import threading
import time

from geas import Err, Ok, Variant

log = logging.getLogger("bridge_server")

BUSY = 0
REFUSED = 1

# How long the remedy for open takes, long enough to stop a server inside it
UNDO_S = 1.5

# The instances whose flaky already answered Busy once
_flaky_seen = set()
_flaky_lock = threading.Lock()


def _ledger(inst, line):
    """Appends one line to the ledger file the instance's vow names; an
    instance signed without one keeps no ledger."""
    path = inst.vow("ledger")
    if not path:
        return
    with open(path, "a", encoding="utf-8") as ledger:
        ledger.write(line + "\n")


def _mark(inst, what):
    """Appends one line to the marks file beside the instance's ledger, the
    walk's proof that a body has begun"""
    path = inst.vow("ledger")
    if not path:
        return
    with open(path + ".marks", "a", encoding="utf-8") as marks:
        marks.write(what + "\n")


def open_(inst, args):
    return Ok(f"opened {args[0]}")


def slow(inst, args):
    _mark(inst, "slow")
    time.sleep(args[0] / 1000.0)
    return Ok(args[0])


def flaky(inst, args):
    with _flaky_lock:
        is_first = inst.address not in _flaky_seen
        _flaky_seen.add(inst.address)
    if is_first:
        _mark(inst, "flaky busy")
        return Err(Variant(BUSY))
    return Ok(args[0])


def patient(inst, args):
    if args[0] < 1:
        _mark(inst, "patient busy")
        return Err(Variant(BUSY))
    return Ok(args[0])


def fail(inst, args):
    if args[0] < 1:
        return Err(Variant(REFUSED))
    return Ok(args[0])


def undo(inst, args):
    _mark(inst, "undo")
    time.sleep(UNDO_S)
    _ledger(inst, f"undo {args[0]}")
    log.info("undo ran for %s", args[0])
    return Ok(None)


def prepare(inst, args):
    _mark(inst, "prepare")
    time.sleep(args[0] / 1000.0)
    return Ok(args[0])


def unprepare(inst, args):
    _ledger(inst, f"unprepare {args[0]}")
    return Ok(None)


HANDLERS = {
    "Drain.open": open_,
    "Drain.slow": slow,
    "Drain.flaky": flaky,
    "Drain.patient": patient,
    "Drain.fail": fail,
    "Drain.undo": undo,
    "DrainCourse.prepare": prepare,
    "DrainCourse.unprepare": unprepare,
}
