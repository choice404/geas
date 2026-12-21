// The host's side of a course, geas_course_info and geas_course_wait, which
// read the published block under the course's own leaf mutex and never
// wait on a running course, and the checkpoint the emitted code calls at
// every step boundary, where an armed autopark writes the row
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "core.hpp"
#include "course.hpp"
#include "courselane.hpp"
#include "courseops.hpp"
#include "events.hpp"

namespace geas::rt {

namespace {

bool pubBusy(const Course* k) {
    return k->pub.state == GEAS_COURSE_RUNNING || k->settling > 0;
}

// The published view a reader gets, RUNNING while busy. Under k->mu
GeasCourseInfo pubView(const Course* k) {
    GeasCourseInfo view = k->pub;
    if (pubBusy(k)) view.state = GEAS_COURSE_RUNNING;
    return view;
}

// Fills the fields of out that fit the caller's size and keeps that size
void infoCopy(GeasCourseInfo* out, const GeasCourseInfo& view) {
    uint32_t size = out->size;
    size_t take = size < sizeof(view) ? size : sizeof(view);
    memcpy(out, &view, take);
    out->size = size;
}

// The lazy tick, only tried: a reader never queues behind a running course
void tryTick(GeasContract* c) {
    if (!tryLockInstance(c)) return;
    tick(c);
    unlockInstance(c);
}

// A reader counts itself in before its lazy tick and out as its last touch,
// so a tick that ends the instance and hands its end to a hook that frees
// it finds the free refused until the read is done
void courseReader(Course* k, int delta) {
    Guard guard(k->mu);
    k->readers = static_cast<uint32_t>(static_cast<int>(k->readers) + delta);
}

// Waits on the published block alone until the course settles or the
// deadline passes, both answering Ok; a timed wait that fails for any
// reason but its deadline is reported and answers GEAS_ERR_STATE. Under
// k->mu
Status waitSettled(Course* k, int64_t timeoutMs) {
    timespec until = monotonicAfter(timeoutMs > 0 ? timeoutMs : 0);
    while (pubBusy(k)) {
        if (timeoutMs < 0) {
            k->cv.wait(k->mu.native());
            continue;
        }
        int rc = k->cv.waitUntil(k->mu.native(), until);
        if (rc == ETIMEDOUT) return Status::Ok;
        if (rc != 0) {
            fprintf(stderr, "[libgeasrt] course wait failed: %s\n", strerror(rc));
            return Status::State;
        }
    }
    return Status::Ok;
}

}  // namespace

bool courseInfoFits(const GeasCourseInfo* out) {
    return out->size >= offsetof(GeasCourseInfo, state) + sizeof(out->state);
}

Status courseInfo(GeasContract* c, GeasCourseInfo* out) {
    GeasCourseInfo view{};
    view.size = sizeof(GeasCourseInfo);
    Course* k = c->course;
    if (k) {
        courseReader(k, 1);
        tryTick(c);
        Guard guard(k->mu);
        view = pubView(k);
        k->readers--;
    }
    infoCopy(out, view);
    return Status::Ok;
}

// A wait that runs out answers Ok with the state RUNNING. A caller that
// could be what the course waits on, a body, a together body, a hook, a
// delivery, or any holder of an instance lock, answers GEAS_ERR_STATE at
// once with out read as it stands
Status courseWait(GeasContract* c, int64_t timeoutMs, GeasCourseInfo* out) {
    Course* k = c->course;
    if (!k) return courseInfo(c, out);
    if (threadBusy() || inJoinBody()) {
        courseInfo(c, out);
        return Status::State;
    }
    courseReader(k, 1);
    tryTick(c);
    GeasCourseInfo view{};
    Status st = Status::Ok;
    {
        Guard guard(k->mu);
        st = waitSettled(k, timeoutMs);
        view = pubView(k);
        k->readers--;
    }
    infoCopy(out, view);
    return st;
}

// The step boundary, the course's or a lane's. The emitted code stores the
// next step and calls this, so the step is
// published at once and the row it writes enters the course after the step
// that just finished. A delivery another thread holds is waited out before
// the write; a break that landed during that wait is the cut, answered here
// as at an operation, since the emitted code reads the slots right after
Status courseCheckpoint(GeasContract* c, GeasCourseFrame* f) {
    Course* k = courseOf(c, f);
    if (!k) return Status::State;
    Lane* lane = laneOf(c, f);
    laneNoteWait(c, f, false);
    if (lane) lanePublish(k, lane);
    else coursePublishStep(k);
    if (k->held != GEAS_OK) return fromC(k->held);
    if (!c->autoparkDsn) return Status::Ok;
    if (settleDelivery(c) && courseCut(c)) {
        k->isRefused = 1;
        return Status::State;
    }
    if (!c->autoparkDsn) return Status::Ok;
    autoparkMark(c);
    return autoparkFlush(c);
}

}  // namespace geas::rt
