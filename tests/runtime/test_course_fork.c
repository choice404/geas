/* test_course_fork.c: the fork end to end. The compiler builds
 * tests/runtime/course_fork.geas, whose together holds two branches and a
 * call, and this host binds every body and drives the compiled course on a
 * fake clock: a run through with the branches' bodies at once and their
 * values handed on, a branch whose ? fires while its siblings run to their
 * ends, the host's lane reads from inside a body, and a child killed inside
 * a branch's body whose row this process resumes and finishes */
#define TEST_NAME "test_course_fork"
#include "workflow_util.h"
#include "lane_util.h"

#include <sys/mman.h>
#include <sys/wait.h>

#define FORK_SO "target/geas-out/libcourse_fork.geas.so"
#define KILL_CODE 42

enum { P_RESERVE = 0, P_CONFIRM, P_QUOTE, P_AUDIT, P_SETTLE, P_COUNT };

typedef struct Shared {
    atomic_int   runs[P_COUNT];
    atomic_int   kill_body;   /* the pledge whose body the child dies in */
    atomic_int   quote_none;  /* quote answers None */
    atomic_int   meet_in;
    atomic_int   is_meeting;  /* both bodies run in this process, so they meet */
    atomic_int   overlap;
    atomic_int   lane_state;
    atomic_int   lane_step;
    atomic_llong settled;
    atomic_llong now;
} Shared;

static Shared* g_shared;
static int     g_is_child;

static void shared_reset(int kill_body, int quote_none) {
    for (int i = 0; i < P_COUNT; i++) atomic_store(&g_shared->runs[i], 0);
    atomic_store(&g_shared->kill_body, kill_body);
    atomic_store(&g_shared->quote_none, quote_none);
    atomic_store(&g_shared->meet_in, 0);
    atomic_store(&g_shared->is_meeting, kill_body < 0);
    atomic_store(&g_shared->overlap, 0);
    atomic_store(&g_shared->lane_state, -1);
    atomic_store(&g_shared->lane_step, -1);
    atomic_store(&g_shared->settled, -1);
}

static int runs(int p) { return atomic_load(&g_shared->runs[p]); }

static GeasStatus option_of(GeasContract* c, int is_some, int64_t i, GeasValue* out) {
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_OPTION;
    if (!is_some) return GEAS_OK;
    GeasValue* box = geas_box(c);
    if (!box) return GEAS_ERR_OOM;
    *box = int_val(i);
    out->tag = 1;
    out->as.box = box;
    return GEAS_OK;
}

/* Counts the run and dies there in the child the test named */
static int enter(int p, const GeasValue* args, size_t nargs) {
    if (nargs != 1 || args[0].ty != GEAS_TY_INT) return 0;
    atomic_fetch_add(&g_shared->runs[p], 1);
    if (g_is_child && atomic_load(&g_shared->kill_body) == p) {
        atomic_store(&g_shared->now, (long long)fake_now(NULL));
        _exit(KILL_CODE);
    }
    return 1;
}

/* Reserve and quote meet, two branches' bodies at once, in the rounds that
 * run both in one process. A kill round's resume reruns only the bodies the
 * row left owed, so no partner is waited on there */
static void meet(void) {
    if (!atomic_load(&g_shared->is_meeting)) return;
    atomic_fetch_add(&g_shared->meet_in, 1);
    spin_until(&g_shared->meet_in, 2);
    if (atomic_load(&g_shared->meet_in) >= 2) atomic_fetch_add(&g_shared->overlap, 1);
}

static GeasStatus fn_reserve(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!enter(P_RESERVE, args, nargs)) return GEAS_ERR_TYPE;
    meet();
    return ok_int(ctx, args[0].as.i + 1, out);
}

/* Reads where its own branch stands */
static GeasStatus fn_confirm(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!enter(P_CONFIRM, args, nargs)) return GEAS_ERR_TYPE;
    GeasCourseLaneInfo lane = lane_of(ctx, 0);
    atomic_store(&g_shared->lane_state, (int)lane.state);
    atomic_store(&g_shared->lane_step, (int)lane.step);
    return ok_int(ctx, args[0].as.i + 10, out);
}

static GeasStatus fn_quote(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!enter(P_QUOTE, args, nargs)) return GEAS_ERR_TYPE;
    meet();
    return option_of(ctx, !atomic_load(&g_shared->quote_none), args[0].as.i * 4 + 2, out);
}

static GeasStatus fn_audit(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!enter(P_AUDIT, args, nargs)) return GEAS_ERR_TYPE;
    return option_of(ctx, 1, args[0].as.i, out);
}

static GeasStatus fn_settle(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!enter(P_SETTLE, args, nargs)) return GEAS_ERR_TYPE;
    atomic_store(&g_shared->settled, args[0].as.i);
    return option_of(ctx, 1, args[0].as.i, out);
}

static GeasRuntime* fork_runtime(void) {
    GeasRuntime* rt = lane_runtime(4);
    if (!rt) return NULL;
    int is_ok = geas_module_load(rt, FORK_SO) == GEAS_OK &&
                geas_pledge_bind(rt, "ForkFlow.reserve", fn_reserve) == GEAS_OK &&
                geas_pledge_bind(rt, "ForkFlow.confirm", fn_confirm) == GEAS_OK &&
                geas_pledge_bind(rt, "ForkFlow.quote", fn_quote) == GEAS_OK &&
                geas_pledge_bind(rt, "ForkFlow.audit", fn_audit) == GEAS_OK &&
                geas_pledge_bind(rt, "ForkFlow.settle", fn_settle) == GEAS_OK;
    CHECK(is_ok, "load the module and bind its bodies");
    if (!is_ok) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    geas_runtime_freeze(rt);
    return rt;
}

static GeasContract* sign_armed(GeasRuntime* rt) {
    GeasContract* c = lane_sign(rt, "ForkFlow");
    CHECK(c && geas_signal(c, "arm", NULL, 0) == GEAS_OK, "arm delivered");
    return c;
}

/* reserve(7) 8, confirm 18, quote 30, settle 48 */
static void test_through(void) {
    shared_reset(-1, 0);
    clock_set(1000);
    GeasRuntime* rt = fork_runtime();
    if (!rt) return;
    GeasContract* c = sign_armed(rt);
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the compiled fork runs through");
    CHECK(atomic_load(&g_shared->settled) == 48, "both branches' values reach the course");
    CHECK(atomic_load(&g_shared->overlap) == 2, "two branches' bodies ran at once");
    for (int p = 0; p < P_COUNT; p++) CHECK(runs(p) == 1, "every call ran once");
    CHECK(atomic_load(&g_shared->lane_state) == GEAS_LANE_ENTERED &&
          atomic_load(&g_shared->lane_step) == 4, "lane info reads the branch at its call");
    CHECK(geas_contract_state(c) == GEAS_FULFILLED, "the contract fulfills");
    geas_runtime_shutdown(rt);
}

/* quote None: its branch fires, the others run to their ends, and the
 * course ends at the fork */
static void test_fired(void) {
    shared_reset(-1, 1);
    clock_set(1000);
    GeasRuntime* rt = fork_runtime();
    if (!rt) return;
    GeasContract* c = sign_armed(rt);
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "a fired branch ends the course");
    CHECK(runs(P_CONFIRM) == 1 && runs(P_AUDIT) == 1, "its siblings ran to their ends");
    CHECK(runs(P_SETTLE) == 0, "nothing after the fork ran");
    geas_runtime_shutdown(rt);
}

/* A child dies inside a branch's body with autopark set; this process
 * resumes the row, the dead body runs again and nothing recorded does */
static void kill_round(const char* dsn, int kill_body) {
    char key[16];
    snprintf(key, sizeof(key), "fork-%d", kill_body);
    shared_reset(kill_body, 0);
    fflush(NULL);
    pid_t pid = fork();
    CHECK(pid >= 0, "fork");
    if (pid < 0) return;
    if (pid == 0) {
        g_is_child = 1;
        clock_set(1000);
        GeasRuntime* rt = fork_runtime();
        GeasContract* c = rt ? lane_sign(rt, "ForkFlow") : NULL;
        if (!c || geas_contract_set_autopark(c, dsn, key) != GEAS_OK) _exit(2);
        if (geas_signal(c, "arm", NULL, 0) != GEAS_OK) _exit(2);
        settle_end(c);
        _exit(3);
    }
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid, "the child is reaped");
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == KILL_CODE, "the child died in the body");
    atomic_store(&g_shared->kill_body, -1);
    clock_set((int64_t)atomic_load(&g_shared->now));
    GeasRuntime* rt = fork_runtime();
    if (!rt) return;
    GeasContract* c = NULL;
    CHECK(geas_instance_resume(rt, dsn, key, 0, &c) == GEAS_OK && c, "the row resumes");
    CHECK(c && settle_end(c) == GEAS_COURSE_FINISHED, "the resumed fork runs to its end");
    CHECK(atomic_load(&g_shared->settled) == 48, "with both branches' values");
    CHECK(runs(kill_body) == 2, "the body that died ran again");
    CHECK(runs(P_SETTLE) == 1, "the call after the fork ran once");
    geas_runtime_shutdown(rt);
}

int main(void) {
    g_shared = mmap(NULL, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS,
                    -1, 0);
    if (g_shared == MAP_FAILED) {
        fprintf(stderr, "[%s] FAIL: mmap\n", TEST_NAME);
        return 1;
    }
    char dir[] = "/tmp/geas_course_fork_XXXXXX";
    if (!mkdtemp(dir)) {
        fprintf(stderr, "[%s] FAIL: mkdtemp\n", TEST_NAME);
        return 1;
    }
    char dsn[300];
    snprintf(dsn, sizeof(dsn), "%s/park.db", dir);
    test_through();
    test_fired();
    kill_round(dsn, P_CONFIRM);
    kill_round(dsn, P_QUOTE);
    kill_round(dsn, P_AUDIT);
    unlink(dsn);
    rmdir(dir);
    munmap(g_shared, sizeof(Shared));
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d check(s) failed\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
