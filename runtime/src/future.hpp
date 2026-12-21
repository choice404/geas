// GeasFuture, the receipt of one fulfillment and the pool's task in one
// struct: between the fulfill and the worker it carries the dispatch, the
// prepared frame, and the queue link, so queueing allocates nothing. The
// struct is plain heap on its instance's futures list until release or
// shutdown; the receipt and the queued task each hold it, and the last hold
// frees it. The queued task holds its instance too, see pool.cpp. A break
// forfeits every unwaited receipt to GEAS_ERR_STATE and clears its pointers
// into the instance heap first. The future lock ranks
// below the instance and the runtime
#pragma once

#include <geas/geas.h>

#include <cstdint>

#include "sync.hpp"

struct GeasFuture {
    GeasFuture* next;
    GeasContract* c;
    uint32_t pidx;
    GeasStatus status;
    // Completion is published once, atomically
    uint32_t done;
    uint32_t waited;
    GeasValue value;
    uint32_t refcnt;
    geas::rt::Mutex mu;
    geas::rt::CondVar cv;

    // ---- the core's fields from here on ----

    // The pool queue link, under the queue lock
    GeasFuture* qnext;
    GeasPledgeFn fn;

    // A worker is inside the body, under the instance lock
    uint8_t isRunning;
    // A break by the fulfillment's own body forfeited it; the worker
    // publishes the forfeit once its events are delivered
    uint8_t isForfeited;

    // The instance owned frame, one slot per parameter, and the refs copied
    // beside it with the trailing slots they write back from
    GeasValue* frame;
    size_t frameNargs;
    GeasRef* refs;
    GeasValue* refSlots;
    size_t nrefs;

    // CourseNode*: the pool node of a course entry or of one together call,
    // the course's own memory, never a receipt and never on futures
    uint8_t courseNode;
};

namespace geas::rt {

// A fresh receipt linked onto c, nullptr when it cannot be had. poolfuture.cpp
GeasFuture* futureNew(GeasContract* c);

// Drops one hold, freeing the struct with the last
void futureUnref(GeasFuture* f);

// Frees the struct whatever holds it, at instance teardown
void futureFree(GeasFuture* f);

// Publishes an outcome once; a forfeited receipt keeps its GEAS_ERR_STATE
void futureFinish(GeasFuture* f, GeasStatus st, const GeasValue* val);

// The break's side: an unwaited receipt forfeits and forgets the heap.
// Under the instance lock
void futureForfeit(GeasFuture* f);

// Whether the pool still holds it or no outcome exists yet
bool futureHeld(GeasFuture* f);

// The receipt the pool worker on this thread runs, nullptr elsewhere
GeasFuture* runningFuture();
void setRunningFuture(GeasFuture* f);

// The receipt calls behind geas_future_*
Status futureWait(GeasFuture* f, GeasValue* out);
Status futureRelease(GeasFuture* f);

// The task one pool worker runs, fulfill.cpp
void runTask(GeasFuture* f);

}  // namespace geas::rt
