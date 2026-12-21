/* courselane.c: the lanes of a fork, the branches of a together block.
 *
 * A fork is one course step whose lanes run at once. Its first poll hands
 * every lane to the pool as its own node and the course suspends. A lane is
 * a resumable function of its own, emitted with its own switch over its own
 * frame, whose slots are the course's: the runtime hands each lane a frame
 * with its own step and the course's slots, so the course operations keep
 * their signatures and work inside a lane. The worker that ends the last
 * lane wakes the course, whose next poll of the step answers how the lanes
 * ended: the first lane in lane order that stopped gives the course its
 * status, otherwise the first that fired is named to the course, which ends
 * the way a fired ? ends it.
 *
 * Running at once. A lane's worker takes the instance lock once and calls
 * the lane function with it held, so lane code is serialized the way the
 * course function is. Around each pledge body the lock is given up through
 * the same release and retake a together call uses, so the bodies of
 * different lanes run at once; a pledge of a transactional subcontract keeps
 * the lock across its body. Every step a lane finishes is a checkpoint of
 * its own, so a park row carries each lane's step beside the fork's.
 *
 * Waiting. A lane awaits, sleeps, and selects on its own frame the way the
 * course does on its own, and when the wait answers it has to wait the lane
 * function answers SUSPENDED and the lane rests WAITING off the pool, its
 * deadline in its own frame. courselanewait.c puts it back on the pool when
 * a signal lands or lapses, when a tick finds its deadline due, and ends it
 * cancelled when the cut comes. The course stays suspended at the fork until
 * no lane is out and none waits, and only then is entered again.
 *
 * The cut. A break, a release, or the contract leaving the live states cuts
 * every lane: a lane meets it at its next operation, a queued lane checks it
 * before it touches a slot and never enters its function, and the remedy
 * pass and the reclaim wait until no lane is inside its function, the last
 * lane to end running them. So a lane never finds the heap gone under it.
 *
 * The drain barrier. A deadline is applied when no body is in flight, so
 * lanes whose bodies overlap could keep it from ever applying. Once a
 * deadline is due and bodies are in flight, a lane starts no new call until
 * the bodies in flight have returned, and the call's own tick applies it.
 *
 * Locks. Everything here is under the instance lock except the bodies. The
 * fork array and its published lane views are written under the course's
 * mu as well, so geas_course_lane_info reads them under mu alone, and each
 * publication carries the nearest deadline of the waiting lanes to the
 * course's own published block. */

#include "runtime_internal.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* The lane whose function runs on this thread, NULL elsewhere and while its
 * body runs with the lock released; t_lane_released holds it across that
 * body */
static __thread GeasLane* t_lane;
static __thread GeasLane* t_lane_released;

/* ---- where a lane runs ---- */

GeasLane* geas_rt_lane_of(GeasContract* c, GeasCourseFrame* f) {
    GeasLane* lane = t_lane;
    if (!lane || lane->node.c != c || f != &lane->frame) return NULL;
    return lane;
}

int geas_rt_lane_level_here(const GeasContract* c) {
    return t_lane && t_lane->node.c == c;
}

int geas_rt_lane_body_here(void) {
    return t_lane_released != NULL;
}

int geas_rt_lanes_busy(const GeasContract* c) {
    return c->course && c->course->fork_running > 0;
}

int geas_rt_lane_release(GeasContract* c) {
    GeasLane* lane = t_lane;
    if (!lane || lane->node.c != c || !lane->can_release) return 0;
    c->course->join_unlocked++;
    t_lane_released = lane;
    t_lane = NULL;
    geas_rt_unlock(c);
    return 1;
}

/* The body has returned. The last body in flight to come back wakes a lane
 * held at the drain barrier */
int geas_rt_lane_retake(GeasContract* c) {
    GeasLane* lane = t_lane_released;
    if (!lane) return 0;
    geas_rt_lock(c);
    t_lane_released = NULL;
    geas_rt_course_await_delivery(c);
    c->course->join_unlocked--;
    if (c->course->join_unlocked == 0) geas_rt_delivery_wake(c);
    t_lane = lane;
    return 1;
}

/* ---- publication ---- */

void geas_rt_lane_publish(GeasCourse* k, GeasLane* lane) {
    int64_t due = geas_rt_course_pub_due(k);
    pthread_mutex_lock(&k->mu);
    lane->pub.state = lane->state;
    lane->pub.step = lane->frame.step;
    lane->pub.status = lane->state == GEAS_LANE_STOPPED ? lane->frame.status : GEAS_OK;
    k->pub.wait_due_ms = due;
    pthread_mutex_unlock(&k->mu);
}

/* Puts a fork in place, or none, under mu so a reader never sees half */
static void fork_set(GeasCourse* k, GeasLane* lanes, uint32_t step, uint32_t n) {
    pthread_mutex_lock(&k->mu);
    k->fork = lanes;
    k->fork_step = step;
    k->fork_n = n;
    pthread_mutex_unlock(&k->mu);
}

void geas_rt_fork_clear(GeasCourse* k) {
    GeasLane* lanes = k->fork;
    fork_set(k, NULL, 0, 0);
    free(lanes);
    k->fork_inflight = 0;
    k->fork_running = 0;
    k->fork_restored = 0;
}

void geas_rt_fork_reclaimed(GeasCourse* k) {
    for (uint32_t i = 0; k->fork && i < k->fork_n; i++) {
        k->fork[i].frame.slots = NULL;
        k->fork[i].frame.nslots = 0;
    }
}

/* A lane with a step and nothing else, as the fork opens it or a row
 * brings it back, its wait fields as the row carries them */
static void lane_init(GeasLane* lane, const GeasLaneRow* row) {
    uint32_t state = row->state;
    uint32_t step = row->step;
    uint32_t status = row->status;
    lane->state = state;
    lane->frame.step = step;
    lane->frame.status = status;
    lane->frame.wait_due_ms = row->wait_due_ms;
    lane->frame.wait_step = row->wait_step;
    lane->pub.size = sizeof(GeasCourseLaneInfo);
    lane->pub.state = state;
    lane->pub.step = step;
    lane->pub.status = status;
}

GeasStatus geas_rt_fork_restore(GeasCourse* k, const GeasForkRow* row) {
    if (row->n == 0) return GEAS_OK;
    GeasLane* lanes = calloc(row->n, sizeof(GeasLane));
    if (!lanes) return GEAS_ERR_OOM;
    for (uint32_t i = 0; i < row->n; i++) lane_init(&lanes[i], &row->lanes[i]);
    fork_set(k, lanes, row->step, row->n);
    k->fork_restored = 1;
    return GEAS_OK;
}

/* ---- opening the fork ---- */

static GeasStatus check_lanes(const GeasCourseLane* lanes, size_t nlanes) {
    if (!lanes || nlanes == 0 || nlanes >= UINT32_MAX) return GEAS_ERR_TYPE;
    for (size_t i = 0; i < nlanes; i++) {
        if (!lanes[i].fn || lanes[i].first_step > lanes[i].last_step) return GEAS_ERR_TYPE;
    }
    return GEAS_OK;
}

/* Whether a lane still has to run: never entered, cut off before its end,
 * brought back by a row in the middle, or resting at a wait */
static int lane_owed(const GeasLane* lane) {
    return lane->state == GEAS_LANE_IDLE || lane->state == GEAS_LANE_ENTERED ||
           lane->state == GEAS_LANE_CANCELLED || lane->state == GEAS_LANE_WAITING;
}

/* Whether the fork in flight is the one polled now: same step, same lanes */
static int fork_matches(const GeasCourse* k, uint32_t step, const GeasCourseLane* lanes,
                        size_t n) {
    if (!k->fork || k->fork_step != step || k->fork_n != n) return 0;
    for (size_t i = 0; i < n; i++) {
        const GeasLane* lane = &k->fork[i];
        if (lane->fn != lanes[i].fn || lane->first_step != lanes[i].first_step ||
            lane->last_step != lanes[i].last_step) return 0;
    }
    return 1;
}

/* Lanes a park row brought back take the functions the poll names. A lane
 * still owed stands at 0, entered or not yet past its first checkpoint, or
 * inside its own steps */
static GeasStatus fork_adopt(GeasCourse* k, const GeasCourseLane* lanes, size_t n) {
    if (k->fork_n != n) return GEAS_ERR_TYPE;
    for (size_t i = 0; i < n; i++) {
        const GeasLane* lane = &k->fork[i];
        if (!lane_owed(lane)) continue;
        uint32_t step = lane->frame.step;
        if (step != 0 && (step < lanes[i].first_step || step > lanes[i].last_step))
            return GEAS_ERR_TYPE;
    }
    for (size_t i = 0; i < n; i++) {
        k->fork[i].fn = lanes[i].fn;
        k->fork[i].first_step = lanes[i].first_step;
        k->fork[i].last_step = lanes[i].last_step;
    }
    k->fork_restored = 0;
    return GEAS_OK;
}

static GeasStatus fork_new(GeasCourse* k, uint32_t step, const GeasCourseLane* lanes, size_t n) {
    GeasLane* fork = calloc(n, sizeof(GeasLane));
    if (!fork) return GEAS_ERR_OOM;
    static const GeasLaneRow idle = { 0 };
    for (size_t i = 0; i < n; i++) {
        fork[i].fn = lanes[i].fn;
        fork[i].first_step = lanes[i].first_step;
        fork[i].last_step = lanes[i].last_step;
        lane_init(&fork[i], &idle);
    }
    fork_set(k, fork, step, (uint32_t)n);
    return GEAS_OK;
}

/* A lane that entered keeps its step and its wait fields, so a deadline
 * fixed on its first poll is the one every later poll reads. A waiting lane
 * put back reads ENTERED from here on, on its way back into its function */
void geas_rt_lane_launch(GeasContract* c, GeasLane* lane) {
    GeasCourse* k = c->course;
    lane->node.c = c;
    lane->node.is_course = COURSE_NODE_LANE;
    lane->frame.slots = k->frame.slots;
    lane->frame.nslots = k->frame.nslots;
    if (lane->state == GEAS_LANE_IDLE) {
        lane->frame.step = 0;
        lane->frame.wait_due_ms = 0;
        lane->frame.wait_step = 0;
    }
    if (lane->state == GEAS_LANE_WAITING) lane->state = GEAS_LANE_ENTERED;
    lane->queued = 1;
    lane->rewake = 0;
    k->fork_inflight++;
    geas_rt_lane_publish(k, lane);
    geas_rt_pool_enqueue(c->rt, &lane->node);
}

/* Every owed lane not on the pool goes on it. A waiting lane goes only
 * when the fork was just taken back from a row, which re-arms its wait; in
 * flight a waiting lane moves on its wake alone */
static void fork_launch(GeasContract* c, int is_rearm) {
    GeasCourse* k = c->course;
    for (uint32_t i = 0; i < k->fork_n; i++) {
        GeasLane* lane = &k->fork[i];
        if (!lane_owed(lane) || lane->queued) continue;
        if (lane->state == GEAS_LANE_WAITING && !is_rearm) continue;
        geas_rt_lane_launch(c, lane);
    }
}

/* Takes the fork of this step in hand: the one in flight when it matches,
 * one a park row brought back once it adopts the lanes polled, a fresh one
 * otherwise. A fork in flight at another step with a lane still out is
 * GEAS_ERR_STATE */
static GeasStatus fork_open(GeasContract* c, uint32_t step, const GeasCourseLane* lanes,
                            size_t n) {
    GeasCourse* k = c->course;
    int is_rearm = k->fork && k->fork_restored && k->fork_step == step;
    if (is_rearm) {
        GeasStatus st = fork_adopt(k, lanes, n);
        if (st != GEAS_OK) return st;
    }
    if (k->fork && !fork_matches(k, step, lanes, n)) {
        if (k->fork_inflight > 0) return GEAS_ERR_STATE;
        geas_rt_fork_clear(k);
    }
    if (!k->fork) {
        GeasStatus st = fork_new(k, step, lanes, n);
        if (st != GEAS_OK) return st;
    }
    fork_launch(c, is_rearm);
    return GEAS_OK;
}

int geas_rt_fork_quiet(const GeasCourse* k) {
    if (k->fork_inflight > 0) return 0;
    for (uint32_t i = 0; i < k->fork_n; i++) {
        if (k->fork[i].state == GEAS_LANE_WAITING) return 0;
    }
    return 1;
}

/* Every lane ended and none is out */
static int fork_settled(const GeasCourse* k) {
    if (k->fork_inflight > 0) return 0;
    for (uint32_t i = 0; i < k->fork_n; i++) {
        if (lane_owed(&k->fork[i])) return 0;
    }
    return 1;
}

/* Hands the fork's end over: the first stopped lane's status, or the first
 * fired lane's index. A status the cut caused ends the course cancelled */
static GeasStatus fork_close(GeasContract* c, uint32_t* ready, uint32_t* fired) {
    GeasCourse* k = c->course;
    GeasStatus st = GEAS_OK;
    uint32_t first_fired = UINT32_MAX;
    for (uint32_t i = 0; i < k->fork_n && st == GEAS_OK; i++) {
        const GeasLane* lane = &k->fork[i];
        if (lane->state == GEAS_LANE_STOPPED) st = lane->frame.status;
        if (lane->state == GEAS_LANE_FIRED && first_fired == UINT32_MAX) first_fired = i;
    }
    geas_rt_fork_clear(k);
    geas_rt_autopark_mark(c);
    if (st != GEAS_OK) {
        if (geas_rt_course_cut(c)) k->refused = 1;
        return st;
    }
    *ready = GEAS_COURSE_READY;
    *fired = first_fired;
    return GEAS_OK;
}

GeasStatus geas_course_fork(void* ctx, GeasCourseFrame* f, const GeasCourseLane* lanes,
                            size_t nlanes, uint32_t* ready, uint32_t* fired) {
    if (!ctx || !f || !ready || !fired) return GEAS_ERR_TYPE;
    *ready = GEAS_COURSE_WAIT;
    *fired = UINT32_MAX;
    GeasContract* c = ctx;
    GeasCourse* k = geas_rt_course_main_of(c, f);
    if (!k) return GEAS_ERR_STATE;
    GeasStatus st = geas_rt_course_op_begin(c);
    if (st != GEAS_OK) return st;
    st = check_lanes(lanes, nlanes);
    if (st != GEAS_OK) return st;
    st = fork_open(c, f->step, lanes, nlanes);
    if (st != GEAS_OK) return st;
    if (!fork_settled(k)) return GEAS_OK;
    return fork_close(c, ready, fired);
}

/* ---- one lane on its worker ---- */

/* Whether a lane must not enter its function: the course was cut, it ended
 * cancelled, or the runtime shuts down. Under the instance lock */
static int lane_cut(GeasContract* c) {
    if (__atomic_load_n(&c->rt->shutting_down, __ATOMIC_ACQUIRE)) return 1;
    return geas_rt_course_cut(c) || c->course->state == GEAS_COURSE_CANCELLED;
}

/* What the lane function's answer makes of the lane. A lane that did not
 * reach its end while the cut stood was cut off and stays owed at its step;
 * SUSPENDED rests it at its wait when its last operation was a wait that
 * answered so, and any other answer stops it like a type fault */
static void lane_settle(GeasContract* c, GeasLane* lane, uint32_t answer) {
    if (answer == GEAS_COURSE_DONE) {
        lane->state = GEAS_LANE_DONE;
        lane->frame.status = GEAS_OK;
        return;
    }
    if (c->course->refused || geas_rt_course_cut(c)) {
        lane->state = GEAS_LANE_CANCELLED;
        lane->frame.status = GEAS_OK;
        return;
    }
    if (answer == GEAS_COURSE_FIRED) {
        lane->state = GEAS_LANE_FIRED;
        lane->frame.status = GEAS_OK;
        return;
    }
    if (answer == GEAS_COURSE_SUSPENDED && geas_rt_lane_may_wait(lane)) {
        geas_rt_lane_rest(lane);
        return;
    }
    if (answer != GEAS_COURSE_STOPPED || lane->frame.status == GEAS_OK)
        lane->frame.status = GEAS_ERR_TYPE;
    lane->state = GEAS_LANE_STOPPED;
}

static void lane_run(GeasContract* c, GeasLane* lane) {
    GeasCourse* k = c->course;
    lane->state = GEAS_LANE_ENTERED;
    lane->frame.status = GEAS_OK;
    geas_rt_lane_publish(k, lane);
    k->fork_running++;
    t_lane = lane;
    uint32_t answer = geas_rt_lane_enter(c, lane);
    t_lane = NULL;
    k->fork_running--;
    lane_settle(c, lane, answer);
}

void geas_rt_lane_task(GeasLane* lane) {
    GeasContract* c = lane->node.c;
    GeasCourse* k = c->course;
    geas_rt_lock(c);
    geas_rt_course_await_delivery(c);
    if (lane_cut(c)) lane->state = GEAS_LANE_CANCELLED;
    else lane_run(c, lane);
    lane->queued = 0;
    k->fork_inflight--;
    geas_rt_lane_publish(k, lane);
    geas_rt_autopark_mark(c);
    /* A pass or a reclaim held back while lanes ran goes ahead once no lane
     * is inside its function */
    if (k->fork_running == 0) geas_rt_remedy_drive(c);
    /* The course is entered again once no lane is out and none waits */
    if (geas_rt_fork_quiet(k)) geas_rt_course_wake(c);
    /* Nothing past this point touches the lane: the course may drop the
     * fork the moment the lock is free */
    geas_rt_unlock(c);
}

/* ---- the drain barrier ---- */

/* Holds the lane while a due deadline waits on bodies in flight. The lane
 * first lets the lock go once, so the events it recorded are delivered and
 * no body coming back waits on a reservation this lane keeps, then waits on
 * delivery_cv, which the last body to come back broadcasts. Under the
 * instance lock, held exactly once */
static void lane_drain(GeasContract* c) {
    GeasCourse* k = c->course;
    if (!c->flow.delivery_cv_ready || !geas_rt_may_await_delivery()) return;
    if (k->join_unlocked == 0 || !geas_rt_deadline_due(c)) return;
    geas_rt_unlock(c);
    geas_rt_lock(c);
    while (k->join_unlocked > 0 && !geas_rt_course_cut(c) && geas_rt_deadline_due(c))
        pthread_cond_wait(&c->flow.delivery_cv, &c->mu);
}

void geas_rt_lane_before_call(GeasContract* c, uint32_t pledge) {
    GeasLane* lane = t_lane;
    if (!lane || lane->node.c != c) return;
    lane->can_release = pledge < c->desc->npledges && !geas_rt_pledge_in_txn(c->desc, pledge);
    lane->waits = 0;
    lane_drain(c);
}

/* ---- the host surface ---- */

static int lane_info_fits(const GeasCourseLaneInfo* out) {
    return out->size >= offsetof(GeasCourseLaneInfo, state) + sizeof(out->state);
}

GeasStatus geas_course_lane_info(GeasContract* c, uint32_t lane, GeasCourseLaneInfo* out) {
    if (!c || !out || !lane_info_fits(out)) return GEAS_ERR_TYPE;
    GeasCourse* k = c->course;
    if (!k) return GEAS_ERR_STATE;
    GeasCourseLaneInfo view;
    GeasStatus st = GEAS_OK;
    pthread_mutex_lock(&k->mu);
    if (!k->fork) st = GEAS_ERR_STATE;
    else if (lane >= k->fork_n) st = GEAS_ERR_NAME;
    else view = k->fork[lane].pub;
    pthread_mutex_unlock(&k->mu);
    if (st != GEAS_OK) return st;
    uint32_t size = out->size;
    memcpy(out, &view, size < sizeof(view) ? size : sizeof(view));
    out->size = size;
    return GEAS_OK;
}
