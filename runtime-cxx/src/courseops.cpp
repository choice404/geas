// The operations a course function calls on its own frame: a pledge call,
// an await of a signal, a sleep, a select over signals and timeouts, and the
// clock, in the order of checks of the C runtime's course.c. Every one runs
// under the run's single instance hold and answers GEAS_ERR_STATE to any
// caller that is not the course's own function on the thread running it or
// a lane of its fork on the lane's own frame
#include "courseops.hpp"

#include <cstring>

#include "clock.hpp"
#include "core.hpp"
#include "course.hpp"
#include "courselane.hpp"
#include "desc.hpp"
#include "fulfill.hpp"
#include "runtime.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

// start plus ms, a negative ms read as none
int64_t dueAfter(int64_t start, int64_t ms) {
    return msAfter(start, ms < 0 ? 0 : static_cast<uint64_t>(ms));
}

// The deadline of the wait at the frame's step, fixed on its first poll and
// read back on every later one. A wait never falls due later than its own
// duration from now, which holds a deadline a park row carried to the
// duration the course function passes again. 0 means no wait, so a
// deadline that lands on 0 is stored as 1. Under the instance lock
int64_t waitDue(GeasContract* c, GeasCourseFrame* f, int64_t ms) {
    int64_t latest = dueAfter(runtimeNow(*c->rt), ms);
    if (f->wait_step == f->step && f->wait_due_ms != 0) {
        if (f->wait_due_ms > latest) f->wait_due_ms = latest == 0 ? 1 : latest;
        return f->wait_due_ms;
    }
    f->wait_due_ms = latest == 0 ? 1 : latest;
    f->wait_step = f->step;
    return f->wait_due_ms;
}

void waitDone(GeasCourseFrame* f, uint32_t* ready) {
    f->wait_due_ms = 0;
    f->wait_step = 0;
    *ready = GEAS_COURSE_READY;
}

bool isSignalIndex(const GeasContract* c, uint32_t i) {
    return i < c->desc->npledges && isSignal(*c->desc, i);
}

// A fulfilled signal with no payload kept, a latch an amends seed set or a
// row from before the workflow state, reads as delivered only when its
// payload is Unit
Status payloadReady(const GeasContract* c, uint32_t signal) {
    if (c->flow.pledgeOkSet[signal]) return Status::Ok;
    return c->desc->pledges[signal].nargs == 0 ? Status::Ok : Status::Type;
}

// Some of the payload, boxed on the instance
Status someOf(GeasContract* c, uint32_t signal, GeasValue* out) {
    GeasValue* box = instanceBox(c);
    if (!box) return Status::OOM;
    *box = c->flow.pledgeOk[signal];
    memset(static_cast<void*>(out), 0, sizeof(*out));
    out->ty = GEAS_TY_OPTION;
    out->tag = 1;
    out->as.box = box;
    return Status::Ok;
}

void noneOf(GeasValue* out) {
    memset(static_cast<void*>(out), 0, sizeof(*out));
    out->ty = GEAS_TY_OPTION;
}

// Every arm a timeout or a signal of this contract
Status checkArms(const GeasContract* c, const GeasCourseArm* arms, size_t narms) {
    if (!arms || narms == 0) return Status::Type;
    for (size_t i = 0; i < narms; i++) {
        if (arms[i].is_timeout) continue;
        if (!isSignalIndex(c, arms[i].signal)) return Status::Type;
    }
    return Status::Ok;
}

// The shortest timeout among the arms, -1 when no arm is a timeout
int64_t shortestTimeout(const GeasCourseArm* arms, size_t narms) {
    int64_t shortest = -1;
    for (size_t i = 0; i < narms; i++) {
        if (!arms[i].is_timeout) continue;
        int64_t ms = arms[i].timeout_ms > 0 ? arms[i].timeout_ms : 0;
        if (shortest < 0 || ms < shortest) shortest = ms;
    }
    return shortest;
}

// The time the select's first poll began and the time now, both read off
// the one deadline the frame keeps for the shortest timeout
struct SelectClock {
    int64_t start;
    int64_t now;
};

SelectClock selectClock(GeasContract* c, GeasCourseFrame* f, int64_t shortest) {
    if (shortest < 0) return {0, 0};
    int64_t due = waitDue(c, f, shortest);
    int64_t start = due < INT64_MIN + shortest ? INT64_MIN : due - shortest;
    return {start, runtimeNow(*c->rt)};
}

// The first arm ready in arm order, -1 for none; canArrive says whether any
// arm still can be
int64_t readyArm(GeasContract* c, const GeasCourseArm* arms, size_t narms,
                 const SelectClock& clock, bool& canArrive) {
    for (size_t i = 0; i < narms; i++) {
        if (arms[i].is_timeout) {
            if (clock.now >= dueAfter(clock.start, arms[i].timeout_ms)) return static_cast<int64_t>(i);
            continue;
        }
        uint8_t latch = c->pledgeState[arms[i].signal];
        if (latch == PledgePending) canArrive = true;
        if (latch == PledgeFulfilled) return static_cast<int64_t>(i);
    }
    return -1;
}

// A wait's caller is the course function or a lane, each on its own frame
Status waitBegin(GeasContract* c, GeasCourseFrame* f) {
    if (!courseOf(c, f)) return Status::State;
    return courseOpBegin(c);
}

// A lane notes a wait that answered GEAS_COURSE_WAIT, the answer its
// SUSPENDED must follow
Status waitEnd(GeasContract* c, GeasCourseFrame* f, Status st, const uint32_t* ready) {
    laneNoteWait(c, f, st == Status::Ok && *ready == GEAS_COURSE_WAIT);
    return st;
}

// A lapsed signal never arrives: an await with no deadline of its own has
// nothing left to wait for
Status awaitPoll(GeasContract* c, GeasCourseFrame* f, uint32_t signal, bool hasWithin,
                 int64_t withinMs, uint32_t* ready, GeasValue* out) {
    if (!isSignalIndex(c, signal)) return Status::Type;
    uint8_t latch = c->pledgeState[signal];
    if (latch == PledgeFulfilled) {
        Status st = payloadReady(c, signal);
        if (st != Status::Ok) return st;
        if (hasWithin) st = someOf(c, signal, out);
        else *out = c->flow.pledgeOk[signal];
        if (st == Status::Ok) waitDone(f, ready);
        return st;
    }
    if (!hasWithin) return latch == PledgeBroken ? Status::State : Status::Ok;
    int64_t due = waitDue(c, f, withinMs);
    if (latch == PledgeBroken || runtimeNow(*c->rt) >= due) {
        noneOf(out);
        waitDone(f, ready);
    }
    return Status::Ok;
}

// Every arm awaiting a signal that lapsed, with no timeout among them,
// answers GEAS_ERR_STATE
Status selectPoll(GeasContract* c, GeasCourseFrame* f, const GeasCourseArm* arms, size_t narms,
                  uint32_t* ready, uint32_t* chosen, GeasValue* payload) {
    Status st = checkArms(c, arms, narms);
    if (st != Status::Ok) return st;
    int64_t shortest = shortestTimeout(arms, narms);
    SelectClock clock = selectClock(c, f, shortest);
    bool canArrive = shortest >= 0;
    int64_t found = readyArm(c, arms, narms, clock, canArrive);
    if (found < 0) return canArrive ? Status::Ok : Status::State;
    const GeasCourseArm& arm = arms[found];
    if (!arm.is_timeout) {
        st = payloadReady(c, arm.signal);
        if (st != Status::Ok) return st;
    }
    memset(static_cast<void*>(payload), 0, sizeof(*payload));
    if (!arm.is_timeout) *payload = c->flow.pledgeOk[arm.signal];
    *chosen = static_cast<uint32_t>(found);
    waitDone(f, ready);
    return Status::Ok;
}

}  // namespace

// A step the break cut off, before its body or during its retry wait,
// cancels the course
Status courseCall(GeasContract* c, GeasCourseFrame* f, uint32_t pledge, const GeasValue* args,
                  size_t nargs, GeasValue* out) {
    if (!courseOf(c, f)) return Status::State;
    laneBeforeCall(c, pledge);
    Status st = courseOpBegin(c);
    if (st != Status::Ok) return st;
    st = courseFulfill(c, pledge, args, nargs, out);
    if (st != Status::Ok && courseCut(c)) c->course->isRefused = 1;
    return st;
}

Status courseAwait(GeasContract* c, GeasCourseFrame* f, uint32_t signal, bool hasWithin,
                   int64_t withinMs, uint32_t* ready, GeasValue* out) {
    *ready = GEAS_COURSE_WAIT;
    Status st = waitBegin(c, f);
    if (st == Status::Ok) st = awaitPoll(c, f, signal, hasWithin, withinMs, ready, out);
    return waitEnd(c, f, st, ready);
}

Status courseSleep(GeasContract* c, GeasCourseFrame* f, int64_t durationMs, uint32_t* ready) {
    *ready = GEAS_COURSE_WAIT;
    Status st = waitBegin(c, f);
    if (st != Status::Ok) return waitEnd(c, f, st, ready);
    int64_t due = waitDue(c, f, durationMs);
    if (runtimeNow(*c->rt) >= due) waitDone(f, ready);
    return waitEnd(c, f, st, ready);
}

Status courseSelect(GeasContract* c, GeasCourseFrame* f, const GeasCourseArm* arms, size_t narms,
                    uint32_t* ready, uint32_t* chosen, GeasValue* payload) {
    *ready = GEAS_COURSE_WAIT;
    Status st = waitBegin(c, f);
    if (st == Status::Ok) st = selectPoll(c, f, arms, narms, ready, chosen, payload);
    return waitEnd(c, f, st, ready);
}

int64_t courseNow(GeasContract* c) {
    return runtimeNow(*c->rt);
}

}  // namespace geas::rt
