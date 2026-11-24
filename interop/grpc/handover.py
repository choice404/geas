"""handover.py: a Python bridge client that follows its session across a
rolling deploy.

So a server that is asked to stop with SIGTERM hands every live session
over: it parks the instance under the session's park token, releases it,
and ends the session stream with UNAVAILABLE. The token is the session's
name across servers, the instance id is only this server's handle for it,
so a client that keeps the token can stand the same obligation back up on
any server holding the same park store, with every latch the old one set.

FollowedSession is clientkit's Session, whose ending is read the moment
the stream ends, the way any client that holds a session has to notice
it, and follow waits for that ending and resumes the token on the next
server when the ending carries one: a hand off, or a broken session
handed over with the row its break wrote. The ending is the same four
kinds the emitted Go and TypeScript wrappers read, handed over, broken,
closed, and failed, named in the stream's trailing metadata. A client
resumes only once its own stream has ended, never on an UNAVAILABLE from
some other call, since the stream ends only after the release is done and
the row is the session's.

    session = FollowedSession(stub_a.Session, pb.SignRequest())
    ...
    session = follow(session, stub_b.Resume, pb.ResumeRequest)
    stub_b.GetPartial(pb.PartialRequest(instance_id=session.instance_id))
"""

from clientkit import Session


class SessionLost(RuntimeError):
    """A session stream that ended without handing the session over."""


class FollowedSession(Session):
    """One session stream whose ending is read the moment it comes.
    open_stream is the stream call, a stub's Session or Resume, and request
    its request."""

    def __init__(self, open_stream, request):
        super().__init__(None, request, stream_call=open_stream)

    def wait_ended(self, timeout=None):
        """Waits for the stream to end and answers its code, None when it is
        still open after timeout seconds."""
        end = self.wait_end(timeout)
        return None if end is None else end.code

    @property
    def code(self):
        end = self.end
        return None if end is None else end.code

    @property
    def details(self):
        end = self.end
        return "" if end is None else end.details

    @property
    def is_handed_over(self):
        """Whether the server ended the stream by handing the session over,
        a broken one with the row its break wrote among them."""
        end = self.end
        return end is not None and end.handed_over


def follow(session, open_resume, resume_request, timeout=30.0):
    """Waits for session's stream to end and, when its end carries a park
    token, resumes the token through open_resume, the next server's Resume,
    answering the session there. A stream that ended any other way, or a
    token nobody holds, raises SessionLost or the Resume's RpcError."""
    end = session.wait_end(timeout)
    if end is None:
        raise SessionLost(f"session {session.instance_id} is still held after {timeout}s")
    if not end.park_token:
        raise SessionLost(f"session {session.instance_id} ended {end.kind.value}, "
                          f"{end.code.name}: {end.details}")
    return FollowedSession(open_resume, resume_request(park_token=end.park_token))
