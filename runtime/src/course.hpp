// The course of an engine driven contract: the compiler lowers its course
// block to a resumable function over a frame, and the engine drives it on
// the runtime's pool. Nothing is replayed, an entry jumps to the saved step
// with the saved slots.
//
// The run. Sign schedules the first entry. A pool worker takes the instance
// lock once and calls the course function with it held, so the function's
// slot writes, its pledge calls, and every operation it polls see one
// consistent instance; a pledge call adds no hold of its own, which is what
// lets a retry delay and the gaps between remedies release the lock for
// real. SUSPENDED lands the course WAITING; a signal's first delivery, its
// lapse, a tick that finds the frame's deadline due, or the last outcome of
// a together schedules the next entry. Only one thread is ever inside a
// course, and a reason to enter again that arrives while the function runs
// is kept in isWake and honored before the course is let go.
//
// The end. DONE finishes the course and STOPPED halts it on the frame's
// status. It is cancelled instead when the contract reaches Remedying or
// Broken, when a break is requested, or when one of its operations was
// refused for one of those reasons. The contract's own state is never set
// here; the requirements decide it.
//
// Locks. The instance lock covers the engine state and the frame. Readers
// that must not wait on a running course, geas_course_info and
// geas_course_wait, read the published block under the course's own leaf
// mutex. Files: course.cpp the run and the hooks, courseops.cpp the waits,
// coursehost.cpp the host surface and the checkpoint, coursejoin.cpp the
// together, courselane.cpp the lanes of a fork, courselanewait.cpp the
// lanes that wait
#pragma once

#include <geas/geas.h>

#include <cstddef>
#include <cstdint>

#include "future.hpp"
#include "status.hpp"
#include "sync.hpp"

namespace geas::rt {

// What a pool node that is not a receipt carries, GeasFuture::courseNode
enum : uint8_t {
    CourseNodeNone = 0,
    CourseNodeEntry = 1,
    CourseNodeJoin = 2,
    CourseNodeLane = 3,
};

struct Lane;

// Where one call of a together stands. Idle has not been handed to the
// pool, a call a park row brought back without its outcome reads Idle too
enum : uint32_t {
    JoinIdle = 0,
    JoinQueued = 1,
    JoinRunning = 2,
    JoinDone = 3,
};

// One call of a together. The node rides the pool queue the way a course
// entry does and carries no receipt hold; like every pool node it holds
// its instance's memory until its worker is done. args is the instance
// owned copy taken at the first poll; status and value are the outcome.
// canRelease says the body runs with the instance lock released; a pledge
// of a transactional subcontract keeps it. Under the instance lock but for the queue link
struct JoinCall {
    GeasFuture node;
    uint32_t pledge;
    uint32_t state;
    GeasValue* args;
    size_t nargs;
    uint8_t canRelease;
    GeasStatus status;
    GeasValue value;
};

// The engine side of a course, plain heap, everything but the published
// block under the instance lock.
//
// state is the GeasCourseState: RUNNING from the moment an entry is
// scheduled until it returns, WAITING while suspended, then one of the three
// ends. held is the status of an autopark write that failed, which the next
// operation answers. isRestored marks a frame read from a park row, and
// isReleaseCut a cancel only a published release explains, which the
// release's row records as still running.
//
// The together in flight, at most one: join holds joinN calls for the step
// joinStep. joinUnlocked counts bodies running with the instance lock
// released; they are inside inThunk like any body, and the course's own
// check for a caller inside a body subtracts them.
//
// The fork in flight, at most one, the lanes of a together with branches:
// fork holds its forkN lanes for the step forkStep. forkInflight counts
// lanes on the pool or on a worker and forkRunning the lanes inside their
// function, a lane whose body runs with the lock released among them; a
// waiting lane is in neither count. isForkRestored marks lanes a park row
// brought back, whose functions the next poll supplies. The fork is written
// under the instance lock and mu both, so geas_course_lane_info reads it
// under mu alone.
//
// pub is what the readers see, under mu, a leaf: the state, the step, the
// status, and the deadline. settling counts runs whose events are still
// being delivered, readers the host calls inside geas_course_info or
// geas_course_wait
struct Course {
    GeasCourseFrame frame;
    uint32_t state;
    uint8_t isEntered;
    uint8_t isQueued;
    uint8_t isExecuting;
    uint8_t isWake;
    uint8_t isDeferred;
    uint8_t isRefused;
    uint8_t isRestored;
    uint8_t isReleaseCut;
    GeasStatus held;
    GeasFuture task;

    JoinCall* join;
    uint32_t joinStep;
    uint32_t joinN;
    uint32_t joinDone;
    uint32_t joinInflight;
    uint32_t joinUnlocked;

    Lane* fork;
    uint32_t forkStep;
    uint32_t forkN;
    uint32_t forkInflight;
    uint32_t forkRunning;
    uint8_t isForkRestored;

    Mutex mu;
    CondVar cv;
    GeasCourseInfo pub;
    uint32_t settling;
    uint32_t readers;
};

// ---- the hooks the rest of the engine calls, course.cpp ----

// Builds the course and its zeroed slots on an unpublished instance, a
// contract with no course keeping nullptr
Status courseInit(GeasContract* c);
// Schedules the first entry, or enters a frame a row brought back at its
// saved step, or leaves an ended one as it is
void courseStart(GeasContract* c);
// A reason to poll again: a first delivery, a lapsed signal, a together's
// last outcome
void courseWake(GeasContract* c);
// The tick: a waiting course whose deadline fell due is entered again
void courseTick(GeasContract* c);
// A course not running now is cancelled, at Remedying, Broken, or a release
void courseStop(GeasContract* c);
// A release that failed to write its last row is withdrawn, and a course
// only its cancel cut runs again
void courseUnrelease(GeasContract* c);
// The heap went, and the slots with it
void courseReclaimed(GeasContract* c);
// An entry that found another thread delivering is queued again
void courseRedrive(GeasContract* c);
// The pool's entry for a course node, an entry, a together call, or a lane
void courseTask(GeasFuture* node);
void courseFree(GeasContract* c);

// Whether the course has to end now: the heap is gone, the contract left
// the live states, or a cancel was requested
bool courseCut(GeasContract* c);

// Whether this thread runs c's course function, and at its own level, not
// inside a body it called
bool courseRunningHere(const GeasContract* c);
bool courseLevelHere(const GeasContract* c);

// The course of c when the caller is its own function on the thread
// running it with f its frame, or a lane of its fork on the lane's worker
// with the lane's frame; nullptr for any other caller. courseMainOf answers
// the course function alone, for the operations a lane never runs
Course* courseOf(GeasContract* c, GeasCourseFrame* f);
Course* courseMainOf(GeasContract* c, GeasCourseFrame* f);

// What every operation does first: another thread's delivery waited out,
// the tick, a held autopark failure, then the cut
Status courseOpBegin(GeasContract* c);

// The step published to the readers at a checkpoint
void coursePublishStep(Course* k);

// Whether nothing of the course still runs or reads, for the free
bool courseIdle(GeasContract* c);

// The last row's view of the course, and the view put back after it
struct CourseSaved {
    uint32_t state;
    uint32_t status;
};
CourseSaved courseLastRow(GeasContract* c, bool isBreak);
void courseRestore(GeasContract* c, const CourseSaved& saved);

// ---- the together, coursejoin.cpp ----

void joinTask(JoinCall* call);
void joinClear(Course* k);
// The course's own wait for another thread's delivery, and the wait at a
// fulfillment's gate and after its retry delay; both answer whether they
// waited
bool courseAwaitDelivery(GeasContract* c);
bool settleDelivery(GeasContract* c);
// The body of a together call runs with the lock released
bool joinRelease(GeasContract* c);
void joinRetake(GeasContract* c);
bool inJoinBody();

}  // namespace geas::rt
