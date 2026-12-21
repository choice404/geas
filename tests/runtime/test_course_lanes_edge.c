/* test_course_lanes_edge.c: the edges of a fork, over handwritten course
 * and lane functions in the shape the compiler emits. The gate covers a
 * transactional pledge in a lane, the operations a lane may and may not
 * make, the malformed forks a course is, the answers a lane function must
 * not give, an
 * allocation that fails, and many forks at once on many workers, checking
 * only what must hold whatever the interleaving. Calloc is wrapped so a
 * course function can make the fork's allocation fail on its own thread */
#define TEST_NAME "test_course_lanes_edge"
#include "workflow_util.h"
#include "lane_util.h"

#include <sched.h>

/* ---- the allocation a course function makes fail ---- */

void* __real_calloc(size_t n, size_t size);
static __thread int t_calloc_fail;

void* __wrap_calloc(size_t n, size_t size) {
    if (t_calloc_fail) {
        t_calloc_fail = 0;
        return NULL;
    }
    return __real_calloc(n, size);
}

/* ---- what the bodies record ---- */

static atomic_int g_runs[4];
static atomic_llong g_result;
static atomic_int g_misuse[8];

static void reset(void) {
    for (int i = 0; i < 4; i++) atomic_store(&g_runs[i], 0);
    atomic_store(&g_result, 0);
}

static GeasStatus body_good(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    return ok_int(ctx, 7, out);
}

static GeasStatus body_bad(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    return err_variant(ctx, 1, out);
}

/* A lane of one call into slot, firing on its Err */
static uint32_t one_call(void* ctx, GeasCourseFrame* f, uint32_t pledge, uint32_t slot) {
    GeasStatus st = geas_course_call(ctx, f, pledge, NULL, 0, &f->slots[slot]);
    STOP_ON(st);
    return unwrap_ok(&f->slots[slot]) ? GEAS_COURSE_DONE : GEAS_COURSE_FIRED;
}

static uint32_t lane_bad(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 0, 0); }
static uint32_t lane_good(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 1, 1); }

/* ---- a transactional pledge in a lane ---- */

static atomic_int g_probe_done;
static atomic_int g_txn_held;

static void* probe_tick(void* arg) {
    geas_instance_tick(arg);
    atomic_store(&g_probe_done, 1);
    return NULL;
}

/* A host tick on another thread waits on the instance lock the body keeps */
static GeasStatus body_txn(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs[0], 1);
    if (atomic_load(&g_runs[0]) == 1) {
        atomic_store(&g_probe_done, 0);
        pthread_t probe;
        if (pthread_create(&probe, NULL, probe_tick, ctx) == 0) {
            usleep(30000);
            atomic_store(&g_txn_held, !atomic_load(&g_probe_done));
            pthread_detach(probe);
        }
    }
    return ok_int(ctx, 1, out);
}

static uint32_t lane_txn(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    switch (f->step) {
    case 0:
    case 2: goto step_2;
    case 3: goto step_3;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
step_2:
    st = geas_course_call(ctx, f, 0, NULL, 0, &f->slots[0]);
    STOP_ON(st);
    f->step = 3;
    st = geas_course_checkpoint(ctx, f);
    STOP_ON(st);
step_3:
    st = geas_course_call(ctx, f, 1, NULL, 0, &f->slots[0]);
    STOP_ON(st);
    return unwrap_ok(&f->slots[0]) ? GEAS_COURSE_DONE : GEAS_COURSE_FIRED;
}

static uint32_t lane_loose(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 2, 1); }

static const GeasCourseLane txn_lanes[] = { { lane_txn, 2, 3 }, { lane_loose, 4, 4 } };

static uint32_t txn_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    if (f->step == 0) f->step = 1;
    st = geas_course_fork(ctx, f, txn_lanes, 2, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_store(&g_result, 1);
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc txn_pledges[] = {
    { "debit", NULL, 0, body_txn, 0 },
    { "credit", NULL, 0, body_txn, 0 },
    { "note", NULL, 0, body_good, -1 },
};
static const char* const txn_subs[] = { "vault" };
static const uint8_t txn_flags[] = { GEAS_SUB_TRANSACTIONAL };
static const GeasContractDesc txn = {
    .name = "TxnLane", .version = 1, .shape_hash = 0x77,
    .npledges = 3, .pledges = txn_pledges, .nsubs = 1, .subs = txn_subs,
    .sub_flags = txn_flags,
    .course_fn = txn_course, .course_nslots = 2, .course_hash = 0xd7,
};

static void test_txn(void) {
    reset();
    atomic_store(&g_txn_held, 0);
    GeasRuntime* rt = lane_runtime(3);
    CHECK(rt && geas_register_contract(rt, &txn) == GEAS_OK, "txn registers");
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "TxnLane");
    CHECK(settle_to(c, GEAS_COURSE_FINISHED) == GEAS_COURSE_FINISHED, "the fork finishes");
    CHECK(atomic_load(&g_runs[0]) == 2, "both members ran in their lane, in order");
    CHECK(atomic_load(&g_txn_held) == 1, "a member's body keeps the instance lock");
    CHECK(item_is(c, "vault", GEAS_ITEM_FULFILLED), "both members latched");
    CHECK(geas_contract_state(c) == GEAS_FULFILLED, "the contract fulfills");
    for (int i = 0; i < LANE_WAIT_MS && !atomic_load(&g_probe_done); i++) usleep(1000);
    geas_runtime_shutdown(rt);
}

/* ---- what a lane is refused, and the answers it must not give ---- */

static uint32_t lane_misuse(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    uint32_t chosen = 0;
    GeasValue out;
    GeasCourseArm arm = { 1, 0, 5 };
    GeasCourseCall call = { 0, NULL, 0 };
    GeasCourseLane lane = { lane_bad, 1, 1 };
    atomic_store(&g_misuse[0], geas_course_await(ctx, f, 0, 0, 0, &ready, &out));
    atomic_store(&g_misuse[1], geas_course_sleep(ctx, f, 5, &ready));
    atomic_store(&g_misuse[2], geas_course_select(ctx, f, &arm, 1, &ready, &chosen, &out));
    atomic_store(&g_misuse[3], geas_course_together(ctx, f, &call, 1, &ready, &out));
    atomic_store(&g_misuse[4], geas_course_fork(ctx, f, &lane, 1, &ready, &chosen));
    atomic_store(&g_misuse[5], geas_course_checkpoint(ctx, f));
    return GEAS_COURSE_DONE;
}

static uint32_t lane_suspends(void* ctx, GeasCourseFrame* f) {
    (void)ctx;
    (void)f;
    return GEAS_COURSE_SUSPENDED;
}

static uint32_t lane_silent_stop(void* ctx, GeasCourseFrame* f) {
    (void)ctx;
    f->status = GEAS_OK;
    return GEAS_COURSE_STOPPED;
}

static GeasCourseLane g_misuse_lanes[1];

/* Tries the fork's misuses from the course itself, then forks the lane the
 * test set */
static uint32_t misuse_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    if (f->step == 0) {
        GeasCourseLane bad_fn = { NULL, 1, 1 };
        GeasCourseLane bad_range = { lane_bad, 3, 2 };
        atomic_store(&g_misuse[6], geas_course_fork(ctx, f, NULL, 1, &ready, &fired) == GEAS_ERR_TYPE &&
                     geas_course_fork(ctx, f, g_misuse_lanes, 0, &ready, &fired) == GEAS_ERR_TYPE &&
                     geas_course_fork(ctx, f, g_misuse_lanes, UINT32_MAX, &ready, &fired) == GEAS_ERR_TYPE &&
                     geas_course_fork(ctx, f, g_misuse_lanes, SIZE_MAX, &ready, &fired) == GEAS_ERR_TYPE &&
                     geas_course_fork(ctx, f, &bad_fn, 1, &ready, &fired) == GEAS_ERR_TYPE &&
                     geas_course_fork(ctx, f, &bad_range, 1, &ready, &fired) == GEAS_ERR_TYPE &&
                     geas_course_fork(ctx, f, g_misuse_lanes, 1, NULL, &fired) == GEAS_ERR_TYPE &&
                     geas_course_fork(ctx, f, g_misuse_lanes, 1, &ready, NULL) == GEAS_ERR_TYPE);
        f->step = 1;
    }
    st = geas_course_fork(ctx, f, g_misuse_lanes, 1, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_store(&g_result, 1);
    return GEAS_COURSE_DONE;
}

/* The fork's allocation fails on the course's own thread */
static uint32_t oom_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    f->step = 1;
    t_calloc_fail = 1;
    st = geas_course_fork(ctx, f, g_misuse_lanes, 1, &ready, &fired);
    t_calloc_fail = 0;
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static const GeasPledgeDesc edge_pledges[] = {
    { "bad", NULL, 0, body_bad, -1 },
    { "good", NULL, 0, body_good, -1 },
};
/* A requirements block of none keeps an Err from breaking the contract */
static const GeasContractDesc misuse = {
    .name = "Misuse", .version = 1, .shape_hash = 0x78, .has_reqs = 1,
    .npledges = 2, .pledges = edge_pledges,
    .course_fn = misuse_course, .course_nslots = 2, .course_hash = 0xd8,
};
static const GeasContractDesc oom = {
    .name = "Oom", .version = 1, .shape_hash = 0x79, .has_reqs = 1,
    .npledges = 2, .pledges = edge_pledges,
    .course_fn = oom_course, .course_nslots = 2, .course_hash = 0xd9,
};
static const GeasContractDesc no_course = {
    .name = "NoCourse", .version = 1, .shape_hash = 0x7a,
    .npledges = 2, .pledges = edge_pledges,
};

static GeasCourseInfo run_misuse(GeasRuntime* rt, const char* name, GeasCourseFn fn) {
    g_misuse_lanes[0] = (GeasCourseLane){ fn, 2, 2 };
    GeasContract* c = lane_sign(rt, name);
    settle_end(c);
    return info_of(c);
}

static void test_misuse(void) {
    reset();
    for (int i = 0; i < 8; i++) atomic_store(&g_misuse[i], -1);
    GeasRuntime* rt = lane_runtime(3);
    CHECK(rt && geas_register_contract(rt, &misuse) == GEAS_OK &&
          geas_register_contract(rt, &oom) == GEAS_OK &&
          geas_register_contract(rt, &no_course) == GEAS_OK, "misuse registers");
    if (!rt) return;
    GeasCourseInfo info = run_misuse(rt, "Misuse", lane_misuse);
    CHECK(info.state == GEAS_COURSE_FINISHED, "a lane that keeps to its operations finishes");
    CHECK(atomic_load(&g_misuse[0]) == GEAS_ERR_TYPE, "a lane's await names a signal");
    CHECK(atomic_load(&g_misuse[1]) == GEAS_OK, "a lane sleeps on its own frame");
    CHECK(atomic_load(&g_misuse[2]) == GEAS_OK, "a lane selects on its own frame");
    for (int i = 3; i < 5; i++)
        CHECK(atomic_load(&g_misuse[i]) == GEAS_ERR_STATE, "a lane's together or fork is refused");
    CHECK(atomic_load(&g_misuse[5]) == GEAS_OK, "a lane's checkpoint is its own");
    CHECK(atomic_load(&g_misuse[6]) == 1, "every malformed fork is GEAS_ERR_TYPE");

    info = run_misuse(rt, "Misuse", lane_suspends);
    CHECK(info.state == GEAS_COURSE_HALTED && info.status == GEAS_ERR_TYPE,
          "a lane that suspends stops on GEAS_ERR_TYPE");
    info = run_misuse(rt, "Misuse", lane_silent_stop);
    CHECK(info.state == GEAS_COURSE_HALTED && info.status == GEAS_ERR_TYPE,
          "a lane that stops with no status stops on GEAS_ERR_TYPE");
    info = run_misuse(rt, "Oom", lane_good);
    CHECK(info.state == GEAS_COURSE_HALTED && info.status == GEAS_ERR_OOM,
          "a fork that cannot allocate halts the course on GEAS_ERR_OOM");

    GeasContract* c = lane_sign(rt, "NoCourse");
    GeasCourseLaneInfo lane = { .size = sizeof(lane) };
    CHECK(geas_course_lane_info(c, 0, &lane) == GEAS_ERR_STATE, "no course, no lanes");
    GeasCourseFrame frame;
    memset(&frame, 0, sizeof(frame));
    uint32_t ready;
    uint32_t fired;
    GeasCourseLane one = { lane_good, 1, 1 };
    CHECK(geas_course_fork(c, &frame, &one, 1, &ready, &fired) == GEAS_ERR_STATE,
          "a fork off the course thread is refused");
    CHECK(geas_course_fork(NULL, &frame, &one, 1, &ready, &fired) == GEAS_ERR_TYPE,
          "a NULL ctx is GEAS_ERR_TYPE");
    geas_runtime_shutdown(rt);
}

/* ---- many forks at once ---- */

#define STRESS_INSTANCES 16
#define STRESS_ROUNDS 4

static atomic_int g_stress_bodies;

static GeasStatus body_count(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_stress_bodies, 1);
    sched_yield();
    return ok_int(ctx, 1, out);
}

/* Two calls, a checkpoint between them, its own slot */
static uint32_t stress_lane(void* ctx, GeasCourseFrame* f, uint32_t base, uint32_t slot) {
    GeasStatus st;
    if (f->step == 0 || f->step == base) {
        st = geas_course_call(ctx, f, base - 2, NULL, 0, &f->slots[slot]);
        STOP_ON(st);
        if (!unwrap_ok(&f->slots[slot])) return GEAS_COURSE_FIRED;
        f->step = base + 1;
        st = geas_course_checkpoint(ctx, f);
        STOP_ON(st);
    }
    st = geas_course_call(ctx, f, base - 1, NULL, 0, &f->slots[slot]);
    STOP_ON(st);
    return unwrap_ok(&f->slots[slot]) ? GEAS_COURSE_DONE : GEAS_COURSE_FIRED;
}

static uint32_t stress_a(void* ctx, GeasCourseFrame* f) { return stress_lane(ctx, f, 2, 0); }
static uint32_t stress_b(void* ctx, GeasCourseFrame* f) { return stress_lane(ctx, f, 4, 1); }
static uint32_t stress_c(void* ctx, GeasCourseFrame* f) { return stress_lane(ctx, f, 6, 2); }

static const GeasCourseLane stress_lanes[] = {
    { stress_a, 2, 3 }, { stress_b, 4, 5 }, { stress_c, 6, 7 },
};

static atomic_int g_stress_done;

static uint32_t stress_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    if (f->step == 0) f->step = 1;
    st = geas_course_fork(ctx, f, stress_lanes, 3, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    if (fired == UINT32_MAX && f->slots[0].as.i + f->slots[1].as.i + f->slots[2].as.i == 3)
        atomic_fetch_add(&g_stress_done, 1);
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc stress_pledges[] = {
    { "a1", NULL, 0, body_count, -1 }, { "a2", NULL, 0, body_count, -1 },
    { "b1", NULL, 0, body_count, -1 }, { "b2", NULL, 0, body_count, -1 },
    { "c1", NULL, 0, body_count, -1 }, { "c2", NULL, 0, body_count, -1 },
};
static const GeasContractDesc stress = {
    .name = "Stress", .version = 1, .shape_hash = 0x7b,
    .npledges = 6, .pledges = stress_pledges,
    .course_fn = stress_course, .course_nslots = 3, .course_hash = 0xda,
};

static void test_stress(void) {
    for (int round = 0; round < STRESS_ROUNDS; round++) {
        atomic_store(&g_stress_bodies, 0);
        atomic_store(&g_stress_done, 0);
        GeasRuntime* rt = lane_runtime(8);
        CHECK(rt && geas_register_contract(rt, &stress) == GEAS_OK, "stress registers");
        if (!rt) return;
        GeasContract* cs[STRESS_INSTANCES];
        for (int i = 0; i < STRESS_INSTANCES; i++) cs[i] = lane_sign(rt, "Stress");
        int finished = 0;
        for (int i = 0; i < STRESS_INSTANCES; i++)
            finished += cs[i] && settle_to(cs[i], GEAS_COURSE_FINISHED) == GEAS_COURSE_FINISHED;
        CHECK(finished == STRESS_INSTANCES, "every fork finishes");
        CHECK(atomic_load(&g_stress_done) == STRESS_INSTANCES, "with every lane's value");
        CHECK(atomic_load(&g_stress_bodies) == STRESS_INSTANCES * 6, "every call ran once");
        geas_runtime_shutdown(rt);
    }
}

/* ---- a release held back while a body or a lane holds the instance ---- */

static atomic_int g_held;
static atomic_int g_wake;

/* Stays in until the host has looked */
static void hold_until_woken(void) {
    atomic_store(&g_held, 1);
    spin_until(&g_wake, 1);
}

static GeasStatus body_hold(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    hold_until_woken();
    return ok_int(ctx, 1, out);
}

/* Fails its first run, so its retry delay is where the lane stands */
static GeasStatus body_once_fails(void* ctx, const GeasValue* args, size_t nargs,
                                  GeasValue* out) {
    (void)args;
    (void)nargs;
    if (atomic_fetch_add(&g_runs[2], 1) == 0) return GEAS_ERR_STORE;
    return ok_int(ctx, 2, out);
}

static uint32_t lane_hold(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 0, 0); }
static uint32_t lane_retry(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 1, 0); }
static uint32_t lane_plain(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 2, 1); }

static const GeasCourseLane hold_lanes[] = { { lane_hold, 0, 0 }, { lane_plain, 0, 0 } };
static const GeasCourseLane retry_lanes[] = { { lane_retry, 0, 0 }, { lane_plain, 0, 0 } };

static uint32_t fork_of(void* ctx, GeasCourseFrame* f, const GeasCourseLane* lanes) {
    uint32_t ready;
    uint32_t fired;
    if (f->step == 0) f->step = 1;
    GeasStatus st = geas_course_fork(ctx, f, lanes, 2, &ready, &fired);
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static uint32_t hold_fork_course(void* ctx, GeasCourseFrame* f) { return fork_of(ctx, f, hold_lanes); }
static uint32_t retry_fork_course(void* ctx, GeasCourseFrame* f) { return fork_of(ctx, f, retry_lanes); }

static uint32_t hold_join_course(void* ctx, GeasCourseFrame* f) {
    uint32_t ready;
    GeasCourseCall calls[2] = { { 0, NULL, 0 }, { 2, NULL, 0 } };
    if (f->step == 0) f->step = 1;
    GeasStatus st = geas_course_together(ctx, f, calls, 2, &ready, f->slots);
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static const GeasPledgeDesc pend_pledges[] = {
    { "hold", NULL, 0, body_hold, -1 },
    { "once", NULL, 0, body_once_fails, -1 },
    { "plain", NULL, 0, body_good, -1 },
};
static const GeasTermDesc pend_terms[] = { { 0 }, { .retry_count = 1, .retry_every_ms = 4 }, { 0 } };
#define PEND_DESC(var, label, fn, hash)                                       \
    static const GeasContractDesc var = {                                     \
        .name = label, .version = 1, .shape_hash = hash, .has_reqs = 1,       \
        .npledges = 3, .pledges = pend_pledges, .pledge_terms = pend_terms,   \
        .course_fn = fn, .course_nslots = 2, .course_hash = hash,             \
    }
PEND_DESC(pend_join, "PendJoin", hold_join_course, 0xe5);
PEND_DESC(pend_lane, "PendLane", hold_fork_course, 0xe6);
PEND_DESC(pend_retry, "PendRetry", retry_fork_course, 0xe7);

static void sleep_held(void) {
    if (atomic_load(&g_runs[3])) hold_until_woken();
}

/* Signs one, waits until a body or a retry delay holds it, then releases
 * and looks: park, break, a second release, and free all answer
 * GEAS_ERR_STATE until the release is carried out */
static void pend_round(GeasRuntime* rt, const char* name, int is_sleep, const char* dsn) {
    atomic_store(&g_held, 0);
    atomic_store(&g_wake, 0);
    atomic_store(&g_runs[2], 0);
    atomic_store(&g_runs[3], is_sleep);
    GeasContract* c = lane_sign(rt, name);
    CHECK(spin_until(&g_held, 1), "a body or a retry delay holds the instance");
    CHECK(geas_contract_release(c) == GEAS_OK, "a release is accepted and held back");
    CHECK(geas_instance_park(c, dsn, name) == GEAS_ERR_STATE, "a park waits for the release");
    GeasValue d = str_val(dsn);
    GeasValue k = str_val(name);
    CHECK(geas_instance_park_v(c, &d, &k) == GEAS_ERR_STATE, "and so does park_v");
    CHECK(geas_contract_break(c) == GEAS_ERR_STATE, "a break finds it handed off");
    CHECK(geas_contract_release(c) == GEAS_ERR_STATE, "a second release is refused");
    CHECK(geas_contract_free(c) == GEAS_ERR_STATE, "free waits for the release");
    atomic_store(&g_wake, 1);
    GeasStatus st = GEAS_ERR_STATE;
    for (int i = 0; i < LANE_WAIT_MS && st == GEAS_ERR_STATE; i++) {
        st = geas_contract_free(c);
        if (st == GEAS_ERR_STATE) usleep(1000);
    }
    CHECK(st == GEAS_OK, "the release is carried out and the instance frees");
}

static void test_release_pending(void) {
    char dir[] = "/tmp/geas_lanes_pend_XXXXXX";
    if (!mkdtemp(dir)) return;
    char dsn[300];
    snprintf(dsn, sizeof(dsn), "%s/park.db", dir);
    GeasRuntime* rt = lane_runtime(3);
    CHECK(rt && geas_register_contract(rt, &pend_join) == GEAS_OK &&
          geas_register_contract(rt, &pend_lane) == GEAS_OK &&
          geas_register_contract(rt, &pend_retry) == GEAS_OK, "pend registers");
    if (!rt) return;
    g_sleep_hook = sleep_held;
    pend_round(rt, "PendJoin", 0, dsn);
    pend_round(rt, "PendLane", 0, dsn);
    pend_round(rt, "PendRetry", 1, dsn);
    g_sleep_hook = NULL;
    geas_runtime_shutdown(rt);
    unlink(dsn);
    rmdir(dir);
}

int main(void) {
    test_release_pending();
    test_txn();
    test_misuse();
    test_stress();
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d check(s) failed\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
