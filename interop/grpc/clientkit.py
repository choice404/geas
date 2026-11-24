"""clientkit.py: what every Python bridge walk shares, the check tally, the
status assertion, the session handle, the wait for a row to leave, and the
deadline every unary call and every stream's first event runs under.

The client knows an instance only by the id its stream issued, so it reads
an instance's fate through the contract surface alone: GetPartial answers
while the stream holds the row and NOT_FOUND once the row is gone.
"""

import collections
import sys
import threading
import time

import grpc

# How long a unary call of a walk may go unanswered before the walk counts
# it as a failed check, far past what any call of a gate takes
CALL_DEADLINE_S = 20.0

# How long a stream may take to send its first event, the signature
FIRST_EVENT_S = 20.0


class Tally:
    """Counts failed checks; a walk exits nonzero when any failed."""

    def __init__(self, tag):
        self.tag = tag
        self.failures = 0

    def check(self, cond, what):
        if not cond:
            print(f"[{self.tag}] FAIL: {what}", file=sys.stderr)
            self.failures += 1

    def expect_code(self, fn, code, what):
        """Demands a gRPC error with a given code. A pledge's Err never
        lands here: only a call that did not run does."""
        try:
            fn()
            self.check(False, f"{what} did not fail")
        except grpc.RpcError as e:
            self.check(e.code() == code,
                       f"{what} is {code.name}, got {e.code().name}")


class _CallDetails(collections.namedtuple(
        "_CallDetails", ("method", "timeout", "metadata", "credentials",
                         "wait_for_ready", "compression")),
        grpc.ClientCallDetails):
    pass


class CallDeadline(grpc.UnaryUnaryClientInterceptor):
    """Gives every unary call that names no timeout of its own the walk's
    deadline, and records a call that ran past it as a failed check naming
    the method, so a call a server never answers ends the walk instead of
    holding it."""

    def __init__(self, tally):
        self._tally = tally

    def intercept_unary_unary(self, continuation, details, request):
        if details.timeout is not None:
            return continuation(details, request)
        bounded = _CallDetails(details.method, CALL_DEADLINE_S, details.metadata,
                               details.credentials, details.wait_for_ready,
                               details.compression)
        call = continuation(bounded, request)
        call.add_done_callback(lambda done: self._report(done, details.method))
        return call

    def _report(self, done, method):
        if done.code() == grpc.StatusCode.DEADLINE_EXCEEDED:
            self._tally.check(False, f"{method} did not answer within {CALL_DEADLINE_S:.0f}s")


def first_event(stream, what):
    """The first event off a stream, the stream cancelled when none came
    within FIRST_EVENT_S, which raises the RpcError the cancel leaves."""
    timer = threading.Timer(FIRST_EVENT_S, stream.cancel)
    timer.daemon = True
    timer.start()
    try:
        return next(stream)
    except grpc.RpcError as e:
        if e.code() == grpc.StatusCode.CANCELLED and not timer.is_alive():
            raise RuntimeError(f"{what} sent no first event within "
                               f"{FIRST_EVENT_S:.0f}s") from e
        raise
    finally:
        timer.cancel()


class Session:
    """The client half of the session. Opening it signs, or resumes when
    handed the Resume call; the first event off the stream is the signature;
    holding the object holds the instance, and closing it ends the stream."""

    def __init__(self, stub, request, stream_call=None):
        self._stream = (stub.Session if stream_call is None else stream_call)(request)
        event = first_event(self._stream, "the session stream")
        if event.WhichOneof("event") != "signed":
            raise RuntimeError("the session stream opened without the signature")
        self.signed = event.signed
        self.instance_id = event.signed.instance_id

    def close(self):
        self._stream.cancel()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
        return False


def wait_gone(stub, partial_request, instance_id, timeout):
    """Polls GetPartial on an id until it answers NOT_FOUND, and answers how
    long that took, None on timeout."""
    t0 = time.monotonic()
    deadline = t0 + timeout
    while time.monotonic() < deadline:
        try:
            stub.GetPartial(partial_request(instance_id=instance_id))
        except grpc.RpcError as e:
            if e.code() == grpc.StatusCode.NOT_FOUND:
                return time.monotonic() - t0
            raise
        time.sleep(0.005)
    return None


def wait_until(read, is_done, timeout):
    """Polls read() until is_done holds on what it answered, and answers the
    last reading."""
    deadline = time.monotonic() + timeout
    reading = read()
    while not is_done(reading) and time.monotonic() < deadline:
        time.sleep(0.01)
        reading = read()
    return reading


def bounded_channel(channel, tally):
    """The channel with every unary call under the walk's deadline."""
    return grpc.intercept_channel(channel, CallDeadline(tally))


def channel_ready(port, tally):
    """A channel to the local server once it answers, else None, every
    unary call on it under the walk's deadline."""
    ch = grpc.insecure_channel(f"127.0.0.1:{port}")
    try:
        grpc.channel_ready_future(ch).result(timeout=10)
    except grpc.FutureTimeoutError:
        tally.check(False, "server never came up")
        ch.close()
        return None
    return bounded_channel(ch, tally)
