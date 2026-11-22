"""watch.py: the server's event hook, what a drain waits on and what an
event log records.

A release that meets a body still running is carried out when that body's
fulfillment ends, so its call answers before the instance is gone. The one
sure word that the instance left this process is the runtime's RELEASED
event, and a drain waits on it: expect hands back an Event the hook sets
when RELEASED reaches that instance.

With --event-log the hook also appends every event to a file as one JSON
line, the session's park token beside the kind, the item, and the
sequence number, so two servers that share a park store can share a log
and the order of a hand off reads straight off it, RELEASED on the server
that let a session go before RESUMED on the one that claimed it. A sign
and a claim emit their first events before the server has filed the
instance, so the thread that signs or claims names the token it works
under first, and the hook reads it off that thread.
"""

import json
import logging
import os
import threading
from contextlib import contextmanager

import geas
from geas import GEAS_EVENT_RELEASED

log = logging.getLogger("bridge_server")

# Every event kind by number, spelled the way the runtime's header does
EVENT_NAMES = {getattr(geas, name): name[len("GEAS_EVENT_"):]
               for name in dir(geas) if name.startswith("GEAS_EVENT_")}


class EventWatch:
    def __init__(self, log_path=None):
        self._lock = threading.Lock()
        self._released = {}
        self._tokens = {}
        self._naming = threading.local()
        self._log_path = log_path
        self._log_lock = threading.Lock()

    def install(self, runtime):
        runtime.on_event(self._on_event)

    @contextmanager
    def naming(self, token):
        """Names the token every event this thread raises belongs to, for a
        sign or a claim whose instance is not filed yet."""
        self._naming.token = token
        try:
            yield
        finally:
            self._naming.token = ""

    def note(self, contract, token):
        """Files the token of a live instance by its handle's address."""
        with self._lock:
            self._tokens[contract.address] = token

    def forget(self, contract):
        """Drops what the watch holds for an instance whose session ended."""
        with self._lock:
            self._tokens.pop(contract.address, None)
            self._released.pop(contract.address, None)

    def expect(self, contract):
        """An Event the hook sets once RELEASED reaches this instance. Taken
        before the release is asked for, so the event cannot slip past."""
        released = threading.Event()
        with self._lock:
            self._released[contract.address] = released
        return released

    def _on_event(self, event):
        address = event.instance.address
        with self._lock:
            token = self._tokens.get(address) or getattr(self._naming, "token", "")
            released = None
            if event.kind == GEAS_EVENT_RELEASED:
                released = self._released.pop(address, None)
                self._tokens.pop(address, None)
        if self._log_path:
            self._write(event, token)
        if released is not None:
            released.set()

    def _write(self, event, token):
        """One JSON line, appended whole so two servers can share the file."""
        line = json.dumps({"pid": os.getpid(), "token": token,
                           "contract": event.contract,
                           "kind": EVENT_NAMES.get(event.kind, str(event.kind)),
                           "item": event.item, "seq": event.seq}) + "\n"
        try:
            with self._log_lock:
                with open(self._log_path, "a", encoding="utf-8") as out:
                    out.write(line)
        except OSError as e:
            log.error("event log write failed: %s", e)
