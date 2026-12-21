/* test_free_queued.c: an ended instance freed at once while nodes of it are
 * still queued on the pool. One worker is held by a long body on another
 * instance, nodes of the instance under test pile up behind it, the host
 * breaks the instance, releases its receipts, and frees it, and only then
 * is the worker let go. The free answers GEAS_OK, the queued nodes run
 * after it and find the instance ended, no body of it runs, no event of it
 * arrives after the free, and ASan or TSan sees every node touch only
 * memory the runtime still holds. One case for each kind of pool node:
 * host driven receipts, the calls of a together, the lanes of a fork, and a
 * course entry a tick put on the pool */
#define TEST_NAME "test_free_queued"
#include "workflow_util.h"
#include "lane_util.h"

enum { NQUEUED = 4 };

/* ---- the long body and the queue flush ---- */

static atomic_int g_hold_in;
static atomic_int g_hold_go;
static atomic_int g_runs;
static atomic_int g_entries;
static atomic_int g_step_in;
static atomic_int g_step_go;

static GeasStatus body_hold(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_store(&g_hold_in, 1);
    CHECK(spin_until(&g_hold_go, 1), "the long body is let go in time");
    return ok_int(ctx, 0, out);
}

static GeasStatus body_count(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs, 1);
    return ok_int(ctx, 1, out);
}

static const GeasPledgeDesc hold_pledges[] = { { "hold", NULL, 0, body_hold, -1 } };
static const GeasContractDesc hold = {
    .name = "Hold", .version = 1, .shape_hash = 0x81,
    .npledges = 1, .pledges = hold_pledges,
};

typedef struct Held {
    GeasContract* c;
    GeasFuture* f;
} Held;

/* Puts the long body on the pool behind whatever is there */
static Held hold_queue(GeasRuntime* rt) {
    Held h = { lane_sign(rt, "Hold"), NULL };
    atomic_store(&g_hold_in, 0);
    atomic_store(&g_hold_go, 0);
    if (h.c) h.f = geas_pledge_fulfill(h.c, "hold", NULL, 0, NULL, 0);
    CHECK(h.f != NULL, "the long body is queued");
    return h;
}

static void hold_let_go(Held h) {
    atomic_store(&g_hold_go, 1);
    GeasValue out;
    CHECK(h.f && geas_future_wait(h.f, &out) == GEAS_OK, "the long body answers");
    CHECK(h.f && geas_future_release(h.f) == GEAS_OK, "its receipt releases");
    CHECK(geas_contract_break(h.c) == GEAS_OK, "the holder breaks");
    CHECK(geas_contract_free(h.c) == GEAS_OK, "the holder frees");
}

/* One worker runs the queue in order, so once a fulfillment queued now has
 * answered, every node queued before it has run */
static void pool_flush(GeasRuntime* rt) {
    Held h = hold_queue(rt);
    hold_let_go(h);
}

/* ---- the events, held to nothing after the free ---- */

static atomic_int g_late;
static atomic_int g_watching;
static const char* g_watched;

static void observe(void* user, const GeasEvent* e) {
    (void)user;
    if (!atomic_load(&g_watching) || !g_watched) return;
    if (e->contract && strcmp(e->contract, g_watched) == 0) atomic_fetch_add(&g_late, 1);
}

static void watch_from_free(const char* name) {
    g_watched = name;
    atomic_store(&g_late, 0);
    atomic_store(&g_watching, 1);
}

static void check_quiet(const char* what) {
    atomic_store(&g_watching, 0);
    CHECK(atomic_load(&g_late) == 0, what);
}

static GeasRuntime* one_worker(void) {
    GeasRuntime* rt = lane_runtime(1);
    CHECK(rt != NULL, "a runtime of one worker");
    if (!rt) return NULL;
    CHECK(geas_register_contract(rt, &hold) == GEAS_OK, "hold registers");
    CHECK(geas_runtime_set_event_hook(rt, observe, NULL) == GEAS_OK, "the hook installs");
    atomic_store(&g_runs, 0);
    atomic_store(&g_entries, 0);
    atomic_store(&g_step_in, 0);
    atomic_store(&g_step_go, 0);
    return rt;
}

/* ---- host driven receipts ---- */

static const GeasPledgeDesc plain_pledges[] = { { "p", NULL, 0, body_count, -1 } };
static const GeasContractDesc plain = {
    .name = "Plain", .version = 1, .shape_hash = 0x82,
    .npledges = 1, .pledges = plain_pledges,
};

static void test_receipts(void) {
    GeasRuntime* rt = one_worker();
    if (!rt) return;
    CHECK(geas_register_contract(rt, &plain) == GEAS_OK, "plain registers");
    Held h = hold_queue(rt);
    CHECK(spin_until(&g_hold_in, 1), "the worker is inside the long body");
    GeasContract* c = lane_sign(rt, "Plain");
    GeasFuture* f[NQUEUED] = { 0 };
    for (int i = 0; c && i < NQUEUED; i++) f[i] = geas_pledge_fulfill(c, "p", NULL, 0, NULL, 0);
    CHECK(geas_contract_break(c) == GEAS_OK, "the break answers at once");
    CHECK(geas_contract_free(c) == GEAS_ERR_STATE, "a receipt the host still holds keeps the free back");
    for (int i = 0; i < NQUEUED; i++) {
        GeasValue out;
        CHECK(f[i] && geas_future_wait(f[i], &out) == GEAS_ERR_STATE, "a queued receipt is forfeit");
        CHECK(f[i] && geas_future_release(f[i]) == GEAS_OK, "and releases");
    }
    watch_from_free("Plain");
    CHECK(geas_contract_free(c) == GEAS_OK, "the free answers while its tasks are queued");
    hold_let_go(h);
    pool_flush(rt);
    check_quiet("no event of a freed instance arrives");
    CHECK(atomic_load(&g_runs) == 0, "no queued body of a broken instance runs");
    geas_runtime_shutdown(rt);
}

/* ---- the calls of a together ---- */

/* Step 0 waits for the test to queue the long body, so the calls land
 * behind it; step 1 is the together */
static void step_gate(GeasCourseFrame* f) {
    if (f->step != 0) return;
    atomic_store(&g_step_in, 1);
    CHECK(spin_until(&g_step_go, 1), "the course is let on in time");
    f->step = 1;
}

static uint32_t joins_course(void* ctx, GeasCourseFrame* f) {
    atomic_fetch_add(&g_entries, 1);
    step_gate(f);
    GeasCourseCall calls[NQUEUED];
    GeasValue outs[NQUEUED];
    for (uint32_t i = 0; i < NQUEUED; i++) calls[i] = (GeasCourseCall){ i, NULL, 0 };
    uint32_t ready = 0;
    GeasStatus st = geas_course_together(ctx, f, calls, NQUEUED, &ready, outs);
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static const GeasPledgeDesc four_pledges[] = {
    { "p0", NULL, 0, body_count, -1 },
    { "p1", NULL, 0, body_count, -1 },
    { "p2", NULL, 0, body_count, -1 },
    { "p3", NULL, 0, body_count, -1 },
};
static const GeasContractDesc joins = {
    .name = "Joins", .version = 1, .shape_hash = 0x83,
    .npledges = NQUEUED, .pledges = four_pledges,
    .course_fn = joins_course, .course_nslots = 1, .course_hash = 0xe1,
};

/* Signs a course whose step 0 holds the only worker, queues the long body
 * behind it, and lets the course on, so whatever it queues next waits
 * behind the long body */
static GeasContract* sign_behind(GeasRuntime* rt, const char* name, Held* h) {
    GeasContract* c = lane_sign(rt, name);
    CHECK(spin_until(&g_step_in, 1), "the course is inside step 0");
    *h = hold_queue(rt);
    atomic_store(&g_step_go, 1);
    CHECK(spin_until(&g_hold_in, 1), "the worker is inside the long body");
    return c;
}

/* The break cancels the course, the free answers at once, and the nodes
 * behind the long body run after the free */
static void end_behind(GeasRuntime* rt, GeasContract* c, Held h, const char* name) {
    CHECK(geas_contract_break(c) == GEAS_OK, "the break answers at once");
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(geas_course_info(c, &info) == GEAS_OK && info.state == GEAS_COURSE_CANCELLED,
          "the course is cancelled");
    watch_from_free(name);
    CHECK(geas_contract_free(c) == GEAS_OK, "the free answers while its nodes are queued");
    hold_let_go(h);
    pool_flush(rt);
    check_quiet("no event of a freed instance arrives");
}

static void test_together(void) {
    GeasRuntime* rt = one_worker();
    if (!rt) return;
    CHECK(geas_register_contract(rt, &joins) == GEAS_OK, "joins registers");
    Held h;
    GeasContract* c = sign_behind(rt, "Joins", &h);
    end_behind(rt, c, h, "Joins");
    CHECK(atomic_load(&g_runs) == 0, "no call queued before the break starts");
    CHECK(atomic_load(&g_entries) == 1, "the course is entered once");
    geas_runtime_shutdown(rt);
}

/* ---- the lanes of a fork ---- */

static uint32_t lane_call(void* ctx, GeasCourseFrame* f) {
    GeasValue out;
    GeasStatus st = geas_course_call(ctx, f, 0, NULL, 0, &out);
    STOP_ON(st);
    return GEAS_COURSE_DONE;
}

static const GeasCourseLane four_lanes[NQUEUED] = {
    { lane_call, 1, 1 }, { lane_call, 2, 2 }, { lane_call, 3, 3 }, { lane_call, 4, 4 },
};

static uint32_t fork_course(void* ctx, GeasCourseFrame* f) {
    atomic_fetch_add(&g_entries, 1);
    step_gate(f);
    uint32_t ready = 0;
    uint32_t fired = 0;
    GeasStatus st = geas_course_fork(ctx, f, four_lanes, NQUEUED, &ready, &fired);
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static const GeasContractDesc forks = {
    .name = "Forks", .version = 1, .shape_hash = 0x84,
    .npledges = NQUEUED, .pledges = four_pledges,
    .course_fn = fork_course, .course_nslots = 1, .course_hash = 0xe2,
};

static void test_lanes(void) {
    GeasRuntime* rt = one_worker();
    if (!rt) return;
    CHECK(geas_register_contract(rt, &forks) == GEAS_OK, "forks registers");
    Held h;
    GeasContract* c = sign_behind(rt, "Forks", &h);
    end_behind(rt, c, h, "Forks");
    CHECK(atomic_load(&g_runs) == 0, "no lane queued before the break starts");
    CHECK(atomic_load(&g_entries) == 1, "the course is entered once");
    geas_runtime_shutdown(rt);
}

/* ---- a course entry ---- */

static uint32_t sleep_course(void* ctx, GeasCourseFrame* f) {
    atomic_fetch_add(&g_entries, 1);
    uint32_t ready = 0;
    GeasStatus st = geas_course_sleep(ctx, f, 100, &ready);
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static const GeasContractDesc sleeper = {
    .name = "Sleeper", .version = 1, .shape_hash = 0x85,
    .npledges = 1, .pledges = plain_pledges,
    .course_fn = sleep_course, .course_nslots = 1, .course_hash = 0xe3,
};

static void test_entry(void) {
    GeasRuntime* rt = one_worker();
    if (!rt) return;
    CHECK(geas_register_contract(rt, &sleeper) == GEAS_OK, "sleeper registers");
    clock_set(1000);
    GeasContract* c = lane_sign(rt, "Sleeper");
    CHECK(settle_to(c, GEAS_COURSE_WAITING) == GEAS_COURSE_WAITING, "the course sleeps");
    Held h = hold_queue(rt);
    CHECK(spin_until(&g_hold_in, 1), "the worker is inside the long body");
    clock_advance(200);
    CHECK(geas_instance_tick(c) == GEAS_OK, "the tick queues the entry");
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(geas_course_info(c, &info) == GEAS_OK && info.state == GEAS_COURSE_RUNNING,
          "the entry waits on the pool");
    end_behind(rt, c, h, "Sleeper");
    CHECK(atomic_load(&g_entries) == 1, "the queued entry never enters a cancelled course");
    geas_runtime_shutdown(rt);
}

int main(void) {
    test_receipts();
    test_together();
    test_lanes();
    test_entry();
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d failure(s)\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok: receipts, together calls, lanes, and a course entry freed while queued\n",
           TEST_NAME);
    return 0;
}
