/* stress_lanes: the fork stress_course's course polls at step 2, three
 * lanes in the shape the compiler emits: the first sleeps 2 and then calls
 * p6, which retries and has a within, at step 3, then calls p8 at step 4,
 * firing on an Err; the second selects between the signal and a timeout of
 * 3 and then calls p7, a pledge of the transactional subcontract, at step
 * 5; the third reads the clock and ends. On several workers the lanes'
 * bodies run at once and the first two rest at their waits off the pool
 * while host threads signal, tick, park, claim, release, and break, so the
 * wakes, the cut, the drain barrier, and the release and reclaim the last
 * lane carries all meet the lanes mid flight and at rest. Every lane
 * function counts itself in and out, and every read of a lane is held to
 * the lane's rules */
#include "stress_lanes.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static atomic_int g_inside;
static atomic_int g_entered;
static atomic_int g_fired;
static atomic_int g_stopped;
static atomic_int g_rests;
static atomic_int g_seen_waiting;
static atomic_int g_forks;
static atomic_int g_reads;
static atomic_int g_next_arg;

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

static uint32_t stopped(GeasCourseFrame* f, GeasStatus st) {
    atomic_fetch_add(&g_stopped, 1);
    f->status = st;
    return GEAS_COURSE_STOPPED;
}

/* One call into slot; 0 to go on, or the lane's answer */
static uint32_t lane_call(void* ctx, GeasCourseFrame* f, uint32_t pledge, uint32_t slot) {
    GeasValue arg = int_val(1 + atomic_fetch_add(&g_next_arg, 1) % 19);
    GeasStatus st = geas_course_call(ctx, f, pledge, &arg, 1, &f->slots[slot]);
    if (st != GEAS_OK) return stopped(f, st);
    if (f->slots[slot].ty == GEAS_TY_RESULT && f->slots[slot].tag == 1) {
        atomic_fetch_add(&g_fired, 1);
        return GEAS_COURSE_FIRED;
    }
    return 0;
}

/* Counts the lane in and holds its frame to its own steps and the course's
 * slots */
static void lane_in(GeasCourseFrame* f, uint32_t first, uint32_t last) {
    atomic_fetch_add(&g_inside, 1);
    atomic_fetch_add(&g_entered, 1);
    SL_CHECK(f->slots != NULL && f->nslots > 0, "a lane's frame holds the course's slots");
    SL_CHECK(f->step == 0 || (f->step >= first && f->step <= last), "a lane enters at 0 or a step of its own");
}

static uint32_t lane_out(uint32_t answer) {
    atomic_fetch_sub(&g_inside, 1);
    return answer;
}

/* A wait's answer: 0 to go on, else what the lane answers, SUSPENDED while
 * the wait has to wait */
static uint32_t wait_answer(GeasCourseFrame* f, GeasStatus st, uint32_t ready) {
    if (st != GEAS_OK) return stopped(f, st);
    if (ready == GEAS_COURSE_READY) return 0;
    SL_CHECK(f->wait_step == 0 || f->wait_step == f->step, "a lane's wait names its own step");
    atomic_fetch_add(&g_rests, 1);
    return GEAS_COURSE_SUSPENDED;
}

static uint32_t lane_sleep(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = GEAS_COURSE_WAIT;
    GeasStatus st = geas_course_sleep(ctx, f, 2, &ready);
    return wait_answer(f, st, ready);
}

static uint32_t lane_select(void* ctx, GeasCourseFrame* f) {
    GeasCourseArm arms[2] = { { 0, SIG, 0 }, { 1, 0, 3 } };
    uint32_t ready = GEAS_COURSE_WAIT;
    uint32_t chosen = 9;
    GeasValue payload = { 0 };
    GeasStatus st = geas_course_select(ctx, f, arms, 2, &ready, &chosen, &payload);
    uint32_t end = wait_answer(f, st, ready);
    if (end == 0) SL_CHECK(chosen < 2, "a select names one of its arms");
    return end;
}

static uint32_t lane_0_run(void* ctx, GeasCourseFrame* f) {
    uint32_t end = 0;
    switch (f->step) {
    case 0: break;
    case 3: goto step_3;
    case 4: goto step_4;
    default: return stopped(f, GEAS_ERR_STATE);
    }
    f->step = 3;
    if ((end = geas_course_checkpoint(ctx, f)) != GEAS_OK) return stopped(f, (GeasStatus)end);
step_3:
    if ((end = lane_sleep(ctx, f)) != 0) return end;
    if ((end = lane_call(ctx, f, P6, 8)) != 0) return end;
    f->step = 4;
    if ((end = geas_course_checkpoint(ctx, f)) != GEAS_OK) return stopped(f, (GeasStatus)end);
step_4:
    if ((end = lane_call(ctx, f, P8, 9)) != 0) return end;
    return GEAS_COURSE_DONE;
}

static uint32_t lane_0(void* ctx, GeasCourseFrame* f) {
    lane_in(f, 3, 4);
    return lane_out(lane_0_run(ctx, f));
}

static uint32_t lane_1(void* ctx, GeasCourseFrame* f) {
    lane_in(f, 5, 5);
    uint32_t end = 0;
    if (f->step != 0 && f->step != 5) return lane_out(stopped(f, GEAS_ERR_STATE));
    if (f->step == 0) {
        f->step = 5;
        GeasStatus st = geas_course_checkpoint(ctx, f);
        if (st != GEAS_OK) return lane_out(stopped(f, st));
    }
    if ((end = lane_select(ctx, f)) != 0) return lane_out(end);
    if ((end = lane_call(ctx, f, P7, 10)) != 0) return lane_out(end);
    return lane_out(GEAS_COURSE_DONE);
}

static uint32_t lane_2(void* ctx, GeasCourseFrame* f) {
    lane_in(f, 0, 0);
    f->slots[11] = int_val(geas_course_now(ctx));
    return lane_out(GEAS_COURSE_DONE);
}

static const GeasCourseLane k_lanes[] = { { lane_0, 3, 4 }, { lane_1, 5, 5 }, { lane_2, 0, 0 } };

uint32_t sl_fork(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = GEAS_COURSE_WAIT;
    uint32_t fired = UINT32_MAX;
    GeasStatus st = geas_course_fork(ctx, f, k_lanes, 3, &ready, &fired);
    if (st != GEAS_OK) {
        f->status = st;
        return GEAS_COURSE_STOPPED;
    }
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    atomic_fetch_add(&g_forks, 1);
    SL_CHECK(fired == UINT32_MAX || fired < 3, "a fired lane is one of the fork's");
    return fired == UINT32_MAX ? 0 : GEAS_COURSE_DONE;
}

/* ---- the reads ---- */

static int is_lane_step(uint32_t lane, uint32_t step) {
    if (step == 0) return 1;
    if (lane == 0) return step == 3 || step == 4;
    return lane == 1 && step == 5;
}

void sl_read_lanes(GeasContract* c) {
    atomic_fetch_add(&g_reads, 1);
    for (uint32_t j = 0; j <= 3; j++) {
        GeasCourseLaneInfo info = { .size = sizeof(info) };
        GeasStatus st = geas_course_lane_info(c, j, &info);
        SL_CHECK(st == GEAS_OK || st == GEAS_ERR_STATE || st == GEAS_ERR_NAME, "a lane read answers OK, STATE, or NAME");
        if (st != GEAS_OK) return;
        SL_CHECK(j < 3, "a fork has its three lanes and no more");
        SL_CHECK(info.size == sizeof(info), "a lane read keeps the size");
        SL_CHECK(info.state <= GEAS_LANE_WAITING, "a lane state");
        SL_CHECK((info.status != GEAS_OK) == (info.state == GEAS_LANE_STOPPED), "a status on a stopped lane and only there");
        SL_CHECK(is_lane_step(j, info.step), "a lane stands at a step of its own");
        if (info.state != GEAS_LANE_WAITING) continue;
        atomic_fetch_add(&g_seen_waiting, 1);
        SL_CHECK(j < 2 && info.step != 0, "a waiting lane rests at a wait of its own");
    }
}

void sl_check_settled(GeasContract* c, int is_claimed) {
    SL_CHECK(atomic_load(&g_inside) == 0, "no lane is inside its function once the pool drained");
    sl_read_lanes(c);
    for (uint32_t j = 0; !is_claimed && j < 3; j++) {
        GeasCourseLaneInfo info = { .size = sizeof(info) };
        if (geas_course_lane_info(c, j, &info) != GEAS_OK) return;
        SL_CHECK(info.state != GEAS_LANE_IDLE && info.state != GEAS_LANE_ENTERED, "every lane launched has ended");
    }
    for (uint32_t j = 0; j < 3; j++) {
        GeasCourseLaneInfo info = { .size = sizeof(info) };
        if (geas_course_lane_info(c, j, &info) != GEAS_OK) return;
        SL_CHECK(info.state != GEAS_LANE_WAITING, "the closing break leaves no lane waiting");
    }
}

void sl_print(void) {
    printf("[stress_course] lanes: %d forks joined, %d lane entries, %d fired, %d stopped, %d lane reads,"
           " %d rests at a wait, %d reads of a lane waiting\n",
           atomic_load(&g_forks), atomic_load(&g_entered), atomic_load(&g_fired),
           atomic_load(&g_stopped), atomic_load(&g_reads), atomic_load(&g_rests),
           atomic_load(&g_seen_waiting));
}
