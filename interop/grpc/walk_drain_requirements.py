"""walk_drain_requirements.py: the drain walk over a session its own
requirements broke before the drain began.

Server A and server B share one park store. On A the walk holds two Drain
sessions: one latches open and then answers fail with Refused, which arms
the contract's break line, so the contract breaks itself and runs the
remedy for open once, and one beside it that only latches open. A is
signalled once the broken session reads Broken. A hands both over and
exits 0, the broken one ending broken and handed over with its token,
since the row its release wrote reads Broken, and the one beside it ending
handed over. Followed onto B, the broken session reads Broken there with
open fulfilled, refuses a pledge, and runs no remedy again; the one beside
it fulfills on B with no remedy run.
"""

import grpc

from clientkit import EndKind, wait_until
from handover import follow
from walk_drain import Walk, ledger_lines, read_events

WAIT_S = 15.0

# The limit server A drains under, small so the gate stays quick
DRAIN_MS = 1000

# The line A logs for a session its own requirements broke and it handed over
BROKEN_ROW_OUTCOME = "handed over Broken, broken by its own requirements"


def requirements_broke(server_class, ports, scratch, tally):
    w = Walk(scratch, tally)
    a = server_class("a", ports[0], scratch, drain_ms=DRAIN_MS)
    b = server_class("b", ports[1], scratch)
    try:
        if a.channel is not None and b.channel is not None:
            _walk(w, a, b)
    finally:
        a.close()
        b.close()


def _walk(w, a, b):
    stub = w.drain_stub(a)
    broken = w.open_drain(stub, "broken")
    beside = w.open_drain(stub, "beside")
    _break_by_requirements(w, stub, broken)
    a.terminate()
    code = a.wait_exit()
    w.check(code == 0, f"server a exits 0 once both sessions are handed over, got {code}")
    end = broken.wait_end(WAIT_S)
    w.check(end is not None and end.kind == EndKind.BROKEN and end.handed_over
            and end.park_token == broken.park_token,
            f"the broken session ended broken and handed over with its token, got {end}")
    resumed = _resume_broken(w, b, broken)
    finished = _finish_beside(w, b, beside)
    _check_log(w, a)
    for session in (resumed, finished):
        session.close()
    b.terminate()
    w.check(b.wait_exit() == 0, "server b drains and exits 0")


def _break_by_requirements(w, stub, session):
    """fail answers Refused, the break line fires, and the contract runs
    the remedy for open and reads Broken, all before the drain begins."""
    out = stub.Fail(w.pb.FailRequest(instance_id=session.instance_id, n=0))
    w.check(out.WhichOneof("result") == "err", "fail answered Refused")
    p = wait_until(lambda: w.partial(stub, w.pb, session),
                   lambda p: p.state == w.pb.BROKEN, WAIT_S)
    w.check(p.state == w.pb.BROKEN, "the contract its requirements broke reads Broken on a")
    w.check(len(ledger_lines(w.ledger("broken"))) == 1, "its remedy for open ran once on a")


def _resume_broken(w, b, session):
    """The broken session follows onto B and reads Broken there, with open
    fulfilled as A latched it, a pledge refused, and no remedy run again."""
    stub = w.drain_stub(b)
    resumed = follow(session, stub.Resume, w.pb.ResumeRequest, WAIT_S)
    p = w.partial(stub, w.pb, resumed)
    w.check(p.state == w.pb.BROKEN, "the broken session resumes Broken on b")
    w.check("open" in p.fulfilled, "with open fulfilled as a latched")
    w.expect_code(lambda: stub.Slow(w.pb.SlowRequest(instance_id=resumed.instance_id, ms=1)),
                  grpc.StatusCode.FAILED_PRECONDITION, "a pledge on the broken session")
    w.check(len(ledger_lines(w.ledger("broken"))) == 1, "no remedy ran again on b")
    _check_order(w, session.park_token, "the broken session")
    return resumed


def _finish_beside(w, b, session):
    """The session beside it is handed over and fulfills on B."""
    stub = w.drain_stub(b)
    resumed = follow(session, stub.Resume, w.pb.ResumeRequest, WAIT_S)
    w.check(session.end.kind == EndKind.HANDED_OVER,
            f"the session beside ended handed over, got {session.end}")
    instance_id = resumed.instance_id
    landed = [stub.Slow(w.pb.SlowRequest(instance_id=instance_id, ms=1)),
              stub.Flaky(w.pb.FlakyRequest(instance_id=instance_id, n=1)),
              stub.Fail(w.pb.FailRequest(instance_id=instance_id, n=1))]
    w.check(all(out.WhichOneof("result") == "ok" for out in landed),
            "the session beside lands slow, flaky, and fail on b")
    p = w.partial(stub, w.pb, resumed)
    w.check(p.state == w.pb.FULFILLED, "the session beside fulfills on b")
    w.check(not ledger_lines(w.ledger("beside")), "the session beside ran no remedy")
    _check_order(w, session.park_token, "the session beside")
    return resumed


def _check_order(w, token, name):
    """RELEASED on A before RESUMED on B, once each."""
    kinds = [e["kind"] for e in read_events(w.scratch)
             if e["token"] == token and e["kind"] in ("RELEASED", "RESUMED")]
    w.check(kinds == ["RELEASED", "RESUMED"], f"{name} released before it resumed, read {kinds}")


def _check_log(w, a):
    """A's log names the outcome, hands both over, and breaks nothing."""
    lines = a.log_path.read_text(encoding="utf-8").splitlines()
    w.check(any(BROKEN_ROW_OUTCOME in line for line in lines),
            f"a's log reads '{BROKEN_ROW_OUTCOME}'")
    w.check(not any("was not handed over" in line for line in lines),
            "a logs no session left behind")
    w.check(not any("broken and dropped" in line for line in lines),
            "a's log has no 'broken and dropped'")
