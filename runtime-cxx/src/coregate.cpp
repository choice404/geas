// The lazy tick, the gate a fulfillment passes before its body runs, and the
// attempts. Each keeps the order of checks of the C runtime's terms.c, with
// the clock's parts as named hooks that pass today
#include <cstring>

#include "conform.hpp"
#include "core.hpp"
#include "desc.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// One body run, inThunk marking the instance as inside a body for exactly
// the span of the call, so a tick never breaks it underneath and a break
// never reclaims its frame
Status runBody(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame, size_t nargs,
               GeasValue* out) {
    memset(static_cast<void*>(out), 0, sizeof(*out));
    c->inThunk++;
    Status st = callPledge(c, pidx, fn, frame, nargs, out);
    c->inThunk--;
    return st;
}

// Whether a remedy compensates the pledge, so its Ok would owe a remedy pass
bool isRemedied(const GeasContractDesc& d, uint32_t pidx) {
    for (uint32_t r = 0; d.remedies && r < d.nremedies; r++) {
        if (d.remedies[r].target == pidx) return true;
    }
    return false;
}

}  // namespace

// A no op inside a body on this instance and during a delivery
void tick(GeasContract* c) {
    if (c->inThunk > 0 || eventRead(c)) return;
    if (isLive(c)) termsTick(c);
    remedyDrive(c);
    // TODO: a course ticks here
}

void termsTick(GeasContract*) {}

// The terms of a pledge: its window, its order, and the compensation its Ok
// would owe. TODO: within and after are read here, and a remedied pledge runs
// once the remedy pass does; until then it is refused rather than latched
// with a remedy a break could not run
Status termsGate(GeasContract* c, uint32_t pidx) {
    if (isRemedied(*c->desc, pidx)) return Status::State;
    return Status::Ok;
}

// Another thread's delivery is waited out first, so everything after reads
// the instance as it stands then
Status fulfillGate(GeasContract* c, uint32_t pidx) {
    awaitDelivery(c, Await::Live);
    if ((cancelBits(c) & (CancelBreak | CancelRelease)) || eventsBlocked(c)) {
        return Status::State;
    }
    if (isShuttingDown(*c->rt)) return Status::State;
    tick(c);
    if (!isLive(c)) return Status::State;
    if (pidx >= c->desc->npledges) return Status::Name;
    if (isSignal(*c->desc, pidx)) return Status::Type;
    return termsGate(c, pidx);
}

bool retryAfter(GeasContract*, uint32_t, uint32_t, Status, GeasValue*) {
    return false;
}

// Only the last attempt's outcome latches. An answer that does not conform
// to the declared return is that attempt's GEAS_ERR_TYPE and goes nowhere
Status runAttempts(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame,
                   size_t nargs, GeasValue* out) {
    for (uint32_t attempt = 0;; attempt++) {
        Status st = runBody(c, pidx, fn, frame, nargs, out);
        // A body that broke its own instance left nothing to latch
        if (c->isReclaimed) return Status::State;
        if (st == Status::Ok) st = checkReturn(*c->desc, pidx, *out);
        if (st == Status::Type) memset(static_cast<void*>(out), 0, sizeof(*out));
        if (!retryAfter(c, pidx, attempt, st, out)) return st;
    }
}

Status episodeBefore(GeasContract*, uint32_t) {
    return Status::Ok;
}

Status episodeAfter(GeasContract*, uint32_t, Status st, const GeasValue*) {
    return st;
}

}  // namespace geas::rt
