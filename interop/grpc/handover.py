"""handover.py: a Python bridge client that follows its session across a
rolling deploy.

So a server that is asked to stop with SIGTERM hands every live session
over: it parks the instance under the session's park token, releases it,
and ends the session stream with UNAVAILABLE. The token is the session's
name across servers, the instance id is only this server's handle for it,
so a client that keeps the token can stand the same obligation back up on
any server holding the same park store, with every latch the old one set.

FollowedSession reads its stream on a thread of its own, the way any
client that holds a session has to notice the stream ending, and follow
waits for that ending and resumes the token on the next server when the
ending was a hand off. A client resumes only once its own stream has
ended, never on an UNAVAILABLE from some other call, since the stream
ends only after the release is done and the row is the session's.

    session = FollowedSession(stub_a.Session, pb.SignRequest())
    ...
    session = follow(session, stub_b.Resume, pb.ResumeRequest)
    stub_b.GetPartial(pb.PartialRequest(instance_id=session.instance_id))
"""

import threading

import grpc

from clientkit import first_event


class SessionLost(RuntimeError):
    """A session stream that ended without handing the session over."""


class FollowedSession:
    """One session stream, read to its end on a thread of its own.
    open_stream is the stream call, a stub's Session or Resume, and request
    its request."""

    def __init__(self, open_stream, request):
        self._stream = open_stream(request)
        event = first_event(self._stream, "the session stream")
        if event.WhichOneof("event") != "signed":
            raise RuntimeError("the session stream opened without the signature")
        self.signed = event.signed
        self.instance_id = event.signed.instance_id
        self.park_token = event.signed.park_token
        self._ended = threading.Event()
        self.code = None
        self.details = ""
        threading.Thread(target=self._read_to_end, daemon=True).start()

    def _read_to_end(self):
        try:
            for _ in self._stream:
                pass
            self.code = grpc.StatusCode.OK
        except grpc.RpcError as e:
            self.code = e.code()
            self.details = e.details() or ""
        finally:
            self._ended.set()

    def wait_ended(self, timeout=None):
        """Waits for the stream to end and answers its code, None when it is
        still open after timeout seconds."""
        if not self._ended.wait(timeout):
            return None
        return self.code

    @property
    def is_handed_over(self):
        """Whether the server ended the stream by handing the session over."""
        return (self._ended.is_set() and self.code == grpc.StatusCode.UNAVAILABLE
                and "handed this session over" in self.details)

    def close(self):
        self._stream.cancel()


def follow(session, open_resume, resume_request, timeout=30.0):
    """Waits for session's stream to end and, when the server handed the
    session over, resumes its token through open_resume, the next server's
    Resume, answering the session there. A stream that ended any other way,
    or a token nobody holds, raises SessionLost or the Resume's RpcError."""
    code = session.wait_ended(timeout)
    if code is None:
        raise SessionLost(f"session {session.instance_id} is still held after {timeout}s")
    if not session.is_handed_over:
        raise SessionLost(f"session {session.instance_id} ended {code.name}: "
                          f"{session.details}")
    return FollowedSession(open_resume, resume_request(park_token=session.park_token))
