// Together, the calls of one course step run at once, the C runtime's
// coursejoin.c.
//
// The first poll of a together copies every call's arguments onto the
// instance, all of them before any call starts, and hands each call to the
// pool as its own node; the course suspends. A worker runs one call through
// the course's own fulfillment path and records the outcome on the call,
// and the worker that records the last one wakes the course, whose next poll
// of the step hands every value back in call order, or the first status
// that was not GEAS_OK.
//
// A pledge body runs with the instance lock released on the worker of a
// together call, the way a retry delay releases it, counted in inThunk the
// whole time; a pledge of a transactional subcontract keeps the lock across
// its body, so its open episode never shares a window with another body's
// store calls. Another thread's delivery is waited out on deliveryCv before
// a call starts, when its body returns, and after a retry delay. A call's
// worker holds the instance lock exactly once around the fulfillment
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "conform.hpp"
#include "core.hpp"
#include "course.hpp"
#include "courselane.hpp"
#include "courseops.hpp"
#include "desc.hpp"
#include "events.hpp"
#include "owned.hpp"
#include "runtime.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

// The together call this worker is running, nullptr elsewhere and while its
// body runs; t_released holds it across the body
thread_local JoinCall* t_call;
thread_local JoinCall* t_released;

// A call that has not started yet must never start once the course was cut,
// ended cancelled, or the runtime shuts down. Under the instance lock
bool callCut(GeasContract* c) {
    if (isShuttingDown(*c->rt)) return true;
    return courseCut(c) || c->course->state == GEAS_COURSE_CANCELLED;
}

// Every call one of this contract's pledges, by index, with its declared
// argument count
Status checkCalls(const GeasContract* c, const GeasCourseCall* calls, size_t ncalls,
                  const GeasValue* outs) {
    if (!calls || ncalls == 0 || !outs || ncalls > UINT32_MAX) return Status::Type;
    const GeasContractDesc& d = *c->desc;
    for (size_t i = 0; i < ncalls; i++) {
        if (calls[i].pledge >= d.npledges) return Status::Name;
        if (isSignal(d, calls[i].pledge)) return Status::Type;
        if (calls[i].nargs != d.pledges[calls[i].pledge].nargs) return Status::Type;
        if (calls[i].nargs > 0 && !calls[i].args) return Status::Type;
    }
    return Status::Ok;
}

// Whether the together in flight is the one polled now: same step, same
// calls. A frame a park row brought back carries its calls' pledges
bool joinMatches(const Course* k, uint32_t step, const GeasCourseCall* calls, size_t ncalls) {
    if (!k->join || k->joinStep != step || k->joinN != ncalls) return false;
    for (size_t i = 0; i < ncalls; i++) {
        if (k->join[i].pledge != calls[i].pledge) return false;
    }
    return true;
}

// The instance owned copy of one call's arguments, held to the pledge's
// parameter types before any call starts, so a together with one malformed
// argument runs no body at all. A copy refused is taken off the heap again
Status copyArgs(GeasContract* c, JoinCall* call, const GeasCourseCall& src) {
    call->nargs = src.nargs;
    if (src.nargs == 0) return Status::Ok;
    if (src.nargs > SIZE_MAX / sizeof(GeasValue)) return Status::OOM;
    HeapBlock* mark = c->heap.mark();
    auto* args = reinterpret_cast<GeasValue*>(instanceBytes(c, src.nargs * sizeof(GeasValue)));
    if (!args) return Status::OOM;
    memset(static_cast<void*>(args), 0, src.nargs * sizeof(GeasValue));
    Status st = Status::Ok;
    for (size_t j = 0; j < src.nargs && st == Status::Ok; j++) {
        st = deepCopy(c, src.args[j], args[j]);
    }
    if (st == Status::Ok) st = checkArgs(*c->desc, call->pledge, args, src.nargs);
    if (st != Status::Ok) {
        c->heap.release(mark);
        return st;
    }
    call->args = args;
    return Status::Ok;
}

void launch(GeasContract* c, JoinCall* call) {
    Course* k = c->course;
    call->node.c = c;
    call->node.courseNode = CourseNodeJoin;
    call->canRelease = pledgeInTxn(*c->desc, call->pledge) ? 0 : 1;
    call->state = JoinQueued;
    k->joinInflight++;
    poolEnqueue(*c->rt, &call->node);
}

Status joinAlloc(Course* k, uint32_t step, const GeasCourseCall* calls, size_t ncalls) {
    k->join = allocZeroedArray<JoinCall>(ncalls);
    if (!k->join) return Status::OOM;
    k->joinStep = step;
    k->joinN = static_cast<uint32_t>(ncalls);
    for (size_t i = 0; i < ncalls; i++) k->join[i].pledge = calls[i].pledge;
    return Status::Ok;
}

// Takes the together of this step in hand: the one in flight when it
// matches, a fresh one otherwise. Every idle call gets its arguments copied,
// all before the first of them starts. A together in flight at another step
// with a call still out is GEAS_ERR_STATE
Status joinOpen(GeasContract* c, uint32_t step, const GeasCourseCall* calls, size_t ncalls) {
    Course* k = c->course;
    if (k->join && !joinMatches(k, step, calls, ncalls)) {
        if (k->joinInflight > 0) return Status::State;
        joinClear(k);
    }
    if (!k->join) {
        Status st = joinAlloc(k, step, calls, ncalls);
        if (st != Status::Ok) return st;
    }
    for (size_t i = 0; i < ncalls; i++) {
        if (k->join[i].state != JoinIdle) continue;
        Status st = copyArgs(c, &k->join[i], calls[i]);
        if (st != Status::Ok) return st;
    }
    for (size_t i = 0; i < ncalls; i++) {
        if (k->join[i].state == JoinIdle) launch(c, &k->join[i]);
    }
    return Status::Ok;
}

// Hands the outcomes over once every call has one. A status the cut caused
// ends the course cancelled
Status joinClose(GeasContract* c, uint32_t* ready, GeasValue* outs) {
    Course* k = c->course;
    GeasStatus first = GEAS_OK;
    for (uint32_t i = 0; i < k->joinN && first == GEAS_OK; i++) first = k->join[i].status;
    if (first == GEAS_OK) {
        for (uint32_t i = 0; i < k->joinN; i++) outs[i] = k->join[i].value;
    }
    joinClear(k);
    autoparkMark(c);
    if (first != GEAS_OK) {
        if (courseCut(c)) k->isRefused = 1;
        return fromC(first);
    }
    *ready = GEAS_COURSE_READY;
    return Status::Ok;
}

}  // namespace

// ---- waiting out a delivery ----

// The course's own paths wait out another thread's delivery whole, a remedy
// pass's reservation included
bool courseAwaitDelivery(GeasContract* c) {
    return awaitDelivery(c, Await::All);
}

// A together call on its worker, the course function at its own level, or a
// lane at its own waits the way the course does; a host driven fulfillment waits out a
// delivery but not another thread's remedy pass
bool settleDelivery(GeasContract* c) {
    bool isCall = t_call && t_call->node.c == c;
    bool isCourse = isCall || courseLevelHere(c) || laneLevelHere(c);
    return awaitDelivery(c, isCourse ? Await::All : Await::Live);
}

// ---- the body without the lock ----

bool joinRelease(GeasContract* c) {
    JoinCall* call = t_call;
    if (!call || call->node.c != c || !call->canRelease) return laneRelease(c);
    c->course->joinUnlocked++;
    t_released = call;
    t_call = nullptr;
    unlockInstance(c);
    return true;
}

// The body has returned, so the wait below is the call's own and not a
// body's, which is why t_released goes before it
void joinRetake(GeasContract* c) {
    if (laneRetake(c)) return;
    lockInstance(c);
    JoinCall* call = t_released;
    t_released = nullptr;
    courseAwaitDelivery(c);
    c->course->joinUnlocked--;
    t_call = call;
}

bool inJoinBody() {
    return t_released != nullptr || laneBodyHere();
}

// ---- one call on its worker ----

// Nothing past the unlock touches the call: the course may drop it the
// moment the lock is free
void joinTask(JoinCall* call) {
    GeasContract* c = call->node.c;
    Course* k = c->course;
    lockInstance(c);
    courseAwaitDelivery(c);
    call->state = JoinRunning;
    GeasValue out{};
    Status st = Status::State;
    if (!callCut(c)) {
        t_call = call;
        st = courseFulfill(c, call->pledge, call->args, call->nargs, &out);
        t_call = nullptr;
    }
    call->status = toC(st);
    if (st == Status::Ok) call->value = out;
    call->state = JoinDone;
    k->joinInflight--;
    k->joinDone++;
    autoparkMark(c);
    if (k->joinDone == k->joinN) courseWake(c);
    unlockInstance(c);
}

void joinClear(Course* k) {
    free(k->join);
    k->join = nullptr;
    k->joinStep = 0;
    k->joinN = 0;
    k->joinDone = 0;
    k->joinInflight = 0;
}

Status courseTogether(GeasContract* c, GeasCourseFrame* f, const GeasCourseCall* calls,
                      size_t ncalls, uint32_t* ready, GeasValue* outs) {
    *ready = GEAS_COURSE_WAIT;
    Course* k = courseMainOf(c, f);
    if (!k) return Status::State;
    Status st = courseOpBegin(c);
    if (st != Status::Ok) return st;
    st = checkCalls(c, calls, ncalls, outs);
    if (st != Status::Ok) return st;
    st = joinOpen(c, f->step, calls, ncalls);
    if (st != Status::Ok) return st;
    if (k->joinDone < k->joinN) return Status::Ok;
    return joinClose(c, ready, outs);
}

}  // namespace geas::rt
