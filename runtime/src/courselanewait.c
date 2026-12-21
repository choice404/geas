/* courselanewait.c: the lanes of a fork that wait.
 *
 * A lane awaits a signal, sleeps, or selects on its own frame, through the
 * very operations the course function polls, and when the operation answers
 * GEAS_COURSE_WAIT the lane function answers SUSPENDED. The lane then rests
 * WAITING: it leaves the pool and holds no worker, its step and its wait
 * fields stay in its own frame, and wait_step names its step even for a
 * wait with no deadline, so a park row tells a resting lane by its fields.
 * A SUSPENDED that no such wait came right before, or one at a step outside
 * the lane's own, stops the lane on GEAS_ERR_TYPE.
 *
 * Wakes. A signal's first delivery or its lapse puts every waiting lane of
 * the fork back on the pool in lane order, each to poll its wait again; a
 * tick puts back a waiting lane whose deadline is due, beside the course's
 * own deadline check; a break, a release, or the contract leaving the live
 * states ends every waiting lane cancelled where it stands. A reason to poll
 * again that arrives while a lane is on the pool or inside its function is
 * kept on the lane and honored before it rests, the way the course keeps
 * one. The course itself stays suspended at the fork while any lane is out
 * or waiting, so a wake meant for the lanes never enters the course.
 *
 * Everything here runs under the instance lock. */

#include "runtime_internal.h"

/* Whether a waiting lane's deadline is due. Under the instance lock */
static int lane_due(GeasContract* c, const GeasLane* lane) {
    int64_t due = lane->frame.wait_due_ms;
    return due != 0 && geas_rt_now(c->rt) >= due;
}

void geas_rt_lane_note_wait(GeasContract* c, GeasCourseFrame* f, int is_waiting) {
    GeasLane* lane = geas_rt_lane_of(c, f);
    if (lane) lane->waits = (uint8_t)is_waiting;
}

int geas_rt_lane_may_wait(const GeasLane* lane) {
    uint32_t step = lane->frame.step;
    if (!lane->waits || step == 0) return 0;
    return step >= lane->first_step && step <= lane->last_step;
}

/* A wait with no deadline still names its step, and a deadline some other
 * step left is no deadline of this wait */
void geas_rt_lane_rest(GeasLane* lane) {
    GeasCourseFrame* f = &lane->frame;
    if (f->wait_step != f->step) {
        f->wait_step = f->step;
        f->wait_due_ms = 0;
    }
    f->status = GEAS_OK;
    lane->state = GEAS_LANE_WAITING;
}

/* Calls the lane function until it ends, or rests with no wake and no due
 * deadline behind it. A deadline that was past when the entry began and is
 * still there untouched belongs to no wait the lane stands at, a row brought
 * back with a stray one for instance, and is dropped rather than entering
 * the lane again for it, the rule the course keeps */
uint32_t geas_rt_lane_enter(GeasContract* c, GeasLane* lane) {
    for (;;) {
        lane->rewake = 0;
        lane->waits = 0;
        int64_t carried = lane->frame.wait_due_ms;
        int was_due = lane_due(c, lane);
        uint32_t answer = lane->fn(c, &lane->frame);
        if (answer != GEAS_COURSE_SUSPENDED || !lane->waits) return answer;
        if (c->course->refused || geas_rt_course_cut(c)) return answer;
        if (!lane->rewake && !lane_due(c, lane)) return answer;
        if (!lane->rewake && was_due && lane->frame.wait_due_ms == carried) {
            lane->frame.wait_due_ms = 0;
            return answer;
        }
    }
}

/* The fork whose lanes a wake may move: one in flight whose lanes the
 * course's poll has named. A fork a park row brought back waits for that
 * poll, which re-arms its waiting lanes */
static GeasLane* fork_live(GeasCourse* k) {
    if (!k->fork || k->fork_restored) return NULL;
    return k->fork;
}

int geas_rt_fork_wake(GeasContract* c) {
    GeasCourse* k = c->course;
    if (!fork_live(k)) return 0;
    for (uint32_t i = 0; i < k->fork_n; i++) {
        GeasLane* lane = &k->fork[i];
        if (lane->queued) lane->rewake = 1;
        else if (lane->state == GEAS_LANE_WAITING) geas_rt_lane_launch(c, lane);
    }
    return !geas_rt_fork_quiet(k);
}

void geas_rt_fork_tick(GeasContract* c) {
    GeasCourse* k = c->course;
    if (!fork_live(k)) return;
    for (uint32_t i = 0; i < k->fork_n; i++) {
        GeasLane* lane = &k->fork[i];
        if (lane->state != GEAS_LANE_WAITING || lane->queued) continue;
        if (lane_due(c, lane)) geas_rt_lane_launch(c, lane);
    }
}

/* A cut lane keeps its step and its wait fields, owed where it stood */
void geas_rt_fork_cut(GeasContract* c) {
    GeasCourse* k = c->course;
    for (uint32_t i = 0; i < k->fork_n; i++) {
        GeasLane* lane = &k->fork[i];
        if (lane->state != GEAS_LANE_WAITING || lane->queued) continue;
        lane->state = GEAS_LANE_CANCELLED;
        geas_rt_lane_publish(k, lane);
    }
}

int64_t geas_rt_course_pub_due(const GeasCourse* k) {
    int64_t nearest = k->frame.wait_due_ms;
    for (uint32_t i = 0; k->fork && i < k->fork_n; i++) {
        const GeasLane* lane = &k->fork[i];
        int64_t due = lane->frame.wait_due_ms;
        if (lane->state != GEAS_LANE_WAITING || due == 0) continue;
        if (nearest == 0 || due < nearest) nearest = due;
    }
    return nearest;
}
