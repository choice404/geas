"""handover_client.py: the rolling deploy as a Go, a Node, or a Python
client lives it. This driver stands three bridge servers up on one park
store, the way drain_client.py does, and runs the client's handover walk
against them.

The client first reads a session it closed itself end closed and a token
no server issued answer NOT_FOUND, then holds a session on server C and
says so on a line of its own; the driver kills C with SIGKILL and the
client reads that session's end failed. The client then holds a host
driven Drain session, an engine driven DrainCourse session, and a Drain
session it broke with Break on server A and says so on a line of its own,
naming the three park tokens. The driver reads that line, sends A
SIGTERM, and reads A's exit code, 0 once every session is handed over.
The client meanwhile reads the first two ends handed over and the broken
one broken with the row its break wrote handed over, follows each token
onto server B through the session's follow call, carries the first two to
Fulfilled there, and reads the broken one Broken. The driver then demands
the client exited 0, the shared event log reading RELEASED on A before
RESUMED on B for the first two tokens and only RESUMED on B for the broken
one, the broken session's remedy run once, on A, and no other remedy run,
and B draining empty.

  --go BIN         the built Go client, run with -walk handover
  --node SCRIPT    the Node client's client.mjs, run with --walk handover
  --python SCRIPT  the Python client, walk_handover.py

The servers listen on ports the gate passes in and park into the scratch
directory the gate made, so copies of the gate run side by side. Exit
status 0 means every check held.
"""

import argparse
import queue
import signal
import subprocess
import sys
import threading
import time
from pathlib import Path

import drain_client
from clientkit import Tally
from walk_drain import ledger_lines, read_events

TALLY = Tally("handover_client")

# The servers count their readiness on this driver's tally
drain_client.TALLY = TALLY

# How long the client has to hold its sessions, and then to finish
CLIENT_WAIT_S = 60.0

# The words the client's lines carry once it holds the session on C, and
# once it holds the three sessions on A
DOOMED = "doomed"
HOLDING = "holding"

# The sessions the client holds on A, in the order its line names them
HELD = ("host", "engine", "broken")


class Client:
    """The walk's client process, its stdout read line by line on a thread
    of its own so the driver waits on a line with a deadline."""

    def __init__(self, command):
        self._lines = queue.Queue()
        self.process = subprocess.Popen(command, stdout=subprocess.PIPE, text=True)
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.process.stdout:
            print(line, end="", flush=True)
            self._lines.put(line)
        self._lines.put(None)

    def wait_line(self, word):
        """The words after word on the client's next line that carries it,
        None when the client ended or the wait ran out before it said so."""
        deadline = time.monotonic() + CLIENT_WAIT_S
        while True:
            try:
                line = self._lines.get(timeout=max(0.0, deadline - time.monotonic()))
            except queue.Empty:
                return None
            if line is None:
                return None
            words = line.split()
            if word in words:
                return words[words.index(word) + 1:]

    def wait_exit(self):
        """The exit code once the client left, None when it hung."""
        try:
            return self.process.wait(CLIENT_WAIT_S)
        except subprocess.TimeoutExpired:
            return None

    def close(self):
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()


def client_command(args, ports):
    addr, peer, doomed = (f"127.0.0.1:{port}" for port in ports)
    if args.go:
        return [args.go, "-addr", addr, "-peer", peer, "-doomed", doomed,
                "-scratch", args.scratch, "-walk", "handover"]
    if args.python:
        return [sys.executable, args.python, "--addr", str(ports[0]), "--peer", str(ports[1]),
                "--doomed", str(ports[2]), "--scratch", args.scratch]
    return ["node", args.node, "--addr", addr, "--peer", peer, "--doomed", doomed,
            "--scratch", args.scratch, "--walk", "handover"]


def _indexes(events, token, kind, pid):
    return [i for i, e in enumerate(events) if e["token"] == token and
            e["kind"] == kind and e["pid"] == pid]


def check_event_order(scratch, tokens, a, b):
    """RELEASED on A before RESUMED on B for the sessions A released, and
    for the broken one, whose break wrote its row, RESUMED on B alone."""
    events = read_events(scratch)
    for name, token in zip(HELD, tokens):
        released = _indexes(events, token, "RELEASED", a.process.pid)
        resumed = _indexes(events, token, "RESUMED", b.process.pid)
        want = 0 if name == "broken" else 1
        TALLY.check(len(released) == want,
                    f"{name} {token} released {want} times on a, {len(released)} times")
        TALLY.check(len(resumed) == 1, f"{name} {token} resumed once on b, {len(resumed)} times")
        if released and resumed:
            TALLY.check(released[0] < resumed[0], f"{name} {token} released before it resumed")


def check_remedies(scratch):
    """A hand over runs no remedy, so every ledger the client named is empty
    but the broken session's, whose Break ran its remedy once, on A."""
    for ledger in sorted(Path(scratch).glob("ledger_*.txt")):
        lines = ledger_lines(ledger)
        want = 1 if ledger.name == "ledger_broken.txt" else 0
        TALLY.check(len(lines) == want,
                    f"{ledger.name} holds {len(lines)} remedy runs, expected {want}")


def kill_doomed(c, client):
    """Kills server C once the client holds its session there."""
    token = client.wait_line(DOOMED)
    TALLY.check(token is not None and len(token) == 1,
                f"the client held its session on server c, said {token}")
    if token is None:
        return False
    c.terminate(signal.SIGKILL)
    c.wait_exit()
    return True


def walk(args, a, b, c, client):
    if not kill_doomed(c, client):
        return
    tokens = client.wait_line(HOLDING)
    TALLY.check(tokens is not None and len(tokens) == len(HELD),
                f"the client held its three sessions on server a, said {tokens}")
    if tokens is None or len(tokens) != len(HELD):
        return
    a.terminate()
    code = a.wait_exit()
    TALLY.check(code == 0, f"server a exits 0 once every session is handed over, got {code}")
    code = client.wait_exit()
    TALLY.check(code == 0, f"the client followed its sessions and exited 0, got {code}")
    check_event_order(args.scratch, tokens, a, b)
    check_remedies(args.scratch)
    b.terminate()
    code = b.wait_exit()
    TALLY.check(code == 0, f"server b drains and exits 0, got {code}")


def parse_args():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ports", required=True, metavar="A,B,C",
                    help="the three ports the servers listen on, C the one killed")
    ap.add_argument("--scratch", required=True, metavar="DIR",
                    help="a fresh directory for the park store, ledgers, logs")
    client = ap.add_mutually_exclusive_group(required=True)
    client.add_argument("--go", metavar="BIN")
    client.add_argument("--node", metavar="SCRIPT")
    client.add_argument("--python", metavar="SCRIPT")
    args = ap.parse_args()
    ports = [int(p) for p in args.ports.split(",")]
    if len(ports) != 3:
        ap.error("--ports takes three ports")
    return args, ports


def main():
    args, ports = parse_args()
    started = time.monotonic()
    servers = [drain_client.Server(name, port, args.scratch) for name, port in zip("abc", ports)]
    client = None
    try:
        if all(s.channel is not None for s in servers):
            client = Client(client_command(args, ports))
            walk(args, *servers, client)
    finally:
        if client is not None:
            client.close()
        for s in servers:
            s.close()
    elapsed = time.monotonic() - started
    if TALLY.failures:
        print(f"[handover_client] {TALLY.failures} checks failed", file=sys.stderr)
        return 1
    print(f"[handover_client] ok in {elapsed:.1f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
