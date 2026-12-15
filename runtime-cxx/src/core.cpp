// The state transition, the sign's phase one refusal, the workflow arrays of
// a fresh instance, and the cancel word
#include "core.hpp"

#include <cstdlib>
#include <cstring>

#include "desc.hpp"
#include "owned.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

bool termBinds(const GeasTermDesc& t) {
    return t.within_ms > 0 || t.nafter > 0 || t.retry_count > 0;
}

bool hasTerms(const GeasContractDesc& d) {
    if (d.term_ms > 0) return true;
    for (uint32_t i = 0; d.pledge_terms && i < d.npledges; i++) {
        if (termBinds(d.pledge_terms[i])) return true;
    }
    for (uint32_t s = 0; d.sub_terms && s < d.nsubs; s++) {
        if (termBinds(d.sub_terms[s])) return true;
    }
    return false;
}

Status condsInit(GeasContract* c) {
    if (c->remedyCv.init() != Status::Ok) return Status::OOM;
    if (c->deliveryCv.init() != Status::Ok) {
        c->remedyCv.destroy();
        return Status::OOM;
    }
    bool isCancelCv = c->cancelCv.init() == Status::Ok;
    if (!isCancelCv || c->cancelMu.init(LockRank::Leaf) != Status::Ok) {
        if (isCancelCv) c->cancelCv.destroy();
        c->deliveryCv.destroy();
        c->remedyCv.destroy();
        return Status::OOM;
    }
    c->isFlowReady = 1;
    return Status::Ok;
}

Status pledgeArrays(GeasContract* c, uint32_t n) {
    if (n == 0) return Status::Ok;
    c->pledgeState = allocZeroedArray<uint8_t>(n);
    c->pledgeErr = allocZeroedArray<GeasValue>(n);
    c->pledgeOk = allocZeroedArray<GeasValue>(n);
    c->pledgeOkSet = allocZeroedArray<uint8_t>(n);
    c->latchSeq = allocZeroedArray<uint32_t>(n);
    c->pledgeLapsed = allocZeroedArray<uint8_t>(n);
    bool isWhole = c->pledgeState && c->pledgeErr && c->pledgeOk && c->pledgeOkSet &&
                   c->latchSeq && c->pledgeLapsed;
    return isWhole ? Status::Ok : Status::OOM;
}

Status remedyArrays(GeasContract* c, uint32_t n) {
    if (n == 0) return Status::Ok;
    c->remedyState = allocZeroedArray<uint8_t>(n);
    c->remedyStatus = allocZeroedArray<int32_t>(n);
    c->remedyLapsed = allocZeroedArray<uint8_t>(n);
    c->remedyErr = allocZeroedArray<GeasValue>(n);
    bool isWhole = c->remedyState && c->remedyStatus && c->remedyLapsed && c->remedyErr;
    return isWhole ? Status::Ok : Status::OOM;
}

}  // namespace

void setState(GeasContract* c, GeasContractState state) {
    GeasContractState oldState = c->state;
    c->state = state;
    if (oldState == state) return;
    emitEvent(c, GEAS_EVENT_STATE_CHANGED, nullptr, static_cast<uint32_t>(oldState));
    // TODO: an armed autopark marks the change, and a course stops at
    // Remedying or Broken
}

// A schema, a course, and a clock bind from the moment of signing, so an
// instance carrying one is refused until the core runs them. A signal only
// waits on geas_signal, and a remedy is held at the fulfillment it would
// compensate, see fulfillGate. TODO: each refusal goes as its part lands
Status signGate(const GeasContractDesc& d) {
    if (d.nschemas > 0 || d.course_fn) return Status::State;
    if (hasTerms(d)) return Status::State;
    return Status::Ok;
}

Status flowInit(GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    Status st = condsInit(c);
    if (st == Status::Ok) st = pledgeArrays(c, d.npledges);
    if (st == Status::Ok) st = remedyArrays(c, d.nremedies);
    return st;
}

void flowFree(GeasContract* c) {
    free(c->pledgeState);
    free(c->pledgeErr);
    free(c->pledgeOk);
    free(c->pledgeOkSet);
    free(c->latchSeq);
    free(c->pledgeLapsed);
    free(c->remedyState);
    free(c->remedyStatus);
    free(c->remedyLapsed);
    free(c->remedyErr);
    if (!c->isFlowReady) return;
    c->remedyCv.destroy();
    c->deliveryCv.destroy();
    c->cancelCv.destroy();
    c->cancelMu.destroy();
    c->isFlowReady = 0;
}

void publishCancel(GeasContract* c, uint32_t bits) {
    Guard guard(c->cancelMu);
    __atomic_fetch_or(&c->cancelBits, bits, __ATOMIC_ACQ_REL);
    c->cancelCv.broadcast();
}

void withdrawCancel(GeasContract* c, uint32_t bits) {
    Guard guard(c->cancelMu);
    __atomic_fetch_and(&c->cancelBits, ~bits, __ATOMIC_ACQ_REL);
}

// Only a published break enters the lifecycle here; a request leaves the
// body's outcome to latch like any other
void noteCancel(GeasContract* c) {
    if (!(cancelBits(c) & CancelBreak)) return;
    // TODO: a release left pending keeps the break out as well
    if (c->isReclaimed) return;
    eventCancel(c);
    c->isBreakPending = 1;
    if (c->state == GEAS_SIGNED || c->state == GEAS_PARTIAL) setState(c, GEAS_REMEDYING);
}

// Inside the instance's own remedy pass only a shutdown reads as a cancel,
// since a remedy is the work the cancel asked for
bool cancelRequested(GeasContract* c) {
    if (isShuttingDown(*c->rt)) return true;
    if (remedyPassHere(c)) return false;
    return (cancelBits(c) & CancelAny) != 0;
}

}  // namespace geas::rt
