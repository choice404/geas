"""drain_client.py: the rolling deploy, end to end. This client stands the
bridge servers up itself, so it can send the signal and read the exit code
the drain ends with.

  --handover   server A holds sessions in every state a drain meets, an
               idle host driven one, one with a body running, one inside
               a retry wait, one inside a remedy pass, an engine driven
               one resting at its wait and one still running its first
               step. SIGTERM reaches A while they stand there; new calls
               are UNAVAILABLE, A hands every session over and exits 0,
               and replicas B and C, on the same park store, race one
               Resume per token, exactly one winning, and finish each
               session on the latches A set, the event log reading
               RELEASED on A before RESUMED on the winner, and no remedy
               run anywhere on the way
  --incomplete a body that outlasts the drain limit: A exits nonzero, the
               idle session beside it is handed over all the same, a retry
               wait still under way at the limit is cut and handed over
               with its pledge pending, and the stuck one is neither
               handed over nor broken
  --unparked   a server with no park store breaks its sessions on SIGTERM
               and runs their remedies, the way stopping one always did
  --break-past-limit
               a Break a client sent whose remedy pass is still running
               when the drain begins, three times over: a pass that ends
               inside --remedy-drain-ms lets A exit 0 and hands the broken
               session over with the row its break wrote, read Broken on
               B, a pass resting in a retry delay at that limit is parked
               and finished on B with A exiting 3, and a pass inside a
               remedy body at that limit leaves A exiting 3 with the row
               written before that body, which B finishes; the sessions
               beside each are handed over and finish on B
  --requirements-broke
               a session its own requirements broke before the drain: A
               hands it over with the row its release wrote, which reads
               Broken, so its stream ends broken and handed over, and
               followed onto B it reads Broken with no remedy run again,
               while the session beside it ends handed over and fulfills
               on B

Every server listens on a port the gate passes in and parks into a park
store in the scratch directory the gate made, so copies of the gate run
side by side. Exit status 0 means every check held.
"""

import argparse
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "target" / "grpc-gen"))

from clientkit import Tally, channel_ready  # noqa: E402

TALLY = Tally("drain_client")
OUT = ROOT / "target" / "geas-out"
SERVER = ROOT / "interop" / "grpc" / "bridge_server.py"
HANDLER_DIR = ROOT / "interop" / "grpc" / "handlers"

# The modules a server loads unless its walk names its own
DRAIN_MODULES = ("drain", "drain_course")

# How long a server may take to exit once it was signalled
EXIT_WAIT_S = 30.0


class Server:
    """One bridge server process over the two drain contracts, or over
    the modules and the handlers file its walk names."""

    def __init__(self, name, port, scratch, park=True, drain_ms=6000,
                 modules=DRAIN_MODULES, handlers="drain.py", remedy_drain_ms=None):
        self.name = name
        self.port = port
        self.log_path = Path(scratch) / f"server_{name}.log"
        command = [sys.executable, str(SERVER), "--port", str(port),
                   "--handlers", str(HANDLER_DIR / handlers),
                   "--drain-ms", str(drain_ms),
                   "--event-log", str(Path(scratch) / "events.jsonl")]
        for module in modules:
            command += ["--module", str(OUT / f"lib{module}.geas.so")]
        if park:
            command += ["--park-dsn", str(Path(scratch) / "park.db")]
        if remedy_drain_ms is not None:
            command += ["--remedy-drain-ms", str(remedy_drain_ms)]
        self._log = open(self.log_path, "w", encoding="utf-8")
        self.process = subprocess.Popen(command, stdout=self._log,
                                        stderr=subprocess.STDOUT)
        self.channel = channel_ready(port, TALLY)

    def terminate(self, signum=signal.SIGTERM):
        self.process.send_signal(signum)

    def wait_exit(self):
        """The exit code once the process left, None when it hung."""
        try:
            return self.process.wait(EXIT_WAIT_S)
        except subprocess.TimeoutExpired:
            TALLY.check(False, f"server {self.name} did not exit in {EXIT_WAIT_S}s")
            self.process.kill()
            self.process.wait()
            return None

    def close(self):
        if self.channel is not None:
            self.channel.close()
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        self._log.close()


def parse_args():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ports", required=True, metavar="A,B,C",
                    help="the three ports the servers listen on")
    ap.add_argument("--scratch", required=True, metavar="DIR",
                    help="a fresh directory for the park store, ledgers, logs")
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--handover", action="store_true")
    mode.add_argument("--incomplete", action="store_true")
    mode.add_argument("--unparked", action="store_true")
    mode.add_argument("--break-past-limit", action="store_true")
    mode.add_argument("--requirements-broke", action="store_true")
    args = ap.parse_args()
    ports = [int(p) for p in args.ports.split(",")]
    if len(ports) != 3:
        ap.error("--ports takes three ports")
    return args, ports


def main():
    args, ports = parse_args()
    import walk_drain
    import walk_drain_break
    import walk_drain_requirements
    started = time.monotonic()
    if args.break_past_limit:
        walk_drain_break.break_past_limit(Server, ports, args.scratch, TALLY)
    elif args.requirements_broke:
        walk_drain_requirements.requirements_broke(Server, ports, args.scratch, TALLY)
    elif args.handover:
        walk_drain.handover(Server, ports, args.scratch, TALLY)
    elif args.incomplete:
        walk_drain.incomplete(Server, ports, args.scratch, TALLY)
    else:
        walk_drain.unparked(Server, ports, args.scratch, TALLY)
    elapsed = time.monotonic() - started
    if TALLY.failures:
        print(f"[drain_client] {TALLY.failures} checks failed", file=sys.stderr)
        return 1
    print(f"[drain_client] ok in {elapsed:.1f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
