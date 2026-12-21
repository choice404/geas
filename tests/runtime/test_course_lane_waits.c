/* test_course_lane_waits.c: lanes that wait, over handwritten course and
 * lane functions in the shape the compiler emits, on a fake clock. A lane
 * awaits a signal that lands before its poll and one that lands after it,
 * two lanes await the same signal and are woken in lane order, a sleep falls
 * due on a tick, a select takes its signal arm and its timeout arm, an await
 * with a within runs out, a lane runs a body while another rests, the host
 * reads the resting lanes and the nearest deadline, and a break, a cancel,
 * a lapse, and a release meet a fork whose lanes wait. A lane that answers
 * SUSPENDED with no wait behind it stops on GEAS_ERR_TYPE. The last round
 * runs many forks on many workers with signals and ticks from host threads
 * and checks only what holds whatever the interleaving */
#define TEST_NAME "test_course_lane_waits"
#include "workflow_util.h"
#include "lane_util.h"
#include "lane_wait_course.h"

static const GeasContractDesc lapse_desc = {
    .name = "LaneWaitsTerm", .version = 1, .shape_hash = 0x92, .has_reqs = 1,
    .term_ms = 500,
    .npledges = W_NPLEDGES, .pledges = wait_pledges, .pledge_kinds = wait_kinds,
    .course_fn = wait_course, .course_nslots = W_NSLOTS, .course_hash = 0xf2,
};

static GeasRuntime* waits_runtime(uint32_t workers) {
    GeasRuntime* rt = lane_runtime(workers);
    CHECK(rt && geas_register_contract(rt, &wait_desc) == GEAS_OK &&
          geas_register_contract(rt, &lapse_desc) == GEAS_OK, "the contracts register");
    return rt;
}

/* ---- awaits ---- */

/* go lands after both lanes rest: each is woken, lane 0 first */
static void test_await_late(void) {
    order_reset();
    clock_set(1000);
    lanes_set(2, &L_AWAIT, &L_AWAIT2, NULL, NULL);
    GeasRuntime* rt = waits_runtime(1);
    if (!rt) return;
    GeasContract* c = sign_forked(rt, "LaneWaits");
    CHECK(lanes_rest(c), "both lanes rest");
    GeasCourseLaneInfo a = lane_of(c, 0);
    GeasCourseLaneInfo b = lane_of(c, 1);
    CHECK(a.state == GEAS_LANE_WAITING && a.step == W_AWAIT, "lane 0 reads waiting at its await");
    CHECK(b.state == GEAS_LANE_WAITING && b.step == W_AWAIT2, "lane 1 reads waiting at its await");
    /* The lanes rest a moment ahead of the course function's own return */
    CHECK(settle(c) == GEAS_COURSE_WAITING, "the course settles");
    GeasCourseInfo info = info_of(c);
    CHECK(info.state == GEAS_COURSE_WAITING && info.step == W_FORK, "the course waits at the fork");
    CHECK(info.wait_due_ms == 0, "no lane keeps a deadline");
    CHECK(atomic_load(&g_runs[P_ECHO]) == 0, "nothing past the await ran");
    CHECK(signal_go(c, 5) == GEAS_OK, "go delivered");
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the fork runs to its end");
    CHECK(atomic_load(&g_order[0]) == 0 && atomic_load(&g_order[1]) == 1,
          "the lanes are woken in lane order");
    CHECK(slot_int(1) == 50 && slot_int(2) == 5, "both lanes saw the payload");
    CHECK(atomic_load(&g_runs[P_ECHO]) == 1, "the echo ran once");
    geas_runtime_shutdown(rt);
}

/* go lands before the fork opens: neither lane waits */
static void test_await_early(void) {
    order_reset();
    clock_set(1000);
    lanes_set(2, &L_AWAIT, &L_AWAIT2, NULL, NULL);
    GeasRuntime* rt = waits_runtime(1);
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "LaneWaits");
    CHECK(c && signal_go(c, 3) == GEAS_OK, "go delivered first");
    CHECK(c && geas_signal(c, "arm", NULL, 0) == GEAS_OK, "then arm");
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the fork runs through");
    CHECK(slot_int(1) == 30 && slot_int(2) == 3, "both lanes read the latched payload");
    geas_runtime_shutdown(rt);
}

/* ---- deadlines ---- */

/* The sleep's deadline is the lane's, shown to the host, and falls due on a
 * tick and not a millisecond before */
static void test_sleep_tick(void) {
    order_reset();
    clock_set(1000);
    lanes_set(2, &L_SLEEP, &L_SELECT, NULL, NULL);
    GeasRuntime* rt = waits_runtime(1);
    if (!rt) return;
    GeasContract* c = sign_forked(rt, "LaneWaits");
    CHECK(lanes_rest(c), "both lanes rest");
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(geas_course_wait(c, LANE_WAIT_MS, &info) == GEAS_OK &&
          info.state == GEAS_COURSE_WAITING, "the host wait reads the fork waiting");
    CHECK(info.wait_due_ms == 1000 + W_SELECT_MS, "with the nearest lane deadline");
    clock_set(1000 + W_SELECT_MS - 1);
    geas_instance_tick(c);
    CHECK(lanes_rest(c) && lane_of(c, 1).state == GEAS_LANE_WAITING, "the select still waits");
    clock_set(1000 + W_SELECT_MS);
    geas_instance_tick(c);
    CHECK(lanes_rest(c) && lane_of(c, 1).state == GEAS_LANE_DONE, "the select's timeout arm fires");
    CHECK(slot_int(4) == 2, "arm 2, the timeout");
    CHECK(info_of(c).wait_due_ms == 1000 + W_SLEEP_MS, "the sleep's deadline is shown next");
    clock_set(1000 + W_SLEEP_MS - 1);
    geas_instance_tick(c);
    CHECK(lanes_rest(c) && lane_of(c, 0).state == GEAS_LANE_WAITING, "the sleep still waits");
    clock_set(1000 + W_SLEEP_MS);
    geas_instance_tick(c);
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the sleep falls due and the fork ends");
    CHECK(slot_int(3) == 1, "the sleep lane ran past its wait");
    geas_runtime_shutdown(rt);
}

/* The select's signal arm, and an await within that runs out to None */
static void test_select_signal(void) {
    order_reset();
    clock_set(1000);
    lanes_set(2, &L_SELECT, &L_WITHIN, NULL, NULL);
    GeasRuntime* rt = waits_runtime(1);
    if (!rt) return;
    GeasContract* c = sign_forked(rt, "LaneWaits");
    CHECK(lanes_rest(c), "both lanes rest");
    clock_set(1000 + W_WITHIN_MS);
    geas_instance_tick(c);
    CHECK(lanes_rest(c) && lane_of(c, 1).state == GEAS_LANE_DONE, "the within runs out");
    CHECK(slot_int(6) == 0, "to None");
    CHECK(geas_signal(c, "stop", NULL, 0) == GEAS_OK, "stop delivered");
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the select takes its signal arm");
    CHECK(slot_int(4) == 1, "arm 1, stop");
    GeasCourseInfo info = info_of(c);
    CHECK(info.wait_due_ms == 0, "no deadline is left");
    geas_runtime_shutdown(rt);
}

/* ---- a lane runs while another waits ---- */

static atomic_int g_seen_state;
static atomic_int g_seen_step;

/* Runs with the lock released, so lane 0 reaches its wait meanwhile */
static void hold_reads_lane0(void* ctx) {
    GeasCourseLaneInfo lane = lane_of(ctx, 0);
    for (int i = 0; i < LANE_WAIT_MS && lane.state != GEAS_LANE_WAITING; i++) {
        usleep(1000);
        lane = lane_of(ctx, 0);
    }
    atomic_store(&g_seen_state, (int)lane.state);
    atomic_store(&g_seen_step, (int)lane.step);
}

static void test_body_beside_wait(void) {
    order_reset();
    clock_set(1000);
    atomic_store(&g_seen_state, -1);
    g_hold_hook = hold_reads_lane0;
    lanes_set(2, &L_AWAIT, &L_HOLD, NULL, NULL);
    GeasRuntime* rt = waits_runtime(2);
    if (!rt) return;
    GeasContract* c = sign_forked(rt, "LaneWaits");
    CHECK(lanes_rest(c), "lane 0 rests and lane 1 ends");
    CHECK(lane_of(c, 1).state == GEAS_LANE_DONE, "the hold lane ran its body to its end");
    CHECK(atomic_load(&g_seen_state) == GEAS_LANE_WAITING &&
          atomic_load(&g_seen_step) == W_AWAIT, "its body read lane 0 waiting");
    CHECK(settle(c) == GEAS_COURSE_WAITING, "the course stays at the fork");
    CHECK(signal_go(c, 2) == GEAS_OK, "go delivered");
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, "the fork ends");
    g_hold_hook = NULL;
    geas_runtime_shutdown(rt);
}

/* ---- the cut ---- */

/* Signs a fork of an await and a sleep and waits until both rest */
static GeasContract* resting_pair(GeasRuntime* rt, const char* name) {
    order_reset();
    lanes_set(2, &L_AWAIT, &L_SLEEP, NULL, NULL);
    GeasContract* c = sign_forked(rt, name);
    CHECK(c && lanes_rest(c), "both lanes rest");
    return c;
}

static void check_cut(GeasContract* c, const char* what) {
    CHECK(settle_end(c) == GEAS_COURSE_CANCELLED, what);
    CHECK(lane_of(c, 0).state == GEAS_LANE_CANCELLED &&
          lane_of(c, 1).state == GEAS_LANE_CANCELLED, "every waiting lane ends cancelled");
    CHECK(atomic_load(&g_runs[P_ECHO]) == 0, "no lane ran past its wait");
}

static void test_cuts(void) {
    clock_set(1000);
    GeasRuntime* rt = waits_runtime(1);
    if (!rt) return;
    GeasContract* c = resting_pair(rt, "LaneWaits");
    CHECK(geas_contract_break(c) == GEAS_OK, "a break while the lanes wait");
    check_cut(c, "a break cancels the course");

    c = resting_pair(rt, "LaneWaits");
    CHECK(geas_contract_request_cancel(c) == GEAS_OK, "a cancel request");
    CHECK(settle(c) == GEAS_COURSE_WAITING, "a request alone moves no waiting lane");
    CHECK(signal_go(c, 1) == GEAS_OK, "go wakes the lanes into the cut");
    CHECK(settle_end(c) == GEAS_COURSE_CANCELLED, "a cancel request cancels the course");
    CHECK(lane_of(c, 0).state == GEAS_LANE_CANCELLED, "the woken lane met the cut");
    CHECK(atomic_load(&g_runs[P_ECHO]) == 0, "and ran nothing past its wait");

    clock_set(1000);
    c = resting_pair(rt, "LaneWaitsTerm");
    clock_set(1600);
    geas_instance_tick(c);
    CHECK(geas_contract_state(c) == GEAS_BROKEN || geas_contract_state(c) == GEAS_REMEDYING,
          "the term lapses");
    check_cut(c, "a lapse cancels the course");
    geas_runtime_shutdown(rt);
}

/* A release goes ahead at once while lanes only wait; the park after it is
 * refused and the handle frees */
static void test_release(void) {
    char dir[] = "/tmp/geas_lane_waits_XXXXXX";
    if (!mkdtemp(dir)) return;
    char dsn[300];
    snprintf(dsn, sizeof(dsn), "%s/park.db", dir);
    clock_set(1000);
    GeasRuntime* rt = waits_runtime(1);
    if (!rt) return;
    GeasContract* c = resting_pair(rt, "LaneWaits");
    CHECK(geas_contract_release(c) == GEAS_OK, "a release while the lanes wait");
    CHECK(geas_instance_park(c, dsn, "after") == GEAS_ERR_STATE, "a park after it is refused");
    CHECK(signal_go(c, 1) == GEAS_ERR_STATE, "and so is a signal");
    CHECK(geas_contract_free(c) == GEAS_OK, "the handle frees");
    geas_runtime_shutdown(rt);
    unlink(dsn);
    rmdir(dir);
}

/* ---- answers a lane must not give ---- */

static void test_bad_suspend(void) {
    clock_set(1000);
    GeasRuntime* rt = waits_runtime(1);
    if (!rt) return;
    order_reset();
    lanes_set(1, &L_EARLY, NULL, NULL, NULL);
    GeasContract* c = lane_sign(rt, "LaneWaits");
    CHECK(c && signal_go(c, 1) == GEAS_OK && geas_signal(c, "arm", NULL, 0) == GEAS_OK,
          "go then arm");
    CHECK(settle_end(c) == GEAS_COURSE_HALTED, "SUSPENDED after a ready wait halts");
    CHECK(info_of(c).status == GEAS_ERR_TYPE, "on GEAS_ERR_TYPE");

    order_reset();
    lanes_set(1, &L_STEPLESS, NULL, NULL, NULL);
    c = sign_forked(rt, "LaneWaits");
    CHECK(settle_end(c) == GEAS_COURSE_HALTED, "a wait outside the lane's steps halts");
    CHECK(info_of(c).status == GEAS_ERR_TYPE, "on GEAS_ERR_TYPE");
    geas_runtime_shutdown(rt);
}

/* ---- many forks at once ---- */

#define STRESS_INSTANCES 12
#define STRESS_ROUNDS 3

typedef struct StressArgs {
    GeasContract** cs;
    int            which;
} StressArgs;

/* One host thread delivers go everywhere, the other moves the clock and
 * ticks, both at once */
static void* stress_signals(void* arg) {
    StressArgs* a = arg;
    for (int i = 0; i < STRESS_INSTANCES; i++) {
        if (a->which == 0) (void)signal_go(a->cs[i], i);
        else geas_instance_tick(a->cs[i]);
        if (a->which == 1 && i == STRESS_INSTANCES / 2) clock_advance(W_SLEEP_MS);
    }
    return NULL;
}

/* A lane may reach its sleep only after the host threads moved the clock,
 * so the clock keeps moving a sleep's length at a time, every instance
 * ticked each time, until every fork ended or real time runs out */
static int stress_drive(GeasContract** cs) {
    int finished = 0;
    for (int t = 0; t < LANE_WAIT_MS && finished < STRESS_INSTANCES; t++) {
        clock_advance(W_SLEEP_MS);
        finished = 0;
        for (int i = 0; i < STRESS_INSTANCES; i++) {
            geas_instance_tick(cs[i]);
            GeasCourseInfo info = { .size = sizeof(info) };
            geas_course_wait(cs[i], 0, &info);
            finished += info.state == GEAS_COURSE_FINISHED;
        }
        if (finished < STRESS_INSTANCES) usleep(1000);
    }
    return finished;
}

static void stress_round(void) {
    order_reset();
    clock_set(1000);
    lanes_set(4, &L_AWAIT, &L_AWAIT2, &L_SLEEP, &L_HOLD);
    GeasRuntime* rt = waits_runtime(8);
    if (!rt) return;
    GeasContract* cs[STRESS_INSTANCES];
    for (int i = 0; i < STRESS_INSTANCES; i++) cs[i] = sign_forked(rt, "LaneWaits");
    pthread_t th[2];
    StressArgs args[2] = { { cs, 0 }, { cs, 1 } };
    for (int t = 0; t < 2; t++) pthread_create(&th[t], NULL, stress_signals, &args[t]);
    for (int t = 0; t < 2; t++) pthread_join(th[t], NULL);
    int finished = stress_drive(cs);
    CHECK(finished == STRESS_INSTANCES, "every fork finishes");
    CHECK(atomic_load(&g_course_done) == STRESS_INSTANCES, "each course once past its fork");
    CHECK(atomic_load(&g_runs[P_ECHO]) == STRESS_INSTANCES, "every echo ran once");
    CHECK(atomic_load(&g_runs[P_HOLD]) == STRESS_INSTANCES, "every hold ran once");
    geas_runtime_shutdown(rt);
}

static void test_stress(void) {
    for (int round = 0; round < STRESS_ROUNDS; round++) stress_round();
}

int main(void) {
    test_await_late();
    test_await_early();
    test_sleep_tick();
    test_select_signal();
    test_body_beside_wait();
    test_cuts();
    test_release();
    test_bad_suspend();
    test_stress();
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d check(s) failed\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
