"""server.py: one runtime, every loaded contract, one gRPC server.

Startup is the in process host's order and nothing else: load each module,
bind the supplied bodies, freeze, then read each emitted .proto against the
registered contracts and register one generic handler per service. The
runtime's ticker runs for the server's life, so a deadline, a lapse, and a
course's wait fall due with no rpc in flight to tick them.

SIGTERM and SIGINT start the drain in drain.py, and serve answers the
exit code it ends with: 0 when every live session was handed over or had
already ended, and drain.DRAIN_INCOMPLETE when one was not, in which case
the process leaves at once rather than wait on a body that never returns.
"""

import logging
import os
import signal
import sys
import threading
from concurrent import futures
from dataclasses import dataclass

import grpc
from google.protobuf.message import DecodeError

from geas import Runtime

from .calls import Calls
from .drain import DrainState, run_drain
from .handlers import bind_handlers, load_handlers
from .lifecycle import Lifecycle, ParkStore
from .protoload import load_protos
from .sessions import Reaper, SessionSlots
from .status import abort_argument
from .surface import RESUME, SESSION, build_surfaces
from .table import InstanceTable
from .watch import EventWatch

log = logging.getLogger("bridge_server")

# How long a stopping server gives its streams to finish their last word
STOP_GRACE_S = 2.0


@dataclass(frozen=True)
class Config:
    runtime: str
    modules: tuple
    protos: tuple
    handlers: tuple
    host: str
    port: int
    park_dsn: str
    tick_ms: int
    max_workers: int
    reserve_workers: int
    drain_ms: int
    remedy_drain_ms: int
    event_log: str


def _parsed(method, behavior):
    """Parses the request inside the rpc rather than in gRPC's own
    deserializer, so bytes that do not parse as the request message, a
    string that is not UTF-8, a message nested past the parser's depth, are
    INVALID_ARGUMENT, the client's fault, and not the INTERNAL a failed
    deserializer answers"""
    def run(raw, context):
        try:
            request = method.request.FromString(raw)
        except DecodeError:
            abort_argument(context, method.name, "the request does not parse as "
                           f"{method.request.DESCRIPTOR.name}")
        return behavior(request, context)
    return run


def _method_handler(lifecycle, calls, surface, method):
    serializers = dict(request_deserializer=None,
                       response_serializer=method.reply.SerializeToString)
    if method.role == SESSION:
        return grpc.unary_stream_rpc_method_handler(
            _parsed(method, lambda req, ctx: lifecycle.session(surface, req, ctx)),
            **serializers)
    if method.role == RESUME:
        return grpc.unary_stream_rpc_method_handler(
            _parsed(method, lambda req, ctx: lifecycle.resume(surface, req, ctx)),
            **serializers)
    return grpc.unary_unary_rpc_method_handler(
        _parsed(method, calls.handler(surface, method)), **serializers)


def _generic_handlers(lifecycle, calls, surfaces):
    out = []
    for surface in surfaces.values():
        table = {m.name: _method_handler(lifecycle, calls, surface, m)
                 for m in surface.methods}
        out.append(grpc.method_handlers_generic_handler(surface.service, table))
        log.info("serving %s, %d rpcs%s", surface.service, len(table),
                 ", engine driven" if surface.has_course else "")
    return tuple(out)


def open_runtime(config, watch):
    """The runtime with every module loaded, every body bound, the event
    hook installed, and frozen."""
    runtime = Runtime(config.runtime)
    for module in config.modules:
        runtime.load(module)
    bind_handlers(runtime, load_handlers(config.handlers))
    watch.install(runtime)
    runtime.freeze()
    if config.tick_ms > 0:
        runtime.start_ticker(config.tick_ms)
    return runtime


def _stop_signals():
    """An Event SIGTERM and SIGINT set, the drain's start."""
    stop = threading.Event()

    def on_signal(signum, frame):
        log.info("%s received", signal.Signals(signum).name)
        stop.set()
    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)
    return stop


def _leave(code):
    """Leaves the process at once with code, the logs written out first,
    for a drain that left a body running under the runtime."""
    logging.shutdown()
    sys.stdout.flush()
    sys.stderr.flush()
    os._exit(code)


def serve(config):
    """Runs the server until SIGTERM or SIGINT and answers the exit code."""
    # The pool is checked before anything loads, so a size that cannot hold
    # a session beside the reserve refuses to start
    slots = SessionSlots(config.max_workers, config.reserve_workers)
    watch = EventWatch(config.event_log)
    runtime = open_runtime(config, watch)
    _, loaded = load_protos(config.protos)
    surfaces = build_surfaces(loaded, runtime)
    table = InstanceTable()
    park = ParkStore(config.park_dsn) if config.park_dsn else None
    drain = DrainState(config.drain_ms, config.remedy_drain_ms)
    lifecycle = Lifecycle(runtime, table, park, slots, Reaper(), drain, watch)
    # A session holds a worker thread for the instance's whole life, and the
    # slots keep the reserve free for the calls that drive them
    pool = futures.ThreadPoolExecutor(max_workers=config.max_workers)
    server = grpc.server(pool)
    server.add_generic_rpc_handlers(
        _generic_handlers(lifecycle, Calls(table, drain, park), surfaces))
    bound = server.add_insecure_port(f"{config.host}:{config.port}")
    stop = _stop_signals()
    server.start()
    log.info("listening on %s:%d, sessions are streams, at most %d live",
             config.host, bound, slots.limit)
    # A wait with a timeout, so the signal handler runs between waits
    while not stop.wait(1.0):
        pass
    code = run_drain(drain, lifecycle, table)
    if code != 0:
        _leave(code)
    # The grace lets the drained streams send their UNAVAILABLE, and the
    # pool joins before the runtime goes away underneath a body
    server.stop(STOP_GRACE_S).wait()
    lifecycle.shutdown()
    pool.shutdown(wait=True)
    runtime.shutdown()
    log.info("stopped")
    return 0
