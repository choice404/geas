"""walk_drain.py: the three drain walks drain_client.py runs, each standing
its own servers up through the Server class it is handed.

Every Drain session signs with a ledger file of its own, which the supplied
remedy for open appends a line to each time it runs, and every DrainCourse
session a ledger for the remedy for prepare, so a walk counts remedy runs
per session by counting lines. The bodies also mark the file beside each
ledger as they begin, and a walk signals a server only once every body it
means the drain to meet has marked its start.
"""

import json
import time
from concurrent import futures
from pathlib import Path

import grpc

from clientkit import EndKind, wait_until
from handover import FollowedSession, follow

WAIT_S = 15.0

# The delay the running course's first step takes, long enough that the
# signal lands inside it once every other call has marked its start
COURSE_STEP_MS = 2500

# The body that outlasts the incomplete walk's drain limit
STUCK_MS = 8000


def _stubs():
    import drain_course_pb2 as cpb
    import drain_course_pb2_grpc as cpb_grpc
    import drain_pb2 as pb
    import drain_pb2_grpc as pb_grpc
    return pb, pb_grpc, cpb, cpb_grpc


def ledger_lines(path):
    if not Path(path).exists():
        return []
    return Path(path).read_text(encoding="utf-8").splitlines()


def wait_marked(w, marks):
    """Polls the marks file of each named session until it carries the line
    asked of it, so every body the signal must meet is under way."""
    for name, what in marks.items():
        path = w.ledger(name) + ".marks"
        is_marked = wait_until(lambda: what in ledger_lines(path), bool, WAIT_S)
        w.check(is_marked, f"{name} began {what} before the signal")


def wait_draining(w, server, session):
    """Polls a read on a live session until the server refuses it
    UNAVAILABLE, the sign its drain has begun."""
    stub = w.drain_stub(server)

    def refused():
        try:
            w.partial(stub, w.pb, session)
        except grpc.RpcError as e:
            return e.code() == grpc.StatusCode.UNAVAILABLE
        return False

    w.check(wait_until(refused, bool, WAIT_S), f"server {server.name} began its drain")


class Walk:
    """The stubs and the scratch directory one walk shares."""

    def __init__(self, scratch, tally):
        self.pb, self.pb_grpc, self.cpb, self.cpb_grpc = _stubs()
        self.scratch = Path(scratch)
        self.tally = tally
        self.check = tally.check
        self.pool = futures.ThreadPoolExecutor(max_workers=8)

    def ledger(self, name):
        return str(self.scratch / f"ledger_{name}.txt")

    def drain_stub(self, server):
        return self.pb_grpc.DrainStub(server.channel)

    def course_stub(self, server):
        return self.cpb_grpc.DrainCourseStub(server.channel)

    def open_drain(self, stub, name):
        """A Drain session with its own ledger, open latched."""
        session = FollowedSession(stub.Session,
                                  self.pb.SignRequest(ledger=self.ledger(name)))
        out = stub.Open(self.pb.OpenRequest(instance_id=session.instance_id, note=name))
        self.check(out.WhichOneof("result") == "ok", f"{name} latched open")
        return session

    def open_course(self, stub, name, prepare_ms):
        """A DrainCourse session with its own ledger and its first step's delay."""
        request = self.cpb.SignRequest(ledger=self.ledger(name), prepare_ms=prepare_ms)
        return FollowedSession(stub.Session, request)

    def course_state(self, stub, session):
        return stub.GetCourse(self.cpb.CourseRequest(instance_id=session.instance_id))

    def partial(self, stub, pb, session):
        return stub.GetPartial(pb.PartialRequest(instance_id=session.instance_id))

    def expect_code(self, fn, code, what):
        self.tally.expect_code(fn, code, what)


# ---- the hand over ----

def handover(server_class, ports, scratch, tally):
    w = Walk(scratch, tally)
    servers = [server_class(name, port, scratch) for name, port in zip("abc", ports)]
    try:
        if any(s.channel is None for s in servers):
            return
        _handover_walk(w, *servers)
    finally:
        for s in servers:
            s.close()


def _handover_walk(w, a, b, c):
    held = _sessions_on_a(w, a)
    calls = _calls_in_flight(w, a, held)
    wait_marked(w, {"body": "slow", "retry": "flaky busy", "pass": "undo", "runs": "prepare"})
    a.terminate()
    wait_draining(w, a, held["idle"])
    _refused_while_draining(w, a, held)
    _calls_answered(w, calls)
    code = a.wait_exit()
    w.check(code == 0, f"server a exits 0 once every session is handed over, got {code}")
    winners = {name: _race(w, name, held[name], b, c) for name in held}
    _finish_on_winners(w, held, winners, b, c)
    _check_event_order(w, a, held, winners)
    _check_no_remedy(w, held)
    _stop_cleanly(w, winners, b, c)


def _sessions_on_a(w, a):
    """Six sessions on A, each in the state the drain will meet it in."""
    stub, cstub = w.drain_stub(a), w.course_stub(a)
    held = {name: w.open_drain(stub, name) for name in ("idle", "body", "retry", "pass")}
    held["waits"] = w.open_course(cstub, "waits", 0)
    course = wait_until(lambda: w.course_state(cstub, held["waits"]),
                        lambda r: r.state == w.cpb.COURSE_WAITING, WAIT_S)
    w.check(course.state == w.cpb.COURSE_WAITING, "the resting course waits for go")
    # The first step's body holds the instance for COURSE_STEP_MS, so the
    # signal lands while it runs
    held["runs"] = w.open_course(cstub, "runs", COURSE_STEP_MS)
    return held


def _calls_in_flight(w, a, held):
    """A body running, a retry waiting, and a remedy pass, all in flight
    when the signal lands."""
    stub, pb = w.drain_stub(a), w.pb
    return {
        "body": w.pool.submit(stub.Slow, pb.SlowRequest(
            instance_id=held["body"].instance_id, ms=COURSE_STEP_MS)),
        "retry": w.pool.submit(stub.Flaky, pb.FlakyRequest(
            instance_id=held["retry"].instance_id, n=7)),
        "pass": w.pool.submit(stub.Fail, pb.FailRequest(
            instance_id=held["pass"].instance_id, n=0)),
    }


def _refused_while_draining(w, a, held):
    stub = w.drain_stub(a)
    w.expect_code(lambda: FollowedSession(stub.Session, w.pb.SignRequest()),
                  grpc.StatusCode.UNAVAILABLE, "a Session on a draining server")
    w.expect_code(lambda: w.partial(stub, w.pb, held["idle"]),
                  grpc.StatusCode.UNAVAILABLE, "a GetPartial on a draining server")


def _calls_answered(w, calls):
    """The calls admitted before the signal finish on A with their answers."""
    body = calls["body"].result(WAIT_S)
    w.check(body.WhichOneof("result") == "ok" and body.ok == COURSE_STEP_MS,
            "the running body finished on the draining server")
    retry = calls["retry"].result(WAIT_S)
    w.check(retry.WhichOneof("result") == "ok" and retry.ok == 7,
            "the retry landed on the draining server")
    failed = calls["pass"].result(WAIT_S)
    w.check(failed.WhichOneof("result") == "err",
            "the refused pledge answered its Err while its pass ran")


def _race(w, name, session, b, c):
    """Waits out the session's stream and resumes its token on B and C at
    once; exactly one claim wins. Answers (server, session) for the winner.
    The session whose pass ran was broken by its own requirements, so its
    released row reads Broken and it ends broken, handed over all the same."""
    code = session.wait_ended(WAIT_S)
    w.check(session.is_handed_over,
            f"{name} stream ended as a hand over, got {code} {session.details!r}")
    kind = EndKind.BROKEN if name == "pass" else EndKind.HANDED_OVER
    w.check(session.end is not None and session.end.kind == kind,
            f"{name} ended {kind.value}, got {session.end}")
    if not session.is_handed_over:
        return None
    stubs = {s: _stub_for(w, name, s) for s in (b, c)}
    tries = {s: w.pool.submit(follow, session, stubs[s].Resume, _resume_request(w, name))
             for s in (b, c)}
    won = []
    for server, attempt in tries.items():
        try:
            won.append((server, attempt.result(WAIT_S)))
        except grpc.RpcError as e:
            w.check(e.code() == grpc.StatusCode.NOT_FOUND,
                    f"{name} losing claim is NOT_FOUND, got {e.code().name}")
    w.check(len(won) == 1, f"{name} has exactly one claimer, got {len(won)}")
    return won[0] if won else None


def _is_course(name):
    return name in ("waits", "runs")


def _stub_for(w, name, server):
    return w.course_stub(server) if _is_course(name) else w.drain_stub(server)


def _resume_request(w, name):
    return w.cpb.ResumeRequest if _is_course(name) else w.pb.ResumeRequest


def _finish_on_winners(w, held, winners, b, c):
    for name, won in winners.items():
        if won is None:
            continue
        server, session = won
        if _is_course(name):
            _finish_course(w, name, w.course_stub(server), session)
        elif name == "pass":
            _check_broken(w, w.drain_stub(server), session)
        else:
            _finish_drain(w, name, w.drain_stub(server), session)


def _finish_drain(w, name, stub, session):
    """The latches A set are there, and the rest lands on the claimer."""
    pb, iid = w.pb, session.instance_id
    expected = {"idle": "open", "body": "slow", "retry": "flaky"}[name]
    p = w.partial(stub, pb, session)
    w.check(expected in p.fulfilled, f"{name} resumed with {expected} fulfilled")
    for call, request in (("Slow", pb.SlowRequest(instance_id=iid, ms=1)),
                          ("Flaky", pb.FlakyRequest(instance_id=iid, n=1)),
                          ("Fail", pb.FailRequest(instance_id=iid, n=1))):
        if call.lower() in p.fulfilled:
            continue
        out = getattr(stub, call)(request)
        w.check(out.WhichOneof("result") == "ok", f"{name} {call} lands after the claim")
    p = w.partial(stub, pb, session)
    w.check(p.state == pb.FULFILLED, f"{name} fulfills on the claimer")


def _check_broken(w, stub, session):
    p = w.partial(stub, w.pb, session)
    w.check(p.state == w.pb.BROKEN, "the session whose pass ran resumes broken")


def _finish_course(w, name, stub, session):
    """The course stands at its wait on the claimer, go finishes it."""
    cpb = w.cpb
    course = wait_until(lambda: w.course_state(stub, session),
                        lambda r: r.state == cpb.COURSE_WAITING, WAIT_S)
    w.check(course.state == cpb.COURSE_WAITING, f"{name} course waits for go after the claim")
    stub.SignalGo(cpb.SignalGoRequest(instance_id=session.instance_id, note="go"))
    course = wait_until(lambda: w.course_state(stub, session),
                        lambda r: r.state == cpb.COURSE_FINISHED, WAIT_S)
    w.check(course.state == cpb.COURSE_FINISHED, f"{name} course finishes on the claimer")
    p = w.partial(stub, cpb, session)
    w.check(p.state == cpb.FULFILLED, f"{name} fulfills on the claimer")


def read_events(scratch):
    path = Path(scratch) / "events.jsonl"
    if not path.exists():
        return []
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()]


def _check_event_order(w, a, held, winners):
    """RELEASED on A before RESUMED on the claimer, once per token."""
    events = read_events(w.scratch)
    for name, won in winners.items():
        if won is None:
            continue
        token = held[name].park_token
        released = [i for i, e in enumerate(events) if e["token"] == token and
                    e["kind"] == "RELEASED" and e["pid"] == a.process.pid]
        resumed = [i for i, e in enumerate(events) if e["token"] == token and
                   e["kind"] == "RESUMED"]
        w.check(len(released) == 1, f"{name} released once on a, {len(released)} times")
        w.check(len(resumed) == 1, f"{name} resumed once, {len(resumed)} times")
        if released and resumed:
            w.check(released[0] < resumed[0], f"{name} released before it resumed")
            w.check(events[resumed[0]]["pid"] == won[0].process.pid,
                    f"{name} resumed on the claimer")


def _check_no_remedy(w, held):
    """No remedy ran for a hand over; the pass that was under way ran its one."""
    for name in held:
        lines = ledger_lines(w.ledger(name))
        expected = 1 if name == "pass" else 0
        w.check(len(lines) == expected,
                f"{name} ran its remedy {len(lines)} times, expected {expected}")


def _stop_cleanly(w, winners, b, c):
    """The claimers park their sessions as they drop, and drain empty."""
    for won in winners.values():
        if won is not None:
            won[1].close()
    for server in (b, c):
        server.terminate()
        code = server.wait_exit()
        w.check(code == 0, f"server {server.name} drains and exits 0, got {code}")


# ---- a drain that cannot finish ----

def incomplete(server_class, ports, scratch, tally):
    w = Walk(scratch, tally)
    a = server_class("a", ports[0], scratch, drain_ms=1000)
    b = server_class("b", ports[1], scratch)
    try:
        if a.channel is not None and b.channel is not None:
            _incomplete_walk(w, a, b)
    finally:
        a.close()
        b.close()


def _incomplete_walk(w, a, b):
    stub = w.drain_stub(a)
    stuck = w.open_drain(stub, "stuck")
    idle = w.open_drain(stub, "idle")
    waiting = w.open_drain(stub, "waiting")
    call = w.pool.submit(stub.Slow, w.pb.SlowRequest(instance_id=stuck.instance_id,
                                                     ms=STUCK_MS))
    retry = w.pool.submit(stub.Patient, w.pb.PatientRequest(
        instance_id=waiting.instance_id, n=0))
    wait_marked(w, {"stuck": "slow", "waiting": "patient busy"})
    started = time.monotonic()
    a.terminate()
    code = a.wait_exit()
    took = time.monotonic() - started
    w.check(code not in (0, None), f"server a exits nonzero when a session stays, got {code}")
    w.check(took < STUCK_MS / 1000.0, f"server a left in {took:.1f}s, before the body ended")
    resumed = follow(idle, w.drain_stub(b).Resume, w.pb.ResumeRequest, WAIT_S)
    p = w.partial(w.drain_stub(b), w.pb, resumed)
    w.check("open" in p.fulfilled, "the idle session beside the stuck one was handed over")
    resumed.close()
    _check_retry_cut(w, b, waiting, retry)
    _check_stuck(w, b, stuck, call)
    b.terminate()
    w.check(b.wait_exit() == 0, "server b drains and exits 0")


def _check_retry_cut(w, b, waiting, retry):
    """A retry wait still under way at the limit is woken by the release's
    cancel and handed over with its pledge pending, and lands on the
    claimer."""
    w.expect_code(lambda: retry.result(WAIT_S), grpc.StatusCode.UNAVAILABLE,
                  "the call whose retry wait the hand over cut")
    stub = w.drain_stub(b)
    resumed = follow(waiting, stub.Resume, w.pb.ResumeRequest, WAIT_S)
    p = w.partial(stub, w.pb, resumed)
    w.check("patient" in p.pending, "the cut retry resumed with its pledge pending")
    out = stub.Patient(w.pb.PatientRequest(instance_id=resumed.instance_id, n=1))
    w.check(out.WhichOneof("result") == "ok", "the cut pledge lands on the claimer")
    resumed.close()


def _check_stuck(w, b, stuck, call):
    """The stuck session was not handed over and not broken."""
    end = stuck.wait_end(WAIT_S)
    w.check(not stuck.is_handed_over, "the stuck session was not reported handed over")
    w.check(end is not None and end.kind == EndKind.FAILED and not end.park_token,
            f"the stuck session ended failed with no token, got {end}")
    w.expect_code(lambda: call.result(WAIT_S), grpc.StatusCode.UNAVAILABLE,
                  "the stuck call when its server left")
    stub = w.drain_stub(b)
    w.expect_code(lambda: FollowedSession(stub.Resume, w.pb.ResumeRequest(
        park_token=stuck.park_token)), grpc.StatusCode.NOT_FOUND,
        "resuming the stuck session's token")
    lines = ledger_lines(w.ledger("stuck"))
    w.check(not lines, f"the stuck session was never broken, its remedy ran {len(lines)} times")


# ---- a server with no park store ----

def unparked(server_class, ports, scratch, tally):
    w = Walk(scratch, tally)
    a = server_class("a", ports[0], scratch, park=False)
    try:
        if a.channel is not None:
            _unparked_walk(w, a)
    finally:
        a.close()


def _unparked_walk(w, a):
    session = w.open_drain(w.drain_stub(a), "unparked")
    a.terminate()
    code = session.wait_ended(WAIT_S)
    w.check(code == grpc.StatusCode.UNAVAILABLE, f"the stream ended UNAVAILABLE, got {code}")
    w.check(not session.is_handed_over, "a server with no store hands nothing over")
    w.check("broken" in session.details, f"the stream says it broke: {session.details!r}")
    w.check(session.end.kind == EndKind.BROKEN and not session.end.handed_over,
            f"the session ended broken with nothing handed over, got {session.end}")
    w.check(a.wait_exit() == 0, "server a exits 0 once every session is broken")
    lines = ledger_lines(w.ledger("unparked"))
    w.check(len(lines) == 1, f"the break ran the remedy once, ran {len(lines)} times")
