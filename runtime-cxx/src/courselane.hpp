// The lanes of a fork, the branches of a together block, the C runtime's
// courselane.c and courselanerow.c. A fork is one course step whose lanes
// run at once, each a resumable function of its own over a frame of its own
// whose slots are the course's. See courselane.cpp for the run, the cut,
// the drain barrier, and the locks
#pragma once

#include <geas/geas.h>

#include <cstddef>
#include <cstdint>

#include "future.hpp"
#include "status.hpp"

namespace geas::rt {

struct Course;

// One lane of a fork. The node rides the pool queue the way a together call
// does and carries no hold. frame is the lane's own, its slots the course's,
// and fn, firstStep, and lastStep the lane as the poll named it; a lane a
// park row brought back has no fn until the course polls the fork again.
// state is a GeasCourseLaneState, isQueued says the node is on the pool or
// on a worker, and canRelease that the call the lane is making runs its
// body with the instance lock released. pub is what geas_course_lane_info
// reads, under the course's mu. Everything else is under the instance lock
struct Lane {
    GeasFuture node;
    GeasCourseFrame frame;
    GeasCourseFn fn;
    uint32_t firstStep;
    uint32_t lastStep;
    uint32_t state;
    uint8_t isQueued;
    uint8_t canRelease;
    GeasCourseLaneInfo pub;
};

// One lane as a park row carries it, and the fork section around them;
// lanes is plain heap its holder frees
struct LaneRow {
    uint8_t state;
    uint32_t step;
    uint32_t status;
};

struct ForkRow {
    uint32_t step;
    uint32_t n;
    LaneRow* lanes;
};

// ---- the fork engine, courselane.cpp ----

// One lane on a pool worker, no lock held
void laneTask(Lane* lane);

// The lane whose function runs on this thread when f is its frame, and
// whether this thread runs a lane of c at the lane's own level
Lane* laneOf(GeasContract* c, GeasCourseFrame* f);
bool laneLevelHere(const GeasContract* c);

// The pair that brackets a lane's pledge body the way the together pair
// does: release answers true when it let the lock go, retake true when it
// took back a lane's. bodyHere says this thread runs a lane's body with the
// lock released
bool laneRelease(GeasContract* c);
bool laneRetake(GeasContract* c);
bool laneBodyHere();

// Whether the call about to run releases the lock, and the drain barrier
void laneBeforeCall(GeasContract* c, uint32_t pledge);

// A lane is inside its function, the moment no remedy pass and no reclaim
// may run
bool lanesBusy(const GeasContract* c);

// The lane's step and state published to the readers
void lanePublish(Course* k, Lane* lane);

// The slots the lanes alias dropped with the heap, the fork dropped, and
// lanes a park row carried put back
void forkReclaimed(Course* k);
void forkClear(Course* k);
Status forkRestore(Course* k, const ForkRow& row);

// The course's poll of a fork and the host's read of one lane
Status courseFork(GeasContract* c, GeasCourseFrame* f, const GeasCourseLane* lanes,
                  size_t nlanes, uint32_t* ready, uint32_t* fired);
Status laneInfo(GeasContract* c, uint32_t lane, GeasCourseLaneInfo* out);
bool laneInfoFits(const GeasCourseLaneInfo* out);

// ---- the row, courselanerow.cpp ----

// The fork section of a flow blob of version 6, read at off and moved past
// it into out, whose lanes the caller frees whatever the answer. frameStep
// and njoin are the frame's step and the together section's call count
// read just before it. Type for a section that does not hold up, OOM
Status forkDecode(const uint8_t* buf, size_t len, size_t& off, uint32_t frameStep,
                  uint32_t njoin, ForkRow& out);

}  // namespace geas::rt
