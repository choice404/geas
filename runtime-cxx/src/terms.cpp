// The terms a declaration trails: eligibility, the deadlines, and the gate
// they put in front of a body. Every item carries the moment it became
// eligible, stamped at sign when it waits on nothing and otherwise when the
// last thing it waits on latched fulfilled. A deadline counted from that
// stamp lapses the item, a broken latch with no Err payload and a mark
// saying why. Nothing owns a timer: every entry point that reads or moves
// an instance ticks first, and a tick applies whatever is due in deadline
// order, earliest first, the policy evaluated after each. The order of every
// check is the C runtime's terms.c
#include "clock.hpp"
#include "amend.hpp"
#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// Whether everything a term waits on latched fulfilled; no term, or one
// with no after, waits on nothing
bool afterLanded(const GeasContract* c, const GeasTermDesc* t) {
    if (!t) return true;
    for (uint32_t i = 0; i < t->nafter; i++) {
        const GeasItemRef& r = t->after[i];
        if (r.kind == GEAS_REF_SUB) {
            if (!subAll(c, r.index, PledgeFulfilled)) return false;
        } else if (c->pledgeState[r.index] != PledgeFulfilled) {
            return false;
        }
    }
    return true;
}

bool subHasPending(const GeasContract* c, uint32_t s) {
    const GeasContractDesc& d = *c->desc;
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (d.pledges[i].sub != static_cast<int32_t>(s)) continue;
        if (c->pledgeState[i] == PledgePending) return true;
    }
    return false;
}

enum class DueKind : uint8_t { None, Pledge, Sub, Term };

struct Due {
    DueKind kind;
    uint32_t index;
    int64_t at;
};

// A strictly earlier deadline wins, so a tie goes to what was offered first
void dueOffer(Due& best, DueKind kind, uint32_t index, int64_t at) {
    if (best.kind != DueKind::None && at >= best.at) return;
    best = Due{kind, index, at};
}

void duePledges(const GeasContract* c, Due& best) {
    const GeasContractDesc& d = *c->desc;
    const Flow& f = c->flow;
    for (uint32_t i = 0; d.pledge_terms && i < d.npledges; i++) {
        uint64_t within = d.pledge_terms[i].within_ms;
        if (within == 0 || f.pledgeEligibleMs[i] == notEligible) continue;
        if (c->pledgeState[i] != PledgePending) continue;
        dueOffer(best, DueKind::Pledge, i, msAfter(f.pledgeEligibleMs[i], within));
    }
}

// The earliest deadline still running: a pending pledge or signal, a
// subcontract with something unlatched, the term while not Fulfilled
Due nextDue(const GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    const Flow& f = c->flow;
    Due best{DueKind::None, 0, 0};
    duePledges(c, best);
    for (uint32_t s = 0; d.sub_terms && s < d.nsubs; s++) {
        uint64_t within = d.sub_terms[s].within_ms;
        if (within == 0 || f.subEligibleMs[s] == notEligible) continue;
        if (!subHasPending(c, s)) continue;
        dueOffer(best, DueKind::Sub, s, msAfter(f.subEligibleMs[s], within));
    }
    if (d.term_ms > 0 && !f.termLapsed && c->state != GEAS_FULFILLED) {
        dueOffer(best, DueKind::Term, 0, msAfter(f.signedMs, d.term_ms));
    }
    return best;
}

void lapseSub(GeasContract* c, uint32_t s) {
    const GeasContractDesc& d = *c->desc;
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (d.pledges[i].sub != static_cast<int32_t>(s)) continue;
        if (c->pledgeState[i] == PledgePending) lapsePledge(c, i);
    }
}

// Stops the moment the contract leaves the live states, since what fell due
// after a break is moot. A term that ran out goes down the break road
void lapseDue(GeasContract* c, int64_t now) {
    while (isLive(c)) {
        Due due = nextDue(c);
        if (due.kind == DueKind::None || due.at > now) return;
        if (due.kind == DueKind::Term) {
            c->flow.termLapsed = 1;
            emitEvent(c, GEAS_EVENT_TERM_LAPSED, nullptr, c->state);
            setState(c, breakState(c));
            return;
        }
        if (due.kind == DueKind::Pledge) lapsePledge(c, due.index);
        else lapseSub(c, due.index);
        evalPolicy(c);
    }
}

// A contract with no terms never reads the clock past its sign
bool hasClock(const GeasContractDesc& d) {
    return d.pledge_terms || d.sub_terms || d.term_ms > 0;
}

// Whether pending pledge i waits on something under the instance's terms:
// its subcontract not yet eligible, or its own after not landed
bool pledgeHeld(const GeasContract* c, uint32_t i) {
    const GeasContractDesc& d = *c->desc;
    if (!isPledgeLoose(d, i) && c->flow.subEligibleMs[d.pledges[i].sub] == notEligible) {
        return true;
    }
    return !afterLanded(c, pledgeTerm(d, i));
}

}  // namespace

// An amended instance keeps the stamps its row carried, so a deadline keeps
// counting from where it started. A stamp the new terms no longer stand
// behind, on a subcontract with something pending or on a pending item
// whose after has not landed, is taken back, and every item with no stamp
// is then stamped now when its after has landed. Subcontracts go first
void recheckEligible(GeasContract* c, int64_t now) {
    const GeasContractDesc& d = *c->desc;
    Flow& f = c->flow;
    for (uint32_t s = 0; s < d.nsubs; s++) {
        if (f.subEligibleMs[s] == notEligible || !subHasPending(c, s)) continue;
        if (!afterLanded(c, subTerm(d, s))) f.subEligibleMs[s] = notEligible;
    }
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (f.pledgeEligibleMs[i] == notEligible || c->pledgeState[i] != PledgePending) continue;
        if (pledgeHeld(c, i)) f.pledgeEligibleMs[i] = notEligible;
    }
    refreshEligible(c, now);
}

void flowStart(GeasContract* c, int64_t now) {
    c->flow.signedMs = now;
    refreshEligible(c, now);
}

// A pledge inside a subcontract waits on its subcontract's stamp as well as
// its own after
void refreshEligible(GeasContract* c, int64_t now) {
    const GeasContractDesc& d = *c->desc;
    Flow& f = c->flow;
    for (uint32_t s = 0; s < d.nsubs; s++) {
        if (f.subEligibleMs[s] != notEligible) continue;
        if (afterLanded(c, subTerm(d, s))) f.subEligibleMs[s] = now;
    }
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (f.pledgeEligibleMs[i] != notEligible) continue;
        if (!isPledgeLoose(d, i) && f.subEligibleMs[d.pledges[i].sub] == notEligible) continue;
        if (afterLanded(c, pledgeTerm(d, i))) f.pledgeEligibleMs[i] = now;
    }
}

// Without a terms table nothing waits on anything, so the clock is left alone
void latched(GeasContract* c, uint32_t pidx, const GeasValue& ok) {
    Flow& f = c->flow;
    if (!f.pledgeOk) return;
    f.pledgeOk[pidx] = ok;
    f.pledgeOkSet[pidx] = 1;
    f.latchSeq[pidx] = ++f.nextSeq;
    const GeasContractDesc& d = *c->desc;
    if (!d.pledge_terms && !d.sub_terms) return;
    refreshEligible(c, runtimeNow(*c->rt));
}

// No Err payload exists for a lapse: the pledge's own error type has no say
// in a deadline. A course awaiting a signal that can no longer arrive polls
// again
void lapsePledge(GeasContract* c, uint32_t i) {
    c->pledgeState[i] = PledgeBroken;
    c->flow.pledgeLapsed[i] = 1;
    autoparkMark(c);
    emitEvent(c, GEAS_EVENT_LATCH_LAPSED, c->desc->pledges[i].name, c->state);
    if (c->course && isSignal(*c->desc, i)) courseWake(c);
}

void termsTick(GeasContract* c) {
    if (!hasClock(*c->desc)) return;
    lapseDue(c, runtimeNow(*c->rt));
}

// The question the lanes of a fork ask before a call: a deadline a tick
// would apply has come due while bodies in flight keep the tick standing
// down
bool deadlineDue(GeasContract* c) {
    if (!isLive(c) || !hasClock(*c->desc)) return false;
    Due due = nextDue(c);
    return due.kind != DueKind::None && due.at <= runtimeNow(*c->rt);
}

int64_t pledgeDeadline(const GeasContract* c, uint32_t pidx) {
    const GeasTermDesc* t = pledgeTerm(*c->desc, pidx);
    if (!t || t->within_ms == 0) return INT64_MAX;
    return msAfter(c->flow.pledgeEligibleMs[pidx], t->within_ms);
}

// Not yet eligible, already lapsed, or inside a retry wait another
// fulfillment runs or a park row carried, each refused before the body
Status termsGate(GeasContract* c, uint32_t pidx) {
    const Flow& f = c->flow;
    if (f.pledgeEligibleMs[pidx] == notEligible) return Status::State;
    if (f.pledgeLapsed[pidx]) return Status::State;
    if (f.retryWaiting[pidx]) return Status::State;
    if (f.retryAttempts[pidx] && runtimeNow(*c->rt) < f.retryDueMs[pidx]) return Status::State;
    return Status::Ok;
}

}  // namespace geas::rt
