/* lane_wait_course.h: the handwritten course both lane wait gates drive, in
 * the shape the compiler emits. The course awaits arm at step 1, then forks
 * at step 10 the lanes the gate put in g_lanes; each lane function below
 * sets its step and checkpoints before its wait, polls the wait on its own
 * frame at the label, and answers SUSPENDED while the wait says so. Every
 * lane that gets past its wait appends its index to g_order, so a gate on a
 * one worker pool reads the order the lanes were woken in. Include
 * workflow_util.h and lane_util.h first. */

#ifndef GEAS_TEST_LANE_WAIT_COURSE_H
#define GEAS_TEST_LANE_WAIT_COURSE_H

enum { S_ARM = 0, S_GO, S_STOP, P_ECHO, P_HOLD, W_NPLEDGES };

/* The steps of the lanes, in the course's global numbering */
enum {
    W_STEP_ARM = 1, W_AWAIT = 2, W_ECHO = 3, W_AWAIT2 = 4, W_SLEEP = 5, W_SELECT = 6,
    W_WITHIN = 7, W_HOLD = 8, W_EARLY = 9, W_FORK = 10
};

/* Slots: 0 the first await's payload, 1 its echo, 2 the second await's
 * payload, 3 the sleep's mark, 4 the select's arm, 5 its payload, 6 the
 * within's Option, 7 the hold's value */
#define W_NSLOTS 8
#define W_SLEEP_MS 100
#define W_SELECT_MS 50
#define W_WITHIN_MS 30

static GeasCourseLane g_lanes[4];
static atomic_int     g_nlanes;
static atomic_int     g_order[8];
static atomic_int     g_norder;
static atomic_int     g_runs[W_NPLEDGES];
static atomic_int     g_course_done;
static atomic_llong   g_slot_vals[W_NSLOTS];

static void order_reset(void) {
    for (int i = 0; i < W_NSLOTS; i++) atomic_store(&g_slot_vals[i], -1);
    atomic_store(&g_norder, 0);
    for (int i = 0; i < 8; i++) atomic_store(&g_order[i], -1);
    for (int i = 0; i < W_NPLEDGES; i++) atomic_store(&g_runs[i], 0);
    atomic_store(&g_course_done, 0);
}

static void order_note(int lane) {
    int at = atomic_fetch_add(&g_norder, 1);
    if (at < 8) atomic_store(&g_order[at], lane);
}

/* Records the Int a lane left in slot, -1 for any other value, so a gate
 * reads what the lanes wrote from the host */
static void slot_note(const GeasCourseFrame* f, uint32_t slot) {
    const GeasValue* v = &f->slots[slot];
    atomic_store(&g_slot_vals[slot], v->ty == GEAS_TY_INT ? (long long)v->as.i : -1);
}

UNUSED_OK static int64_t slot_int(uint32_t slot) {
    return slot < W_NSLOTS ? (int64_t)atomic_load(&g_slot_vals[slot]) : -1;
}

#define CHECKPOINT_AT(n)                                  \
    do {                                                  \
        f->step = (n);                                    \
        GeasStatus ck = geas_course_checkpoint(ctx, f);   \
        STOP_ON(ck);                                      \
    } while (0)

/* Steps 2 and 3: await go into slot 0, then echo it into slot 1 */
static uint32_t lane_await(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    switch (f->step) {
    case 0: break;
    case W_AWAIT: goto step_await;
    case W_ECHO: goto step_echo;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
    CHECKPOINT_AT(W_AWAIT);
step_await: {
        GeasStatus st = geas_course_await(ctx, f, S_GO, 0, 0, &ready, &f->slots[0]);
        STOP_ON(st);
    }
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    order_note(0);
    CHECKPOINT_AT(W_ECHO);
step_echo: {
        GeasValue a[1] = { f->slots[0] };
        GeasStatus st = geas_course_call(ctx, f, P_ECHO, a, 1, &f->slots[1]);
        STOP_ON(st);
    }
    if (!unwrap_ok(&f->slots[1])) return GEAS_COURSE_FIRED;
    slot_note(f, 1);
    return GEAS_COURSE_DONE;
}

/* Step 4: the same signal awaited again, into slot 2 */
static uint32_t lane_await2(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    if (f->step == 0) CHECKPOINT_AT(W_AWAIT2);
    if (f->step != W_AWAIT2) {
        f->status = GEAS_ERR_STATE;
        return GEAS_COURSE_STOPPED;
    }
    GeasStatus st = geas_course_await(ctx, f, S_GO, 0, 0, &ready, &f->slots[2]);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    order_note(1);
    slot_note(f, 2);
    return GEAS_COURSE_DONE;
}

/* Step 5: a sleep, then slot 3 marked */
static uint32_t lane_sleep(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    if (f->step == 0) CHECKPOINT_AT(W_SLEEP);
    GeasStatus st = geas_course_sleep(ctx, f, W_SLEEP_MS, &ready);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    order_note(2);
    f->slots[3] = int_val(1);
    slot_note(f, 3);
    return GEAS_COURSE_DONE;
}

/* Step 6: go, stop, or a timeout, the arm into slot 4 */
static uint32_t lane_select(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    uint32_t chosen = 0;
    if (f->step == 0) CHECKPOINT_AT(W_SELECT);
    GeasCourseArm arms[3] = { { 0, S_GO, 0 }, { 0, S_STOP, 0 }, { 1, 0, W_SELECT_MS } };
    GeasStatus st = geas_course_select(ctx, f, arms, 3, &ready, &chosen, &f->slots[5]);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    order_note(3);
    f->slots[4] = int_val(chosen);
    slot_note(f, 4);
    slot_note(f, 5);
    return GEAS_COURSE_DONE;
}

/* Step 7: go within a deadline, the Option into slot 6 */
static uint32_t lane_within(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    if (f->step == 0) CHECKPOINT_AT(W_WITHIN);
    GeasStatus st = geas_course_await(ctx, f, S_GO, 1, W_WITHIN_MS, &ready, &f->slots[6]);
    STOP_ON(st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    order_note(4);
    atomic_store(&g_slot_vals[6], f->slots[6].tag);
    return GEAS_COURSE_DONE;
}

/* Step 8: one call whose body the gate holds */
static uint32_t lane_hold(void* ctx, GeasCourseFrame* f) {
    if (f->step == 0) CHECKPOINT_AT(W_HOLD);
    GeasStatus st = geas_course_call(ctx, f, P_HOLD, NULL, 0, &f->slots[7]);
    STOP_ON(st);
    order_note(5);
    return unwrap_ok(&f->slots[7]) ? GEAS_COURSE_DONE : GEAS_COURSE_FIRED;
}

/* Step 9: SUSPENDED though its wait answered ready */
static uint32_t lane_early(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    GeasValue out;
    if (f->step == 0) CHECKPOINT_AT(W_EARLY);
    GeasStatus st = geas_course_await(ctx, f, S_GO, 0, 0, &ready, &out);
    STOP_ON(st);
    return GEAS_COURSE_SUSPENDED;
}

/* No steps of its own: a sleep at step 0, then SUSPENDED */
static uint32_t lane_stepless(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    GeasStatus st = geas_course_sleep(ctx, f, W_SLEEP_MS, &ready);
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static const GeasCourseLane L_AWAIT = { lane_await, W_AWAIT, W_ECHO };
static const GeasCourseLane L_AWAIT2 = { lane_await2, W_AWAIT2, W_AWAIT2 };
static const GeasCourseLane L_SLEEP = { lane_sleep, W_SLEEP, W_SLEEP };
static const GeasCourseLane L_SELECT = { lane_select, W_SELECT, W_SELECT };
static const GeasCourseLane L_WITHIN = { lane_within, W_WITHIN, W_WITHIN };
static const GeasCourseLane L_HOLD = { lane_hold, W_HOLD, W_HOLD };
static const GeasCourseLane L_EARLY = { lane_early, W_EARLY, W_EARLY };
static const GeasCourseLane L_STEPLESS = { lane_stepless, 0, 0 };

/* Up to four lanes, in the order given */
UNUSED_OK static void lanes_set(int n, const GeasCourseLane* a, const GeasCourseLane* b,
                                const GeasCourseLane* c, const GeasCourseLane* d) {
    const GeasCourseLane* all[4] = { a, b, c, d };
    for (int i = 0; i < n; i++) g_lanes[i] = *all[i];
    atomic_store(&g_nlanes, n);
}

static uint32_t wait_course(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 0;
    uint32_t fired = 0;
    switch (f->step) {
    case 0: break;
    case W_STEP_ARM: goto step_arm;
    case W_FORK: goto step_fork;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
    CHECKPOINT_AT(W_STEP_ARM);
step_arm: {
        GeasValue unit;
        GeasStatus st = geas_course_await(ctx, f, S_ARM, 0, 0, &ready, &unit);
        STOP_ON(st);
    }
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    CHECKPOINT_AT(W_FORK);
step_fork: {
        GeasStatus st = geas_course_fork(ctx, f, g_lanes, (size_t)atomic_load(&g_nlanes),
                                         &ready, &fired);
        STOP_ON(st);
    }
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_fetch_add(&g_course_done, 1);
    return GEAS_COURSE_DONE;
}

static GeasStatus body_echo(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (nargs != 1 || args[0].ty != GEAS_TY_INT) return GEAS_ERR_TYPE;
    atomic_fetch_add(&g_runs[P_ECHO], 1);
    return ok_int(ctx, args[0].as.i * 10, out);
}

/* The gate sets what the hold body does while it runs */
static void (*g_hold_hook)(void* ctx);

static GeasStatus body_hold(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_runs[P_HOLD], 1);
    if (g_hold_hook) g_hold_hook(ctx);
    return ok_int(ctx, 7, out);
}

static const GeasPledgeDesc wait_pledges[] = {
    { "arm", NULL, 0, NULL, -1 }, { "go", NULL, 1, NULL, -1 }, { "stop", NULL, 0, NULL, -1 },
    { "echo", NULL, 1, body_echo, -1 }, { "hold", NULL, 0, body_hold, -1 },
};
static const uint8_t wait_kinds[] = { GEAS_KIND_SIGNAL, GEAS_KIND_SIGNAL, GEAS_KIND_SIGNAL, 0, 0 };

/* A requirements block of none keeps a halted course from moving the state */
static const GeasContractDesc wait_desc = {
    .name = "LaneWaits", .version = 1, .shape_hash = 0x91, .has_reqs = 1,
    .npledges = W_NPLEDGES, .pledges = wait_pledges, .pledge_kinds = wait_kinds,
    .course_fn = wait_course, .course_nslots = W_NSLOTS, .course_hash = 0xf1,
};

/* Spins in real time until every lane of the fork rests or ended, 1 when
 * they did */
UNUSED_OK static int lanes_rest(GeasContract* c) {
    int n = atomic_load(&g_nlanes);
    for (int t = 0; t < LANE_WAIT_MS; t++) {
        int is_resting = 1;
        for (int i = 0; i < n; i++) {
            uint32_t state = lane_of(c, (uint32_t)i).state;
            if (state == GEAS_LANE_IDLE || state == GEAS_LANE_ENTERED || state == LANE_REFUSED)
                is_resting = 0;
        }
        if (is_resting) return 1;
        usleep(1000);
    }
    return 0;
}

UNUSED_OK static GeasStatus signal_go(GeasContract* c, int64_t v) {
    GeasValue arg = int_val(v);
    return geas_signal(c, "go", &arg, 1);
}

/* Signs one and hands it arm, so its fork opens */
UNUSED_OK static GeasContract* sign_forked(GeasRuntime* rt, const char* name) {
    GeasContract* c = lane_sign(rt, name);
    CHECK(c && geas_signal(c, "arm", NULL, 0) == GEAS_OK, "arm delivered");
    return c;
}

#endif /* GEAS_TEST_LANE_WAIT_COURSE_H */
