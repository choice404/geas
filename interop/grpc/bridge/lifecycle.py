"""lifecycle.py: the two streams that own an instance, and its one ending.

Session signs, yields the signature as the stream's first event, and then
blocks for as long as the peer holds the stream. gRPC calls the termination
callback the moment the stream ends, for any reason, and the callback hands
the ending to the reaper, which ends the session off gRPC's own thread.
There is no window in which an instance exists without a stream, and no
timer anywhere decides a contract's ending.

An ending asks the instance's bodies to stop, closes the gate and waits out
the calls it admitted, and then either breaks the instance or, with a park
store, parks it under the session's token and releases it: the runtime lets
the instance go with no remedy run, the row is the obligation's only home,
and whichever replica resumes the token owes whatever the contract owes.
An engine driven contract parks without the request, since a course the
request cut would reach the row as cancelled.

Resume claims a row, the runtime's one move that resumes the instance and
deletes its row, so a token is spent the moment one replica holds it: of two
replicas resuming one token over a shared store exactly one claim takes the
row and the other answers NOT_FOUND, the same answer a spent token gets.

A Session or Resume holds a gRPC worker for its whole life, so the server
admits only as many as its pool spares beside the reserve its unary calls
need, and answers one more with RESOURCE_EXHAUSTED.

While the server drains, see drain.py, an ending hands the session over
instead: it waits for the calls in flight up to the limit, arms the
runtime's autopark under the session's token and releases the instance,
so the release writes the last row itself with whatever the calls it
waited for latched, an open episode recorded rolled back and a course it
cut recorded at its step. The stream stays open until the release is
done, and then ends UNAVAILABLE, the client's word to resume the token on
another server. Nothing is broken on the way, whatever happens.
"""

import logging
import threading
import uuid
from dataclasses import dataclass

import grpc

from geas import GEAS_BROKEN, GEAS_COURSE_RUNNING, GEAS_ERR_STATE, GeasError

from .convert import field_value, set_field
from .drain import HANDOVER_GRACE_S
from .shapes import is_optional
from .sessions import break_quietly, cancel_quietly, release_quietly
from .status import abort_argument, abort_status

log = logging.getLogger("bridge_server")

# How long an ending waits for a running course to settle before parking it
COURSE_SETTLE_MS = 5000

# The outcome of an ending that parked and released a draining session
HANDED_OVER = "handed over, parked and released"

HANDOVER_DETAIL = ("the server is draining and handed this session over; resume "
                   "its park token on another replica")


@dataclass(frozen=True)
class ParkStore:
    """The sqlite park store a closed session writes its row to and a
    Resume claims it from."""
    dsn: str


def sign_vows(surface, request):
    """The vow overrides a SignRequest carries; an unset field takes the
    declared default. A scalar vow rides an optional field and a composite
    one its message, so presence reads the same for both, and a set
    message is the whole composite value its type spells, an Option wrapper
    included."""
    vows = {}
    for field in surface.vow_fields:
        if not request.HasField(field.name):
            continue
        value = field_value(request, field)
        vows[field.name] = value.value if is_optional(field) else value
    return vows


class Lifecycle:
    def __init__(self, runtime, table, park_store, slots, reaper, drain, watch):
        self._rt = runtime
        self._table = table
        self._park = park_store
        self._slots = slots
        self._reaper = reaper
        self._drain = drain
        self._watch = watch

    def session(self, surface, request, context):
        """The signing rpc: admit, sign, hand back the signature, hold."""
        self._drain.refuse(context)
        self._admit(context)
        try:
            yield from self._sign_and_hold(surface, request, context)
        finally:
            self._slots.give_back()

    def resume(self, surface, request, context):
        """Claims one parked row and holds its new stream under the same
        token, so a later drop parks the same session name again."""
        self._drain.refuse(context)
        if not self._park:
            context.abort(grpc.StatusCode.FAILED_PRECONDITION,
                          "server runs without a park store")
        self._admit(context)
        try:
            yield from self._claim_and_hold(surface, request, context)
        finally:
            self._slots.give_back()

    def _admit(self, context):
        if self._slots.try_take():
            return
        context.abort(grpc.StatusCode.RESOURCE_EXHAUSTED,
                      f"the server holds its limit of {self._slots.limit} live "
                      "sessions, close one or try again later")

    def _sign_and_hold(self, surface, request, context):
        try:
            vows = sign_vows(surface, request)
        except ValueError as e:
            abort_argument(context, "sign", e)
        token = uuid.uuid4().hex if self._park else ""
        try:
            with self._watch.naming(token):
                contract = self._rt.sign(surface.contract, vows=vows or None,
                                         expected_hash=request.expected_hash)
        except GeasError as e:
            abort_status(context, e, f"sign {surface.contract}")
        self._watch.note(contract, token)
        inst = self._table.insert(surface.contract, contract, token,
                                  surface.has_course)
        yield from self._hold(surface, inst, context, "signed")

    def _claim_and_hold(self, surface, request, context):
        """The claim always checks the row against this service's shape, so
        a wrong hash, a row of another contract, and a row of another build
        are all refused with ABORTED before the row is touched."""
        token = request.park_token
        if request.expected_hash not in (0, surface.shape_hash):
            context.abort(grpc.StatusCode.ABORTED,
                          f"resume: expected hash {request.expected_hash:#x} is "
                          f"not {surface.contract}'s {surface.shape_hash:#x}")
        try:
            with self._watch.naming(token):
                contract = self._rt.claim(self._park.dsn, token, surface.shape_hash)
        except GeasError as e:
            abort_status(context, e, "resume")
        self._watch.note(contract, token)
        inst = self._table.insert(surface.contract, contract, token,
                                  surface.has_course)
        yield from self._hold(surface, inst, context, "resumed")

    def _hold(self, surface, inst, context, verb):
        """Yields the signature and holds the stream. add_callback answers
        False when the rpc is already over, the one case the callback cannot
        cover, so that case ends the session inline; the finally is the third
        path, free because ending is idempotent by the table."""
        instance_id = inst.instance_id
        log.info("session %d %s, %s", instance_id, verb, surface.contract)
        # The signature is read before the callback can end the instance
        try:
            event = signed_event(surface, inst)
        except Exception:
            self.end(instance_id, "signature could not be read")
            raise
        on_done = lambda: self._reaper.submit(self.end, instance_id, "stream terminated")
        if not context.add_callback(on_done):
            self.end(instance_id, "stream was already over")
            return
        try:
            yield event
            inst.done.wait()
            inst.fate.over.wait()
            self._close_drained(inst, context)
        finally:
            self.end(instance_id, "handler exit")

    def _close_drained(self, inst, context):
        """Ends the stream of a session a drain ended with UNAVAILABLE, the
        client's word to go elsewhere: a session handed over resumes under
        its token on another replica, and one that was not says what
        happened to it instead. Raises, like context.abort."""
        if not self._drain.is_draining:
            return
        if inst.fate.is_handed_over:
            context.abort(grpc.StatusCode.UNAVAILABLE, HANDOVER_DETAIL)
        context.abort(grpc.StatusCode.UNAVAILABLE, "the server stopped without "
                      f"handing this session over: {inst.fate.outcome}")

    def end(self, instance_id, reason):
        """Ends a session, once, whoever calls first. The gate closes so no
        new call is admitted, the bodies are asked to stop, and the calls
        admitted before are waited out, their replies decoded; then the
        instance parks and is released, or breaks, and only then does its
        row leave the table."""
        inst = self._table.get(instance_id)
        if inst is None or not inst.gate.begin_close():
            return
        inst.done.set()
        action = "failed: the ending raised"
        try:
            action = self._finish(inst, reason)
            log.info("session %d ended (%s), %s", instance_id, reason, action)
        finally:
            self._table.remove(instance_id)
            self._watch.forget(inst.contract)
            inst.gate.finish()
            inst.fate.settle(action, is_handed_over=action == HANDED_OVER)

    def _finish(self, inst, reason):
        if self._drain.is_draining:
            return self._finish_drained(inst)
        if not (self._park and inst.has_course):
            cancel_quietly(inst.contract)
        inst.gate.wait_idle()
        is_parked = self._park_instance(inst, reason)
        if is_parked and release_quietly(inst.contract):
            return "parked, released and dropped"
        break_quietly(inst.contract)
        return "broken and dropped"

    def _park_instance(self, inst, reason):
        if not self._park:
            return False
        if inst.has_course:
            self._settle_course(inst.contract)
        try:
            inst.contract.park(self._park.dsn, inst.park_token)
            return True
        except GeasError as e:
            log.info("session %d (%s) did not park, park answered %s",
                     inst.instance_id, reason, e.status_name)
            return False

    @staticmethod
    def _settle_course(contract, timeout_ms=COURSE_SETTLE_MS):
        """A course parks while it waits or after it ended, so a running one
        is given a moment to reach its next wait first."""
        try:
            info = contract.course_wait(timeout_ms)
        except GeasError as e:
            log.info("course wait before the park answered %s", e.status_name)
            return
        if info.state == GEAS_COURSE_RUNNING:
            log.info("course still running after %dms, parking it as it stands",
                     timeout_ms)

    def _finish_drained(self, inst):
        """A draining session's ending. The calls in flight and a running
        course step get until the limit; then, with a park store, the
        session is handed over, and without one it is broken the way
        stopping a server without a store always ended it."""
        is_idle = inst.gate.wait_idle(self._drain.remaining())
        if inst.has_course:
            self._settle_course(inst.contract, int(self._drain.remaining() * 1000))
        if not self._park:
            cancel_quietly(inst.contract)
            inst.gate.wait_idle()
            break_quietly(inst.contract)
            return "broken, the server runs without a park store"
        if not is_idle:
            # Past the limit a body that polls the cancel flag is asked to
            # return, the same request the release itself publishes
            log.info("session %d still has calls in flight at the drain limit",
                     inst.instance_id)
            cancel_quietly(inst.contract)
        return self._hand_over(inst)

    def _hand_over(self, inst):
        """Arms autopark under the session's token and releases the instance,
        so the release writes the last row and then emits RELEASED. A body
        runs under its instance's lock, so both calls wait out a body still
        running, and they run on a thread of their own while this waits on
        RELEASED with the drain's limit and its grace. A session already
        broken has nothing to hand over, and one that cannot be released is
        left as it stands, never broken."""
        released = self._watch.expect(inst.contract)
        answer = []
        worker = threading.Thread(target=self._release_for_hand_over,
                                  args=(inst, answer), daemon=True,
                                  name=f"bridge-release-{inst.instance_id}")
        worker.start()
        worker.join(self._drain.remaining() + HANDOVER_GRACE_S)
        if worker.is_alive():
            return "failed: a body still running holds the instance past the limit"
        if answer:
            return answer[0]
        if not released.is_set():
            return "failed: the release answered but RELEASED never came"
        return HANDED_OVER

    def _release_for_hand_over(self, inst, answer):
        """Arms autopark and releases; a refusal leaves its outcome in answer."""
        try:
            inst.contract.set_autopark(self._park.dsn, inst.park_token)
            inst.contract.release()
        except GeasError as e:
            answer.append(self._not_released(inst, e))

    @staticmethod
    def _not_released(inst, err):
        """What a refused release leaves. An instance a Break already ended
        answers GEAS_ERR_STATE and reads Broken, which is no failure; any
        other refusal is, and the autopark is cleared so the instance writes
        no row behind the server's back."""
        contract = inst.contract
        if err.status == GEAS_ERR_STATE and contract.state() == GEAS_BROKEN:
            return "already broken, nothing to hand over"
        try:
            contract.set_autopark(None)
        except GeasError as e:
            log.error("session %d autopark clear answered %s", inst.instance_id,
                      e.status_name)
        return f"failed: release answered {err.status_name}"

    def shutdown(self):
        """Ends every session still standing the way a dropped stream does,
        parked and released where the server has a store, so a restart can
        resume it, and broken where it has none, since a signed contract
        that outlives its server with no row is an obligation nobody can
        keep. The reaper drains after, so no ending outlives the runtime."""
        for instance_id in self._table.ids():
            self.end(instance_id, "server stopping")
        self._reaper.shutdown()


def signed_event(surface, inst):
    """The stream's first event: the id, the effective vows, the shape hash,
    the signing time, and the park token."""
    event = surface.event()
    signed = getattr(event, surface.signed_field.name)
    contract = inst.contract
    signed.instance_id = inst.instance_id
    for field in surface.vow_fields:
        set_field(signed, signed.DESCRIPTOR.fields_by_name[field.name],
                  contract.vow(field.name), is_declared=False)
    signed.shape_hash = contract.hash()
    signed.signed_at = contract.signed_at()
    signed.park_token = inst.park_token
    return event
