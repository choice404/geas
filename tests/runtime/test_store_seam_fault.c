/* test_store_seam_fault.c: a backend failing behind the store seam, answered
 * the way the runtime answers SQLite failing. tests/runtime/store_fault.h
 * wraps a backend and fails one call of a chosen kind with GEAS_ERR_STORE,
 * and every case here runs twice, once wrapped around the built in SQLite
 * table over a temp file and once around the memory backend, holding both
 * to the same outcome.
 *
 * A host park that fails leaves the row it found and raises no PARKED
 * event, and the next park lands. An autopark write that fails in the
 * middle of a course is logged and halts the course with GEAS_ERR_STORE at
 * its next step. A claim whose read or take fails answers GEAS_ERR_STORE
 * and leaves the row for the next claim, and a claim whose take races a
 * rewrite of the row loses that round and takes the rewritten row on the
 * next. A begin that fails leaves the episode unopened, a commit that fails
 * rolls the episode back and answers GEAS_ERR_STORE, and a rollback that
 * fails is logged and closes the connection, which rolls the episode back
 * in the backend and leaves the instance's store calls answering
 * GEAS_ERR_STORE. An Err that rolls an episode back leaves no write behind
 * while the instance is still live. */

#define TEST_NAME "test_store_seam_fault"
#include "workflow_util.h"
#include "course_host.h"
#include "store_memory.h"
#include "store_fault.h"

#include <fcntl.h>
#include <unistd.h>

#define LEDGER_SO "target/geas-out/libledger.geas.so"

static MemStore   g_mem;
static FaultStore g_fault;

/* One backend under the fault wrapper, and the dsn prefix that reaches it */
typedef struct Flavour {
    const char* name;
    int         is_sqlite;
} Flavour;

static const Flavour* g_flavour;

/* A dsn through the wrapper naming a store of this process's own */
static void fault_dsn(char* out, size_t cap, const char* what) {
    if (g_flavour->is_sqlite) {
        snprintf(out, cap, "fault:target/geasfault_%d_%s.db", (int)getpid(), what);
    } else {
        snprintf(out, cap, "fault:%d-%s", (int)getpid(), what);
    }
}

static void fault_dsn_unlink(const char* dsn) {
    if (g_flavour->is_sqlite) unlink(dsn + 6);
}

static GeasRuntime* fault_runtime(void) {
    GeasRuntime* rt = course_runtime();
    if (!rt) return NULL;
    int ok = geas_store_register_backend(rt, "fault", &FAULT_BACKEND, &g_fault) == GEAS_OK &&
             course_bind(rt) && geas_module_load(rt, LEDGER_SO) == GEAS_OK &&
             geas_runtime_set_event_hook(rt, NULL, NULL) == GEAS_OK;
    CHECK(ok, "register the wrapper, load the saga and the ledger");
    if (!ok) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

/* ---- stderr, watched ---- */

static char g_log_path[64];

static int log_begin(void) {
    snprintf(g_log_path, sizeof(g_log_path), "target/geasfault_%d.log", (int)getpid());
    fflush(stderr);
    int saved = dup(2);
    int fd = open(g_log_path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd >= 0) {
        dup2(fd, 2);
        close(fd);
    }
    return saved;
}

/* Puts stderr back and answers whether the log carried needle */
static int log_end(int saved, const char* needle) {
    fflush(stderr);
    dup2(saved, 2);
    close(saved);
    FILE* f = fopen(g_log_path, "r");
    char buf[4096];
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    unlink(g_log_path);
    return strstr(buf, needle) != NULL;
}

/* ---- events ---- */

static atomic_int g_parked_events;

static void count_parked(void* user, const GeasEvent* e) {
    (void)user;
    if (e->kind == GEAS_EVENT_PARKED) atomic_fetch_add(&g_parked_events, 1);
}

/* ---- the ledger ---- */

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

static GeasStatus ledger_run(GeasContract* c, const char* pledge, GeasValue* args, size_t n,
                             GeasValue* out) {
    memset(out, 0, sizeof(*out));
    return geas_pledge_fulfill_sync(c, pledge, args, n, NULL, 0, out);
}

static int ledger_ok(GeasContract* c, const char* pledge, GeasValue* args, size_t n) {
    GeasValue out;
    return ledger_run(c, pledge, args, n, &out) == GEAS_OK && out.ty == GEAS_TY_RESULT &&
           out.tag == 0;
}

static double read_balance(GeasRuntime* rt, const char* dsn, int64_t id) {
    GeasContract* c = sign_ledger(rt, dsn);
    if (!c) return -1.0;
    GeasValue key[1] = { int_val(id) };
    GeasValue out;
    double bal = -1.0;
    GeasStatus st = ledger_run(c, "balance", key, 1, &out);
    if (st == GEAS_OK && out.ty == GEAS_TY_RESULT && out.tag == 0)
        bal = ((const GeasValue*)out.as.box)->as.f;
    geas_contract_break(c);
    return bal;
}

/* Opens the two accounts every transaction case starts from */
static void open_accounts(GeasRuntime* rt, const char* dsn) {
    GeasContract* l = sign_ledger(rt, dsn);
    if (!l) return;
    GeasValue ann[3] = { int_val(1), str_val("ann"), float_val(50.0) };
    GeasValue bob[3] = { int_val(2), str_val("bob"), float_val(10.0) };
    CHECK(ledger_ok(l, "open", ann, 3) && ledger_ok(l, "open", bob, 3), "open two accounts");
    geas_contract_break(l);
}

static int balances_are(GeasRuntime* rt, const char* dsn, double ann, double bob) {
    return read_balance(rt, dsn, 1) == ann && read_balance(rt, dsn, 2) == bob;
}

/* ---- park ---- */

static GeasContract* sign_course(GeasRuntime* rt) {
    GeasContract* c = NULL;
    atomic_store(&g_course_captured, 0);
    CHECK(geas_contract_sign(rt, "OrderCourse", NULL, 0, 0, &c) == GEAS_OK, "sign the saga");
    return c;
}

static void case_park_fails(void) {
    char dsn[96];
    fault_dsn(dsn, sizeof(dsn), "park");
    GeasRuntime* rt = fault_runtime();
    if (!rt) return;
    geas_runtime_set_event_hook(rt, count_parked, NULL);
    GeasContract* c = sign_course(rt);
    CHECK(c && course_wait_select(c), "the course rests on the delivered signal");
    CHECK(c && geas_instance_park(c, dsn, "k") == GEAS_OK, "a first park lands");
    int parked = atomic_load(&g_parked_events);
    fault_arm(&g_fault, FAULT_PARK_PUT, 1);
    CHECK(c && geas_instance_park(c, dsn, "k") == GEAS_ERR_STORE, "a failed park is GEAS_ERR_STORE");
    fault_disarm(&g_fault);
    CHECK(atomic_load(&g_parked_events) == parked, "and raises no PARKED event");
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(c && geas_course_info(c, &info) == GEAS_OK && info.state == GEAS_COURSE_WAITING,
          "the course still waits");
    CHECK(c && geas_instance_park(c, dsn, "k") == GEAS_OK, "the next park lands");
    if (c) geas_contract_release(c);
    GeasContract* r = NULL;
    CHECK(geas_instance_claim(rt, dsn, "k", 0, &r) == GEAS_OK, "the row claims");
    CHECK(r && course_deliver_and_finish(r), "and finishes");
    geas_runtime_shutdown(rt);
    fault_dsn_unlink(dsn);
}

/* Waits for the course to leave RUNNING and WAITING, its last info in *info */
static void course_settle(GeasContract* c, GeasCourseInfo* info) {
    for (int i = 0; i < COURSE_WAIT_MS; i++) {
        if (geas_course_wait(c, 100, info) != GEAS_OK) return;
        if (info->state != GEAS_COURSE_RUNNING && info->state != GEAS_COURSE_WAITING) return;
        course_nap();
    }
}

/* An autopark write fails mid course: logged, and the course halts on it.
 * The course rests on its signal first, so arming autopark writes the first
 * row inside that call, on this thread, and that write is the armed one;
 * the signal then wakes the course into an operation that answers it */
static void case_autopark_fails(void) {
    char dsn[96];
    fault_dsn(dsn, sizeof(dsn), "auto");
    GeasRuntime* rt = fault_runtime();
    if (!rt) return;
    GeasContract* c = sign_course(rt);
    CHECK(c && course_wait_select(c), "the course rests on the delivered signal");
    if (!c) {
        geas_runtime_shutdown(rt);
        return;
    }
    int saved = log_begin();
    fault_arm(&g_fault, FAULT_PARK_PUT, 1);
    GeasStatus armed = geas_contract_set_autopark(c, dsn, "auto");
    int failed = atomic_load(&g_fault.failed);
    int puts = atomic_load(&g_fault.calls[FAULT_PARK_PUT]);
    fault_disarm(&g_fault);
    int is_logged = log_end(saved, "[libgeasrt] autopark write for OrderCourse failed: 10");
    CHECK(armed == GEAS_OK, "arm autopark");
    CHECK(failed == 1 && puts == 1, "the first autopark write is the failed one");
    CHECK(is_logged, "the failed write is logged");
    GeasValue fields[2] = { str_val("ACME"), str_val("T-1") };
    GeasValue tracking = course_record(fields, 2);
    CHECK(geas_signal(c, "delivered", &tracking, 1) == GEAS_OK, "the signal lands");
    GeasCourseInfo info = { .size = sizeof(info) };
    course_settle(c, &info);
    CHECK(info.state == GEAS_COURSE_HALTED && info.status == GEAS_ERR_STORE,
          "the course halts with GEAS_ERR_STORE");
    geas_contract_break(c);
    geas_runtime_shutdown(rt);
    fault_dsn_unlink(dsn);
}

/* ---- claim ---- */

static void case_claim_fails(void) {
    char dsn[96];
    char data[96];
    fault_dsn(dsn, sizeof(dsn), "claim");
    fault_dsn(data, sizeof(data), "claimdata");
    GeasRuntime* rt = fault_runtime();
    if (!rt) return;
    GeasContract* l = sign_ledger(rt, data);
    CHECK(l && geas_instance_park(l, dsn, "k") == GEAS_OK, "park a ledger");
    if (l) geas_contract_release(l);
    GeasContract* r = NULL;
    fault_arm(&g_fault, FAULT_PARK_GET, 1);
    CHECK(geas_instance_claim(rt, dsn, "k", 0, &r) == GEAS_ERR_STORE && !r,
          "a failed read is GEAS_ERR_STORE");
    fault_arm(&g_fault, FAULT_PARK_TAKE, 1);
    CHECK(geas_instance_claim(rt, dsn, "k", 0, &r) == GEAS_ERR_STORE && !r,
          "a failed take is GEAS_ERR_STORE");
    fault_disarm(&g_fault);
    CHECK(geas_instance_claim(rt, dsn, "k", 0, &r) == GEAS_OK && r, "the row is still there");
    CHECK(geas_instance_claim(rt, dsn, "k", 0, &r) == GEAS_ERR_NAME, "and taken once");
    geas_runtime_shutdown(rt);
    fault_dsn_unlink(dsn);
    fault_dsn_unlink(data);
}

/* The live instance a racing rewrite parks again, once */
typedef struct Rewrite {
    GeasContract* live;
    const char*   dsn;
    atomic_int    times;
} Rewrite;

static void rewrite_once(void* user) {
    Rewrite* w = user;
    if (atomic_fetch_add(&w->times, 1) != 0) return;
    if (geas_instance_park(w->live, w->dsn, "k") != GEAS_OK) atomic_fetch_add(&g_failures, 1);
}

static void case_claim_races_rewrite(void) {
    char dsn[96];
    char data[96];
    fault_dsn(dsn, sizeof(dsn), "rewrite");
    fault_dsn(data, sizeof(data), "rewritedata");
    GeasRuntime* a = fault_runtime();
    GeasRuntime* b = fault_runtime();
    GeasContract* l = a ? sign_ledger(a, data) : NULL;
    if (!l || !b) return;
    CHECK(geas_instance_park(l, dsn, "k") == GEAS_OK, "park a ledger");
    Rewrite w = { l, dsn, 0 };
    fault_arm(&g_fault, -1, 0);
    g_fault.before_take_user = &w;
    g_fault.before_take = rewrite_once;
    GeasContract* r = NULL;
    CHECK(geas_instance_claim(b, dsn, "k", 0, &r) == GEAS_OK && r,
          "the claim takes the rewritten row");
    CHECK(atomic_load(&g_fault.calls[FAULT_PARK_TAKE]) == 2,
          "after losing its first round to the rewrite");
    g_fault.before_take = NULL;
    geas_contract_release(l);
    geas_runtime_shutdown(a);
    geas_runtime_shutdown(b);
    fault_dsn_unlink(dsn);
    fault_dsn_unlink(data);
}

/* ---- transactions ---- */

static void case_begin_fails(GeasRuntime* rt, const char* dsn) {
    GeasContract* t = sign_ledger(rt, dsn);
    GeasValue debit[2] = { int_val(1), float_val(20.0) };
    GeasValue out;
    fault_arm(&g_fault, FAULT_BEGIN, 1);
    CHECK(t && ledger_run(t, "debit", debit, 2, &out) == GEAS_ERR_STORE,
          "a failed begin is GEAS_ERR_STORE");
    fault_disarm(&g_fault);
    CHECK(balances_are(rt, dsn, 50.0, 10.0), "and wrote nothing");
    if (t) geas_contract_break(t);
}

static void case_commit_fails(GeasRuntime* rt, const char* dsn) {
    GeasContract* t = sign_ledger(rt, dsn);
    GeasValue debit[2] = { int_val(1), float_val(20.0) };
    GeasValue credit[2] = { int_val(2), float_val(20.0) };
    GeasValue out;
    CHECK(t && ledger_ok(t, "debit", debit, 2), "the debit runs");
    fault_arm(&g_fault, FAULT_COMMIT, 1);
    CHECK(t && ledger_run(t, "credit", credit, 2, &out) == GEAS_ERR_STORE,
          "a failed commit is GEAS_ERR_STORE");
    fault_disarm(&g_fault);
    CHECK(atomic_load(&g_fault.calls[FAULT_ROLLBACK]) == 1, "and rolls the episode back");
    CHECK(balances_are(rt, dsn, 50.0, 10.0), "so neither write landed");
    CHECK(t && ledger_run(t, "debit", debit, 2, &out) == GEAS_ERR_STATE,
          "the rolled back episode stays closed");
    if (t) geas_contract_break(t);
}

static void case_err_rolls_back(GeasRuntime* rt, const char* dsn) {
    GeasContract* t = sign_ledger(rt, dsn);
    GeasValue debit[2] = { int_val(1), float_val(20.0) };
    GeasValue nobody[2] = { int_val(99), float_val(20.0) };
    GeasValue out;
    CHECK(t && ledger_ok(t, "debit", debit, 2), "the debit runs");
    CHECK(t && ledger_run(t, "credit", nobody, 2, &out) == GEAS_OK && out.tag == 1,
          "a credit to nobody is the ledger's own Err");
    CHECK(balances_are(rt, dsn, 50.0, 10.0), "the Err rolled the debit back, the instance live");
    if (t) geas_contract_break(t);
}

static void case_rollback_fails(GeasRuntime* rt, const char* dsn) {
    GeasContract* t = sign_ledger(rt, dsn);
    GeasValue debit[2] = { int_val(1), float_val(20.0) };
    GeasValue nobody[2] = { int_val(99), float_val(20.0) };
    GeasValue key[1] = { int_val(1) };
    GeasValue out;
    CHECK(t && ledger_ok(t, "debit", debit, 2), "the debit runs");
    int saved = log_begin();
    fault_arm(&g_fault, FAULT_ROLLBACK, 1);
    CHECK(t && ledger_run(t, "credit", nobody, 2, &out) == GEAS_OK, "the credit answers its Err");
    fault_disarm(&g_fault);
    CHECK(log_end(saved, "[libgeasrt] rollback failed for Ledger"), "the failed rollback is logged");
    CHECK(balances_are(rt, dsn, 50.0, 10.0), "the closed connection rolled the episode back");
    CHECK(t && ledger_run(t, "balance", key, 1, &out) == GEAS_ERR_STORE,
          "and the instance has no store left");
    if (t) geas_contract_break(t);
}

static void case_transactions(void) {
    char dsn[96];
    fault_dsn(dsn, sizeof(dsn), "txn");
    GeasRuntime* rt = fault_runtime();
    if (!rt) return;
    fault_disarm(&g_fault);
    open_accounts(rt, dsn);
    case_begin_fails(rt, dsn);
    case_commit_fails(rt, dsn);
    case_err_rolls_back(rt, dsn);
    case_rollback_fails(rt, dsn);
    geas_runtime_shutdown(rt);
    fault_dsn_unlink(dsn);
}

/* ---- the run ---- */

static void run_flavour(const Flavour* f) {
    g_flavour = f;
    if (f->is_sqlite) fault_init(&g_fault, geas_store_sqlite_backend(), NULL);
    else fault_init(&g_fault, &MEMORY_BACKEND, &g_mem);
    int before = atomic_load(&g_failures);
    case_park_fails();
    case_autopark_fails();
    case_claim_fails();
    case_claim_races_rewrite();
    case_transactions();
    if (atomic_load(&g_failures) != before) {
        fprintf(stderr, "[%s] the %s backend failed above\n", TEST_NAME, f->name);
    }
}

int main(void) {
    static const Flavour flavours[] = { { "sqlite", 1 }, { "memory", 0 } };
    mem_store_init(&g_mem);
    clock_set(1700000000000LL);
    for (size_t i = 0; i < sizeof(flavours) / sizeof(flavours[0]); i++) run_flavour(&flavours[i]);
    mem_store_free(&g_mem);
    if (atomic_load(&g_failures)) return 1;
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
