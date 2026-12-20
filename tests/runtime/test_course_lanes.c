/* test_course_lanes.c: the lanes of a fork, driven over handwritten course
 * and lane functions in the shape the compiler emits, on handwritten
 * descriptors and a fake clock. Every lane is its own switch over its own
 * frame whose slots are the course's. The gate covers a fork run through
 * with its bodies at once, the order a stopped and a fired lane are weighed
 * in, a break and a cancel while lanes run, a retry inside a lane, the drain
 * barrier a due deadline puts before a lane's next call, the host's lane
 * reads, a course wait refused from a lane, and the events in order;
 * test_course_lanes_edge.c covers the rest */
#define TEST_NAME "test_course_lanes"
#include "workflow_util.h"
#include "lane_util.h"

/* ---- what the bodies record ---- */

static atomic_int g_meet_in;
static atomic_int g_overlap;
static atomic_int g_runs[16];
static atomic_llong g_result;
static atomic_int g_fired;
static atomic_int g_lane_state;
static atomic_int g_lane_step;
static atomic_int g_course_step;
static atomic_int g_wait_level;
static atomic_int g_wait_body;

static void reset(void) {
    atomic_store(&g_meet_in, 0);
    atomic_store(&g_overlap, 0);
    for (int i = 0; i < 16; i++) atomic_store(&g_runs[i], 0);
    atomic_store(&g_result, 0);
    atomic_store(&g_fired, -1);
    atomic_store(&g_lane_state, -1);
    atomic_store(&g_lane_step, -1);
    atomic_store(&g_course_step, -1);
}

/* Waits until both bodies are inside, the barrier that shows two lanes'
 * bodies running at once */
static void meet(void) {
    atomic_fetch_add(&g_meet_in, 1);
    spin_until(&g_meet_in, 2);
    if (atomic_load(&g_meet_in) >= 2) atomic_fetch_add(&g_overlap, 1);
}

static int is_int_frame(const GeasValue* args, size_t nargs) {
    return nargs == 1 && args[0].ty == GEAS_TY_INT;
}

/* ---- a fork run through ---- */

enum { P_LEFT = 0, P_RIGHT = 1, P_TAIL = 2 };

static GeasStatus body_left(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!is_int_frame(args, nargs)) return GEAS_ERR_TYPE;
    atomic_fetch_add(&g_runs[P_LEFT], 1);
    meet();
    return ok_int(ctx, args[0].as.i * 10, out);
}

static GeasStatus body_right(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!is_int_frame(args, nargs)) return GEAS_ERR_TYPE;
    atomic_fetch_add(&g_runs[P_RIGHT], 1);
    meet();
    return ok_int(ctx, args[0].as.i + 1, out);
}

/* Reads where the course and lane 0 stand while lane 0's second call runs,
 * and is refused a course wait from inside a lane's body */
static GeasStatus body_tail(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!is_int_frame(args, nargs)) return GEAS_ERR_TYPE;
    atomic_fetch_add(&g_runs[P_TAIL], 1);
    GeasCourseLaneInfo lane = lane_of(ctx, 0);
    atomic_store(&g_lane_state, (int)lane.state);
    atomic_store(&g_lane_step, (int)lane.step);
    atomic_store(&g_course_step, (int)info_of(ctx).step);
    GeasCourseInfo info = { .size = sizeof(info) };
    atomic_store(&g_wait_body, geas_course_wait(ctx, 0, &info));
    return ok_int(ctx, args[0].as.i + 100, out);
}

/* Lane 0, steps 2 and 3: let a = left(n)?; let a = tail(a)? into slot 1 */
static uint32_t lane_left(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    switch (f->step) {
    case 0:
    case 2: goto step_2;
    case 3: goto step_3;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
step_2: {
        GeasValue a[1] = { f->slots[0] };
        st = geas_course_call(ctx, f, P_LEFT, a, 1, &f->slots[1]);
    }
    STOP_ON(st);
    if (!unwrap_ok(&f->slots[1])) return GEAS_COURSE_FIRED;
    f->step = 3;
    st = geas_course_checkpoint(ctx, f);
    STOP_ON(st);
step_3: {
        GeasValue a[1] = { f->slots[1] };
        st = geas_course_call(ctx, f, P_TAIL, a, 1, &f->slots[1]);
    }
    STOP_ON(st);
    if (!unwrap_ok(&f->slots[1])) return GEAS_COURSE_FIRED;
    return GEAS_COURSE_DONE;
}

/* Lane 1, step 4: let b = right(n)? into slot 2, refused a course wait */
static uint32_t lane_right(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    if (f->step != 0 && f->step != 4) {
        f->status = GEAS_ERR_STATE;
        return GEAS_COURSE_STOPPED;
    }
    GeasCourseInfo info = { .size = sizeof(info) };
    atomic_store(&g_wait_level, geas_course_wait(ctx, 0, &info));
    GeasValue a[1] = { f->slots[0] };
    st = geas_course_call(ctx, f, P_RIGHT, a, 1, &f->slots[2]);
    STOP_ON(st);
    if (!unwrap_ok(&f->slots[2])) return GEAS_COURSE_FIRED;
    return GEAS_COURSE_DONE;
}

static const GeasCourseLane two_lanes[] = { { lane_left, 2, 3 }, { lane_right, 4, 4 } };

/* slot 0 = 4; together { branch {...} branch {...} }; result a + b */
static uint32_t pair_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    switch (f->step) {
    case 0: break;
    case 1: goto step_1;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
    f->slots[0] = int_val(4);
    f->step = 1;
    st = geas_course_checkpoint(ctx, f);
    STOP_ON(st);
step_1:
    st = geas_course_fork(ctx, f, two_lanes, 2, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    if (fired != UINT32_MAX) return GEAS_COURSE_DONE;
    atomic_store(&g_result, f->slots[1].as.i + f->slots[2].as.i);
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc pair_pledges[] = {
    { "left", NULL, 1, body_left, -1 },
    { "right", NULL, 1, body_right, -1 },
    { "tail", NULL, 1, body_tail, -1 },
};
static const GeasContractDesc pair = {
    .name = "Pair", .version = 1, .shape_hash = 0x71,
    .npledges = 3, .pledges = pair_pledges,
    .course_fn = pair_course, .course_nslots = 3, .course_hash = 0xd1,
};

/* ---- the events of one run ---- */

#define MAX_EVENTS 128
static pthread_mutex_t g_event_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t        g_seqs[MAX_EVENTS];
static uint32_t        g_kinds[MAX_EVENTS];
static size_t          g_nevents;

static void observe(void* user, const GeasEvent* event) {
    (void)user;
    pthread_mutex_lock(&g_event_mu);
    if (g_nevents < MAX_EVENTS) {
        g_seqs[g_nevents] = event->seq;
        g_kinds[g_nevents] = event->kind;
    }
    g_nevents++;
    pthread_mutex_unlock(&g_event_mu);
}

/* Every event in seq order from 1, each one after the last, none lost, and
 * one finish */
static void check_events(void) {
    pthread_mutex_lock(&g_event_mu);
    size_t n = g_nevents < MAX_EVENTS ? g_nevents : MAX_EVENTS;
    int is_in_order = n > 0;
    int finishes = 0;
    for (size_t i = 0; i < n; i++) {
        if (g_seqs[i] != i + 1 || g_kinds[i] == GEAS_EVENT_LOST) is_in_order = 0;
        if (g_kinds[i] == GEAS_EVENT_COURSE_FINISHED) finishes++;
    }
    pthread_mutex_unlock(&g_event_mu);
    CHECK(is_in_order, "the events of a fork arrive in seq order, each one after the last");
    CHECK(finishes == 1, "the course finishes once");
}

static void test_pair(void) {
    reset();
    g_nevents = 0;
    GeasRuntime* rt = lane_runtime(4);
    CHECK(rt && geas_register_contract(rt, &pair) == GEAS_OK, "pair registers");
    if (!rt) return;
    CHECK(geas_runtime_set_event_hook(rt, observe, NULL) == GEAS_OK, "hook installs");
    GeasContract* c = lane_sign(rt, "Pair");
    CHECK(settle_to(c, GEAS_COURSE_FINISHED) == GEAS_COURSE_FINISHED, "the fork runs through");
    CHECK(atomic_load(&g_result) == 145, "both lanes' values reach the course");
    CHECK(atomic_load(&g_overlap) == 2, "the two lanes' bodies ran at once");
    CHECK(atomic_load(&g_runs[P_LEFT]) == 1 && atomic_load(&g_runs[P_RIGHT]) == 1 &&
          atomic_load(&g_runs[P_TAIL]) == 1, "every call ran once");
    CHECK(atomic_load(&g_lane_state) == GEAS_LANE_ENTERED, "lane info reads a lane inside");
    CHECK(atomic_load(&g_lane_step) == 3, "at the step its checkpoint published");
    CHECK(atomic_load(&g_course_step) == 1, "course info reads the fork's step");
    CHECK(atomic_load(&g_wait_level) == GEAS_ERR_STATE, "a lane's course wait is refused");
    CHECK(atomic_load(&g_wait_body) == GEAS_ERR_STATE, "and so is its body's");
    CHECK(geas_contract_state(c) == GEAS_FULFILLED, "the contract fulfills");
    GeasCourseLaneInfo info = { .size = sizeof(info) };
    CHECK(geas_course_lane_info(c, 0, &info) == GEAS_ERR_STATE, "no fork in flight after it");
    CHECK(geas_course_lane_info(c, 0, NULL) == GEAS_ERR_TYPE, "a NULL out is refused");
    info.size = 4;
    CHECK(geas_course_lane_info(c, 0, &info) == GEAS_ERR_TYPE, "a size short of state is");
    geas_runtime_shutdown(rt);
    check_events();
}

/* ---- a stopped lane against a fired one ---- */

enum { V_BAD = 0, V_BROKE = 1, V_GOOD = 2, V_AFTER = 3, V_BAD2 = 4, V_GOOD2 = 5 };

static GeasStatus body_bad(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs[V_BAD], 1);
    return err_variant(ctx, 1, out);
}

static GeasStatus body_bad2(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs[V_BAD2], 1);
    return err_variant(ctx, 2, out);
}

static GeasStatus body_broke(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    (void)out;
    atomic_fetch_add(&g_runs[V_BROKE], 1);
    return GEAS_ERR_STORE;
}

static GeasStatus body_good(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs[V_GOOD], 1);
    return ok_int(ctx, 7, out);
}

static GeasStatus body_good2(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs[V_GOOD2], 1);
    return ok_int(ctx, 8, out);
}

static GeasStatus body_after(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs[V_AFTER], 1);
    return ok_int(ctx, 9, out);
}

/* A lane of one call into slot, firing on its Err */
static uint32_t one_call(void* ctx, GeasCourseFrame* f, uint32_t pledge, uint32_t slot) {
    GeasStatus st = geas_course_call(ctx, f, pledge, NULL, 0, &f->slots[slot]);
    STOP_ON(st);
    return unwrap_ok(&f->slots[slot]) ? GEAS_COURSE_DONE : GEAS_COURSE_FIRED;
}

static uint32_t lane_bad(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, V_BAD, 0); }
static uint32_t lane_bad2(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, V_BAD2, 1); }
static uint32_t lane_broke(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, V_BROKE, 1); }
static uint32_t lane_good(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, V_GOOD, 2); }

/* good2()? then after()?, the sibling that runs to its end whoever fires */
static uint32_t lane_good_after(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    switch (f->step) {
    case 0:
    case 5: goto step_5;
    case 6: goto step_6;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
step_5:
    st = geas_course_call(ctx, f, V_GOOD2, NULL, 0, &f->slots[3]);
    STOP_ON(st);
    if (!unwrap_ok(&f->slots[3])) return GEAS_COURSE_FIRED;
    f->step = 6;
    st = geas_course_checkpoint(ctx, f);
    STOP_ON(st);
step_6:
    st = geas_course_call(ctx, f, V_AFTER, NULL, 0, &f->slots[3]);
    STOP_ON(st);
    return unwrap_ok(&f->slots[3]) ? GEAS_COURSE_DONE : GEAS_COURSE_FIRED;
}

/* The fired lane comes first in lane order; the stopped one still wins */
static const GeasCourseLane stop_lanes[] = {
    { lane_bad, 2, 2 }, { lane_broke, 3, 3 }, { lane_good_after, 5, 6 },
};
/* Two lanes fire; the first in lane order is named */
static const GeasCourseLane fire_lanes[] = {
    { lane_good, 2, 2 }, { lane_bad, 3, 3 }, { lane_bad2, 4, 4 }, { lane_good_after, 5, 6 },
};

static uint32_t verdict_course(void* ctx, GeasCourseFrame* f, const GeasCourseLane* lanes,
                               size_t n) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    switch (f->step) {
    case 0: break;
    case 1: goto step_1;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
    f->step = 1;
    st = geas_course_checkpoint(ctx, f);
    STOP_ON(st);
step_1:
    st = geas_course_fork(ctx, f, lanes, n, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_store(&g_fired, fired == UINT32_MAX ? -2 : (int)fired);
    return GEAS_COURSE_DONE;
}

static uint32_t stop_course(void* ctx, GeasCourseFrame* f) {
    return verdict_course(ctx, f, stop_lanes, 3);
}

static uint32_t fire_course(void* ctx, GeasCourseFrame* f) {
    return verdict_course(ctx, f, fire_lanes, 4);
}

static const GeasPledgeDesc verdict_pledges[] = {
    { "bad", NULL, 0, body_bad, -1 },   { "broke", NULL, 0, body_broke, -1 },
    { "good", NULL, 0, body_good, -1 }, { "after", NULL, 0, body_after, -1 },
    { "bad2", NULL, 0, body_bad2, -1 }, { "good2", NULL, 0, body_good2, -1 },
};
/* A requirements block of none keeps the Errs from breaking the contract,
 * so every lane runs to its own end */
static const GeasContractDesc stop_verdict = {
    .name = "StopVerdict", .version = 1, .shape_hash = 0x72, .has_reqs = 1,
    .npledges = 6, .pledges = verdict_pledges,
    .course_fn = stop_course, .course_nslots = 4, .course_hash = 0xd2,
};
static const GeasContractDesc fire_verdict = {
    .name = "FireVerdict", .version = 1, .shape_hash = 0x73, .has_reqs = 1,
    .npledges = 6, .pledges = verdict_pledges,
    .course_fn = fire_course, .course_nslots = 4, .course_hash = 0xd3,
};

static void test_verdicts(void) {
    reset();
    GeasRuntime* rt = lane_runtime(4);
    CHECK(rt && geas_register_contract(rt, &stop_verdict) == GEAS_OK &&
          geas_register_contract(rt, &fire_verdict) == GEAS_OK, "verdicts register");
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "StopVerdict");
    CHECK(settle_end(c) == GEAS_COURSE_HALTED, "a stopped lane halts the course");
    GeasCourseInfo info = info_of(c);
    CHECK(info.status == GEAS_ERR_STORE && info.step == 1, "on its status at the fork");
    CHECK(atomic_load(&g_fired) == -1, "the course never read a ready fork");
    CHECK(atomic_load(&g_runs[V_AFTER]) == 1, "a sibling ran to its end");

    reset();
    c = lane_sign(rt, "FireVerdict");
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "a fired lane ends the course at its ?");
    CHECK(atomic_load(&g_fired) == 1, "the first fired lane in lane order is named");
    CHECK(atomic_load(&g_runs[V_BAD]) == 1 && atomic_load(&g_runs[V_BAD2]) == 1,
          "a fired lane cancels no sibling");
    CHECK(atomic_load(&g_runs[V_AFTER]) == 1 && atomic_load(&g_runs[V_GOOD]) == 1,
          "every other lane ran to its end");
    geas_runtime_shutdown(rt);
}

/* ---- a break and a cancel while lanes run ---- */

static atomic_int g_hold_started;
static atomic_int g_undos;

/* Spins until the cut reaches it */
static GeasStatus body_hold(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_hold_started, 1);
    for (int i = 0; i < LANE_WAIT_MS * 10 && !geas_cancel_requested(ctx); i++) usleep(100);
    return ok_int(ctx, 5, out);
}

static GeasStatus undo_hold(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_undos, 1);
    memset(out, 0, sizeof(*out));
    return GEAS_OK;
}

static uint32_t lane_hold0(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 0, 0); }
static uint32_t lane_hold1(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 1, 1); }
static uint32_t lane_hold2(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 2, 2); }

static const GeasCourseLane hold_lanes[] = {
    { lane_hold0, 2, 2 }, { lane_hold1, 3, 3 }, { lane_hold2, 4, 4 },
};

static uint32_t hold_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    switch (f->step) {
    case 0: break;
    case 1: goto step_1;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
    f->step = 1;
step_1:
    st = geas_course_fork(ctx, f, hold_lanes, 3, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_store(&g_result, 1);
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc hold_pledges[] = {
    { "hold0", NULL, 0, body_hold, -1 },
    { "hold1", NULL, 0, body_hold, -1 },
    { "hold2", NULL, 0, body_hold, -1 },
};
static const GeasRemedyDesc hold_remedies[] = {
    { "undo0", NULL, 0, 0, undo_hold, { 0 } },
    { "undo1", NULL, 1, 0, undo_hold, { 0 } },
};
static const GeasContractDesc hold = {
    .name = "Hold", .version = 1, .shape_hash = 0x74,
    .npledges = 3, .pledges = hold_pledges, .nremedies = 2, .remedies = hold_remedies,
    .course_fn = hold_course, .course_nslots = 3, .course_hash = 0xd4,
};

/* Two workers, so two lanes run and the third waits on the pool */
static GeasContract* hold_running(GeasRuntime* rt) {
    atomic_store(&g_hold_started, 0);
    atomic_store(&g_undos, 0);
    atomic_store(&g_result, 0);
    GeasContract* c = lane_sign(rt, "Hold");
    CHECK(spin_until(&g_hold_started, 2), "two lanes' bodies are inside");
    return c;
}

/* Frees the instance once nothing runs on it */
static void free_when_done(GeasContract* c) {
    GeasStatus st = GEAS_ERR_STATE;
    for (int i = 0; i < LANE_WAIT_MS && st == GEAS_ERR_STATE; i++) {
        st = geas_contract_free(c);
        if (st == GEAS_ERR_STATE) usleep(1000);
    }
    CHECK(st == GEAS_OK, "the instance frees once its lanes ended");
}

static void test_break(void) {
    GeasRuntime* rt = lane_runtime(2);
    CHECK(rt && geas_register_contract(rt, &hold) == GEAS_OK, "hold registers");
    if (!rt) return;
    GeasContract* c = hold_running(rt);
    CHECK(geas_contract_break(c) == GEAS_OK, "a break while lanes run");
    CHECK(settle(c) == GEAS_COURSE_CANCELLED, "cancels the course");
    for (int i = 0; i < LANE_WAIT_MS && geas_contract_state(c) != GEAS_BROKEN; i++) usleep(1000);
    CHECK(geas_contract_state(c) == GEAS_BROKEN, "the last lane to end runs the pass");
    CHECK(atomic_load(&g_undos) == 2, "over both calls that latched");
    CHECK(atomic_load(&g_hold_started) == 2, "the lane waiting on the pool never started");
    CHECK(atomic_load(&g_result) == 0, "the course never read the fork");
    CHECK(lane_of(c, 2).state == GEAS_LANE_CANCELLED, "lane info reads it cancelled");
    free_when_done(c);

    c = hold_running(rt);
    CHECK(geas_contract_request_cancel(c) == GEAS_OK, "a cancel request while lanes run");
    CHECK(settle_end(c) == GEAS_COURSE_CANCELLED, "cancels the course");
    CHECK(atomic_load(&g_hold_started) == 2, "the waiting lane never started");
    GeasContractState state = geas_contract_state(c);
    CHECK(state != GEAS_REMEDYING && state != GEAS_BROKEN, "a request ends nothing else");
    CHECK(geas_contract_break(c) == GEAS_OK, "the host breaks it after");
    for (int i = 0; i < LANE_WAIT_MS && geas_contract_state(c) != GEAS_BROKEN; i++) usleep(1000);
    free_when_done(c);
    geas_runtime_shutdown(rt);
}

/* ---- a retry inside a lane ---- */

static atomic_int g_shaky_runs;

static GeasStatus body_shaky(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    if (atomic_fetch_add(&g_shaky_runs, 1) == 0) return GEAS_ERR_STORE;
    return ok_int(ctx, 3, out);
}

static uint32_t lane_shaky(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 0, 0); }
static uint32_t lane_plain(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 1, 1); }

static const GeasCourseLane retry_lanes[] = { { lane_shaky, 2, 2 }, { lane_plain, 3, 3 } };

static uint32_t retry_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    if (f->step == 0) f->step = 1;
    st = geas_course_fork(ctx, f, retry_lanes, 2, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_store(&g_result, f->slots[0].as.i + f->slots[1].as.i);
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc retry_pledges[] = {
    { "shaky", NULL, 0, body_shaky, -1 },
    { "good", NULL, 0, body_good, -1 },
};
static const GeasTermDesc retry_terms[] = { { .retry_count = 2, .retry_every_ms = 4 }, { 0 } };
static const GeasContractDesc retry = {
    .name = "Retry", .version = 1, .shape_hash = 0x75,
    .npledges = 2, .pledges = retry_pledges, .pledge_terms = retry_terms,
    .course_fn = retry_course, .course_nslots = 2, .course_hash = 0xd5,
};

static void test_retry(void) {
    reset();
    atomic_store(&g_shaky_runs, 0);
    clock_set(1000);
    sleeps_reset();
    GeasRuntime* rt = lane_runtime(3);
    CHECK(rt && geas_register_contract(rt, &retry) == GEAS_OK, "retry registers");
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "Retry");
    CHECK(settle_to(c, GEAS_COURSE_FINISHED) == GEAS_COURSE_FINISHED, "the fork finishes");
    CHECK(atomic_load(&g_shaky_runs) == 2, "the lane's call ran again after its delay");
    CHECK(atomic_load(&g_result) == 10, "with its value in the lane's slot");
    pthread_mutex_lock(&g_sleep_mu);
    CHECK(g_nsleeps >= 1 && g_sleeps[0] == 4, "the retry delay was its term's");
    pthread_mutex_unlock(&g_sleep_mu);
    geas_runtime_shutdown(rt);
}

/* ---- the drain barrier and a lapse ---- */

static atomic_int g_b_calling;
static atomic_int g_r_runs;
static atomic_int g_ws_inside;
static atomic_int g_clock_moved;

/* Once lane 1's first body is in flight too, moves the clock past q's
 * deadline, then stays in until lane 1 is at its next call */
static GeasStatus body_slow(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    spin_until(&g_ws_inside, 1);
    clock_advance(1000);
    atomic_store(&g_clock_moved, 1);
    spin_until(&g_b_calling, 1);
    usleep(50000);
    return ok_int(ctx, 1, out);
}

static GeasStatus body_r(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_r_runs, 1);
    return ok_int(ctx, 2, out);
}

static uint32_t lane_slow(void* ctx, GeasCourseFrame* f) { return one_call(ctx, f, 0, 0); }

/* Waits in a body of its own for the clock to move, so the lane never
 * holds the lock while it waits */
static GeasStatus body_wait_slow(void* ctx, const GeasValue* args, size_t nargs,
                                 GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_store(&g_ws_inside, 1);
    spin_until(&g_clock_moved, 1);
    return ok_int(ctx, 0, out);
}

static uint32_t lane_late(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    switch (f->step) {
    case 0:
    case 3: goto step_3;
    case 4: goto step_4;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
step_3:
    st = geas_course_call(ctx, f, 3, NULL, 0, &f->slots[1]);
    STOP_ON(st);
    f->step = 4;
    st = geas_course_checkpoint(ctx, f);
    STOP_ON(st);
step_4:
    atomic_store(&g_b_calling, 1);
    return one_call(ctx, f, 1, 1);
}

/* Marks the slow body inside before lane 1 calls */
static GeasStatus body_slow_marked(void* ctx, const GeasValue* args, size_t nargs,
                                   GeasValue* out) {
    atomic_store(&g_hold_started, 1);
    return body_slow(ctx, args, nargs, out);
}

static const GeasCourseLane drain_lanes[] = { { lane_slow, 2, 2 }, { lane_late, 3, 4 } };

static uint32_t drain_course(void* ctx, GeasCourseFrame* f) {
    GeasStatus st;
    uint32_t ready;
    uint32_t fired;
    if (f->step == 0) f->step = 1;
    st = geas_course_fork(ctx, f, drain_lanes, 2, &ready, &fired);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_store(&g_result, 1);
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc drain_pledges[] = {
    { "slow", NULL, 0, body_slow_marked, -1 },
    { "r", NULL, 0, body_r, -1 },
    { "q", NULL, 0, body_good, -1 },
    { "wait_slow", NULL, 0, body_wait_slow, -1 },
};
static const GeasContractDesc drain = {
    .name = "Drain", .version = 1, .shape_hash = 0x76,
    .npledges = 4, .pledges = drain_pledges, .term_ms = 100,
    .course_fn = drain_course, .course_nslots = 2, .course_hash = 0xd6,
};

/* The contract's term falls due while slow's body runs. Lane 1's call
 * waits for that body, its tick then applies the term, the contract breaks,
 * and r never runs */
static void test_drain(void) {
    reset();
    atomic_store(&g_b_calling, 0);
    atomic_store(&g_r_runs, 0);
    atomic_store(&g_ws_inside, 0);
    atomic_store(&g_clock_moved, 0);
    atomic_store(&g_hold_started, 0);
    clock_set(1000);
    GeasRuntime* rt = lane_runtime(3);
    CHECK(rt && geas_register_contract(rt, &drain) == GEAS_OK, "drain registers");
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "Drain");
    CHECK(settle_end(c) == GEAS_COURSE_CANCELLED, "the lapse cancels the course");
    CHECK(atomic_load(&g_r_runs) == 0, "no call started past a due deadline");
    GeasContractState state = geas_contract_state(c);
    CHECK(state == GEAS_REMEDYING || state == GEAS_BROKEN, "the term was applied and broke it");
    geas_runtime_shutdown(rt);
}

int main(void) {
    test_pair();
    test_verdicts();
    test_break();
    test_retry();
    test_drain();
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d check(s) failed\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
