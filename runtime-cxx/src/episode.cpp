// The store side of an instance's life: the connection a schema bearing
// contract opens at sign and closes at reclaim, and the episode of each
// transactional subcontract. An episode opens lazily at the first
// fulfillment of one of its pledges, commits when the last of them latches
// Ok, and rolls back at the first Err, a failure, or a break before the
// commit, so no half written episode survives. Everything here runs under
// the instance lock, the C runtime's txn_before and txn_after in runtime.c
#include <cstdio>
#include <cstdlib>

#include "core.hpp"
#include "owned.hpp"
#include "store.hpp"

namespace geas::rt {

namespace {

// The subcontract pidx belongs to when that subcontract is transactional,
// -1 for a loose pledge, an index outside the table, or no flag at all
int32_t pledgeTxnSub(const GeasContractDesc& d, uint32_t pidx) {
    if (pidx >= d.npledges) return -1;
    int32_t s = d.pledges[pidx].sub;
    if (s < 0 || static_cast<uint32_t>(s) >= d.nsubs) return -1;
    if (!d.sub_flags) return -1;
    if ((d.sub_flags[s] & GEAS_SUB_TRANSACTIONAL) == 0) return -1;
    return s;
}

// The episode pidx would run in, -1 when none applies to this instance
int32_t episodeOf(const GeasContract* c, uint32_t pidx) {
    if (!c->subTxn || !c->store) return -1;
    return pledgeTxnSub(*c->desc, pidx);
}

}  // namespace

bool pledgeInTxn(const GeasContractDesc& d, uint32_t pidx) {
    return pledgeTxnSub(d, pidx) >= 0;
}

// The fate slots come first, all TxnNone, then the connection
Status storeAttach(GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    if (d.nsubs > 0) {
        c->subTxn = allocZeroedArray<uint8_t>(d.nsubs);
        if (!c->subTxn) return Status::OOM;
    }
    return storeSignOpen(*c->rt, d, c->vowVals, &c->store);
}

// A rollback the backend refuses closes the connection, releasing its
// locks; the fate reads rolled back either way
void rollbackOpen(GeasContract* c) {
    if (!c->subTxn) return;
    for (uint32_t s = 0; s < c->desc->nsubs; s++) {
        if (c->subTxn[s] != TxnOpen) continue;
        if (c->store && storeRollback(*c->store) != Status::Ok) {
            fprintf(stderr, "[libgeasrt] rollback failed for %s\n", c->desc->name);
            storeClose(c->store);
            c->store = nullptr;
        }
        c->subTxn[s] = TxnRolledBack;
    }
}

void storeDetach(GeasContract* c) {
    rollbackOpen(c);
    storeClose(c->store);
    c->store = nullptr;
}

// A resolved episode refuses another run; a begin the backend refuses
// leaves the episode unopened and rides back as its status
Status episodeBefore(GeasContract* c, uint32_t pidx) {
    int32_t s = episodeOf(c, pidx);
    if (s < 0) return Status::Ok;
    if (c->subTxn[s] >= TxnDone) return Status::State;
    if (c->subTxn[s] == TxnOpen) return Status::Ok;
    Status st = storeBegin(*c->store);
    if (st != Status::Ok) return st;
    c->subTxn[s] = TxnOpen;
    return Status::Ok;
}

// The commit point is subAll over the fulfilled latch, the predicate the
// requirements read, so it never drifts from the subcontract's own
// fulfillment. A commit the backend refuses is Store, the episode rolled back
Status episodeAfter(GeasContract* c, uint32_t pidx, Status st, const GeasValue* out) {
    int32_t s = episodeOf(c, pidx);
    if (s < 0 || c->subTxn[s] != TxnOpen) return st;
    // A nested break leaves the outer body's writes in the episode until
    // that body returns and the outermost fulfillment rolls it back
    if (!isLive(c) && c->flow.inThunk > 0) return st;
    if (st != Status::Ok || (out && isErrResult(*out)) || !isLive(c)) {
        rollbackOpen(c);
        return st;
    }
    if (!subAll(c, static_cast<uint32_t>(s), PledgeFulfilled)) return st;
    if (storeCommit(*c->store) != Status::Ok) {
        rollbackOpen(c);
        return Status::Store;
    }
    c->subTxn[s] = TxnDone;
    return st;
}

}  // namespace geas::rt
