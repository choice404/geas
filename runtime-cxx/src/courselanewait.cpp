// The lanes of a fork that wait, the C runtime's courselanewait.c.
//
// A lane awaits a signal, sleeps, or selects on its own frame, through the
// very operations the course function polls, and when the operation answers
// GEAS_COURSE_WAIT the lane function answers SUSPENDED. The lane then rests
// WAITING: it leaves the pool and holds no worker, its step and its wait
// fields stay in its own frame, and wait_step names its step even for a
// wait with no deadline, so a park row tells a resting lane by its fields.
// A SUSPENDED that no such wait came right before, or one at a step outside
// the lane's own, stops the lane on GEAS_ERR_TYPE.
//
// Wakes. A signal's first delivery or its lapse puts every waiting lane of
// the fork back on the pool in lane order, each to poll its wait again; a
// tick puts back a waiting lane whose deadline is due, beside the course's
// own deadline check; a break, a release, or the contract leaving the live
// states ends every waiting lane cancelled where it stands. A reason to poll
// again that arrives while a lane is on the pool or inside its function is
// kept on the lane and honored before it rests, the way the course keeps
// one. The course itself stays suspended at the fork while any lane is out
// or waiting, so a wake meant for the lanes never enters the course.
//
// Everything here runs under the instance lock
#include "courselane.hpp"

#include "core.hpp"
#include "course.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// Whether a waiting lane's deadline is due. Under the instance lock
bool laneDue(GeasContract* c, const Lane& lane) {
    int64_t due = lane.frame.wait_due_ms;
    return due != 0 && runtimeNow(*c->rt) >= due;
}

// The fork whose lanes a wake may move: one in flight whose lanes the
// course's poll has named. A fork a park row brought back waits for that
// poll, which re-arms its waiting lanes
Lane* forkLive(Course* k) {
    if (!k->fork || k->isForkRestored) return nullptr;
    return k->fork;
}

}  // namespace

void laneNoteWait(GeasContract* c, GeasCourseFrame* f, bool isWaiting) {
    Lane* lane = laneOf(c, f);
    if (lane) lane->hasWaitAnswer = isWaiting ? 1 : 0;
}

bool laneMayWait(const Lane& lane) {
    uint32_t step = lane.frame.step;
    if (!lane.hasWaitAnswer || step == 0) return false;
    return step >= lane.firstStep && step <= lane.lastStep;
}

// A wait with no deadline still names its step, and a deadline some other
// step left is no deadline of this wait
void laneRest(Lane& lane) {
    GeasCourseFrame& f = lane.frame;
    if (f.wait_step != f.step) {
        f.wait_step = f.step;
        f.wait_due_ms = 0;
    }
    f.status = GEAS_OK;
    lane.state = GEAS_LANE_WAITING;
}

// Calls the lane function until it ends, or rests with no wake and no due
// deadline behind it. A deadline that was past when the entry began and is
// still there untouched belongs to no wait the lane stands at, a row brought
// back with a stray one for instance, and is dropped rather than entering
// the lane again for it, the rule the course keeps
uint32_t laneEnter(GeasContract* c, Lane& lane) {
    for (;;) {
        lane.hasRewake = 0;
        lane.hasWaitAnswer = 0;
        int64_t carried = lane.frame.wait_due_ms;
        bool wasDue = laneDue(c, lane);
        uint32_t answer = lane.fn(c, &lane.frame);
        if (answer != GEAS_COURSE_SUSPENDED || !lane.hasWaitAnswer) return answer;
        if (c->course->isRefused || courseCut(c)) return answer;
        if (!lane.hasRewake && !laneDue(c, lane)) return answer;
        if (!lane.hasRewake && wasDue && lane.frame.wait_due_ms == carried) {
            lane.frame.wait_due_ms = 0;
            return answer;
        }
    }
}

bool forkWake(GeasContract* c) {
    Course* k = c->course;
    if (!forkLive(k)) return false;
    for (uint32_t i = 0; i < k->forkN; i++) {
        Lane& lane = k->fork[i];
        if (lane.isQueued) lane.hasRewake = 1;
        else if (lane.state == GEAS_LANE_WAITING) laneLaunch(c, lane);
    }
    return !forkQuiet(k);
}

void forkTick(GeasContract* c) {
    Course* k = c->course;
    if (!forkLive(k)) return;
    for (uint32_t i = 0; i < k->forkN; i++) {
        Lane& lane = k->fork[i];
        if (lane.state != GEAS_LANE_WAITING || lane.isQueued) continue;
        if (laneDue(c, lane)) laneLaunch(c, lane);
    }
}

// A cut lane keeps its step and its wait fields, owed where it stood
void forkCut(GeasContract* c) {
    Course* k = c->course;
    for (uint32_t i = 0; i < k->forkN; i++) {
        Lane& lane = k->fork[i];
        if (lane.state != GEAS_LANE_WAITING || lane.isQueued) continue;
        lane.state = GEAS_LANE_CANCELLED;
        lanePublish(k, &lane);
    }
}

int64_t coursePubDue(const Course* k) {
    int64_t nearest = k->frame.wait_due_ms;
    for (uint32_t i = 0; k->fork && i < k->forkN; i++) {
        const Lane& lane = k->fork[i];
        int64_t due = lane.frame.wait_due_ms;
        if (lane.state != GEAS_LANE_WAITING || due == 0) continue;
        if (nearest == 0 || due < nearest) nearest = due;
    }
    return nearest;
}

}  // namespace geas::rt
