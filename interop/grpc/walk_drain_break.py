"""walk_drain_break.py: the drain walks whose server is asked to stop while
a Break a client sent is still inside its remedy pass.

A remedy pass is a compensation under way, so a draining server gives it
--remedy-drain-ms, counted apart from --drain-ms, to finish. The walk runs
three servers A in turn, each beside its own server B on one park store,
and holds on each A a DrainBreak session a client breaks beside an idle
one, plus one with a body running in the last case:

  finish   undo holds the pass past the drain limit and is let go before
           the remedy limit: the pass ends once, here, A exits 0, and the
           broken session is handed over with the row its break wrote, so
           B resumes it Broken with open fulfilled, refuses its pledges,
           and runs no remedy again
  parked   unseal answers TimedOut, so the pass rests in its retry delay
           at the remedy limit with undo still owed: A parks it under its
           token and exits 3, and B resumes the token and runs unseal, in
           flight when it was parked, again from its first attempt, and
           then undo
  held     undo holds the pass inside its body past the remedy limit: a
           body holds the instance's lock, so A exits 3 with the pass under
           way, and the token names the row written before undo's body ran,
           so B resumes it and runs undo again

The remedies mark the file beside their session's ledger as they begin and
undo writes the ledger line as it ends, so the walk reads both counts, and
it signals A only once the pass and the bodies have marked their start.
"""

import time
from concurrent import futures
from pathlib import Path

import grpc

from clientkit import EndKind, wait_until
from handover import FollowedSession, follow
from walk_drain import ledger_lines, read_events

WAIT_S = 15.0

# The limit every server A drains under, small so the gate stays quick
DRAIN_MS = 1000

# The remedy pass limit of the finish case, far past the release
FINISH_REMEDY_MS = 20000

# The remedy pass limit of the parked and held cases
SHORT_REMEDY_MS = 2000

# The body in flight when the signal lands, over well inside the limit
BODY_MS = 100

# The exit code of a drain that left a session not handed over
DRAIN_INCOMPLETE = 3

MODULES = ("drain_break",)
HANDLERS = "drain_break.py"

# The line A logs once a Break's pass outlasts the drain limit
AT_DRAIN_LIMIT = "is inside the remedy pass of a Break at the drain limit"


class Walk:
    """The stubs and the scratch directory one case shares."""

    def __init__(self, scratch, tally):
        import drain_break_pb2 as pb
        import drain_break_pb2_grpc as pb_grpc
        self.pb, self.pb_grpc = pb, pb_grpc
        self.scratch = Path(scratch)
        self.check = tally.check
        self.expect_code = tally.expect_code
        self.pool = futures.ThreadPoolExecutor(max_workers=4)

    def ledger(self, name):
        return str(self.scratch / f"ledger_{name}.txt")

    def marks(self, name):
        return ledger_lines(self.ledger(name) + ".marks")

    def stub(self, server):
        return self.pb_grpc.DrainBreakStub(server.channel)

    def open_session(self, stub, name, mode="hold"):
        """A DrainBreak session with its own ledger, open latched."""
        request = self.pb.SignRequest(ledger=self.ledger(name), mode=mode)
        session = FollowedSession(stub.Session, request)
        out = stub.Open(self.pb.OpenRequest(instance_id=session.instance_id, note=name))
        self.check(out.WhichOneof("result") == "ok", f"{name} latched open")
        return session

    def partial(self, stub, session):
        return stub.GetPartial(self.pb.PartialRequest(instance_id=session.instance_id))

    def wait_marked(self, name, what):
        """Polls the session's marks file until the body named has begun."""
        is_marked = wait_until(lambda: what in self.marks(name), bool, WAIT_S)
        self.check(is_marked, f"{name} began {what} before the signal")

    def release(self, name):
        """Writes the release file the remedy for name polls for."""
        Path(self.ledger(name) + ".release").write_text("release\n", encoding="utf-8")


def break_past_limit(server_class, ports, scratch, tally):
    for case, remedy_ms in (("finish", FINISH_REMEDY_MS), ("parked", SHORT_REMEDY_MS),
                            ("held", SHORT_REMEDY_MS)):
        case_dir = Path(scratch) / case
        case_dir.mkdir()
        _run_case(server_class, ports, case_dir, tally, case, remedy_ms)


def _run_case(server_class, ports, case_dir, tally, case, remedy_ms):
    """One case over a fresh server A and B in its own directory."""
    w = Walk(case_dir, tally)
    a = server_class("a", ports[0], case_dir, drain_ms=DRAIN_MS, modules=MODULES,
                     handlers=HANDLERS, remedy_drain_ms=remedy_ms)
    b = server_class("b", ports[1], case_dir, modules=MODULES, handlers=HANDLERS)
    try:
        if a.channel is not None and b.channel is not None:
            CASES[case](w, a, b)
    finally:
        # A pass still held, on a server that did not leave, is let go
        w.release("broken")
        a.close()
        b.close()


def _break_held(w, stub, held, mark):
    """Sends the Break on a thread of its own and waits until its pass has
    marked the remedy named."""
    broke = w.pool.submit(stub.Break, w.pb.BreakRequest(
        instance_id=held["broken"].instance_id))
    w.wait_marked("broken", mark)
    return broke


def _stop(w, a, want):
    """Signals A and checks its exit code and that it waited its limit."""
    started = time.monotonic()
    a.terminate()
    code = a.wait_exit()
    took = time.monotonic() - started
    w.check(code == want, f"server a exits {want}, got {code}")
    w.check(took >= DRAIN_MS / 1000.0, f"server a waited out its limit, left in {took:.2f}s")


def _finish_case(w, a, b):
    stub = w.stub(a)
    held = {name: w.open_session(stub, name) for name in ("broken", "idle")}
    broke = _break_held(w, stub, held, "undo")
    a.terminate()
    is_at_limit = wait_until(lambda: AT_DRAIN_LIMIT in a.log_path.read_text("utf-8"),
                             bool, WAIT_S)
    w.check(is_at_limit, "a reports the pass still running at the drain limit")
    w.check(not ledger_lines(w.ledger("broken")), "the pass outlasted the drain limit")
    w.release("broken")
    code = a.wait_exit()
    w.check(code == 0, f"server a exits 0 once the pass finished, got {code}")
    out = broke.result(WAIT_S)
    w.check(out is not None, "the Break answers once its pass finished")
    _check_remedy_counts(w, "broken", undo_began=1, undo_ended=1, unseal_began=0)
    winners = {"broken": _resume_broken(w, b, held["broken"])}
    _check_remedy_counts(w, "broken", undo_began=1, undo_ended=1, unseal_began=0)
    winners.update(_finish_beside(w, b, held, ("idle",)))
    _check_log(w, a, missed=0, has=("finished inside the remedy limit",
                                    "its row handed over"))
    _close(w, b, winners)


def _parked_case(w, a, b):
    stub = w.stub(a)
    held = {"broken": w.open_session(stub, "broken", mode="retry"),
            "idle": w.open_session(stub, "idle")}
    sealed = stub.Seal(w.pb.SealRequest(instance_id=held["broken"].instance_id, note="broken"))
    w.check(sealed.WhichOneof("result") == "ok", "broken latched seal")
    broke = _break_held(w, stub, held, "unseal")
    _stop(w, a, DRAIN_INCOMPLETE)
    w.expect_code(lambda: broke.result(WAIT_S), grpc.StatusCode.UNAVAILABLE,
                  "the Break whose pass was parked as its server left")
    _check_remedy_counts(w, "broken", undo_began=0, undo_ended=0, unseal_began=1)
    end = held["broken"].wait_end(WAIT_S)
    w.check(not held["broken"].is_handed_over, "the parked pass was not reported handed over")
    w.check(end is not None and end.kind == EndKind.FAILED,
            f"the parked pass's stream ended failed, got {end}")
    resumed = FollowedSession(w.stub(b).Resume, w.pb.ResumeRequest(
        park_token=held["broken"].park_token))
    p = wait_until(lambda: w.partial(w.stub(b), resumed),
                   lambda p: p.state == w.pb.BROKEN, WAIT_S)
    w.check(p.state == w.pb.BROKEN, "the parked pass ends Broken on b")
    # unseal was waiting to retry when the row was written, so it is owed
    # on b and runs again, and its run there finishes it
    _check_remedy_counts(w, "broken", undo_began=1, undo_ended=1, unseal_began=2)
    winners = _finish_beside(w, b, held, ("idle",))
    winners["broken"] = resumed
    # The PARKED of a park inside a pass reaches the hook when the pass lets
    # its instance go, which a server leaving mid pass never sees
    kinds = _kinds(read_events(w.scratch), held["broken"].park_token)
    w.check(kinds.count("RESUMED") == 1 and kinds.count("RELEASED") == 0,
            f"the pass resumed once on b and was never released, read {kinds}")
    _check_log(w, a, missed=1, has=("parked inside a retry delay",))
    _close(w, b, winners)


def _held_case(w, a, b):
    stub = w.stub(a)
    held = {name: w.open_session(stub, name) for name in ("broken", "idle", "body")}
    broke = _break_held(w, stub, held, "undo")
    body = w.pool.submit(stub.Slow, w.pb.SlowRequest(
        instance_id=held["body"].instance_id, ms=BODY_MS))
    w.wait_marked("body", "slow")
    _stop(w, a, DRAIN_INCOMPLETE)
    _check_remedy_counts(w, "broken", undo_began=1, undo_ended=0, unseal_began=0)
    w.release("broken")
    w.expect_code(lambda: broke.result(WAIT_S), grpc.StatusCode.UNAVAILABLE,
                  "the Break whose pass was running when its server left")
    end = held["broken"].wait_end(WAIT_S)
    w.check(not held["broken"].is_handed_over, "the held pass was not reported handed over")
    w.check(end is not None and end.kind == EndKind.FAILED,
            f"the held pass's stream ended failed, got {end}")
    _check_remedy_counts(w, "broken", undo_began=1, undo_ended=0, unseal_began=0)
    out = body.result(WAIT_S)
    w.check(out.WhichOneof("result") == "ok" and out.ok == BODY_MS,
            "the running body finished on the draining server")
    # The row written before undo's body ran records undo running, so b
    # owes it and runs it again, the release already in place
    resumed = FollowedSession(w.stub(b).Resume, w.pb.ResumeRequest(
        park_token=held["broken"].park_token))
    p = wait_until(lambda: w.partial(w.stub(b), resumed),
                   lambda p: p.state == w.pb.BROKEN, WAIT_S)
    w.check(p.state == w.pb.BROKEN, "the held pass ends Broken on b")
    _check_remedy_counts(w, "broken", undo_began=2, undo_ended=1, unseal_began=0)
    winners = _finish_beside(w, b, held, ("idle", "body"))
    winners["broken"] = resumed
    _check_log(w, a, missed=1, has=("records that remedy running",))
    _close(w, b, winners)


CASES = {"finish": _finish_case, "parked": _parked_case, "held": _held_case}


def _check_remedy_counts(w, name, undo_began, undo_ended, unseal_began):
    """The remedy passes the marks and the ledger of a session record."""
    marks = w.marks(name)
    ended = ledger_lines(w.ledger(name))
    w.check(marks.count("undo") == undo_began,
            f"undo began {undo_began} times, began {marks.count('undo')}")
    w.check(len(ended) == undo_ended, f"undo ended {undo_ended} times, ended {len(ended)}")
    w.check(marks.count("unseal") == unseal_began,
            f"unseal began {unseal_began} times, began {marks.count('unseal')}")


def _resume_broken(w, b, session):
    """A session handed over with the row its break wrote resumes on B
    Broken, with what A latched, and refuses a pledge the way a broken
    instance does. Its token was never released, only resumed once."""
    stub = w.stub(b)
    end = session.wait_end(WAIT_S)
    w.check(end is not None and end.kind == EndKind.BROKEN and end.handed_over
            and end.park_token == session.park_token,
            f"the broken session ended broken with its row handed over, got {end}")
    resumed = follow(session, stub.Resume, w.pb.ResumeRequest, WAIT_S)
    p = w.partial(stub, resumed)
    w.check(p.state == w.pb.BROKEN, "the broken session resumes Broken on b")
    w.check("open" in p.fulfilled, "with open fulfilled as a latched")
    w.expect_code(lambda: stub.Seal(w.pb.SealRequest(instance_id=resumed.instance_id,
                                                     note="late")),
                  grpc.StatusCode.FAILED_PRECONDITION, "a pledge on the broken session")
    kinds = [k for k in _kinds(read_events(w.scratch), session.park_token)
             if k in ("RELEASED", "RESUMED")]
    w.check(kinds == ["RESUMED"], f"the broken session resumed once, read {kinds}")
    return resumed


def _finish_beside(w, b, held, names):
    """The sessions beside the Break are handed over, resume on B with what
    A latched, and fulfill there with no remedy run."""
    stub, winners = w.stub(b), {}
    for name in names:
        resumed = follow(held[name], stub.Resume, w.pb.ResumeRequest, WAIT_S)
        w.check(held[name].end.kind == EndKind.HANDED_OVER,
                f"{name} ended handed over, got {held[name].end}")
        winners[name] = resumed
        w.check("open" in w.partial(stub, resumed).fulfilled,
                f"{name} resumed on b with open fulfilled")
        if "slow" not in w.partial(stub, resumed).fulfilled:
            landed = stub.Slow(w.pb.SlowRequest(instance_id=resumed.instance_id, ms=1))
            w.check(landed.WhichOneof("result") == "ok", f"{name} slow lands on b")
        w.check(w.partial(stub, resumed).state == w.pb.FULFILLED, f"{name} fulfills on b")
        w.check(not ledger_lines(w.ledger(name)) and not w.marks(name).count("undo"),
                f"{name} ran no remedy on the way")
        _check_order(w, held[name].park_token, name)
    return winners


def _kinds(events, token):
    return [e["kind"] for e in events if e["token"] == token]


def _check_order(w, token, name):
    """RELEASED on A before RESUMED on B, once each."""
    kinds = [k for k in _kinds(read_events(w.scratch), token) if k in ("RELEASED", "RESUMED")]
    w.check(kinds == ["RELEASED", "RESUMED"], f"{name} released before it resumed, read {kinds}")


def _check_log(w, a, missed, has):
    """A's log counts the sessions not handed over, carries the outcome of
    the Break's session, and breaks nothing a second time."""
    lines = a.log_path.read_text(encoding="utf-8").splitlines()
    missing = [line for line in lines if "was not handed over" in line]
    w.check(len(missing) == missed, f"a logs {missed} sessions not handed over: {missing}")
    for text in has:
        w.check(any(text in line for line in lines), f"a's log reads '{text}'")
    for word in ("broken and dropped", "break answered"):
        w.check(not any(word in line for line in lines), f"a's log has no '{word}'")


def _close(w, b, winners):
    for session in winners.values():
        session.close()
    b.terminate()
    w.check(b.wait_exit() == 0, "server b drains and exits 0")
