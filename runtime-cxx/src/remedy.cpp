// The remedies: what is due, newest latch first, and one remedy's run to its
// end, the body handed its pledge's Ok value and run again while its retry
// term says so, the instance lock released across each delay. A remedy that
// fails is recorded and the pass moves on; nothing a remedy does stops the
// others. The pass itself, the break, and the reclaim live in corebreak.cpp.
// The order of every step is the C runtime's remedy.c
#include <cstring>

#include "clock.hpp"
#include "conform.hpp"
#include "core.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// A pledge whose writes sit in a transactional episode that did not commit
// needs no remedy, the rollback is its undo. An older row's closed episode
// counts as committed only when every pledge in it latched fulfilled
bool inUncommittedEpisode(const GeasContract* c, uint32_t pidx) {
    const GeasContractDesc& d = *c->desc;
    int32_t s = d.pledges[pidx].sub;
    if (s < 0 || static_cast<uint32_t>(s) >= d.nsubs || !d.sub_flags || !c->subTxn) return false;
    if ((d.sub_flags[s] & GEAS_SUB_TRANSACTIONAL) == 0) return false;
    if (c->subTxn[s] == TxnOpen || c->subTxn[s] == TxnRolledBack) return true;
    if (c->subTxn[s] != TxnDone) return false;
    return !subAll(c, static_cast<uint32_t>(s), PledgeFulfilled);
}

// Owed and not yet started: its pledge latched fulfilled
bool remedyDue(const GeasContract* c, uint32_t r) {
    if (c->flow.remedyState[r] != GEAS_REMEDY_IDLE) return false;
    uint32_t target = c->desc->remedies[r].target;
    if (c->pledgeState[target] != PledgeFulfilled) return false;
    return !inUncommittedEpisode(c, target);
}

void remedyFail(GeasContract* c, uint32_t r, Status st, const GeasValue* out, bool isLapsed) {
    Flow& f = c->flow;
    f.remedyState[r] = GEAS_REMEDY_FAILED;
    f.remedyStatus[r] = static_cast<int32_t>(st);
    f.remedyLapsed[r] = isLapsed ? 1 : 0;
    autoparkMark(c);
    memset(static_cast<void*>(&f.remedyErr[r]), 0, sizeof(GeasValue));
    if (st == Status::Ok && out && isErrResult(*out) && out->as.box) {
        f.remedyErr[r] = *static_cast<const GeasValue*>(out->as.box);
    }
    emitEvent(c, GEAS_EVENT_REMEDY_FAILED, c->desc->remedies[r].name, c->state);
}

// One delay with the lock released, never past the remedy's own deadline.
// False when its within ran out. Saturating, so a clock below zero or at
// either end of time reads the time left as it is
bool remedyWait(GeasContract* c, const GeasTermDesc& t, int64_t started, uint32_t attempt) {
    uint64_t delay = retryDelay(t, attempt);
    int64_t at = t.within_ms > 0 ? msAfter(started, t.within_ms) : INT64_MAX;
    uint64_t left = msUntil(at, runtimeNow(*c->rt));
    if (left == 0) return false;
    if (left < delay) delay = left;
    if (delay > 0) {
        unlockInstance(c);
        runtimeSleep(*c->rt, delay);
        lockInstance(c);
        if (c->flow.isBreakPending) eventCancel(c);
    }
    return runtimeNow(*c->rt) < at;
}

// The signed remedy binding, or the dispatch resolved at sign
Status callRemedy(GeasContract* c, uint32_t r, const GeasValue* args, size_t nargs,
                  GeasValue* out) {
    const Binding* b = instanceBinding(c, &c->desc->remedies[r]);
    if (b && b->userFn) return fromC(b->userFn(b->user, c, args, nargs, out));
    return fromC(c->remedyFns[r](c, args, nargs, out));
}

// One attempt: the body, the checked return, a break noted
Status remedyAttempt(GeasContract* c, uint32_t r, GeasValue* arg, size_t nargs, GeasValue& out) {
    out = GeasValue{};
    c->flow.inThunk++;
    Status st = callRemedy(c, r, nargs ? arg : nullptr, nargs, &out);
    c->flow.inThunk--;
    if (st == Status::Ok) st = checkRemedyReturn(*c->desc, r, out);
    if (st == Status::Type) out = GeasValue{};
    if (c->flow.isBreakPending) eventCancel(c);
    return st;
}

// The attempts after the argument passed, until one succeeds, the retries
// are spent, or the within runs out
void remedyAttempts(GeasContract* c, uint32_t r, GeasValue* arg, size_t nargs, int64_t started) {
    const GeasRemedyDesc& rd = c->desc->remedies[r];
    for (uint32_t attempt = 0;; attempt++) {
        GeasValue out{};
        Status st = remedyAttempt(c, r, arg, nargs, out);
        if (st == Status::Ok && !isErrResult(out)) {
            c->flow.remedyState[r] = GEAS_REMEDY_DONE;
            autoparkMark(c);
            emitEvent(c, GEAS_EVENT_REMEDY_DONE, rd.name, c->state);
            return;
        }
        if (!retryable(rd.terms, attempt, st, out)) {
            remedyFail(c, r, st, &out, false);
            return;
        }
        if (!remedyWait(c, rd.terms, started, attempt)) {
            remedyFail(c, r, st, &out, true);
            return;
        }
    }
}

}  // namespace

// Two remedies on one pledge run in declaration order
int32_t nextRemedy(const GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    int32_t best = -1;
    uint32_t bestSeq = 0;
    for (uint32_t r = 0; r < d.nremedies; r++) {
        if (!remedyDue(c, r)) continue;
        uint32_t seq = c->flow.latchSeq[d.remedies[r].target];
        if (best >= 0 && seq <= bestSeq) continue;
        best = static_cast<int32_t>(r);
        bestSeq = seq;
    }
    return best;
}

// The host clock runs between remedies, before this one starts. A remedy
// that takes its pledge's Ok value and finds none, or one that does not
// conform to its parameter, fails before its body runs. An armed autopark
// records the remedy as running before its body, so a crash inside the
// body resumes it owed
void runRemedy(GeasContract* c, uint32_t r) {
    const GeasRemedyDesc& rd = c->desc->remedies[r];
    Flow& f = c->flow;
    int64_t started = runtimeNow(*c->rt);
    f.remedyState[r] = GEAS_REMEDY_RUNNING;
    autoparkMark(c);
    emitEvent(c, GEAS_EVENT_REMEDY_STARTED, rd.name, c->state);
    if (rd.has_param && !f.pledgeOkSet[rd.target]) {
        remedyFail(c, r, Status::Type, nullptr, false);
        return;
    }
    autoparkFlush(c);
    GeasValue arg{};
    if (rd.has_param) arg = f.pledgeOk[rd.target];
    size_t nargs = rd.has_param ? 1 : 0;
    if (nargs && checkRemedyArg(*c->desc, r, arg) != Status::Ok) {
        remedyFail(c, r, Status::Type, nullptr, false);
        return;
    }
    remedyAttempts(c, r, &arg, nargs, started);
}

// Nothing else can reach the instance yet, so no lock is taken
void remedySettle(GeasContract* c) {
    Flow& f = c->flow;
    bool isPassOpen = c->state == GEAS_REMEDYING;
    for (uint32_t r = 0; r < c->desc->nremedies; r++) {
        if (f.remedyState[r] != GEAS_REMEDY_RUNNING) continue;
        f.remedyState[r] = isPassOpen ? GEAS_REMEDY_IDLE : GEAS_REMEDY_FAILED;
        f.remedyStatus[r] = static_cast<int32_t>(isPassOpen ? GEAS_OK : GEAS_ERR_STATE);
        f.remedyLapsed[r] = 0;
        memset(static_cast<void*>(&f.remedyErr[r]), 0, sizeof(GeasValue));
    }
}

}  // namespace geas::rt
