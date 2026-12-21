// The lanes of a fork, the branches of a together block, the C runtime's
// courselane.c.
//
// A fork is one course step whose lanes run at once. Its first poll hands
// every lane to the pool as its own node and the course suspends. A lane is
// a resumable function of its own, emitted with its own switch over its own
// frame, whose slots are the course's, so the course operations keep their
// signatures and work inside a lane. The worker that ends the last lane
// wakes the course, whose next poll of the step answers how the lanes
// ended: the first lane in lane order that stopped gives the course its
// status, otherwise the first that fired is named to the course, which ends
// the way a fired ? ends it.
//
// Running at once. A lane's worker takes the instance lock once and calls
// the lane function with it held, so lane code is serialized the way the
// course function is. Around each pledge body the lock is given up through
// the same release and retake a together call uses, so the bodies of
// different lanes run at once; a pledge of a transactional subcontract keeps
// the lock across its body. Every step a lane finishes is a checkpoint of
// its own, so a park row carries each lane's step beside the fork's.
//
// Waiting. A lane awaits, sleeps, and selects on its own frame the way the
// course does on its own, and when the wait answers it has to wait the lane
// function answers SUSPENDED and the lane rests WAITING off the pool, its
// deadline in its own frame. courselanewait.cpp puts it back on the pool
// when a signal lands or lapses, when a tick finds its deadline due, and
// ends it cancelled when the cut comes. The course stays suspended at the
// fork until no lane is out and none waits, and only then is entered again.
//
// The cut. A break, a release, or the contract leaving the live states cuts
// every lane: a lane meets it at its next operation, a queued lane checks it
// before it touches a slot and never enters its function, and the remedy
// pass and the reclaim wait until no lane is inside its function, the last
// lane to end running them.
//
// The drain barrier. Once a deadline is due and bodies are in flight, a
// lane starts no new call until the bodies in flight have returned, and the
// call's own tick applies it, so overlapping lanes never starve a deadline.
//
// Locks. Everything here is under the instance lock except the bodies. The
// fork array and its published lane views are written under the course's
// mu as well, so geas_course_lane_info reads them under mu alone, and each
// publication carries the nearest deadline of the waiting lanes to the
// course's own published block
#include "courselane.hpp"

#include <cstdlib>
#include <cstring>

#include "contract.hpp"
#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "events.hpp"
#include "owned.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// The lane whose function runs on this thread, nullptr elsewhere and while
// its body runs with the lock released; t_laneReleased holds it across that
// body
thread_local Lane* t_lane;
thread_local Lane* t_laneReleased;

}  // namespace

// ---- where a lane runs ----

Lane* laneOf(GeasContract* c, GeasCourseFrame* f) {
    Lane* lane = t_lane;
    if (!lane || lane->node.c != c || f != &lane->frame) return nullptr;
    return lane;
}

bool laneLevelHere(const GeasContract* c) {
    return t_lane && t_lane->node.c == c;
}

bool laneBodyHere() {
    return t_laneReleased != nullptr;
}

bool lanesBusy(const GeasContract* c) {
    return c->course && c->course->forkRunning > 0;
}

bool laneRelease(GeasContract* c) {
    Lane* lane = t_lane;
    if (!lane || lane->node.c != c || !lane->canRelease) return false;
    c->course->joinUnlocked++;
    t_laneReleased = lane;
    t_lane = nullptr;
    unlockInstance(c);
    return true;
}

// The body has returned. The last body in flight to come back wakes a lane
// held at the drain barrier
bool laneRetake(GeasContract* c) {
    Lane* lane = t_laneReleased;
    if (!lane) return false;
    lockInstance(c);
    t_laneReleased = nullptr;
    courseAwaitDelivery(c);
    c->course->joinUnlocked--;
    if (c->course->joinUnlocked == 0) deliveryWake(c);
    t_lane = lane;
    return true;
}

// ---- publication ----

void lanePublish(Course* k, Lane* lane) {
    int64_t due = coursePubDue(k);
    Guard guard(k->mu);
    lane->pub.state = lane->state;
    lane->pub.step = lane->frame.step;
    bool isStopped = lane->state == GEAS_LANE_STOPPED;
    lane->pub.status = isStopped ? lane->frame.status : static_cast<uint32_t>(GEAS_OK);
    k->pub.wait_due_ms = due;
}

namespace {

// Puts a fork in place, or none, under mu so a reader never sees half
void forkSet(Course* k, Lane* lanes, uint32_t step, uint32_t n) {
    Guard guard(k->mu);
    k->fork = lanes;
    k->forkStep = step;
    k->forkN = n;
}

// A lane with a step and nothing else, as the fork opens it or a row
// brings it back, its wait fields as the row carries them
void laneInit(Lane& lane, const LaneRow& row) {
    uint32_t state = row.state;
    uint32_t step = row.step;
    uint32_t status = row.status;
    lane.state = state;
    lane.frame.step = step;
    lane.frame.status = status;
    lane.frame.wait_due_ms = row.waitDueMs;
    lane.frame.wait_step = row.waitStep;
    lane.pub.size = sizeof(GeasCourseLaneInfo);
    lane.pub.state = state;
    lane.pub.step = step;
    lane.pub.status = status;
}

}  // namespace

void forkClear(Course* k) {
    Lane* lanes = k->fork;
    forkSet(k, nullptr, 0, 0);
    free(lanes);
    k->forkInflight = 0;
    k->forkRunning = 0;
    k->isForkRestored = 0;
}

void forkReclaimed(Course* k) {
    for (uint32_t i = 0; k->fork && i < k->forkN; i++) {
        k->fork[i].frame.slots = nullptr;
        k->fork[i].frame.nslots = 0;
    }
}

Status forkRestore(Course* k, const ForkRow& row) {
    if (row.n == 0) return Status::Ok;
    Lane* lanes = allocZeroedArray<Lane>(row.n);
    if (!lanes) return Status::OOM;
    for (uint32_t i = 0; i < row.n; i++) laneInit(lanes[i], row.lanes[i]);
    forkSet(k, lanes, row.step, row.n);
    k->isForkRestored = 1;
    return Status::Ok;
}

// ---- opening the fork ----

namespace {

Status checkLanes(const GeasCourseLane* lanes, size_t nlanes) {
    if (!lanes || nlanes == 0 || nlanes >= UINT32_MAX) return Status::Type;
    for (size_t i = 0; i < nlanes; i++) {
        if (!lanes[i].fn || lanes[i].first_step > lanes[i].last_step) return Status::Type;
    }
    return Status::Ok;
}

// Whether a lane still has to run: never entered, cut off before its end,
// brought back by a row in the middle, or resting at a wait
bool laneOwed(const Lane& lane) {
    return lane.state == GEAS_LANE_IDLE || lane.state == GEAS_LANE_ENTERED ||
           lane.state == GEAS_LANE_CANCELLED || lane.state == GEAS_LANE_WAITING;
}

// Whether the fork in flight is the one polled now: same step, same lanes
bool forkMatches(const Course* k, uint32_t step, const GeasCourseLane* lanes, size_t n) {
    if (!k->fork || k->forkStep != step || k->forkN != n) return false;
    for (size_t i = 0; i < n; i++) {
        const Lane& lane = k->fork[i];
        if (lane.fn != lanes[i].fn || lane.firstStep != lanes[i].first_step ||
            lane.lastStep != lanes[i].last_step) return false;
    }
    return true;
}

// Lanes a park row brought back take the functions the poll names. A lane
// still owed stands at 0, entered or not yet past its first checkpoint, or
// inside its own steps
Status forkAdopt(Course* k, const GeasCourseLane* lanes, size_t n) {
    if (k->forkN != n) return Status::Type;
    for (size_t i = 0; i < n; i++) {
        const Lane& lane = k->fork[i];
        if (!laneOwed(lane)) continue;
        uint32_t step = lane.frame.step;
        if (step != 0 && (step < lanes[i].first_step || step > lanes[i].last_step))
            return Status::Type;
    }
    for (size_t i = 0; i < n; i++) {
        k->fork[i].fn = lanes[i].fn;
        k->fork[i].firstStep = lanes[i].first_step;
        k->fork[i].lastStep = lanes[i].last_step;
    }
    k->isForkRestored = 0;
    return Status::Ok;
}

Status forkNew(Course* k, uint32_t step, const GeasCourseLane* lanes, size_t n) {
    Lane* fork = allocZeroedArray<Lane>(n);
    if (!fork) return Status::OOM;
    const LaneRow idle{};
    for (size_t i = 0; i < n; i++) {
        fork[i].fn = lanes[i].fn;
        fork[i].firstStep = lanes[i].first_step;
        fork[i].lastStep = lanes[i].last_step;
        laneInit(fork[i], idle);
    }
    forkSet(k, fork, step, static_cast<uint32_t>(n));
    return Status::Ok;
}

// Every owed lane not on the pool goes on it. A waiting lane goes only
// when the fork was just taken back from a row, which re-arms its wait; in
// flight a waiting lane moves on its wake alone
void forkLaunch(GeasContract* c, bool isRearm) {
    Course* k = c->course;
    for (uint32_t i = 0; i < k->forkN; i++) {
        Lane& lane = k->fork[i];
        if (!laneOwed(lane) || lane.isQueued) continue;
        if (lane.state == GEAS_LANE_WAITING && !isRearm) continue;
        laneLaunch(c, lane);
    }
}

// Takes the fork of this step in hand: the one in flight when it matches,
// one a park row brought back once it adopts the lanes polled, a fresh one
// otherwise. A fork in flight at another step with a lane still out is
// GEAS_ERR_STATE
Status forkOpen(GeasContract* c, uint32_t step, const GeasCourseLane* lanes, size_t n) {
    Course* k = c->course;
    bool isRearm = k->fork && k->isForkRestored && k->forkStep == step;
    if (isRearm) {
        Status st = forkAdopt(k, lanes, n);
        if (st != Status::Ok) return st;
    }
    if (k->fork && !forkMatches(k, step, lanes, n)) {
        if (k->forkInflight > 0) return Status::State;
        forkClear(k);
    }
    if (!k->fork) {
        Status st = forkNew(k, step, lanes, n);
        if (st != Status::Ok) return st;
    }
    forkLaunch(c, isRearm);
    return Status::Ok;
}

// Every lane ended and none is out
bool forkSettled(const Course* k) {
    if (k->forkInflight > 0) return false;
    for (uint32_t i = 0; i < k->forkN; i++) {
        if (laneOwed(k->fork[i])) return false;
    }
    return true;
}

// Hands the fork's end over: the first stopped lane's status, or the first
// fired lane's index. A status the cut caused ends the course cancelled
Status forkClose(GeasContract* c, uint32_t* ready, uint32_t* fired) {
    Course* k = c->course;
    GeasStatus st = GEAS_OK;
    uint32_t firstFired = UINT32_MAX;
    for (uint32_t i = 0; i < k->forkN && st == GEAS_OK; i++) {
        const Lane& lane = k->fork[i];
        if (lane.state == GEAS_LANE_STOPPED) st = static_cast<GeasStatus>(lane.frame.status);
        if (lane.state == GEAS_LANE_FIRED && firstFired == UINT32_MAX) firstFired = i;
    }
    forkClear(k);
    autoparkMark(c);
    if (st != GEAS_OK) {
        if (courseCut(c)) k->isRefused = 1;
        return fromC(st);
    }
    *ready = GEAS_COURSE_READY;
    *fired = firstFired;
    return Status::Ok;
}

}  // namespace

// A lane that entered keeps its step and its wait fields, so a deadline
// fixed on its first poll is the one every later poll reads. A waiting lane
// put back reads ENTERED from here on, on its way back into its function
void laneLaunch(GeasContract* c, Lane& lane) {
    Course* k = c->course;
    lane.node.c = c;
    lane.node.courseNode = CourseNodeLane;
    lane.frame.slots = k->frame.slots;
    lane.frame.nslots = k->frame.nslots;
    if (lane.state == GEAS_LANE_IDLE) {
        lane.frame.step = 0;
        lane.frame.wait_due_ms = 0;
        lane.frame.wait_step = 0;
    }
    if (lane.state == GEAS_LANE_WAITING) lane.state = GEAS_LANE_ENTERED;
    lane.isQueued = 1;
    lane.hasRewake = 0;
    k->forkInflight++;
    lanePublish(k, &lane);
    poolEnqueue(*c->rt, &lane.node);
}

bool forkQuiet(const Course* k) {
    if (k->forkInflight > 0) return false;
    for (uint32_t i = 0; i < k->forkN; i++) {
        if (k->fork[i].state == GEAS_LANE_WAITING) return false;
    }
    return true;
}

Status courseFork(GeasContract* c, GeasCourseFrame* f, const GeasCourseLane* lanes,
                  size_t nlanes, uint32_t* ready, uint32_t* fired) {
    *ready = GEAS_COURSE_WAIT;
    *fired = UINT32_MAX;
    Course* k = courseMainOf(c, f);
    if (!k) return Status::State;
    Status st = courseOpBegin(c);
    if (st != Status::Ok) return st;
    st = checkLanes(lanes, nlanes);
    if (st != Status::Ok) return st;
    st = forkOpen(c, f->step, lanes, nlanes);
    if (st != Status::Ok) return st;
    if (!forkSettled(k)) return Status::Ok;
    return forkClose(c, ready, fired);
}

// ---- one lane on its worker ----

namespace {

// Whether a lane must not enter its function: the course was cut, it ended
// cancelled, or the runtime shuts down. Under the instance lock
bool laneCut(GeasContract* c) {
    if (isShuttingDown(*c->rt)) return true;
    return courseCut(c) || c->course->state == GEAS_COURSE_CANCELLED;
}

// What the lane function's answer makes of the lane. A lane that did not
// reach its end while the cut stood was cut off and stays owed at its step;
// SUSPENDED rests it at its wait when its last operation was a wait that
// answered so, and any other answer stops it like a type fault
void laneSettle(GeasContract* c, Lane& lane, uint32_t answer) {
    if (answer == GEAS_COURSE_DONE) {
        lane.state = GEAS_LANE_DONE;
        lane.frame.status = GEAS_OK;
        return;
    }
    if (c->course->isRefused || courseCut(c)) {
        lane.state = GEAS_LANE_CANCELLED;
        lane.frame.status = GEAS_OK;
        return;
    }
    if (answer == GEAS_COURSE_FIRED) {
        lane.state = GEAS_LANE_FIRED;
        lane.frame.status = GEAS_OK;
        return;
    }
    if (answer == GEAS_COURSE_SUSPENDED && laneMayWait(lane)) {
        laneRest(lane);
        return;
    }
    if (answer != GEAS_COURSE_STOPPED || lane.frame.status == GEAS_OK)
        lane.frame.status = GEAS_ERR_TYPE;
    lane.state = GEAS_LANE_STOPPED;
}

void laneRun(GeasContract* c, Lane& lane) {
    Course* k = c->course;
    lane.state = GEAS_LANE_ENTERED;
    lane.frame.status = GEAS_OK;
    lanePublish(k, &lane);
    k->forkRunning++;
    t_lane = &lane;
    uint32_t answer = laneEnter(c, lane);
    t_lane = nullptr;
    k->forkRunning--;
    laneSettle(c, lane, answer);
}

}  // namespace

void laneTask(Lane* lane) {
    GeasContract* c = lane->node.c;
    Course* k = c->course;
    lockInstance(c);
    courseAwaitDelivery(c);
    if (laneCut(c)) lane->state = GEAS_LANE_CANCELLED;
    else laneRun(c, *lane);
    lane->isQueued = 0;
    k->forkInflight--;
    lanePublish(k, lane);
    autoparkMark(c);
    // A pass or a reclaim held back while lanes ran goes ahead once no lane
    // is inside its function
    if (k->forkRunning == 0) remedyDrive(c);
    // The course is entered again once no lane is out and none waits
    if (forkQuiet(k)) courseWake(c);
    // Nothing past this point touches the lane: the course may drop the
    // fork the moment the lock is free
    unlockInstance(c);
}

// ---- the drain barrier ----

namespace {

// Holds the lane while a due deadline waits on bodies in flight. The lane
// first lets the lock go once, so the events it recorded are delivered and
// no body coming back waits on a reservation this lane keeps, then waits on
// deliveryCv, which the last body to come back broadcasts. Under the
// instance lock, held exactly once
void laneDrain(GeasContract* c) {
    Course* k = c->course;
    if (!c->flow.isFlowReady || !mayAwaitDelivery()) return;
    if (k->joinUnlocked == 0 || !deadlineDue(c)) return;
    unlockInstance(c);
    lockInstance(c);
    while (k->joinUnlocked > 0 && !courseCut(c) && deadlineDue(c))
        c->flow.deliveryCv.wait(c->mu.native());
}

}  // namespace

void laneBeforeCall(GeasContract* c, uint32_t pledge) {
    Lane* lane = t_lane;
    if (!lane || lane->node.c != c) return;
    bool isTxn = pledge < c->desc->npledges && pledgeInTxn(*c->desc, pledge);
    lane->canRelease = pledge < c->desc->npledges && !isTxn ? 1 : 0;
    lane->hasWaitAnswer = 0;
    laneDrain(c);
}

// ---- the host surface ----

bool laneInfoFits(const GeasCourseLaneInfo* out) {
    return out->size >= offsetof(GeasCourseLaneInfo, state) + sizeof(out->state);
}

Status laneInfo(GeasContract* c, uint32_t lane, GeasCourseLaneInfo* out) {
    Course* k = c->course;
    if (!k) return Status::State;
    GeasCourseLaneInfo view{};
    Status st = Status::Ok;
    {
        Guard guard(k->mu);
        if (!k->fork) st = Status::State;
        else if (lane >= k->forkN) st = Status::Name;
        else view = k->fork[lane].pub;
    }
    if (st != Status::Ok) return st;
    uint32_t size = out->size;
    memcpy(out, &view, size < sizeof(view) ? size : sizeof(view));
    out->size = size;
    return Status::Ok;
}

}  // namespace geas::rt
