"""calls.py: the unary rpcs, each one runtime call against an admitted
instance.

A pledge rpc fulfills the pledge and answers its declared return, Err
included, on an OK rpc. A signal rpc delivers the signal and answers the
empty SignalReply, a refusal riding the call's status. GetPartial reads the
partial surface with the state, Remedying included where the file's enum
carries it, GetCourse reads where an engine driven contract's course stands
without waiting on it, and Break ends the contract while the row stays
behind its stream, so a broken instance still says broken. With a park
store, Break arms the runtime's autopark under the session's park token
first, so the remedy pass writes where it stands as it goes and the break
writes the last row, Broken with every outcome in it, before it reclaims
the instance: a drain hands that row over and a stream that ends otherwise
takes it back out. Every reply is
built while the call is admitted, so nothing a reply reads outlives the
instance it came from.
"""

import logging

import grpc

from geas import GEAS_ERR_STATE, GEAS_ERR_TYPE, STATE_NAMES, GeasError

from .convert import ConversionError, error_code, fill_message, request_args
from .drain import REFUSAL
from .handlers import ANSWERS
from .sessions import break_quietly, cancel_quietly
from .status import abort_argument, abort_reply, abort_status, abort_unknown
from .surface import BREAK, COURSE, PARTIAL, PLEDGE, SIGNAL
from .table import UnknownInstance

log = logging.getLogger("bridge_server")


class Calls:
    def __init__(self, table, drain, park=None):
        self._table = table
        self._park = park
        self._drain = drain

    def handler(self, surface, method):
        """The behavior of one unary rpc. A server that drains refuses every
        new one with UNAVAILABLE before it reads the request."""
        behaviors = {PLEDGE: self._pledge, SIGNAL: self._signal,
                     PARTIAL: self._partial, BREAK: self._break,
                     COURSE: self._course}
        behavior = behaviors[method.role]

        def run(request, context):
            self._drain.refuse(context)
            return behavior(surface, method, request, context)
        return run

    def _unknown(self, context, instance_id):
        """An id that names nothing here. While the server drains that is a
        session being handed over, so the answer is UNAVAILABLE, go elsewhere,
        rather than NOT_FOUND."""
        if self._drain.is_draining:
            context.abort(grpc.StatusCode.UNAVAILABLE, REFUSAL)
        abort_unknown(context, instance_id)

    def _run(self, surface, request, context, what, action):
        """Runs action(contract) with the instance admitted. An unknown id is
        NOT_FOUND and a Geas status its gRPC code. A call the drain's release
        ended answers GEAS_ERR_STATE through its wait, and crosses as
        UNAVAILABLE: whatever it latched is in the row the session resumes
        from."""
        try:
            inst = self._table.acquire(request.instance_id, surface.contract)
        except UnknownInstance:
            self._unknown(context, request.instance_id)
        try:
            return action(inst.contract)
        except GeasError as e:
            if e.status == GEAS_ERR_STATE and self._drain.is_draining:
                context.abort(grpc.StatusCode.UNAVAILABLE, f"{what}: {REFUSAL}")
            abort_status(context, e, what)
        finally:
            inst.gate.leave()

    @staticmethod
    def _args(method, request, context):
        try:
            return request_args(request)
        except ValueError as e:
            # ConversionError is one, and protobuf's own reads raise the rest
            abort_argument(context, method.target, e)

    def _pledge(self, surface, method, request, context):
        """The reply is decoded inside the gate, so the value it reads off
        the instance heap is copied out before an ending can reclaim it."""
        args = self._args(method, request, context)
        name = f"{surface.contract}.{method.target}"

        def fulfill_and_fill(contract):
            reply = method.reply()
            with ANSWERS.watching(contract, name) as ran:
                try:
                    value = contract.fulfill_sync(method.target, *args)
                except GeasError as e:
                    # A supplied body ran, so the arguments conformed and
                    # the body's own answer did not
                    if e.status == GEAS_ERR_TYPE and ran[0]:
                        raise ConversionError("the runtime refused the supplied "
                                              "body's answer, GEAS_ERR_TYPE") from e
                    raise
            fill_message(reply, value)
            return reply
        try:
            return self._run(surface, request, context,
                             f"fulfill {method.target}", fulfill_and_fill)
        except ConversionError as e:
            abort_reply(context, method.target, e)

    def _signal(self, surface, method, request, context):
        args = self._args(method, request, context)
        self._run(surface, request, context, f"signal {method.target}",
                  lambda c: c.signal(method.target, *args))
        return method.reply()

    def _partial(self, surface, method, request, context):
        partial, state = self._run(surface, request, context, "partial",
                                   lambda c: (c.partial(), c.state()))
        reply = method.reply(state=state_number(surface, state))
        reply.fulfilled.extend(partial.fulfilled)
        reply.pending.extend(partial.pending)
        reply.broken.extend(partial.broken)
        for name, value in partial.errors:
            if value is not None:
                reply.errors.add(pledge=name, err=error_code(value))
        return reply

    def _break(self, surface, method, request, context):
        """Break ends the contract while its stream stays, so it drains the
        gate rather than closing it: the bodies are asked to stop, the calls
        already admitted finish, the break runs with nothing in flight, and
        the calls held back then reach the broken instance. A gate already
        closed belongs to an ending under way, which reclaims the instance
        itself."""
        try:
            inst = self._table.lookup(request.instance_id, surface.contract)
        except UnknownInstance:
            abort_unknown(context, request.instance_id)
        cancel_quietly(inst.contract)
        if not inst.gate.drain():
            abort_unknown(context, request.instance_id)
        try:
            is_armed = self._arm_break_row(inst)
            if break_quietly(inst.contract) and is_armed:
                inst.break_row.set()
        finally:
            inst.gate.reopen()
        return method.reply()

    def _arm_break_row(self, inst):
        """Arms autopark under the session's token before the break, so the
        break writes the row it leaves behind. Answers whether it is armed;
        an instance a Break already reclaimed has nothing left to write."""
        if not (self._park and inst.park_token):
            return False
        try:
            inst.contract.set_autopark(self._park.dsn, inst.park_token)
            return True
        except GeasError as e:
            log.info("session %d autopark before its break answered %s",
                     inst.instance_id, e.status_name)
            return False

    def _course(self, surface, method, request, context):
        info = self._run(surface, request, context, "course",
                         lambda c: c.course_info())
        return method.reply(state=info.state, step=info.step,
                            status=info.status, wait_due_ms=info.wait_due_ms)


def state_number(surface, state):
    """The runtime state in the file's ContractState enum. A file without
    the workflow tail has no REMEDYING, and none of its contracts reach it;
    the break it ends in is the nearest name it does carry."""
    name = STATE_NAMES.get(state, "Broken").upper()
    value = surface.state_enum.values_by_name.get(name)
    if value is None:
        value = surface.state_enum.values_by_name["BROKEN"]
    return value.number
