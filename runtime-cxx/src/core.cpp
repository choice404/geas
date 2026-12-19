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

Status condsInit(GeasContract* c) {
    if (c->flow.remedyCv.init() != Status::Ok) return Status::OOM;
    if (c->flow.deliveryCv.init() != Status::Ok) {
        c->flow.remedyCv.destroy();
        return Status::OOM;
    }
    bool isCancelCv = c->flow.cancelCv.init() == Status::Ok;
    if (!isCancelCv || c->flow.cancelMu.init(LockRank::Leaf) != Status::Ok) {
        if (isCancelCv) c->flow.cancelCv.destroy();
        c->flow.deliveryCv.destroy();
        c->flow.remedyCv.destroy();
        return Status::OOM;
    }
    c->flow.isFlowReady = 1;
    return Status::Ok;
}

// An array of n stamps, every one not yet eligible
int64_t* stampArray(uint32_t n) {
    auto* stamps = static_cast<int64_t*>(malloc(n * sizeof(int64_t)));
    for (uint32_t i = 0; stamps && i < n; i++) stamps[i] = notEligible;
    return stamps;
}

Status pledgeArrays(GeasContract* c, uint32_t n) {
    if (n == 0) return Status::Ok;
    Flow& f = c->flow;
    c->pledgeState = allocZeroedArray<uint8_t>(n);
    c->pledgeErr = allocZeroedArray<GeasValue>(n);
    f.pledgeEligibleMs = stampArray(n);
    f.pledgeLapsed = allocZeroedArray<uint8_t>(n);
    f.pledgeOk = allocZeroedArray<GeasValue>(n);
    f.pledgeOkSet = allocZeroedArray<uint8_t>(n);
    f.latchSeq = allocZeroedArray<uint32_t>(n);
    f.retryAttempts = allocZeroedArray<uint32_t>(n);
    f.retryDueMs = allocZeroedArray<int64_t>(n);
    f.retryWaiting = allocZeroedArray<uint8_t>(n);
    bool isWhole = c->pledgeState && c->pledgeErr && f.pledgeEligibleMs && f.pledgeLapsed &&
                   f.pledgeOk && f.pledgeOkSet && f.latchSeq && f.retryAttempts &&
                   f.retryDueMs && f.retryWaiting;
    return isWhole ? Status::Ok : Status::OOM;
}

Status subArrays(GeasContract* c, uint32_t n) {
    if (n == 0) return Status::Ok;
    c->flow.subEligibleMs = stampArray(n);
    return c->flow.subEligibleMs ? Status::Ok : Status::OOM;
}

Status remedyArrays(GeasContract* c, uint32_t n) {
    if (n == 0) return Status::Ok;
    Flow& f = c->flow;
    f.remedyState = allocZeroedArray<uint8_t>(n);
    f.remedyStatus = allocZeroedArray<int32_t>(n);
    f.remedyLapsed = allocZeroedArray<uint8_t>(n);
    f.remedyErr = allocZeroedArray<GeasValue>(n);
    bool isWhole = f.remedyState && f.remedyStatus && f.remedyLapsed && f.remedyErr;
    return isWhole ? Status::Ok : Status::OOM;
}

}  // namespace

void setState(GeasContract* c, GeasContractState state) {
    GeasContractState oldState = c->state;
    c->state = state;
    if (oldState == state) return;
    emitEvent(c, GEAS_EVENT_STATE_CHANGED, nullptr, static_cast<uint32_t>(oldState));
    autoparkMark(c);
    // TODO: a course stops at Remedying or Broken
}

// A course drives itself from the moment of signing, so an instance
// carrying one is refused until the engine runs it. TODO: the course
Status signGate(const GeasContractDesc& d) {
    if (d.course_fn) return Status::State;
    return Status::Ok;
}

Status flowInit(GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    Status st = condsInit(c);
    if (st == Status::Ok) st = pledgeArrays(c, d.npledges);
    if (st == Status::Ok) st = subArrays(c, d.nsubs);
    if (st == Status::Ok) st = remedyArrays(c, d.nremedies);
    return st;
}

void flowFree(GeasContract* c) {
    Flow& f = c->flow;
    free(c->pledgeState);
    free(c->pledgeErr);
    free(f.pledgeEligibleMs);
    free(f.pledgeLapsed);
    free(f.pledgeOk);
    free(f.pledgeOkSet);
    free(f.latchSeq);
    free(f.retryAttempts);
    free(f.retryDueMs);
    free(f.retryWaiting);
    free(f.subEligibleMs);
    free(f.remedyState);
    free(f.remedyStatus);
    free(f.remedyLapsed);
    free(f.remedyErr);
    if (!f.isFlowReady) return;
    f.remedyCv.destroy();
    f.deliveryCv.destroy();
    f.cancelCv.destroy();
    f.cancelMu.destroy();
    f.isFlowReady = 0;
}

void publishCancel(GeasContract* c, uint32_t bits) {
    Guard guard(c->flow.cancelMu);
    __atomic_fetch_or(&c->flow.cancelBits, bits, __ATOMIC_ACQ_REL);
    c->flow.cancelCv.broadcast();
}

void withdrawCancel(GeasContract* c, uint32_t bits) {
    Guard guard(c->flow.cancelMu);
    __atomic_fetch_and(&c->flow.cancelBits, ~bits, __ATOMIC_ACQ_REL);
}

// Only a published break enters the lifecycle here; a request leaves the
// body's outcome to latch like any other
void noteCancel(GeasContract* c) {
    if (!(cancelBits(c) & CancelBreak)) return;
    if (c->isReclaimed || c->flow.isReleasePending) return;
    eventCancel(c);
    c->flow.isBreakPending = 1;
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
