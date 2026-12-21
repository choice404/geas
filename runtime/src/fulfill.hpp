// The fulfillment paths: the queued one behind geas_pledge_fulfill, the
// inline one a body's geas_pledge_fulfill_sync takes on a pool worker, and
// the frame and by reference arguments both share. Arguments are deep
// copied onto the instance on the caller's thread and checked against the
// pledge's parameter types; refs are written back on the thread that
// collects the outcome, the callbacks after every runtime lock is let go
#pragma once

#include <geas/geas.h>

#include <cstddef>

#include "status.hpp"

namespace geas::rt {

// One write back a ref callback carries out with no lock held, on a private
// copy of the slot's final value
struct WriteBackCall {
    GeasRef ref;
    GeasValue value;
};

// The callback write backs one delivery owes, in ref order, in one block
// with their string bytes behind them
struct WriteBackSet {
    WriteBackCall* calls;
    size_t ncalls;
};

// The frame a body sees, built and checked under the instance lock, taken
// back off the heap when either step fails. fulfillrefs.cpp
Status prepareFrame(GeasContract* c, uint32_t pidx, const GeasValue* args, size_t nargs,
                    const GeasRef* refs, size_t nrefs, GeasValue** out);

// Checks every slot against its ref, writes the plain refs in place, and
// sets the callbacks aside. Under the instance lock
Status writeBackTake(GeasContract* c, const GeasRef* refs, const GeasValue* slots, size_t nrefs,
                     WriteBackSet& set);

// Runs the callbacks set aside, with the instance lock released
void writeBackRun(GeasContract* c, WriteBackSet& set);

// The receipt form and the synchronous form. fulfill.cpp
GeasFuture* pledgeFulfill(GeasContract* c, const char* name, const GeasValue* args, size_t nargs,
                          const GeasRef* refs, size_t nrefs);
Status pledgeFulfillSync(GeasContract* c, const char* name, const GeasValue* args, size_t nargs,
                         const GeasRef* refs, size_t nrefs, GeasValue* out);

}  // namespace geas::rt
