// The break and everything it ends in: the state a break lands in, the
// remedy pass, the explicit break, and the reclaim of the heap. The pass
// runs no remedy yet, since no contract with one signs, but it keeps the
// shape the C runtime's remedy.c gives it: a break decided under a running
// body lands in Remedying and the outermost fulfillment drives the pass,
// which latches Broken and carries out a break left pending
#include <cstring>

#include "core.hpp"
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
    zeroValues(c->pledgeOk, d.npledges);
    if (c->pledgeOkSet && d.npledges > 0) memset(c->pledgeOkSet, 0, d.npledges);
    zeroValues(c->remedyErr, d.nremedies);
}

// The pass proper, owned by this thread from start to end
void runPass(GeasContract* c) {
    c->isRemedyActive = 1;
    c->remedyOwner = pthread_self();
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
    c->isRemedyActive = 0;
}

}  // namespace

bool remedyPassHere(const GeasContract* c) {
    return t_pass == c;
}

int32_t nextRemedy(const GeasContract*) {
    return -1;
}

void runRemedy(GeasContract*, uint32_t) {}

// Decided underneath a running body, a break always lands in Remedying: the
// body's own pledge has not latched yet and what is due is settled once the
// outermost fulfillment drives the pass
GeasContractState breakState(const GeasContract* c) {
    if (c->inThunk > 0) return GEAS_REMEDYING;
    return nextRemedy(c) >= 0 ? GEAS_REMEDYING : GEAS_BROKEN;
}

void remedyDrive(GeasContract* c) {
    if (c->isRemedyActive || c->inThunk > 0 || c->isReclaimed) return;
    // TODO: a published release hands the pass to whoever claims the row
    // An open episode rolls back before the pass chooses what is due
    if (c->state == GEAS_REMEDYING || c->state == GEAS_BROKEN) rollbackOpen(c);
    if (c->state != GEAS_REMEDYING) {
        // A break made inside a body on a contract with no pass to run left
        // only its reclaim behind
        if (c->isBreakPending) reclaim(c);
        return;
    }
    runPass(c);
    setState(c, GEAS_BROKEN);
    if (c->isBreakPending) reclaim(c);
    c->remedyCv.broadcast();
    deliveryWake(c);
}

Status breakExplicit(GeasContract* c) {
    if (c->state == GEAS_REMEDYING && c->isRemedyActive) {
        c->isBreakPending = 1;
        if (pthread_equal(c->remedyOwner, pthread_self()) || c->inThunk > 0) return Status::Ok;
        while (c->isRemedyActive) c->remedyCv.wait(c->mu.native());
        return Status::Ok;
    }
    eventCancel(c);
    bool isOpen = c->state == GEAS_SIGNED || c->state == GEAS_PARTIAL;
    // Inside a body the frame lives on the heap, so the break is noted and
    // the fulfillment the body runs in carries it out when it ends
    if (c->inThunk > 0) {
        if (isOpen) setState(c, breakState(c));
        if (!c->isReclaimed) c->isBreakPending = 1;
        return Status::Ok;
    }
    if (isOpen) setState(c, breakState(c));
    if (c->state == GEAS_REMEDYING) {
        c->isBreakPending = 1;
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
    c->vowVals = nullptr;
    c->fns = nullptr;
    free(c->bindings);
    c->bindings = nullptr;
    c->isReclaimed = 1;
    c->isBreakPending = 0;
    Guard guard(c->cancelMu);
    __atomic_fetch_or(&c->cancelBits, CancelGone, __ATOMIC_ACQ_REL);
}

// The state lands after the heap is marked gone
void reclaim(GeasContract* c) {
    bool wasReclaimed = c->isReclaimed;
    // TODO: an armed autopark writes the row the break leaves behind here
    reclaimHeap(c);
    setState(c, GEAS_BROKEN);
    if (!wasReclaimed) emitEvent(c, GEAS_EVENT_RECLAIMED, nullptr, c->state);
}

}  // namespace geas::rt
