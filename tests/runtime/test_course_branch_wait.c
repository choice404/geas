/* test_course_branch_wait.c: branches that wait, end to end. The compiler
 * builds tests/runtime/course_branch_wait.geas, whose together holds a
 * branch that awaits, calls, and sleeps, a branch that selects before its
 * call, and a plain call, and this host binds every body and drives the
 * compiled course on a fake clock and a one worker pool: both branches rest
 * at their waits and one signal wakes them in branch order, the select's
 * timeout arm on a tick while the other branch still waits, and a child that
 * dies with both branches at rest whose row this process resumes and
 * finishes, nothing that ran there running again */
#define TEST_NAME "test_course_branch_wait"
#include "workflow_util.h"
#include "lane_util.h"

#include <sys/mman.h>
#include <sys/wait.h>

#define WAIT_SO "target/geas-out/libcourse_branch_wait.geas.so"
#define KILL_CODE 42

/* The steps the compiler numbers: the fork, then each branch's own */
enum { STEP_FORK = 1, STEP_AWAIT = 2, STEP_SLEEP = 4, STEP_SELECT = 5 };

enum { P_FIRST = 0, P_SECOND, P_THIRD, P_SETTLE, P_COUNT };

typedef struct Shared {
    atomic_int   runs[P_COUNT];
    atomic_llong settled;
    atomic_llong first_arg;
} Shared;

static Shared* g_shared;

static void shared_reset(void) {
    for (int i = 0; i < P_COUNT; i++) atomic_store(&g_shared->runs[i], 0);
    atomic_store(&g_shared->settled, -1);
    atomic_store(&g_shared->first_arg, -1);
}

static int runs(int p) { return atomic_load(&g_shared->runs[p]); }

static GeasStatus some_int(GeasContract* c, int64_t i, GeasValue* out) {
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_OPTION;
    GeasValue* box = geas_box(c);
    if (!box) return GEAS_ERR_OOM;
    *box = int_val(i);
    out->tag = 1;
    out->as.box = box;
    return GEAS_OK;
}

static int enter(int p, const GeasValue* args, size_t nargs) {
    if (nargs != 1 || args[0].ty != GEAS_TY_INT) return 0;
    atomic_fetch_add(&g_shared->runs[p], 1);
    return 1;
}

static GeasStatus fn_first(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (!enter(P_FIRST, a, n)) return GEAS_ERR_TYPE;
    atomic_store(&g_shared->first_arg, a[0].as.i);
    return some_int(ctx, a[0].as.i + 1, out);
}

static GeasStatus fn_second(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (!enter(P_SECOND, a, n)) return GEAS_ERR_TYPE;
    return some_int(ctx, a[0].as.i * 10, out);
}

static GeasStatus fn_third(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (!enter(P_THIRD, a, n)) return GEAS_ERR_TYPE;
    return some_int(ctx, a[0].as.i, out);
}

static GeasStatus fn_settle(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (!enter(P_SETTLE, a, n)) return GEAS_ERR_TYPE;
    atomic_store(&g_shared->settled, a[0].as.i);
    return some_int(ctx, a[0].as.i, out);
}

static GeasRuntime* wait_runtime(void) {
    GeasRuntime* rt = lane_runtime(1);
    if (!rt) return NULL;
    int is_ok = geas_module_load(rt, WAIT_SO) == GEAS_OK &&
                geas_pledge_bind(rt, "BranchWait.first", fn_first) == GEAS_OK &&
                geas_pledge_bind(rt, "BranchWait.second", fn_second) == GEAS_OK &&
                geas_pledge_bind(rt, "BranchWait.third", fn_third) == GEAS_OK &&
                geas_pledge_bind(rt, "BranchWait.settle", fn_settle) == GEAS_OK;
    CHECK(is_ok, "load the module and bind its bodies");
    if (!is_ok) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    geas_runtime_freeze(rt);
    return rt;
}

/* Spins in real time until lane reads state */
static int lane_reaches(GeasContract* c, uint32_t lane, uint32_t state) {
    for (int i = 0; i < LANE_WAIT_MS; i++) {
        if (lane_of(c, lane).state == state) return 1;
        usleep(1000);
    }
    return 0;
}

static GeasStatus signal_ready(GeasContract* c, int64_t v) {
    GeasValue arg = int_val(v);
    return geas_signal(c, "ready", &arg, 1);
}

/* Both branches rest; ready wakes both, branch 0 sleeps 2s */
static void test_through(void) {
    shared_reset();
    clock_set(1000);
    GeasRuntime* rt = wait_runtime();
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "BranchWait");
    CHECK(c && lane_reaches(c, 0, GEAS_LANE_WAITING) && lane_reaches(c, 2, GEAS_LANE_DONE),
          "the await branch rests and the call ends");
    CHECK(c && lane_reaches(c, 1, GEAS_LANE_WAITING), "the select branch rests");
    CHECK(lane_of(c, 0).step == STEP_AWAIT && lane_of(c, 1).step == STEP_SELECT,
          "each at its own wait's step");
    /* The branches rest a moment ahead of the course function's own return */
    CHECK(c && settle(c) == GEAS_COURSE_WAITING, "the course settles");
    GeasCourseInfo info = info_of(c);
    CHECK(info.state == GEAS_COURSE_WAITING && info.step == STEP_FORK, "the course waits at the fork");
    CHECK(info.wait_due_ms == 6000, "showing the select's timeout");
    CHECK(signal_ready(c, 5) == GEAS_OK, "ready delivered");
    CHECK(lane_reaches(c, 1, GEAS_LANE_DONE), "the select branch takes the signal arm");
    CHECK(lane_reaches(c, 0, GEAS_LANE_WAITING) && lane_of(c, 0).step == STEP_SLEEP,
          "the await branch now sleeps");
    CHECK(atomic_load(&g_shared->first_arg) == 5, "its call had the payload");
    clock_set(3000);
    geas_instance_tick(c);
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the course finishes");
    CHECK(atomic_load(&g_shared->settled) == 50, "the select branch's value reached it");
    for (int p = 0; p < P_COUNT; p++) CHECK(runs(p) == 1, "every call ran once");
    geas_runtime_shutdown(rt);
}

/* The select's timeout arm while the await branch still waits */
static void test_timeout(void) {
    shared_reset();
    clock_set(1000);
    GeasRuntime* rt = wait_runtime();
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "BranchWait");
    CHECK(c && lane_reaches(c, 1, GEAS_LANE_WAITING), "the select branch rests");
    clock_set(6000);
    geas_instance_tick(c);
    CHECK(lane_reaches(c, 1, GEAS_LANE_DONE), "its timeout arm fires");
    CHECK(lane_of(c, 0).state == GEAS_LANE_WAITING, "the await branch still waits");
    CHECK(signal_ready(c, 2) == GEAS_OK, "ready delivered");
    CHECK(lane_reaches(c, 0, GEAS_LANE_WAITING) && lane_of(c, 0).step == STEP_SLEEP,
          "the await branch sleeps");
    clock_set(8000);
    geas_instance_tick(c);
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the course finishes");
    CHECK(atomic_load(&g_shared->settled) == 10, "with the timeout arm's value");
    geas_runtime_shutdown(rt);
}

/* A child parks with both branches at rest and dies; this process resumes
 * the row and finishes, the call the child ran never running again */
static void test_resume(const char* dsn) {
    shared_reset();
    fflush(NULL);
    pid_t pid = fork();
    CHECK(pid >= 0, "fork");
    if (pid < 0) return;
    if (pid == 0) {
        clock_set(1000);
        GeasRuntime* rt = wait_runtime();
        GeasContract* c = rt ? lane_sign(rt, "BranchWait") : NULL;
        if (!c || geas_contract_set_autopark(c, dsn, "rest") != GEAS_OK) _exit(2);
        if (!lane_reaches(c, 0, GEAS_LANE_WAITING) || !lane_reaches(c, 1, GEAS_LANE_WAITING) ||
            !lane_reaches(c, 2, GEAS_LANE_DONE)) _exit(2);
        /* The row the last rest wrote is the one autopark keeps */
        if (geas_instance_park(c, dsn, "rest") != GEAS_OK) _exit(2);
        _exit(KILL_CODE);
    }
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid, "the child is reaped");
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == KILL_CODE, "the child left its branches at rest");
    clock_set(1000);
    GeasRuntime* rt = wait_runtime();
    if (!rt) return;
    GeasContract* c = NULL;
    CHECK(geas_instance_resume(rt, dsn, "rest", 0, &c) == GEAS_OK && c, "the row resumes");
    if (c) settle(c);
    CHECK(c && lane_reaches(c, 0, GEAS_LANE_WAITING) && lane_reaches(c, 1, GEAS_LANE_WAITING),
          "both branches wait again");
    CHECK(c && signal_ready(c, 3) == GEAS_OK, "ready delivered");
    CHECK(c && lane_reaches(c, 1, GEAS_LANE_DONE) && lane_reaches(c, 0, GEAS_LANE_WAITING) &&
          lane_of(c, 0).step == STEP_SLEEP, "the await branch sleeps");
    clock_set(3000);
    if (c) geas_instance_tick(c);
    uint32_t end = c ? settle_end(c) : GEAS_COURSE_NONE;
    if (end != GEAS_COURSE_FINISHED && c) {
        GeasCourseInfo info = info_of(c);
        fprintf(stderr, "[%s] resumed course ends %u at %u status %u, lanes %u@%u %u@%u %u@%u\n",
                TEST_NAME, end, info.step, info.status, lane_of(c, 0).state, lane_of(c, 0).step,
                lane_of(c, 1).state, lane_of(c, 1).step, lane_of(c, 2).state, lane_of(c, 2).step);
    }
    CHECK(end == GEAS_COURSE_FINISHED, "the resumed course finishes");
    CHECK(atomic_load(&g_shared->settled) == 30, "with the value made after the resume");
    CHECK(runs(P_THIRD) == 1, "the call that ended before the park never ran again");
    CHECK(runs(P_FIRST) == 1 && runs(P_SECOND) == 1, "each waiting branch's call ran once");
    geas_runtime_shutdown(rt);
}

int main(void) {
    g_shared = mmap(NULL, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS,
                    -1, 0);
    if (g_shared == MAP_FAILED) {
        fprintf(stderr, "[%s] FAIL: mmap\n", TEST_NAME);
        return 1;
    }
    char dir[] = "/tmp/geas_branch_wait_XXXXXX";
    if (!mkdtemp(dir)) {
        fprintf(stderr, "[%s] FAIL: mkdtemp\n", TEST_NAME);
        return 1;
    }
    char dsn[300];
    snprintf(dsn, sizeof(dsn), "%s/park.db", dir);
    test_through();
    test_timeout();
    test_resume(dsn);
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
