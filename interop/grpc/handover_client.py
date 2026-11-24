"""handover_client.py: the rolling deploy as a Go or a Node client lives
it. This driver stands two bridge servers up on one park store, the way
drain_client.py does, and runs the client's handover walk against them.

The client holds a host driven Drain session and an engine driven
DrainCourse session on server A and says so on a line of its own, naming
both park tokens. The driver reads that line, sends A SIGTERM, and reads
A's exit code, 0 once every session is handed over. The client meanwhile
sees both streams end UNAVAILABLE, resumes each token on server B through
the emitted session wrapper's Resume helper, and carries both sessions to
Fulfilled there. The driver then demands the client exited 0, the shared
event log reading RELEASED on A before RESUMED on B once per token, no
remedy run on the way, and B draining empty.

  --go BIN       the built Go client, run with -walk handover
  --node SCRIPT  the Node client's client.mjs, run with --walk handover

Both servers listen on ports the gate passes in and park into the scratch
directory the gate made, so copies of the gate run side by side. Exit
status 0 means every check held.
"""

import argparse
import queue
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

# The word the client's line carries once both sessions are held
HOLDING = "holding"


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

    def wait_holding(self):
        """The two park tokens off the client's holding line, None when the
        client ended or the wait ran out before it said so."""
        deadline = time.monotonic() + CLIENT_WAIT_S
        while True:
            try:
                line = self._lines.get(timeout=max(0.0, deadline - time.monotonic()))
            except queue.Empty:
                return None
            if line is None:
                return None
            words = line.split()
            if HOLDING in words:
                return words[words.index(HOLDING) + 1:]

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
    addr, peer = (f"127.0.0.1:{port}" for port in ports)
    if args.go:
        return [args.go, "-addr", addr, "-peer", peer, "-scratch", args.scratch,
                "-walk", "handover"]
    return ["node", args.node, "--addr", addr, "--peer", peer, "--scratch", args.scratch,
            "--walk", "handover"]


def check_event_order(scratch, tokens, a, b):
    """RELEASED on A before RESUMED on B, once per token."""
    events = read_events(scratch)
    for token in tokens:
        released = [i for i, e in enumerate(events) if e["token"] == token and
                    e["kind"] == "RELEASED" and e["pid"] == a.process.pid]
        resumed = [i for i, e in enumerate(events) if e["token"] == token and
                   e["kind"] == "RESUMED" and e["pid"] == b.process.pid]
        TALLY.check(len(released) == 1, f"{token} released once on a, {len(released)} times")
        TALLY.check(len(resumed) == 1, f"{token} resumed once on b, {len(resumed)} times")
        if released and resumed:
            TALLY.check(released[0] < resumed[0], f"{token} released before it resumed")


def check_no_remedy(scratch):
    """A hand over runs no remedy, so every ledger the client named is empty."""
    for ledger in sorted(Path(scratch).glob("ledger_*.txt")):
        lines = ledger_lines(ledger)
        TALLY.check(not lines, f"{ledger.name} holds {len(lines)} remedy runs, expected none")


def walk(args, a, b, client):
    tokens = client.wait_holding()
    TALLY.check(tokens is not None and len(tokens) == 2,
                f"the client held its two sessions on server a, said {tokens}")
    if tokens is None or len(tokens) != 2:
        return
    a.terminate()
    code = a.wait_exit()
    TALLY.check(code == 0, f"server a exits 0 once every session is handed over, got {code}")
    code = client.wait_exit()
    TALLY.check(code == 0, f"the client followed both sessions and exited 0, got {code}")
    check_event_order(args.scratch, tokens, a, b)
    check_no_remedy(args.scratch)
    b.terminate()
    code = b.wait_exit()
    TALLY.check(code == 0, f"server b drains and exits 0, got {code}")


def parse_args():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ports", required=True, metavar="A,B",
                    help="the two ports the servers listen on")
    ap.add_argument("--scratch", required=True, metavar="DIR",
                    help="a fresh directory for the park store, ledgers, logs")
    client = ap.add_mutually_exclusive_group(required=True)
    client.add_argument("--go", metavar="BIN")
    client.add_argument("--node", metavar="SCRIPT")
    args = ap.parse_args()
    ports = [int(p) for p in args.ports.split(",")]
    if len(ports) != 2:
        ap.error("--ports takes two ports")
    return args, ports


def main():
    args, ports = parse_args()
    started = time.monotonic()
    servers = [drain_client.Server(name, port, args.scratch) for name, port in zip("ab", ports)]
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
