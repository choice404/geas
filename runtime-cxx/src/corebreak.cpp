// The break and everything it ends in: the state a break lands in, the
// remedy pass, the explicit break, and the reclaim of the heap, the shape
// the C runtime's remedy.c gives them. A break decided under a running body
// lands in Remedying and the outermost fulfillment drives the pass, which
// runs every remedy owed, latches Broken, and carries out a break left
// pending. One thread owns a pass from start to end; a break from another
// waits for it on remedyCv
#include <cstring>

#include "core.hpp"
#include "course.hpp"
#include "courselane.hpp"
#include "future.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// The instance whose pass this thread runs, nullptr elsewhere
thread_local const GeasContract* t_pass;

void zeroValues(GeasValue* vals, uint32_t n) {
    if (vals && n > 0) memset(static_cast<void*>(vals), 0, n * sizeof(GeasValue));
}

// The values kept beside the latches point into the heap about to go; the
// latches themselves stay for the partial surface
void zeroStored(GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    zeroValues(c->pledgeErr, d.npledges);
    zeroValues(c->flow.pledgeOk, d.npledges);
    if (c->flow.pledgeOkSet && d.npledges > 0) memset(c->flow.pledgeOkSet, 0, d.npledges);
    zeroValues(c->flow.remedyErr, d.nremedies);
}

// The pass proper, owned by this thread from start to end
void runPass(GeasContract* c) {
    c->flow.isRemedyActive = 1;
    c->flow.remedyOwner = pthread_self();
    // A host call waiting out a delivery stops at another thread's pass
    deliveryWake(c);
    const GeasContract* outer = t_pass;
    t_pass = c;
    for (;;) {
        int32_t r = nextRemedy(c);
        if (r < 0) break;
        runRemedy(c, static_cast<uint32_t>(r));
        if (nextRemedy(c) < 0) break;
        // Finished remedies are a snapshot boundary between bodies
        unlockInstance(c);
        lockInstance(c);
    }
    t_pass = outer;
    c->flow.isRemedyActive = 0;
}

}  // namespace

bool remedyPassHere(const GeasContract* c) {
    return t_pass == c;
}

// Decided underneath a running body, a break always lands in Remedying: the
// body's own pledge has not latched yet and what is due is settled once the
// outermost fulfillment drives the pass
GeasContractState breakState(const GeasContract* c) {
    if (c->flow.inThunk > 0) return GEAS_REMEDYING;
    return nextRemedy(c) >= 0 ? GEAS_REMEDYING : GEAS_BROKEN;
}

void remedyDrive(GeasContract* c) {
    // Nor while a lane of a fork is inside its function: the last lane to
    // end drives it
    if (c->flow.isRemedyActive || c->flow.inThunk > 0 || c->isReclaimed || lanesBusy(c)) return;
    // A published release hands the pass to whoever claims the row, and a
    // release a body left pending is carried out now that no body runs; a
    // break noted first keeps its pass
    if (releasePublished(c) && !c->flow.isBreakPending) {
        if (c->flow.isReleasePending) releaseCarry(c);
        return;
    }
    // An open episode rolls back before the pass chooses what is due
    if (c->state == GEAS_REMEDYING || c->state == GEAS_BROKEN) rollbackOpen(c);
    if (c->state != GEAS_REMEDYING) {
        // A break made inside a body on a contract with no pass to run left
        // only its reclaim behind
        if (c->flow.isBreakPending) reclaim(c);
        return;
    }
    runPass(c);
    setState(c, GEAS_BROKEN);
    if (c->flow.isBreakPending) reclaim(c);
    else if (c->flow.isReleasePending) releaseCarry(c);
    c->flow.remedyCv.broadcast();
    deliveryWake(c);
}

Status breakExplicit(GeasContract* c) {
    if (c->state == GEAS_REMEDYING && c->flow.isRemedyActive) {
        c->flow.isBreakPending = 1;
        if (pthread_equal(c->flow.remedyOwner, pthread_self()) || c->flow.inThunk > 0) return Status::Ok;
        while (c->flow.isRemedyActive) c->flow.remedyCv.wait(c->mu.native());
        return Status::Ok;
    }
    eventCancel(c);
    bool isOpen = c->state == GEAS_SIGNED || c->state == GEAS_PARTIAL;
    // Inside a body the frame lives on the heap, and so it is while a lane
    // of a fork runs, so the break is noted and the fulfillment the body
    // runs in, or the last lane to end, carries it out
    if (c->flow.inThunk > 0 || lanesBusy(c)) {
        if (isOpen) setState(c, breakState(c));
        if (!c->isReclaimed) c->flow.isBreakPending = 1;
        return Status::Ok;
    }
    if (isOpen) setState(c, breakState(c));
    if (c->state == GEAS_REMEDYING) {
        c->flow.isBreakPending = 1;
        remedyDrive(c);
        return Status::Ok;
    }
    reclaim(c);
    return Status::Ok;
}

void reclaimHeap(GeasContract* c) {
    for (GeasFuture* f = c->futures; f; f = f->next) futureForfeit(f);
    zeroStored(c);
    // The rows the episode wrote go before the heap they were read onto
    storeDetach(c);
    c->heap.freeAll();
    if (c->course) courseReclaimed(c);
    c->vowVals = nullptr;
    c->fns = nullptr;
    free(c->bindings);
    c->bindings = nullptr;
    c->isReclaimed = 1;
    c->flow.isBreakPending = 0;
    Guard guard(c->flow.cancelMu);
    __atomic_fetch_or(&c->flow.cancelBits, CancelGone, __ATOMIC_ACQ_REL);
}

// The state lands after the heap is marked gone
void reclaim(GeasContract* c) {
    bool wasReclaimed = c->isReclaimed;
    // An armed autopark writes the row the break leaves behind while the
    // heap it reads still stands
    breakLastRow(c);
    reclaimHeap(c);
    setState(c, GEAS_BROKEN);
    if (!wasReclaimed) emitEvent(c, GEAS_EVENT_RECLAIMED, nullptr, c->state);
}

}  // namespace geas::rt
