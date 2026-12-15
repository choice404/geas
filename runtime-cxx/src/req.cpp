// The per pledge latch and the requirements evaluator. A pledge latches on
// its first Ok, or Broken on an Err before any Ok, and never moves again;
// the contract state is recomputed after every outcome from the break,
// fulfill, and partial lines in that order. A written line is a postfix
// program over the atom table; a descriptor with no requirements data gets
// the structural default from its shape, through 255 items
#include "core.hpp"

namespace geas::rt {

namespace {

// The stack bound of one line. A written line needs at most 3 + 2 * 499
// slots over the parser's nesting, a synthesized default 2
constexpr int reqStackMax = 1024;

bool atomTrue(const GeasContract* c, const GeasReqAtom& a) {
    uint8_t want = a.kind == GEAS_ATOM_BROKEN ? PledgeBroken : PledgeFulfilled;
    if (a.sub >= 0) return subAll(c, static_cast<uint32_t>(a.sub), want);
    bool isPledge = a.pledge >= 0 && static_cast<uint32_t>(a.pledge) < c->desc->npledges;
    if (isPledge && c->pledgeState) return c->pledgeState[a.pledge] == want;
    return false;
}

// One operator on the stack; false for a program that over or underflows
bool applyOp(const GeasContract* c, const GeasReqOp& op, uint8_t* st, int& sp) {
    switch (op.op) {
    case GEAS_REQ_ATOM:
        if (sp >= reqStackMax || op.atom >= c->desc->natoms) return false;
        st[sp++] = atomTrue(c, c->desc->atoms[op.atom]) ? 1 : 0;
        return true;
    case GEAS_REQ_NOT:
        if (sp < 1) return false;
        st[sp - 1] = !st[sp - 1];
        return true;
    case GEAS_REQ_AND:
        if (sp < 2) return false;
        st[sp - 2] = st[sp - 2] && st[sp - 1];
        sp--;
        return true;
    case GEAS_REQ_OR:
        if (sp < 2) return false;
        st[sp - 2] = st[sp - 2] || st[sp - 1];
        sp--;
        return true;
    default:
        return false;
    }
}

// An empty line is a line the source did not write and never fires
bool evalLine(const GeasContract* c, const GeasReqOp* ops, uint32_t n) {
    uint8_t st[reqStackMax];
    int sp = 0;
    if (n == 0 || !ops) return false;
    for (uint32_t i = 0; i < n; i++) {
        if (!applyOp(c, ops[i], st, sp)) return false;
    }
    return sp == 1 && st[0];
}

// Every subcontract and every loose pledge latched want
bool defaultLine(const GeasContract* c, uint8_t want) {
    const GeasContractDesc& d = *c->desc;
    bool isSeen = false;
    if (!c->pledgeState) return false;
    for (uint32_t s = 0; s < d.nsubs; s++) {
        isSeen = true;
        if (!subAll(c, s, want)) return false;
    }
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (!isPledgeLoose(d, i)) continue;
        isSeen = true;
        if (c->pledgeState[i] != want) return false;
    }
    return isSeen;
}

bool defaultPartial(const GeasContract* c) {
    for (uint32_t s = 0; s < c->desc->nsubs; s++) {
        if (subAll(c, s, PledgeFulfilled)) return true;
    }
    return false;
}

bool isArmed(const GeasContract* c) {
    for (uint32_t i = 0; c->pledgeState && i < c->desc->npledges; i++) {
        if (c->pledgeState[i] == PledgeBroken) return true;
    }
    return false;
}

// The Ok value rides beside the latch with the order it landed in.
// TODO: an item waiting on this one becomes eligible here
void latched(GeasContract* c, uint32_t pidx, const GeasValue& ok) {
    if (!c->pledgeOk) return;
    c->pledgeOk[pidx] = ok;
    c->pledgeOkSet[pidx] = 1;
    c->latchSeq[pidx] = ++c->nextSeq;
}

}  // namespace

// A sub index outside the table reads as loose
bool isPledgeLoose(const GeasContractDesc& d, uint32_t i) {
    int32_t s = d.pledges[i].sub;
    return s < 0 || static_cast<uint32_t>(s) >= d.nsubs;
}

// An empty subcontract reads false both ways
bool subAll(const GeasContract* c, uint32_t s, uint8_t want) {
    const GeasContractDesc& d = *c->desc;
    bool isSeen = false;
    if (!c->pledgeState) return false;
    for (uint32_t i = 0; i < d.npledges; i++) {
        int32_t sub = d.pledges[i].sub;
        if (sub != static_cast<int32_t>(s) || static_cast<uint32_t>(sub) >= d.nsubs) continue;
        isSeen = true;
        if (c->pledgeState[i] != want) return false;
    }
    return isSeen;
}

// The break line arms only once something latched broken, so a line over
// negated atoms never tears down a contract nothing broke
void evalPolicy(GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    if (c->state == GEAS_BROKEN || c->state == GEAS_REMEDYING) return;
    bool isArmedNow = isArmed(c);
    bool hasTrees = d.has_reqs || d.natoms > 0 || d.nfulfill > 0 || d.npartial > 0 ||
                    d.nbreak > 0;
    bool brk, ful, par;
    if (hasTrees) {
        brk = isArmedNow && evalLine(c, d.req_break, d.nbreak);
        ful = evalLine(c, d.req_fulfill, d.nfulfill);
        par = evalLine(c, d.req_partial, d.npartial);
    } else {
        brk = isArmedNow && defaultLine(c, PledgeBroken);
        ful = defaultLine(c, PledgeFulfilled);
        par = defaultPartial(c);
    }
    if (brk) setState(c, breakState(c));
    else if (ful) setState(c, GEAS_FULFILLED);
    else if (par) setState(c, GEAS_PARTIAL);
    else setState(c, GEAS_SIGNED);
}

// The first Err's payload is kept beside the latch, a struct copy into the
// heap; a Result's Ok payload, or the value itself, rides the fulfilled one
void latchPledge(GeasContract* c, uint32_t pidx, const GeasValue& out) {
    if (!c->pledgeState || pidx >= c->desc->npledges) return;
    if (c->pledgeState[pidx] != PledgePending) return;
    const char* name = c->desc->pledges[pidx].name;
    if (isErrResult(out)) {
        c->pledgeState[pidx] = PledgeBroken;
        // TODO: an armed autopark marks the latch
        if (out.as.box) c->pledgeErr[pidx] = *static_cast<const GeasValue*>(out.as.box);
        emitEvent(c, GEAS_EVENT_LATCH_BROKEN, name, c->state);
        return;
    }
    static const GeasValue unit{};
    const GeasValue* ok = &out;
    if (out.ty == GEAS_TY_RESULT) ok = out.as.box ? static_cast<const GeasValue*>(out.as.box) : &unit;
    c->pledgeState[pidx] = PledgeFulfilled;
    latched(c, pidx, *ok);
    emitEvent(c, GEAS_EVENT_LATCH_FULFILLED, name, c->state);
}

}  // namespace geas::rt
