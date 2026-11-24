"""drain.py: what the server does between SIGTERM and its exit, so a
rolling deploy hands every live session over instead of ending it.

SIGTERM and SIGINT both start the drain. From that moment every new rpc,
a Session, a Resume, a pledge, a signal, a read, a Break, is answered with
UNAVAILABLE and a message that says to try another replica, while the
calls already admitted run on. The ticker keeps running, so a deadline
still falls due while the drain waits.

Then every live session ends at once, each on its own thread, the way a
dropped stream ends except for what the ending does, which lifecycle.py
decides: with a park store the session waits up to --drain-ms for its
calls in flight and a running course step, then is parked and released
for another server to claim under its park token, and without one it is
broken, as stopping a server without a store always did. A session still
busy at the limit is released all the same, which asks a body that polls
the cancel flag to return, and is given HANDOVER_GRACE_S more for its body
to finish before the server stops waiting on it.

A session a client broke with Break carries the row its break wrote under
the park token, so it is handed over Broken, and the next server's Resume
reads its outcomes. A Break still running the remedy pass the break
started is a compensation under way, so with a park store it gets
--remedy-drain-ms, counted from the same start as the drain's limit and on
its own, for the pass to finish, and a pass that finishes is handed over
with its row like any broken session. A pass still running at that limit
is parked where it stands when it rests in a retry delay, the one place a
pass gives its instance's lock up, so the next server that resumes the
token runs the remedies still owed, the one waiting to retry among them
from its first attempt; a pass inside a remedy body holds the lock, and
its last row is the one the autopark wrote before that body ran, so the
next server runs that remedy again. Either way the session was not handed
over.

The exit code says how it went: 0 when every session was handed over or
had already ended, DRAIN_INCOMPLETE when one was not, which is logged with
the reason and never broken, so its remedies stay owed rather than run on
a deploy. An incomplete drain leaves the process at once, since a body
still running would hold the runtime's shutdown forever.
"""

import logging
import threading
import time

import grpc

log = logging.getLogger("bridge_server")

# How long the drain waits for calls in flight when --drain-ms is not given
DEFAULT_DRAIN_MS = 10000

# How long a Break's remedy pass gets when --remedy-drain-ms is not given
DEFAULT_REMEDY_DRAIN_MS = 60000

# How long a release past the limit has to finish before the drain gives up
HANDOVER_GRACE_S = 2.0

# How much longer the tally waits than an ending does, so an ending that
# gives up says why itself
TALLY_MARGIN_S = 1.0

# The exit code of a drain that left a session not handed over
DRAIN_INCOMPLETE = 3

REFUSAL = ("the server is draining for a restart, call another replica; a "
           "session it held resumes there under its park token")


class DrainState:
    """Whether the server drains, and the clock the drain runs against."""

    def __init__(self, drain_ms, remedy_drain_ms=DEFAULT_REMEDY_DRAIN_MS):
        self.drain_ms = drain_ms
        self.remedy_drain_ms = remedy_drain_ms
        self._started = threading.Event()
        self._deadline = 0.0
        self._remedy_deadline = 0.0

    @property
    def is_draining(self):
        return self._started.is_set()

    def begin(self):
        now = time.monotonic()
        self._deadline = now + self.drain_ms / 1000.0
        self._remedy_deadline = now + self.remedy_drain_ms / 1000.0
        self._started.set()

    def remaining(self):
        """Seconds left before the limit, never below zero."""
        return max(0.0, self._deadline - time.monotonic())

    def remedy_remaining(self):
        """Seconds left before the remedy pass limit, never below zero."""
        return max(0.0, self._remedy_deadline - time.monotonic())

    def refuse(self, context):
        """Ends a new rpc with UNAVAILABLE while the server drains. Raises,
        like context.abort, and returns when the server is not draining."""
        if self.is_draining:
            context.abort(grpc.StatusCode.UNAVAILABLE, REFUSAL)


def run_drain(state, lifecycle, table):
    """Drains every live session and answers the exit code."""
    state.begin()
    log.info("draining %d live sessions, up to %dms for calls in flight",
             len(table.ids()), state.drain_ms)
    endings = {}
    breaking = set()
    for instance_id in table.ids():
        inst = table.get(instance_id)
        if inst is None:
            continue
        endings[instance_id] = inst
        if inst.gate.is_breaking():
            breaking.add(instance_id)
        threading.Thread(target=lifecycle.end, args=(instance_id, "server draining"),
                         name=f"bridge-drain-{instance_id}", daemon=True).start()
    return _tally(state, endings, breaking)


def _tally(state, endings, breaking):
    """Waits for every ending until its limit and the grace, the remedy
    pass limit for a session whose Break was under way, and logs one line
    per session that was not handed over."""
    incomplete = 0
    for instance_id, inst in endings.items():
        left = state.remaining()
        if instance_id in breaking:
            left = max(left, state.remedy_remaining())
        timeout = left + HANDOVER_GRACE_S + TALLY_MARGIN_S
        if not inst.fate.over.wait(timeout):
            log.error("session %d was not handed over: its ending was still "
                      "waiting on a running body past the limit", instance_id)
            incomplete += 1
            continue
        if not inst.fate.outcome.startswith("failed"):
            continue
        log.error("session %d was not handed over: %s", instance_id,
                  inst.fate.outcome)
        incomplete += 1
    if incomplete:
        log.error("drain incomplete, %d of %d sessions not handed over",
                  incomplete, len(endings))
        return DRAIN_INCOMPLETE
    log.info("drain complete, %d sessions handed over or ended", len(endings))
    return 0
