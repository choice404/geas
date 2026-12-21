// The course engine: the hooks the rest of the engine calls, the published
// block the readers see, and the run loop a pool worker drives. See
// course.hpp for the run and its locks
#include "course.hpp"

#include <cstdlib>
#include <cstring>

#include "conform.hpp"
#include "core.hpp"
#include "courselane.hpp"
#include "owned.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// The instance whose course this thread is running, nullptr elsewhere
thread_local GeasContract* t_course;

// ---- publication ----

// A reader still calls the course RUNNING while an entry is scheduled or
// running, or the events of one are still being delivered. Under k->mu
bool pubBusy(const Course* k) {
    return k->pub.state == GEAS_COURSE_RUNNING || k->settling > 0;
}

// Copies the engine state into the published block and wakes the waiters
// once the course stopped running. Under the instance lock
void coursePublish(Course* k) {
    Guard guard(k->mu);
    k->pub.state = k->state;
    k->pub.step = k->frame.step;
    k->pub.status = k->frame.status;
    k->pub.wait_due_ms = coursePubDue(k);
    if (!pubBusy(k)) k->cv.broadcast();
}

void courseSettling(Course* k, int delta) {
    Guard guard(k->mu);
    k->settling = static_cast<uint32_t>(static_cast<int>(k->settling) + delta);
    if (!pubBusy(k)) k->cv.broadcast();
}

// Whether the frame's pending wait fell due. Under the instance lock
bool courseDue(GeasContract* c) {
    int64_t due = c->course->frame.wait_due_ms;
    return due != 0 && runtimeNow(*c->rt) >= due;
}

uint32_t endEvent(uint32_t state) {
    switch (state) {
    case GEAS_COURSE_WAITING:
        return GEAS_EVENT_COURSE_SUSPENDED;
    case GEAS_COURSE_FINISHED:
        return GEAS_EVENT_COURSE_FINISHED;
    case GEAS_COURSE_HALTED:
        return GEAS_EVENT_COURSE_HALTED;
    default:
        return GEAS_EVENT_COURSE_CANCELLED;
    }
}

// A cut only a release explains leaves the course running as far as the row
// is concerned; a request, a break, or a contract past the live states is a
// real cancel
bool isReleaseCut(GeasContract* c, uint32_t state) {
    if (state != GEAS_COURSE_CANCELLED) return false;
    uint32_t bits = cancelBits(c);
    if (!(bits & CancelRelease) || (bits & (CancelAsk | CancelBreak))) return false;
    return isLive(c) && !isShuttingDown(*c->rt);
}

// Lands the course in WAITING or one of its ends, records the event, and
// publishes. A landing an armed autopark has not written yet is marked for
// it. Under the instance lock
void courseLand(GeasContract* c, uint32_t state) {
    Course* k = c->course;
    if (k->state != state) autoparkMark(c);
    k->isReleaseCut = isReleaseCut(c, state) ? 1 : 0;
    k->state = state;
    k->isDeferred = 0;
    emitEvent(c, endEvent(state), nullptr, static_cast<uint32_t>(c->state));
    coursePublish(k);
}

// Puts the next entry on the pool. A course already queued or running polls
// everything again on its own. Under the instance lock
void courseSchedule(GeasContract* c) {
    Course* k = c->course;
    k->state = GEAS_COURSE_RUNNING;
    if (!k->isQueued && !k->isExecuting) {
        k->isQueued = 1;
        k->isDeferred = 0;
        poolEnqueue(*c->rt, &k->task);
    }
    coursePublish(k);
}

void courseDestroy(Course* k) {
    k->cv.destroy();
    k->mu.destroy();
    free(k);
}

Result<Course*> courseNew() {
    auto* k = allocZeroed<Course>();
    if (!k) return Fail(Status::OOM);
    if (k->mu.init(LockRank::Leaf) != Status::Ok) {
        free(k);
        return Fail(Status::OOM);
    }
    if (k->cv.init() != Status::Ok) {
        k->mu.destroy();
        free(k);
        return Fail(Status::OOM);
    }
    return k;
}

// The slots live on the instance heap and die with it; every one starts at
// the smallest value of its type, so a slot no instruction wrote yet
// conforms as much as one that was
Status slotsInit(GeasContract* c, Course* k) {
    uint32_t n = c->desc->course_nslots;
    if (n > 0) {
        uint64_t bytes = static_cast<uint64_t>(n) * sizeof(GeasValue);
        k->frame.slots = reinterpret_cast<GeasValue*>(instanceBytes(c, bytes));
        if (!k->frame.slots) return Status::OOM;
        memset(static_cast<void*>(k->frame.slots), 0, bytes);
    }
    k->frame.nslots = n;
    return courseSlotsZero(c, k->frame.slots, k->frame.nslots);
}

}  // namespace

// ---- the hooks ----

Status courseInit(GeasContract* c) {
    if (!c->desc->course_fn) return Status::Ok;
    Result<Course*> made = courseNew();
    if (!made) return made.error();
    Course* k = *made;
    Status st = slotsInit(c, k);
    if (st != Status::Ok) {
        courseDestroy(k);
        return st;
    }
    k->task.c = c;
    k->task.courseNode = CourseNodeEntry;
    k->pub.size = sizeof(GeasCourseInfo);
    c->course = k;
    return Status::Ok;
}

// A frame a park row brought back enters again at its saved step when it
// was waiting or running, and stays as it ended otherwise; a record resumed
// past the live states has nothing left to run
void courseStart(GeasContract* c) {
    Course* k = c->course;
    if (!k) return;
    if (k->isRestored) {
        k->isEntered = 1;
        if (k->state != GEAS_COURSE_RUNNING && k->state != GEAS_COURSE_WAITING) {
            coursePublish(k);
            return;
        }
    }
    if (!isLive(c)) {
        k->state = GEAS_COURSE_CANCELLED;
        coursePublish(k);
        return;
    }
    courseSchedule(c);
}

// A fork in flight takes the wake to its waiting lanes, and the course
// stays where it is until the fork has nothing out
void courseWake(GeasContract* c) {
    Course* k = c->course;
    if (!k || forkWake(c)) return;
    if (k->isExecuting) {
        k->isWake = 1;
        return;
    }
    if (k->state == GEAS_COURSE_WAITING) courseSchedule(c);
}

void courseTick(GeasContract* c) {
    Course* k = c->course;
    if (!k) return;
    forkTick(c);
    if (k->state == GEAS_COURSE_WAITING && courseDue(c)) courseSchedule(c);
}

// Waiting lanes end cancelled whatever the course is doing; a course inside
// its function meets the cut at its next operation
void courseStop(GeasContract* c) {
    Course* k = c->course;
    if (!k) return;
    forkCut(c);
    if (k->isExecuting) return;
    if (k->state != GEAS_COURSE_RUNNING && k->state != GEAS_COURSE_WAITING) return;
    courseLand(c, GEAS_COURSE_CANCELLED);
}

void courseUnrelease(GeasContract* c) {
    Course* k = c->course;
    if (!k || !k->isReleaseCut) return;
    k->isReleaseCut = 0;
    k->isRefused = 0;
    k->frame.status = GEAS_OK;
    if (k->state == GEAS_COURSE_CANCELLED && isLive(c)) courseSchedule(c);
}

void courseReclaimed(GeasContract* c) {
    c->course->frame.slots = nullptr;
    c->course->frame.nslots = 0;
    forkReclaimed(c->course);
}

void courseRedrive(GeasContract* c) {
    Course* k = c->course;
    if (!k || !k->isDeferred) return;
    k->isDeferred = 0;
    if (k->state != GEAS_COURSE_RUNNING || k->isQueued || k->isExecuting) return;
    k->isQueued = 1;
    poolEnqueue(*c->rt, &k->task);
}

void courseFree(GeasContract* c) {
    Course* k = c->course;
    if (!k) return;
    joinClear(k);
    forkClear(k);
    courseDestroy(k);
    c->course = nullptr;
}

bool courseCut(GeasContract* c) {
    return c->isReclaimed || !isLive(c) || cancelRequested(c);
}

// Neither the course function nor a lane's running, and no reader inside a
// call. An entry, a together call, or a lane still on the pool holds the
// instance's memory and meets the cut of an ended instance when it runs, so
// only what runs counts. Under the instance lock of a reclaimed instance
bool courseIdle(GeasContract* c) {
    Course* k = c->course;
    if (!k) return true;
    if (k->isExecuting || k->forkRunning) return false;
    Guard guard(k->mu);
    return k->settling + k->readers == 0;
}

void coursePublishStep(Course* k) {
    Guard guard(k->mu);
    k->pub.step = k->frame.step;
}

// A release records a course its cancel cut as running at its step, the
// place the claimer enters it again, the refused operation's status being
// the cut's; a break records a course still running or waiting as
// cancelled, the end the break gives it
CourseSaved courseLastRow(GeasContract* c, bool isBreak) {
    Course* k = c->course;
    if (!k) return {0, 0};
    CourseSaved saved{k->state, k->frame.status};
    bool isGoing = k->state == GEAS_COURSE_RUNNING || k->state == GEAS_COURSE_WAITING;
    if (isBreak && isGoing) k->state = GEAS_COURSE_CANCELLED;
    if (!isBreak && k->isReleaseCut) {
        k->state = GEAS_COURSE_RUNNING;
        k->frame.status = GEAS_OK;
    }
    return saved;
}

void courseRestore(GeasContract* c, const CourseSaved& saved) {
    Course* k = c->course;
    if (!k) return;
    k->state = saved.state;
    k->frame.status = saved.status;
}

// ---- the run loop ----

namespace {

// What one entry's answer makes of the course; an answer outside the three
// halts like a type fault of the function. Under the instance lock
uint32_t courseOutcome(GeasContract* c, uint32_t answer) {
    Course* k = c->course;
    if (k->isRefused) return GEAS_COURSE_CANCELLED;
    if (answer == GEAS_COURSE_DONE) return GEAS_COURSE_FINISHED;
    if (courseCut(c)) return GEAS_COURSE_CANCELLED;
    if (answer == GEAS_COURSE_SUSPENDED) return GEAS_COURSE_WAITING;
    if (answer != GEAS_COURSE_STOPPED) k->frame.status = GEAS_ERR_TYPE;
    return GEAS_COURSE_HALTED;
}

// Calls the course function until it ends or suspends with nothing new to
// see. A wake or a deadline that came due while it ran enters it again at
// once. A deadline that was past when the entry began and is still there
// untouched belongs to no wait the course stands at, a row brought back
// with a stray one, so it is dropped and the run ends. Under the single
// instance hold of the run
uint32_t courseEnter(GeasContract* c) {
    Course* k = c->course;
    for (;;) {
        k->isWake = 0;
        int64_t carried = k->frame.wait_due_ms;
        bool wasDue = courseDue(c);
        uint32_t answer = c->desc->course_fn(c, &k->frame);
        if (c->autoparkDsn) courseAwaitDelivery(c);
        if (answer != GEAS_COURSE_SUSPENDED || k->isRefused || courseCut(c)) return answer;
        if (!k->isWake && !courseDue(c)) return answer;
        if (!k->isWake && wasDue && k->frame.wait_due_ms == carried) {
            k->frame.wait_due_ms = 0;
            k->frame.wait_step = 0;
            return answer;
        }
    }
}

// An armed autopark writes the row with the course where it lands, before
// anything is announced; a course that would wait on a row that could not
// be written halts on the write's status instead
void courseFinish(GeasContract* c, uint32_t state) {
    Course* k = c->course;
    if (c->autoparkDsn) {
        k->state = state;
        autoparkMark(c);
        Status st = autoparkFlush(c);
        if (st != Status::Ok && state == GEAS_COURSE_WAITING) {
            k->frame.status = static_cast<uint32_t>(toC(st));
            state = GEAS_COURSE_HALTED;
        }
    }
    courseLand(c, state);
}

// Lets the run's hold go, which delivers the events it recorded, and only
// then lets a waiter see the course settled
void courseRelease(GeasContract* c) {
    Course* k = c->course;
    unlockInstance(c);
    courseSettling(k, -1);
}

void courseRun(GeasContract* c) {
    Course* k = c->course;
    k->isExecuting = 1;
    t_course = c;
    uint32_t kind = k->isEntered ? GEAS_EVENT_COURSE_RESUMED : GEAS_EVENT_COURSE_STARTED;
    emitEvent(c, kind, nullptr, static_cast<uint32_t>(c->state));
    k->isEntered = 1;
    uint32_t answer = courseEnter(c);
    t_course = nullptr;
    k->isExecuting = 0;
    courseFinish(c, courseOutcome(c, answer));
}

// An entry that finds another thread delivering this instance's events
// defers to that delivery's end, which queues it again
void courseEntry(GeasContract* c) {
    Course* k = c->course;
    lockInstance(c);
    k->isQueued = 0;
    if (k->state != GEAS_COURSE_RUNNING || k->isExecuting || isShuttingDown(*c->rt)) {
        unlockInstance(c);
        return;
    }
    if (eventsBlocked(c)) {
        k->isDeferred = 1;
        unlockInstance(c);
        return;
    }
    courseSettling(k, 1);
    if (courseCut(c)) courseLand(c, GEAS_COURSE_CANCELLED);
    else courseRun(c);
    courseRelease(c);
}

}  // namespace

void courseTask(GeasFuture* node) {
    if (node->courseNode == CourseNodeJoin) {
        joinTask(reinterpret_cast<JoinCall*>(node));
        return;
    }
    if (node->courseNode == CourseNodeLane) {
        laneTask(reinterpret_cast<Lane*>(node));
        return;
    }
    courseEntry(node->c);
}

// ---- who is calling ----

// The bodies of a together or of lanes run with the lock released on other
// threads and are no caller here, so they are taken out of the count
Course* courseMainOf(GeasContract* c, GeasCourseFrame* f) {
    if (t_course != c || !c->course) return nullptr;
    if (c->flow.inThunk > c->course->joinUnlocked) return nullptr;
    if (f != &c->course->frame) return nullptr;
    return c->course;
}

Course* courseOf(GeasContract* c, GeasCourseFrame* f) {
    if (!c->course || c->flow.inThunk > c->course->joinUnlocked) return nullptr;
    if (laneOf(c, f)) return c->course;
    return courseMainOf(c, f);
}

bool courseRunningHere(const GeasContract* c) {
    return t_course == c && c->course && c->course->isExecuting;
}

bool courseLevelHere(const GeasContract* c) {
    if (!courseRunningHere(c)) return false;
    return c->flow.inThunk <= c->course->joinUnlocked;
}

// The wait gives the lock up, so a break that landed meanwhile is the cut;
// a refusal for the cut marks the course cancelled. Under the instance lock
Status courseOpBegin(GeasContract* c) {
    settleDelivery(c);
    tick(c);
    if (c->course->held != GEAS_OK) return fromC(c->course->held);
    if (!courseCut(c)) return Status::Ok;
    c->course->isRefused = 1;
    return Status::State;
}

}  // namespace geas::rt
