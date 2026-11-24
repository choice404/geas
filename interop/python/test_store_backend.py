"""test_store_backend.py: a store backend written in Python, held to the
seam's contract through ctypes. geas.memstore keeps every row in dicts and
is no database, so everything here reaches the runtime through callbacks
into Python on whatever thread the runtime makes the call from.

The registration rules come first, the statuses a bad, reserved, or twice
registered scheme, a backend short a park entry, and a frozen runtime
answer. Then the park row whole: the engine driven saga parked mid course
into the dict and claimed by a second Runtime sharing the same store, which
finishes it. Then autopark writing the rows from the runtime's own threads,
a row rewritten between a claimer's read and its take, which the generation
catches, and two runtimes claiming one row round after round with exactly
one winner. Then a park_put that raises: the park answers GEAS_ERR_STORE,
the traceback is logged, and the process carries on. Then two ledgers
fulfilled through receipts so their store calls land on two pool workers at
once, the keyed rows and a transfer over the dict, and the SQL entries over
a backend that keeps its rows in the sqlite3 module.

Exit status 0 means every check below held.
"""

import logging
import os
import shutil
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

from geas import (GEAS_COURSE_FINISHED, GEAS_COURSE_WAITING,  # noqa: E402
                  GEAS_ERR_NAME, GEAS_ERR_STATE, GEAS_ERR_STORE, GEAS_ERR_TYPE,
                  GEAS_FULFILLED, GEAS_TY_FLOAT, GEAS_TY_STRING, Err, GeasError,
                  MemoryStore, Ok, Record, Runtime)

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "target" / "geas-out"
SCHEME = "pydict"

# The step the compiled course waits on its delivered signal at
STEP_SELECT = 5

# Real seconds a course, a body, or a thread gets before the gate calls it lost
WAIT_SECONDS = 10
CLAIM_ROUNDS = 16

NO_SUCH_ACCOUNT = (0, [])

_failures = 0


def check(cond, what):
    global _failures
    if not cond:
        print(f"[test_store_backend.py] FAIL: {what}", file=sys.stderr)
        _failures = 1


def dsn_for(what, scheme=SCHEME):
    """A dsn naming a database of this process's own"""
    return f"{scheme}:{os.getpid()}-{what}"


def refused(status, what, call):
    """Holds call to raising a GeasError of status"""
    try:
        call()
        check(False, f"{what} should be refused")
    except GeasError as error:
        check(error.status == status, f"{what} answers {error.status_name}")


class LogCapture(logging.Handler):
    """Keeps what the binding logs, so the gate reads it and stderr stays quiet"""

    def __init__(self):
        super().__init__()
        self.records = []

    def emit(self, record):
        self.records.append(record)


class CourseHost:
    """The saga's abstract bodies and how many of them ran"""

    def __init__(self):
        self.runs = 0
        self._lock = threading.Lock()

    def _ran(self, answer):
        with self._lock:
            self.runs += 1
        return answer

    def authorize(self, inst, args):
        return self._ran(Ok(Record("AUTH-1")))

    def capture(self, inst, args):
        return self._ran(Ok(Record("RC-7", 100)))

    def reserve(self, inst, args):
        return self._ran(Ok(Record(f"R-{args[0]}", args[0], args[1])))

    def ship(self, inst, args):
        return self._ran(Ok(Record("ACME", "T-1")))

    def chase(self, inst, args):
        return self._ran(Ok(None))

    def refund(self, inst, args):
        return self._ran(Ok(None))


def seam_runtime(store, host=None, scheme=SCHEME):
    """A runtime with store behind scheme, the saga bound, and the ledger"""
    host = host or CourseHost()
    rt = Runtime(OUT / "libgeasrt.so")
    rt.register_store_backend(scheme, store)
    rt.load(OUT / "liborder_course.geas.so")
    rt.load(OUT / "libledger.geas.so")
    for body in ("authorize", "capture", "reserve", "ship", "chase", "refund"):
        rt.bind(f"OrderCourse.{body}", getattr(host, body))
    rt.freeze()
    return rt


def settle(saga, want, step=None):
    """Waits until the course reads want, at step when one is named"""
    deadline = time.monotonic() + WAIT_SECONDS
    info = saga.course_wait(WAIT_SECONDS * 1000)
    while time.monotonic() < deadline:
        if info.state == want and (step is None or info.step == step):
            return True
        time.sleep(0.001)
        info = saga.course_wait(WAIT_SECONDS * 1000)
    return False


def deliver_and_finish(saga):
    saga.signal("delivered", Record("ACME", "T-1"))
    return settle(saga, GEAS_COURSE_FINISHED) and saga.state() == GEAS_FULFILLED


# ---- registration ----

class NoTake:
    """A backend short one required entry"""

    def park_put(self, conn, row):
        return None

    def park_get(self, conn, key):
        return None


def case_register():
    store = MemoryStore()
    rt = Runtime(OUT / "libgeasrt.so")
    for bad in ("", "Mem", "1mem", "m:x", "sqlite", "file", "a" * 33):
        refused(GEAS_ERR_NAME, f"the scheme {bad!r}",
                lambda: rt.register_store_backend(bad, store))
    refused(GEAS_ERR_TYPE, "a backend with no park_take",
            lambda: rt.register_store_backend(SCHEME, NoTake()))
    rt.register_store_backend(SCHEME, store)
    refused(GEAS_ERR_NAME, "a scheme registered twice",
            lambda: rt.register_store_backend(SCHEME, store))
    rt.freeze()
    refused(GEAS_ERR_STATE, "a registration on a frozen runtime",
            lambda: rt.register_store_backend("late", store))
    rt.shutdown()


# ---- the park row ----

def case_course_handoff():
    """Parks the saga mid course on one runtime and finishes it on another"""
    store, dsn = MemoryStore(), dsn_for("course")
    name = dsn.split(":", 1)[1]
    first = seam_runtime(store)
    saga = first.sign("OrderCourse")
    check(settle(saga, GEAS_COURSE_WAITING, STEP_SELECT), "the course rests at the select")
    saga.park(dsn, "mid")
    saga.release()
    first.shutdown()
    check(store.parks(name) == 1, "the dict holds the parked row")

    host = CourseHost()
    second = seam_runtime(store, host)
    peek = second.resume(dsn, "mid")
    check(store.parks(name) == 1, "a resume leaves the row")
    peek.release()
    claimed = second.claim(dsn, "mid")
    check(store.parks(name) == 0, "the claim takes the row")
    check(deliver_and_finish(claimed), "the course finishes on the second runtime")
    check(host.runs == 0, "no body ran again on the second runtime")
    refused(GEAS_ERR_NAME, "a second claim", lambda: second.claim(dsn, "mid"))
    second.shutdown()


class WatchedStore(MemoryStore):
    """A MemoryStore that notes the thread every park write arrives on"""

    def __init__(self):
        super().__init__()
        self.put_threads = set()
        self._watch = threading.Lock()

    def park_put(self, conn, row):
        with self._watch:
            self.put_threads.add(threading.get_ident())
        super().park_put(conn, row)


def case_course_autopark():
    """Autopark writes the rows, the release the last, and the claimed
    course writes its own from the worker it resumes on"""
    store, dsn = WatchedStore(), dsn_for("auto")
    first = seam_runtime(store)
    saga = first.sign("OrderCourse")
    saga.set_autopark(dsn, "auto")
    check(settle(saga, GEAS_COURSE_WAITING, STEP_SELECT), "the course rests at the select")
    saga.release()
    first.shutdown()

    second = seam_runtime(store)
    claimed = second.claim(dsn, "auto")
    claimed.set_autopark(dsn, "auto")
    check(settle(claimed, GEAS_COURSE_WAITING, STEP_SELECT), "the claimed course rests")
    store.put_threads.clear()
    check(deliver_and_finish(claimed), "the course finishes from the autopark row")
    check(store.put_threads - {threading.get_ident()},
          "a park write arrived on a thread that is not the host's")
    second.shutdown()


class RewritingStore(MemoryStore):
    """A MemoryStore that writes the row again, the same bytes under a new
    generation, right after the first read of it"""

    def __init__(self):
        super().__init__()
        self.is_armed = False
        self.generations = []
        self.takes = []

    def park_get(self, conn, key):
        row = super().park_get(conn, key)
        if row is None:
            return None
        self.generations.append(row.gen)
        if self.is_armed:
            self.is_armed = False
            super().park_put(conn, row)
        return row

    def park_take(self, conn, expected):
        is_taken = super().park_take(conn, expected)
        self.takes.append(is_taken)
        return is_taken


def case_generation():
    """A row rewritten since the read is not the row the claimer read"""
    store, dsn = RewritingStore(), dsn_for("gen")
    rt = seam_runtime(store)
    saga = rt.sign("OrderCourse")
    check(settle(saga, GEAS_COURSE_WAITING, STEP_SELECT), "the course rests at the select")
    saga.park(dsn, "gen")
    saga.release()
    store.is_armed = True
    claimed = rt.claim(dsn, "gen")
    check(store.takes == [False, True],
          f"the stale take misses and the claim goes round again, got {store.takes}")
    check(len(set(store.generations)) == 2 and all(g & 1 for g in store.generations),
          f"every write took a fresh odd generation, got {store.generations}")
    check(deliver_and_finish(claimed), "the claimed course finishes")
    rt.shutdown()


def claim_into(rt, dsn, gate, statuses, slot):
    """One claimer: lines up at the gate, claims, and records its status"""
    try:
        gate.wait(WAIT_SECONDS)
        rt.claim(dsn, "contend").break_()
        statuses[slot] = 0
    except GeasError as error:
        statuses[slot] = error.status
    except threading.BrokenBarrierError:
        statuses[slot] = -1


def case_contend():
    """Two runtimes claim one row, round after round, and one of them wins"""
    store, dsn, data = MemoryStore(), dsn_for("contend"), dsn_for("contend-data")
    parker, left, right = (seam_runtime(store) for _ in range(3))
    for _ in range(CLAIM_ROUNDS):
        ledger = parker.sign("Ledger", vows={"dsn": data})
        ledger.park(dsn, "contend")
        ledger.release()
        gate, statuses = threading.Barrier(2), [None, None]
        claimers = [threading.Thread(target=claim_into, args=(rt, dsn, gate, statuses, k))
                    for k, rt in enumerate((left, right))]
        for claimer in claimers:
            claimer.start()
        for claimer in claimers:
            claimer.join(WAIT_SECONDS)
        check(sorted(statuses) == [0, GEAS_ERR_NAME],
              f"exactly one claimer wins and the other finds no row, got {statuses}")
    for rt in (parker, left, right):
        rt.shutdown()


# ---- a backend that raises ----

class FailingStore(MemoryStore):
    """A MemoryStore whose park write raises while it is told to"""

    def __init__(self):
        super().__init__()
        self.is_failing = False

    def park_put(self, conn, row):
        if self.is_failing:
            raise RuntimeError("the disk is full")
        super().park_put(conn, row)


def case_park_raises(logs):
    store, dsn = FailingStore(), dsn_for("raise")
    name = dsn.split(":", 1)[1]
    rt = seam_runtime(store)
    saga = rt.sign("OrderCourse")
    check(settle(saga, GEAS_COURSE_WAITING, STEP_SELECT), "the course rests at the select")
    saga.park(dsn, "raise")
    store.is_failing = True
    logs.records.clear()
    refused(GEAS_ERR_STORE, "a park whose backend raised", lambda: saga.park(dsn, "raise"))
    raised = [r for r in logs.records if r.exc_info and r.exc_info[0] is RuntimeError]
    check(len(raised) == 1 and "park_put" in raised[0].getMessage(),
          "the exception is logged once with its traceback and its entry")
    check(store.parks(name) == 1, "the row the key held stays")
    store.is_failing = False
    saga.park(dsn, "raise")
    saga.release()
    claimed = rt.claim(dsn, "raise")
    check(deliver_and_finish(claimed), "the runtime carries on and the course finishes")
    rt.shutdown()


# ---- the Store surface ----

class MeetingStore(MemoryStore):
    """A MemoryStore whose inserts wait for each other, so two of them are
    inside the backend at once, and that notes the thread of every call"""

    def __init__(self):
        super().__init__()
        self.meeting = threading.Barrier(2)
        self.insert_threads = []
        self.open_threads = set()
        self._watch = threading.Lock()

    def open(self, target):
        with self._watch:
            self.open_threads.add(threading.get_ident())
        return super().open(target)

    def row_insert(self, conn, schema, cells):
        with self._watch:
            self.insert_threads.append(threading.get_ident())
        self.meeting.wait(WAIT_SECONDS)
        super().row_insert(conn, schema, cells)


def case_worker_threads():
    """Two ledgers fulfilled through receipts reach the backend from two
    pool workers at the same time"""
    store, data = MeetingStore(), dsn_for("threads")
    rt = seam_runtime(store)
    ledgers = [rt.sign("Ledger", vows={"dsn": data}) for _ in range(2)]
    receipts = [ledger.fulfill("open", k + 1, f"owner-{k}", 10.0)
                for k, ledger in enumerate(ledgers)]
    answers = [receipt.wait() for receipt in receipts]
    for receipt in receipts:
        receipt.release()
    check(answers == [Ok(True), Ok(True)], f"both inserts landed, got {answers}")
    host = threading.get_ident()
    check(host in store.open_threads, "the sign opened its connection on the host thread")
    check(len(set(store.insert_threads)) == 2 and host not in store.insert_threads,
          f"the inserts ran on two threads, neither the host's, got {store.insert_threads}")
    for ledger in ledgers:
        ledger.break_()
    rt.shutdown()


def balance(rt, data, account):
    """One account's balance read through a fresh ledger"""
    ledger = rt.sign("Ledger", vows={"dsn": data})
    answer = ledger.fulfill_sync("balance", account)
    ledger.break_()
    return answer


def ledger_rows(rt, data):
    ledger = rt.sign("Ledger", vows={"dsn": data})
    check(ledger.fulfill_sync("open", 1, "ann", 50.0) == Ok(True) and
          ledger.fulfill_sync("open", 2, "bob", 10.0) == Ok(True), "open two accounts")
    refused(GEAS_ERR_STORE, "a taken key", lambda: ledger.fulfill_sync("open", 1, "ann", 50.0))
    check(ledger.fulfill_sync("set_balance", 2, "bob", 15.0) == Ok(True), "update a row")
    check(ledger.fulfill_sync("balance", 9) == Err(NO_SUCH_ACCOUNT), "a missing row is a value")
    ledger.break_()
    check(balance(rt, data, 1) == Ok(50.0) and balance(rt, data, 2) == Ok(15.0),
          "the rows read back")


def ledger_transfers(rt, data):
    transfer = rt.sign("Ledger", vows={"dsn": data})
    check(transfer.fulfill_sync("debit", 1, 20.0) == Ok(None) and
          transfer.fulfill_sync("credit", 2, 20.0) == Ok(None), "a transfer commits")
    transfer.break_()
    check(balance(rt, data, 1) == Ok(30.0) and balance(rt, data, 2) == Ok(35.0),
          "both writes landed")
    undone = rt.sign("Ledger", vows={"dsn": data})
    check(undone.fulfill_sync("debit", 1, 20.0) == Ok(None), "the debit runs in the episode")
    check(undone.fulfill_sync("credit", 99, 20.0) == Err(NO_SUCH_ACCOUNT),
          "a credit to nobody is the ledger's own Err")
    undone.break_()
    check(balance(rt, data, 1) == Ok(30.0), "and the debit rolled back with it")


def case_ledger():
    """The keyed rows and a transfer over the dict, the SQL forms refused"""
    store, data = MemoryStore(), dsn_for("ledger")
    rt = seam_runtime(store)
    ledger_rows(rt, data)
    ledger_transfers(rt, data)
    ledger = rt.sign("Ledger", vows={"dsn": data})
    refused(GEAS_ERR_STORE, "an aggregate with no SQL entry",
            lambda: ledger.fulfill_sync("owned_total", "ann"))
    refused(GEAS_ERR_STORE, "an ordered query with no SQL entry",
            lambda: ledger.fulfill_sync("owners_asc", 1.0))
    ledger.break_()
    rt.shutdown()


class SqlStore:
    """A backend whose park rows sit in a MemoryStore and whose schema rows
    sit in a database file the sqlite3 module opens, so it has the SQL
    entries. conn is the pair of the two connections."""

    def __init__(self, sqlite3, scratch):
        self._sqlite3 = sqlite3
        self._scratch = scratch
        self._parks = MemoryStore()

    def open(self, target):
        rows = self._sqlite3.connect(self._scratch / f"{target}.db", isolation_level=None,
                                     check_same_thread=False)
        # A scratch file the gate removes needs no sync to disk
        rows.execute("PRAGMA synchronous = OFF")
        return (self._parks.open(target), rows)

    def close(self, conn):
        conn[1].close()

    def park_put(self, conn, row):
        self._parks.park_put(conn[0], row)

    def park_get(self, conn, key):
        return self._parks.park_get(conn[0], key)

    def park_take(self, conn, expected):
        return self._parks.park_take(conn[0], expected)

    def reconcile(self, conn, schema):
        kinds = {GEAS_TY_FLOAT: "REAL", GEAS_TY_STRING: "TEXT"}
        columns = [f"{name} {kinds.get(ty, 'INTEGER')}" for name, ty in schema.columns]
        columns[0] += " PRIMARY KEY"
        conn[1].execute(f"CREATE TABLE IF NOT EXISTS {schema.table} ({', '.join(columns)})")

    def row_insert(self, conn, schema, cells):
        marks = ", ".join("?" for _ in cells)
        conn[1].execute(f"INSERT INTO {schema.table} VALUES ({marks})", cells)

    def exec_params(self, conn, sql, params):
        return conn[1].execute(sql, params).rowcount

    def query(self, conn, sql, params, col_types):
        return conn[1].execute(sql, params).fetchall()


def case_sql(scratch):
    """The predicate, ordered, and aggregate forms ride the SQL entries"""
    try:
        import sqlite3
    except ImportError:
        print("[test_store_backend.py] no sqlite3 module, the SQL entries are not driven")
        return
    data = dsn_for("sql", "pysql")
    rt = seam_runtime(SqlStore(sqlite3, scratch), scheme="pysql")
    ledger = rt.sign("Ledger", vows={"dsn": data})
    accounts = ((1, "ann", 50.0), (2, "bob", 10.0), (3, "ann", 7.5))
    check(all(ledger.fulfill_sync("open", *account) == Ok(True) for account in accounts),
          "open three accounts")
    check(ledger.fulfill_sync("owned_total", "ann") == Ok(57.5), "a sum rides query")
    check(ledger.fulfill_sync("rich", 10.0) == Ok(2), "a count rides query")
    check(ledger.fulfill_sync("owners_asc", 8.0) == Ok("bobann"), "an ordered query rides query")
    check(ledger.fulfill_sync("owned_total", "nobody") == Ok(0.0), "an empty sum is zero")
    refused(GEAS_ERR_STORE, "a keyed read with no row_find entry",
            lambda: ledger.fulfill_sync("balance", 1))
    ledger.break_()
    rt.shutdown()


def main():
    logs = LogCapture()
    logger = logging.getLogger("geas.store")
    logger.addHandler(logs)
    logger.propagate = False
    scratch = Path(tempfile.mkdtemp(prefix="store_backend_py.", dir=ROOT / "target"))
    try:
        case_register()
        case_course_handoff()
        case_course_autopark()
        case_generation()
        case_contend()
        case_park_raises(logs)
        case_worker_threads()
        case_ledger()
        case_sql(scratch)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    if _failures:
        return 1
    print("[test_store_backend.py] ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
