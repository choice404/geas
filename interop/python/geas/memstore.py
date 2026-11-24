"""MemoryStore: a store backend that keeps every row in Python dicts.

It is the Python twin of tests/runtime/store_memory.h and no database: the
park rows live in a dict keyed by their key bytes and a schema's rows in a
dict keyed by their first column, so it carries the park entries, the keyed
row entries, and the transactions, and has no SQL entry at all. A Store
call that needs SQL, a predicate query, an ordered or paged one, or an
aggregate, is refused GEAS_ERR_STORE by the runtime.

One MemoryStore is one process's worth of databases, named by the text a
dsn carries past its scheme, so two Runtimes that register the same
MemoryStore see the same rows, and a row one parks the other claims.

    store = MemoryStore()
    rt.register_store_backend("pydict", store)
    saga.park("pydict:orders", "order-1")

Every database has a lock of its own, because the runtime calls a backend
from its pool workers and its ticker as well as the host thread, see
geas.store. A park write takes a fresh odd generation, and a take deletes
the row only while every column still equals the row its claimer read, the
generation among them, compared and deleted under that lock, which is what
leaves two claimers of one key with exactly one winner. A transaction is a
snapshot of the database's tables taken at begin: commit drops it, and a
rollback, or a close with the transaction still open, puts it back. The
park rows sit outside every snapshot. The rows live as long as the object
does and no longer, so it stands in tests and in hand offs inside one
process.
"""

import threading

from ._abi import GEAS_ERR_STORE, GEAS_ERR_TYPE
from ._storeabi import SCALAR_TAGS
from .errors import GeasError

UINT64_MASK = (1 << 64) - 1
INT64_SIGN = 1 << 63

# Where a database's generations start, mixed with the database's identity
GENERATION_SEED = 0x9E3779B97F4A7C15


class _Table:
    """One schema's rows, keyed by their first column"""

    def __init__(self, columns, rows=None):
        self.columns = columns
        self.rows = dict(rows or {})

    def copy(self):
        return _Table(self.columns, self.rows)


class _Database:
    """One named database: its lock, its park rows, and its tables"""

    def __init__(self):
        self.lock = threading.Lock()
        self.parks = {}
        self.tables = {}
        self._generation = (GENERATION_SEED ^ id(self)) & UINT64_MASK or GENERATION_SEED

    def next_generation(self):
        """A fresh odd generation, never the one before it"""
        x = self._generation
        x ^= (x << 13) & UINT64_MASK
        x ^= x >> 7
        x ^= (x << 17) & UINT64_MASK
        self._generation = x
        odd = x | 1
        return odd - (1 << 64) if odd & INT64_SIGN else odd

    def table(self, schema):
        """The schema's table, GEAS_ERR_STORE when nothing reconciled it"""
        table = self.tables.get(schema.table)
        if table is None:
            raise GeasError(GEAS_ERR_STORE, f"no such table {schema.table}")
        return table


class _Connection:
    """One connection: its database and the snapshot of an open transaction"""

    def __init__(self, database):
        self.database = database
        self.snapshot = None


class MemoryStore:
    """A store backend over dicts, see the module text."""

    def __init__(self):
        self._lock = threading.Lock()
        self._databases = {}

    def open(self, target):
        if not target:
            raise GeasError(GEAS_ERR_STORE, "a memory dsn names its database")
        with self._lock:
            database = self._databases.setdefault(target, _Database())
        return _Connection(database)

    def close(self, conn):
        """A transaction still open at close rolls back"""
        if conn.snapshot is None:
            return
        with conn.database.lock:
            conn.database.tables = conn.snapshot
        conn.snapshot = None

    def parks(self, target):
        """How many park rows the named database holds"""
        with self._lock:
            database = self._databases.get(target)
        if database is None:
            return 0
        with database.lock:
            return len(database.parks)

    # ---- the park rows ----

    def park_put(self, conn, row):
        database = conn.database
        with database.lock:
            database.parks[row.key] = row._replace(gen=database.next_generation())

    def park_get(self, conn, key):
        with conn.database.lock:
            return conn.database.parks.get(key)

    def park_take(self, conn, expected):
        """The compare and delete, one step under the database's lock"""
        database = conn.database
        with database.lock:
            if database.parks.get(expected.key) != expected:
                return False
            del database.parks[expected.key]
            return True

    # ---- the transactions ----

    def begin(self, conn):
        if conn.snapshot is not None:
            raise GeasError(GEAS_ERR_STORE, "a transaction is already open")
        with conn.database.lock:
            tables = conn.database.tables
            conn.snapshot = {name: table.copy() for name, table in tables.items()}

    def commit(self, conn):
        if conn.snapshot is None:
            raise GeasError(GEAS_ERR_STORE, "no transaction is open")
        conn.snapshot = None

    def rollback(self, conn):
        if conn.snapshot is None:
            raise GeasError(GEAS_ERR_STORE, "no transaction is open")
        with conn.database.lock:
            conn.database.tables = conn.snapshot
        conn.snapshot = None

    # ---- the keyed rows ----

    def reconcile(self, conn, schema):
        """Creates the schema's table, or holds a present one to it column
        for column"""
        if not schema.columns:
            raise GeasError(GEAS_ERR_TYPE, f"schema {schema.table} has no column")
        if any(ty not in SCALAR_TAGS for _, ty in schema.columns):
            raise GeasError(GEAS_ERR_TYPE, f"schema {schema.table} holds a non scalar")
        database = conn.database
        with database.lock:
            table = database.tables.get(schema.table)
            if table is None:
                database.tables[schema.table] = _Table(schema.columns)
            elif table.columns != schema.columns:
                raise GeasError(GEAS_ERR_TYPE, f"table {schema.table} diverged")

    def row_find(self, conn, schema, key):
        database = conn.database
        with database.lock:
            return database.table(schema).rows.get(key)

    def row_insert(self, conn, schema, cells):
        database = conn.database
        with database.lock:
            rows = database.table(schema).rows
            if cells[0] in rows:
                raise GeasError(GEAS_ERR_STORE, f"key {cells[0]!r} is taken")
            rows[cells[0]] = tuple(cells)

    def row_update(self, conn, schema, key, cells):
        database = conn.database
        with database.lock:
            rows = database.table(schema).rows
            if key not in rows:
                return
            del rows[key]
            rows[cells[0]] = tuple(cells)

    def row_delete(self, conn, schema, key):
        database = conn.database
        with database.lock:
            database.table(schema).rows.pop(key, None)
