"""walk_handover.py: the rolling deploy as a Python client lives it, the
twin of the Go and Node handover walks, run by handover_client.py as a
process of its own.

The walk first closes a session itself and reads it closed, resumes a
token no server issued and reads NOT_FOUND, and holds a session on the
server --doomed names, says so on a line of its own, and reads it failed
once the driver kills that server. Then it holds three sessions on the
server --addr names, a host driven Drain with open and flaky latched, an
engine driven DrainCourse resting at its wait, and a Drain it broke with
Break, says so on a line of its own, and waits for all three streams to
end. The driver sends the first server SIGTERM. The first two end handed
over and the broken one ends broken with the row its break wrote handed
over, and the client follows each onto the server --peer names, reads the
latches the first server set, carries the first two to Fulfilled, and
reads the broken one Broken with its pledges refused.

Every session is clientkit's Session, whose end reads the same four kinds
the emitted Go and TypeScript wrappers read.
"""

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "target" / "grpc-gen"))

import grpc  # noqa: E402

from clientkit import EndKind, Session, Tally, channel_ready, wait_until  # noqa: E402
from handover import SessionLost, follow  # noqa: E402

TALLY = Tally("bridge_client_python")

WAIT_S = 30.0

# The count flaky answers once its retry lands
FLAKY_COUNT = 7

# A park token no server ever issued
UNKNOWN_TOKEN = "no-such-token"


class Walk:
    """The stubs, the channels, and the scratch directory the walk shares."""

    def __init__(self, args):
        import drain_course_pb2 as cpb
        import drain_course_pb2_grpc as cpb_grpc
        import drain_pb2 as pb
        import drain_pb2_grpc as pb_grpc
        self.pb, self.pb_grpc, self.cpb, self.cpb_grpc = pb, pb_grpc, cpb, cpb_grpc
        self.scratch = Path(args.scratch)
        self.channels = [channel_ready(port, TALLY) for port in (args.addr, args.peer)]

    def ledger(self, name):
        return str(self.scratch / f"ledger_{name}.txt")

    def drain(self, index):
        return self.pb_grpc.DrainStub(self.channels[index])

    def course(self, index):
        return self.cpb_grpc.DrainCourseStub(self.channels[index])

    def open_drain(self, stub, name):
        """A Drain session with a ledger of its own."""
        request = self.pb.SignRequest(ledger=self.ledger(name))
        session = Session(stub, request)
        TALLY.check(session.park_token != "", "the Drain signature carries a park token")
        return session

    def close(self):
        for channel in self.channels:
            if channel is not None:
                channel.close()


def check_end(session, kind, handed_over, token, what):
    """Waits for the stream to end and demands an end of one kind, handed
    over or not, with the token it should carry. Answers the end."""
    end = session.wait_end(WAIT_S)
    if end is None:
        TALLY.check(False, f"{what} stream is still held after {WAIT_S:.0f}s")
        return None
    is_wanted = (end.kind == kind and end.handed_over == handed_over
                 and end.park_token == token)
    TALLY.check(is_wanted, f"{what} ended {kind.value} handed over {handed_over} token "
                f"{token!r}, got {end}")
    return end if is_wanted else None


def check_closed(w):
    """Closes a session and reads it closed, with no token to follow."""
    session = w.open_drain(w.drain(0), "closed")
    TALLY.check(session.end is None, "a held session has no end yet")
    session.close()
    check_end(session, EndKind.CLOSED, False, "", "the closed session")
    try:
        follow(session, w.drain(1).Resume, w.pb.ResumeRequest, WAIT_S)
        TALLY.check(False, "follow resumed a closed session")
    except SessionLost:
        pass


def check_unknown_token(w):
    TALLY.expect_code(lambda: Session(None, w.pb.ResumeRequest(park_token=UNKNOWN_TOKEN),
                                      stream_call=w.drain(1).Resume),
                      grpc.StatusCode.NOT_FOUND, "resuming a token no server issued")


def check_doomed(w, port):
    """Holds a session on the server the driver kills, says so, and reads
    the stream failed once the server is gone."""
    channel = channel_ready(port, TALLY)
    if channel is None:
        return
    try:
        session = w.open_drain(w.pb_grpc.DrainStub(channel), "doomed")
        # The driver reads this line and kills the doomed server
        print(f"[bridge_client_python] doomed {session.park_token}", flush=True)
        end = check_end(session, EndKind.FAILED, False, "", "the doomed session")
        if end is not None:
            TALLY.check(end.code == grpc.StatusCode.UNAVAILABLE,
                        f"the doomed stream ended UNAVAILABLE, got {end.code.name}")
    finally:
        channel.close()


def hold_drain(w):
    """A Drain session with open and flaky latched."""
    stub, pb = w.drain(0), w.pb
    session = w.open_drain(stub, "host")
    iid = session.instance_id
    opened = stub.Open(pb.OpenRequest(instance_id=iid, note="handover"))
    TALLY.check(opened.ok == "opened handover", "open latches on the first server")
    landed = stub.Flaky(pb.FlakyRequest(instance_id=iid, n=FLAKY_COUNT))
    TALLY.check(landed.ok == FLAKY_COUNT, "flaky lands on its retry on the first server")
    return session


def hold_broken(w):
    """A Drain session with open latched, broken, its stream still held."""
    stub, pb = w.drain(0), w.pb
    session = w.open_drain(stub, "broken")
    iid = session.instance_id
    opened = stub.Open(pb.OpenRequest(instance_id=iid, note="broken"))
    TALLY.check(opened.ok == "opened broken", "open latches on the session it breaks")
    stub.Break(pb.BreakRequest(instance_id=iid))
    return session


def hold_course(w):
    """A DrainCourse session resting at its wait for go."""
    stub, cpb = w.course(0), w.cpb
    session = Session(stub, cpb.SignRequest(ledger=w.ledger("engine")))
    course = wait_until(lambda: stub.GetCourse(cpb.CourseRequest(instance_id=session.instance_id)),
                        lambda r: r.state == cpb.COURSE_WAITING, WAIT_S)
    TALLY.check(course.state == cpb.COURSE_WAITING,
                "the course rests at its wait for go on the first server")
    return session


def finish_drain(w, held):
    """Follows the Drain session onto the next server and lands the rest."""
    stub, pb = w.drain(1), w.pb
    session = follow(held, stub.Resume, pb.ResumeRequest, WAIT_S)
    iid = session.instance_id
    TALLY.check(session.park_token == held.park_token,
                "the resumed signature carries the same token")
    p = stub.GetPartial(pb.PartialRequest(instance_id=iid))
    TALLY.check(p.state == pb.PARTIAL and list(p.fulfilled) == ["open", "flaky"],
                f"open and flaky are still latched on the next server, read {list(p.fulfilled)}")
    TALLY.check(stub.Slow(pb.SlowRequest(instance_id=iid, ms=1)).ok == 1,
                "slow lands after the claim")
    TALLY.check(stub.Fail(pb.FailRequest(instance_id=iid, n=1)).ok == 1,
                "fail lands after the claim")
    p = stub.GetPartial(pb.PartialRequest(instance_id=iid))
    TALLY.check(p.state == pb.FULFILLED, "the Drain session fulfills on the next server")
    print(f"[bridge_client_python] session {held.park_token} resumed as {iid} and FULFILLED")
    session.close()


def finish_course(w, held):
    """Follows the DrainCourse session onto the next server and finishes it."""
    stub, cpb = w.course(1), w.cpb
    session = follow(held, stub.Resume, cpb.ResumeRequest, WAIT_S)
    iid = session.instance_id
    read = lambda: stub.GetCourse(cpb.CourseRequest(instance_id=iid))  # noqa: E731
    course = wait_until(read, lambda r: r.state == cpb.COURSE_WAITING, WAIT_S)
    TALLY.check(course.state == cpb.COURSE_WAITING, "the course waits for go on the next server")
    stub.SignalGo(cpb.SignalGoRequest(instance_id=iid, note="go"))
    course = wait_until(read, lambda r: r.state == cpb.COURSE_FINISHED, WAIT_S)
    TALLY.check(course.state == cpb.COURSE_FINISHED, "the course runs to its end on the next server")
    p = wait_until(lambda: stub.GetPartial(cpb.PartialRequest(instance_id=iid)),
                   lambda r: r.state == cpb.FULFILLED, WAIT_S)
    TALLY.check(p.state == cpb.FULFILLED, "the DrainCourse session fulfills on the next server")
    print(f"[bridge_client_python] session {held.park_token} resumed as {iid} and FULFILLED")
    session.close()


def finish_broken(w, held):
    """Follows the broken session onto the next server and reads it Broken."""
    stub, pb = w.drain(1), w.pb
    session = follow(held, stub.Resume, pb.ResumeRequest, WAIT_S)
    iid = session.instance_id
    p = stub.GetPartial(pb.PartialRequest(instance_id=iid))
    TALLY.check(p.state == pb.BROKEN and list(p.fulfilled) == ["open"],
                f"the broken session reads Broken with open latched, read {p.state} {list(p.fulfilled)}")
    TALLY.expect_code(lambda: stub.Slow(pb.SlowRequest(instance_id=iid, ms=1)),
                      grpc.StatusCode.FAILED_PRECONDITION, "a pledge on the broken session")
    print(f"[bridge_client_python] session {held.park_token} resumed as {iid} and BROKEN")
    session.close()


def walk(w, args):
    check_closed(w)
    check_unknown_token(w)
    check_doomed(w, args.doomed)
    held = {"host": hold_drain(w), "engine": hold_course(w), "broken": hold_broken(w)}
    # The driver reads this line and asks the first server to stop
    tokens = " ".join(held[name].park_token for name in ("host", "engine", "broken"))
    print(f"[bridge_client_python] holding {tokens}", flush=True)
    ends = [check_end(held["host"], EndKind.HANDED_OVER, True, held["host"].park_token,
                      "the host driven session"),
            check_end(held["engine"], EndKind.HANDED_OVER, True, held["engine"].park_token,
                      "the engine driven session"),
            check_end(held["broken"], EndKind.BROKEN, True, held["broken"].park_token,
                      "the broken session")]
    if None in ends:
        return
    finish_drain(w, held["host"])
    finish_course(w, held["engine"])
    finish_broken(w, held["broken"])


def parse_args():
    ap = argparse.ArgumentParser()
    ap.add_argument("--addr", type=int, required=True, help="the first server's port")
    ap.add_argument("--peer", type=int, required=True, help="the next server's port")
    ap.add_argument("--doomed", type=int, required=True, help="the port of the server the driver kills")
    ap.add_argument("--scratch", required=True, help="the directory for the walk's ledgers")
    return ap.parse_args()


def main():
    args = parse_args()
    w = Walk(args)
    try:
        if None not in w.channels:
            walk(w, args)
    except grpc.RpcError as e:
        TALLY.check(False, f"a call failed: {e.code().name} {e.details()}")
    finally:
        w.close()
    if TALLY.failures:
        return 1
    print("[bridge_client_python] ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
