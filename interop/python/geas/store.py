"""Store backends written in Python.

A backend is any object with the methods below, registered on a Runtime
under a scheme name, so a dsn spelled "scheme:rest" reaches it with "rest".
StoreBinding fills the runtime's GeasStoreBackend table with ctypes callbacks
over that object, the Python twin of geas_store_register_backend in
docs/abi.md, Store backends.

The methods, conn being whatever open returned:

    open(target) -> conn                 optional, conn is target without it
    close(conn)                          optional
    park_put(conn, row)                  required, row is a ParkRow
    park_get(conn, key) -> ParkRow|None  required, key is bytes
    park_take(conn, expected) -> bool    required
    begin(conn), commit(conn), rollback(conn)
    reconcile(conn, schema)              schema is a StoreSchema
    row_find(conn, schema, key) -> cells|None
    row_insert(conn, schema, cells)
    row_update(conn, schema, key, cells)
    row_delete(conn, schema, key)
    exec(conn, sql)
    exec_params(conn, sql, params) -> affected row count
    query(conn, sql, params, col_types) -> rows of cells

park_put stores the row under row.key with a fresh nonzero odd generation of
its own choosing in place of row.gen. park_take deletes the row under
expected.key only when every column equals expected's, the generation among
them, as one step no other connection can come between, and answers whether
it did. Cells are a row's columns in declaration order as int, float, bool,
and str, a Char a one character string. An entry the object does not have
is left NULL in the table, and the runtime answers a call that reaches it
GEAS_ERR_STORE; one of the three park entries missing refuses the
registration with GEAS_ERR_TYPE.

A method fails by raising. A GeasError carries its own status to the
runtime, the way reconcile reports a diverged table as GEAS_ERR_TYPE, and
every other exception is GEAS_ERR_STORE. No exception ever crosses into C:
each one is logged with its traceback on the "geas.store" logger, and its
text is what geas_store_error reads on that connection.

Threads. A ctypes callback takes the interpreter lock on whatever thread
calls it, so the backend's methods run on the runtime's own threads: a pool
worker for a store call a pledge body makes and for a course's autopark
write, the ticker for a write a deadline causes, and the host thread for a
sign, a park, a resume, and a claim. The interpreter lock is handed over
between bytecodes and whenever a method blocks, so it orders nothing: two
instances reach the backend from two workers with their calls interleaved.
One connection is one thread's at a time. Everything connections share, the
rows above all, the backend guards with a lock of its own, and park_take
holds that lock across its compare and its delete. A method never calls
back into the runtime.
"""

import ctypes as C
import itertools
import logging
import threading

from ._abi import GEAS_ERR_STORE, GEAS_OK
from ._storeabi import (
    ENTRY_TYPES,
    GeasStoreBackend,
    ParkRow,
    StoreSchema,
    blob_bytes,
    park_row_out,
    park_row_py,
    record_out,
    rows_out,
    scalar_py,
    scalars_py,
    schema_py,
)
from .errors import GeasError, _check

log = logging.getLogger("geas.store")

__all__ = ["ParkRow", "StoreBinding", "StoreSchema", "register_store_backend"]

# The entries the binding answers by itself, whatever the backend object has
OWN_ENTRIES = ("open", "close", "error")

# What an entry with no status to give answers when it raised
STATUSLESS_ANSWERS = {"close": None, "error": 0}


class StoreBinding:
    """One Python backend behind one GeasStoreBackend table. The binding
    holds the backend object, the table, and every callback, and the Runtime
    that registered it holds the binding until shutdown, since the runtime
    keeps raw pointers to all of them."""

    def __init__(self, backend):
        self.backend = backend
        self.table = GeasStoreBackend()
        self.table.size = C.sizeof(GeasStoreBackend)
        self._callbacks = []
        self._lock = threading.Lock()
        self._conns = {}
        self._errors = {}
        self._handles = itertools.count(1)
        for name, entry_type in ENTRY_TYPES:
            self._fill(name, entry_type)

    def _fill(self, name, entry_type):
        """Sets one entry of the table, NULL when the backend lacks it"""
        body = getattr(self, f"_{name}", None)
        is_served = name in OWN_ENTRIES or callable(getattr(self.backend, name, None))
        if body is None or not is_served:
            return
        callback = entry_type(self._guarded(name, body))
        self._callbacks.append(callback)
        setattr(self.table, name, callback)

    def _guarded(self, name, body):
        """Wraps an entry so no exception leaves it for C"""
        def entry(handle, *args):
            try:
                result = body(handle, *args)
                return GEAS_OK if result is None else result
            except BaseException as error:
                return self._failed(name, handle, error)
        return entry

    def _failed(self, name, handle, error):
        """Logs an entry's exception and answers the status it stands for"""
        log.error("store backend entry %s raised", name,
                  exc_info=(type(error), error, error.__traceback__))
        text = f"{name}: {error}".encode("utf-8", "replace")
        with self._lock:
            if handle in self._conns:
                self._errors[handle] = C.create_string_buffer(text)
        if name in STATUSLESS_ANSWERS:
            return STATUSLESS_ANSWERS[name]
        if isinstance(error, GeasError) and error.status != GEAS_OK:
            return error.status
        return GEAS_ERR_STORE

    def _conn(self, handle):
        with self._lock:
            return self._conns[handle]

    # ---- the connection ----

    def _open(self, user, target, conn_out):
        text = target.decode("utf-8")
        opener = getattr(self.backend, "open", None)
        conn = opener(text) if callable(opener) else text
        handle = next(self._handles)
        with self._lock:
            self._conns[handle] = conn
        conn_out[0] = handle

    def _close(self, handle):
        with self._lock:
            conn = self._conns.pop(handle)
            self._errors.pop(handle, None)
        closer = getattr(self.backend, "close", None)
        if callable(closer):
            closer(conn)

    def _error(self, handle):
        """The text of the last exception on the connection, NULL for none"""
        with self._lock:
            buffer = self._errors.get(handle)
        return C.addressof(buffer) if buffer is not None else 0

    # ---- the park row ----

    def _park_put(self, handle, row):
        self.backend.park_put(self._conn(handle), park_row_py(row.contents))

    def _park_get(self, handle, key, alloc, out, is_found):
        row = self.backend.park_get(self._conn(handle), blob_bytes(key.contents))
        if row is None:
            return
        park_row_out(alloc.contents, key.contents, row, out.contents)
        is_found[0] = 1

    def _park_take(self, handle, expected, is_taken):
        row = park_row_py(expected.contents)
        is_taken[0] = 1 if self.backend.park_take(self._conn(handle), row) else 0

    # ---- the transactions ----

    def _begin(self, handle):
        self.backend.begin(self._conn(handle))

    def _commit(self, handle):
        self.backend.commit(self._conn(handle))

    def _rollback(self, handle):
        self.backend.rollback(self._conn(handle))

    # ---- the keyed rows ----

    def _reconcile(self, handle, schema):
        self.backend.reconcile(self._conn(handle), schema_py(schema.contents))

    def _row_find(self, handle, schema, key, alloc, row_out, is_found):
        shape = schema_py(schema.contents)
        cells = self.backend.row_find(self._conn(handle), shape, scalar_py(key[0]))
        if cells is None:
            return
        types = [ty for _, ty in shape.columns]
        record_out(alloc.contents, row_out.contents, types, cells)
        is_found[0] = 1

    def _row_insert(self, handle, schema, cols):
        shape = schema_py(schema.contents)
        cells = scalars_py(cols, len(shape.columns))
        self.backend.row_insert(self._conn(handle), shape, cells)

    def _row_update(self, handle, schema, key, cols):
        shape = schema_py(schema.contents)
        cells = scalars_py(cols, len(shape.columns))
        self.backend.row_update(self._conn(handle), shape, scalar_py(key[0]), cells)

    def _row_delete(self, handle, schema, key):
        shape = schema_py(schema.contents)
        self.backend.row_delete(self._conn(handle), shape, scalar_py(key[0]))

    # ---- the SQL entries ----

    def _exec(self, handle, sql):
        self.backend.exec(self._conn(handle), sql.decode("utf-8"))

    def _exec_params(self, handle, sql, params, nparams, affected):
        values = scalars_py(params, nparams)
        count = self.backend.exec_params(self._conn(handle), sql.decode("utf-8"), values)
        if affected:
            affected[0] = int(count or 0)

    def _query(self, handle, sql, params, nparams, col_types, ncols, alloc, out):
        values = scalars_py(params, nparams)
        types = [col_types[k] for k in range(ncols)]
        rows = self.backend.query(self._conn(handle), sql.decode("utf-8"), values, types)
        rows_out(alloc.contents, out.contents, types, rows)


def register_store_backend(runtime, scheme, backend):
    """Registers backend under scheme on runtime and answers the binding
    the runtime must hold. Runtime.register_store_backend is the door to
    this."""
    binding = StoreBinding(backend)
    name = scheme.encode("utf-8") if scheme is not None else None
    _check(runtime._lib.geas_store_register_backend(
        runtime._rt, name, C.byref(binding.table), None),
        f"geas_store_register_backend {scheme}")
    return binding
