/* test_store_seam.c: the store backend seam, held to its contract with a
 * second backend behind it. tests/runtime/store_memory.h keeps every row in
 * process memory and is no database at all, so everything this gate drives
 * through it reaches the runtime through the structured entries of the
 * backend table alone.
 *
 * The registration rules come first: the statuses a malformed table, a bad
 * or reserved scheme, a second registration of one scheme, and a frozen
 * runtime answer, and a table longer than the runtime knows accepted with
 * its tail ignored. Then the dsn routing: a registered scheme reaches its
 * backend, "sqlite:", a bare path, ":memory:", and "file:" reach SQLite as
 * they always did, and a scheme reaches a backend only through a runtime.
 * Then registration racing opens on other threads, which the TSan run of
 * this gate watches. Then the park row path whole: the engine driven saga
 * parked mid course into memory and claimed on a second runtime that runs
 * it to the end, the same through autopark and a release, a resume that
 * leaves the row, and two runtimes racing one claim with exactly one
 * winner. Last the Store surface over memory: the Ledger's keyed reads and
 * writes, a committed transfer, a transfer an Err rolls back, the forms
 * that need SQL refused GEAS_ERR_STORE, and a ledger parked and resumed on
 * another runtime reading the same rows. */

#define TEST_NAME "test_store_seam"
#include "workflow_util.h"
#include "course_host.h"
#include "store_memory.h"

#include "sqlite3.h"

#include <unistd.h>

#define LEDGER_SO "target/geas-out/libledger.geas.so"
#define CLAIM_RACE_ROUNDS 24
#define REG_THREADS 4
#define REG_PER_THREAD 8
#define OPEN_THREADS 4
#define OPEN_ROUNDS 64

static MemStore g_mem;

/* A dsn naming a memory database of this process's own */
static void mem_dsn(char* out, size_t cap, const char* what) {
    snprintf(out, cap, "mem:%d-%s", (int)getpid(), what);
}

static GeasRuntime* seam_runtime(void) {
    GeasRuntime* rt = course_runtime();
    if (!rt) return NULL;
    int ok = geas_store_register_backend(rt, "mem", &MEMORY_BACKEND, &g_mem) == GEAS_OK &&
             course_bind(rt) && geas_module_load(rt, LEDGER_SO) == GEAS_OK;
    CHECK(ok, "register memory, load the saga and the ledger");
    if (!ok) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

/* ---- registration ---- */

/* A table one entry longer than the runtime knows, the tail growth a later
 * backend compiled against a longer header brings */
typedef struct LongerBackend {
    GeasStoreBackend known;
    void*            later;
} LongerBackend;

static void case_register(void) {
    GeasRuntime* rt = fake_runtime();
    if (!rt) return;
    GeasStoreBackend b = MEMORY_BACKEND;
    CHECK(geas_store_register_backend(NULL, "mem", &b, &g_mem) == GEAS_ERR_TYPE, "NULL runtime");
    CHECK(geas_store_register_backend(rt, NULL, &b, &g_mem) == GEAS_ERR_TYPE, "NULL scheme");
    CHECK(geas_store_register_backend(rt, "mem", NULL, &g_mem) == GEAS_ERR_TYPE, "NULL table");
    b.size = GEAS_STORE_BACKEND_V1_SIZE - (uint32_t)sizeof(void*);
    CHECK(geas_store_register_backend(rt, "mem", &b, &g_mem) == GEAS_ERR_VERSION, "short table");
    b = MEMORY_BACKEND;
    b.park_take = NULL;
    CHECK(geas_store_register_backend(rt, "mem", &b, &g_mem) == GEAS_ERR_TYPE,
          "a required entry missing");
    static const char* bad[] = { "", "Mem", "1mem", "m m", "m:x", "sqlite", "file",
                                 "abcdefghijklmnopqrstuvwxyz0123456" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(geas_store_register_backend(rt, bad[i], &MEMORY_BACKEND, &g_mem) == GEAS_ERR_NAME,
              "a malformed or reserved scheme");
    }
    CHECK(geas_store_register_backend(rt, "mem", &MEMORY_BACKEND, &g_mem) == GEAS_OK, "register");
    CHECK(geas_store_register_backend(rt, "mem", &MEMORY_BACKEND, &g_mem) == GEAS_ERR_NAME,
          "a scheme registers once");
    LongerBackend longer = { MEMORY_BACKEND, NULL };
    longer.known.size = (uint32_t)sizeof(longer);
    CHECK(geas_store_register_backend(rt, "kv+v2.x-y", &longer.known, &g_mem) == GEAS_OK,
          "a longer table registers, its tail ignored");
    CHECK(geas_runtime_freeze(rt) == GEAS_OK, "freeze");
    CHECK(geas_store_register_backend(rt, "late", &MEMORY_BACKEND, &g_mem) == GEAS_ERR_STATE,
          "a frozen runtime refuses a registration");
    GeasStore* s = NULL;
    CHECK(geas_store_open_rt(rt, "kv+v2.x-y:longer", &s) == GEAS_OK, "the longer table opens");
    geas_store_close(s);
    geas_runtime_shutdown(rt);
}

/* ---- routing ---- */

static void case_routing(void) {
    GeasRuntime* rt = seam_runtime();
    if (!rt) return;
    GeasStore* s = NULL;
    CHECK(geas_store_open_rt(rt, "mem:route", &s) == GEAS_OK, "a registered scheme opens");
    CHECK(s && !geas_store_native(s), "the memory backend gives no handle");
    CHECK(geas_store_exec(s, "SELECT 1") == GEAS_ERR_STORE, "and takes no SQL");
    geas_store_close(s);
    static const char* sqlite_dsns[] = { ":memory:", "sqlite::memory:", "file::memory:" };
    for (size_t i = 0; i < sizeof(sqlite_dsns) / sizeof(sqlite_dsns[0]); i++) {
        s = NULL;
        CHECK(geas_store_open_rt(rt, sqlite_dsns[i], &s) == GEAS_OK, "a SQLite dsn opens");
        sqlite3* db = s ? (sqlite3*)geas_store_native(s) : NULL;
        CHECK(db && sqlite3_exec(db, "CREATE TABLE t(x)", NULL, NULL, NULL) == SQLITE_OK,
              "its handle is a live sqlite3*");
        CHECK(s && geas_store_exec(s, "INSERT INTO t VALUES (1)") == GEAS_OK, "and takes SQL");
        geas_store_close(s);
    }
    char path[96];
    snprintf(path, sizeof(path), "target/geasseam_%d.db", (int)getpid());
    s = NULL;
    CHECK(geas_store_open_rt(rt, path, &s) == GEAS_OK, "a bare path opens a file");
    geas_store_close(s);
    unlink(path);
    s = NULL;
    CHECK(geas_store_open_rt(rt, "zz:nowhere/x.db", &s) == GEAS_ERR_STORE && !s,
          "an unregistered scheme is a SQLite path, as it always was");
    CHECK(geas_store_open("mem:nowhere/x.db", &s) == GEAS_ERR_STORE && !s,
          "with no runtime a scheme is a SQLite path too");
    CHECK(geas_store_open_rt(NULL, ":memory:", &s) == GEAS_ERR_TYPE, "NULL runtime");
    CHECK(geas_store_open_rt(rt, NULL, &s) == GEAS_ERR_STORE, "NULL dsn");
    CHECK(geas_store_sqlite_backend()->size == sizeof(GeasStoreBackend),
          "the built in table is the full size");
    geas_runtime_shutdown(rt);
}

/* ---- registration racing opens ---- */

typedef struct RaceArg {
    GeasRuntime* rt;
    int          index;
    atomic_int*  failures;
} RaceArg;

static void* register_many(void* p) {
    RaceArg* a = p;
    for (int j = 0; j < REG_PER_THREAD; j++) {
        char name[16];
        snprintf(name, sizeof(name), "t%dx%d", a->index, j);
        if (geas_store_register_backend(a->rt, name, &MEMORY_BACKEND, &g_mem) != GEAS_OK)
            atomic_fetch_add(a->failures, 1);
    }
    return NULL;
}

static void* open_many(void* p) {
    RaceArg* a = p;
    for (int j = 0; j < OPEN_ROUNDS; j++) {
        GeasStore* s = NULL;
        const char* dsn = (j & 1) ? "mem:race" : ":memory:";
        if (geas_store_open_rt(a->rt, dsn, &s) != GEAS_OK) atomic_fetch_add(a->failures, 1);
        geas_store_close(s);
    }
    return NULL;
}

static void case_register_threads(void) {
    GeasRuntime* rt = seam_runtime();
    if (!rt) return;
    atomic_int failures = 0;
    pthread_t th[REG_THREADS + OPEN_THREADS];
    RaceArg args[REG_THREADS + OPEN_THREADS];
    for (int i = 0; i < REG_THREADS + OPEN_THREADS; i++) {
        args[i] = (RaceArg){ rt, i, &failures };
        pthread_create(&th[i], NULL, i < REG_THREADS ? register_many : open_many, &args[i]);
    }
    for (int i = 0; i < REG_THREADS + OPEN_THREADS; i++) pthread_join(th[i], NULL);
    CHECK(atomic_load(&failures) == 0, "every registration and every open landed");
    geas_runtime_freeze(rt);
    for (int i = 0; i < REG_THREADS; i++) {
        char dsn[32];
        snprintf(dsn, sizeof(dsn), "t%dx%d:after", i, REG_PER_THREAD - 1);
        GeasStore* s = NULL;
        CHECK(geas_store_open_rt(rt, dsn, &s) == GEAS_OK && !geas_store_native(s),
              "a scheme registered on another thread routes");
        geas_store_close(s);
    }
    CHECK(geas_store_register_backend(rt, "after", &MEMORY_BACKEND, &g_mem) == GEAS_ERR_STATE,
          "the freeze closes registration");
    geas_runtime_shutdown(rt);
}

/* ---- the park row ---- */

static GeasContract* sign_course(GeasRuntime* rt) {
    GeasContract* c = NULL;
    atomic_store(&g_course_captured, 0);
    CHECK(geas_contract_sign(rt, "OrderCourse", NULL, 0, 0, &c) == GEAS_OK, "sign the saga");
    return c;
}

/* Parks the saga mid course on one runtime and finishes it on another */
static void case_course_handoff(void) {
    char dsn[64];
    mem_dsn(dsn, sizeof(dsn), "course");
    GeasRuntime* a = seam_runtime();
    GeasContract* c = a ? sign_course(a) : NULL;
    if (!c) return;
    CHECK(course_wait_select(c), "the course rests on the delivered signal");
    CHECK(geas_instance_park(c, dsn, "mid") == GEAS_OK, "park into memory");
    CHECK(geas_contract_release(c) == GEAS_OK, "release");
    geas_runtime_shutdown(a);

    GeasRuntime* b = seam_runtime();
    if (!b) return;
    GeasContract* peek = NULL;
    CHECK(geas_instance_resume(b, dsn, "mid", 0, &peek) == GEAS_OK, "resume reads the row");
    CHECK(mem_store_parks(&g_mem, dsn + 4) == 1, "and leaves it");
    if (peek) geas_contract_release(peek);
    GeasContract* r = NULL;
    CHECK(geas_instance_claim(b, dsn, "mid", 0, &r) == GEAS_OK, "claim on a second runtime");
    CHECK(mem_store_parks(&g_mem, dsn + 4) == 0, "the claim takes the row");
    CHECK(r && course_deliver_and_finish(r), "the course finishes on the second runtime");
    geas_runtime_shutdown(b);
}

/* The same hand off with autopark writing the rows and the release the last */
static void case_course_autopark(void) {
    char dsn[64];
    mem_dsn(dsn, sizeof(dsn), "auto");
    GeasRuntime* a = seam_runtime();
    GeasContract* c = a ? sign_course(a) : NULL;
    if (!c) return;
    CHECK(geas_contract_set_autopark(c, dsn, "auto") == GEAS_OK, "arm autopark");
    CHECK(course_wait_select(c), "the course rests on the delivered signal");
    CHECK(mem_store_parks(&g_mem, dsn + 4) == 1, "autopark keeps one row");
    CHECK(geas_contract_release(c) == GEAS_OK, "release writes the last row");
    geas_runtime_shutdown(a);

    GeasRuntime* b = seam_runtime();
    if (!b) return;
    GeasContract* r = NULL;
    CHECK(geas_instance_claim(b, dsn, "auto", 0, &r) == GEAS_OK, "claim the autopark row");
    CHECK(r && course_deliver_and_finish(r), "the course finishes from the autopark row");
    geas_runtime_shutdown(b);
}

typedef struct ClaimArg {
    GeasRuntime*  rt;
    const char*   dsn;
    GeasStatus    st;
    GeasContract* c;
} ClaimArg;

static void* claim_one(void* p) {
    ClaimArg* a = p;
    a->st = geas_instance_claim(a->rt, a->dsn, "race", 0, &a->c);
    return NULL;
}

static GeasValue float_val(double f) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_FLOAT;
    v.as.f = f;
    return v;
}

static GeasContract* sign_ledger(GeasRuntime* rt, const char* dsn) {
    GeasVowBinding vow = { "dsn", str_val(dsn) };
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "Ledger", &vow, 1, 0, &c) == GEAS_OK, "sign the ledger");
    return c;
}

/* Two runtimes race one claim, round after round, and one of them wins */
static void case_claim_race(void) {
    char dsn[64];
    char data[64];
    mem_dsn(dsn, sizeof(dsn), "race");
    mem_dsn(data, sizeof(data), "race-data");
    GeasRuntime* a = seam_runtime();
    GeasRuntime* b = seam_runtime();
    GeasRuntime* c = seam_runtime();
    for (int round = 0; a && b && c && round < CLAIM_RACE_ROUNDS; round++) {
        GeasContract* l = sign_ledger(a, data);
        CHECK(l && geas_instance_park(l, dsn, "race") == GEAS_OK, "park the ledger");
        if (l) geas_contract_release(l);
        ClaimArg args[2] = { { b, dsn, GEAS_OK, NULL }, { c, dsn, GEAS_OK, NULL } };
        pthread_t th[2];
        for (int i = 0; i < 2; i++) pthread_create(&th[i], NULL, claim_one, &args[i]);
        for (int i = 0; i < 2; i++) pthread_join(th[i], NULL);
        int wins = (args[0].st == GEAS_OK) + (args[1].st == GEAS_OK);
        int names = (args[0].st == GEAS_ERR_NAME) + (args[1].st == GEAS_ERR_NAME);
        CHECK(wins == 1 && names == 1, "exactly one claimer wins, the other finds no row");
        for (int i = 0; i < 2; i++) {
            if (args[i].c) geas_contract_break(args[i].c);
        }
    }
    geas_runtime_shutdown(a);
    geas_runtime_shutdown(b);
    geas_runtime_shutdown(c);
}

/* ---- the Store surface ---- */

static GeasStatus ledger_run(GeasContract* c, const char* pledge, GeasValue* args, size_t n,
                             GeasValue* out) {
    memset(out, 0, sizeof(*out));
    return geas_pledge_fulfill_sync(c, pledge, args, n, NULL, 0, out);
}

static int is_ok_result(const GeasValue* v) {
    return v->ty == GEAS_TY_RESULT && v->tag == 0;
}

/* One account's balance read through a fresh ledger, -1 when it did not read */
static double read_balance(GeasRuntime* rt, const char* data, int64_t id) {
    GeasContract* c = sign_ledger(rt, data);
    if (!c) return -1.0;
    GeasValue key[1] = { int_val(id) };
    GeasValue out;
    double bal = -1.0;
    if (ledger_run(c, "balance", key, 1, &out) == GEAS_OK && is_ok_result(&out))
        bal = ((const GeasValue*)out.as.box)->as.f;
    geas_contract_break(c);
    return bal;
}

static int ledger_ok(GeasContract* c, const char* pledge, GeasValue* args, size_t n) {
    GeasValue out;
    return ledger_run(c, pledge, args, n, &out) == GEAS_OK && is_ok_result(&out);
}

static void ledger_accounts(GeasRuntime* rt, const char* data) {
    GeasContract* l = sign_ledger(rt, data);
    if (!l) return;
    GeasValue ann[3] = { int_val(1), str_val("ann"), float_val(50.0) };
    GeasValue bob[3] = { int_val(2), str_val("bob"), float_val(10.0) };
    CHECK(ledger_ok(l, "open", ann, 3) && ledger_ok(l, "open", bob, 3), "open two accounts");
    GeasValue out;
    CHECK(ledger_run(l, "open", ann, 3, &out) == GEAS_ERR_STORE,
          "a taken key is the store failing, GEAS_ERR_STORE");
    GeasValue bob15[3] = { int_val(2), str_val("bob"), float_val(15.0) };
    CHECK(ledger_ok(l, "set_balance", bob15, 3), "update a row");
    geas_contract_break(l);
    CHECK(read_balance(rt, data, 1) == 50.0 && read_balance(rt, data, 2) == 15.0,
          "the rows read back");
}

static void ledger_transfers(GeasRuntime* rt, const char* data) {
    GeasContract* t = sign_ledger(rt, data);
    GeasValue debit[2] = { int_val(1), float_val(20.0) };
    GeasValue credit[2] = { int_val(2), float_val(20.0) };
    CHECK(t && ledger_ok(t, "debit", debit, 2) && ledger_ok(t, "credit", credit, 2),
          "a transfer commits");
    if (t) geas_contract_break(t);
    CHECK(read_balance(rt, data, 1) == 30.0 && read_balance(rt, data, 2) == 35.0,
          "both writes landed");

    GeasContract* u = sign_ledger(rt, data);
    GeasValue nobody[2] = { int_val(99), float_val(20.0) };
    GeasValue out;
    CHECK(u && ledger_ok(u, "debit", debit, 2), "the debit runs in the open episode");
    CHECK(u && ledger_run(u, "credit", nobody, 2, &out) == GEAS_OK && !is_ok_result(&out),
          "a credit to nobody is the ledger's own Err");
    CHECK(read_balance(rt, data, 1) == 30.0, "and the debit rolled back with it");
    if (u) geas_contract_break(u);
}

static void ledger_refusals(GeasRuntime* rt, const char* data) {
    GeasContract* l = sign_ledger(rt, data);
    if (!l) return;
    GeasValue owner[1] = { str_val("ann") };
    GeasValue floor[1] = { float_val(1.0) };
    GeasValue out;
    CHECK(ledger_run(l, "owned_total", owner, 1, &out) == GEAS_ERR_STORE,
          "an aggregate needs SQL and is refused");
    CHECK(ledger_run(l, "owners_asc", floor, 1, &out) == GEAS_ERR_STORE,
          "an ordered query needs SQL and is refused");
    geas_contract_break(l);
}

static void case_ledger(void) {
    char data[64];
    char parks[64];
    mem_dsn(data, sizeof(data), "ledger");
    mem_dsn(parks, sizeof(parks), "ledger-parks");
    GeasRuntime* a = seam_runtime();
    if (!a) return;
    ledger_accounts(a, data);
    ledger_transfers(a, data);
    ledger_refusals(a, data);
    GeasContract* l = sign_ledger(a, data);
    CHECK(l && geas_instance_park(l, parks, "ledger") == GEAS_OK, "park a ledger");
    if (l) geas_contract_release(l);
    geas_runtime_shutdown(a);

    GeasRuntime* b = seam_runtime();
    if (!b) return;
    GeasContract* r = NULL;
    CHECK(geas_instance_claim(b, parks, "ledger", 0, &r) == GEAS_OK, "claim it on another runtime");
    GeasValue key[1] = { int_val(1) };
    GeasValue out;
    CHECK(r && ledger_run(r, "balance", key, 1, &out) == GEAS_OK && is_ok_result(&out) &&
              ((const GeasValue*)out.as.box)->as.f == 30.0,
          "the claimed ledger reads the same rows");
    geas_runtime_shutdown(b);
}

int main(void) {
    mem_store_init(&g_mem);
    clock_set(1700000000000LL);
    case_register();
    case_routing();
    case_register_threads();
    case_course_handoff();
    case_course_autopark();
    case_claim_race();
    case_ledger();
    mem_store_free(&g_mem);
    if (atomic_load(&g_failures)) return 1;
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
