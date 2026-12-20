// A park row decoded onto a fresh instance, column by column: the vows in
// declaration order, each held to its declared tag, the latches byte for
// byte, each present Err payload onto the instance heap, the transactional
// fates, the store the dsn vow names with every schema reconciled, and the
// flow blob last, over the latches it describes. Then every value the row
// brought back is held to the registered type table before anything can
// reach the instance. Nothing else holds the instance, so no lock is taken
// but the heap's own
#include <cstring>

#include "amend.hpp"
#include "conform.hpp"
#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "owned.hpp"
#include "park.hpp"
#include "runtime.hpp"
#include "store.hpp"
#include "wire.hpp"

namespace geas::rt {

namespace {

// One value decoded from bytes at off, used its length, zero on a failure
Status decodeAt(GeasContract* c, const GeasString& bytes, size_t off, GeasValue& v,
                size_t& used) {
    used = 0;
    WireReader reader(c, bytes.ptr + off, bytes.len - off);
    Status st = reader.read(v);
    if (st != Status::Ok) {
        memset(static_cast<void*>(&v), 0, sizeof(v));
        return st;
    }
    used = bytes.len - off - reader.left();
    return Status::Ok;
}

// Exactly the declared count, no more and no less
Status resumeVows(GeasContract* c, const GeasString& vows) {
    const GeasContractDesc& d = *c->desc;
    if (d.nvows == 0) return vows.len != 0 ? Status::Type : Status::Ok;
    c->vowVals = reinterpret_cast<GeasValue*>(instanceBytes(c, d.nvows * sizeof(GeasValue)));
    if (!c->vowVals) return Status::OOM;
    memset(static_cast<void*>(c->vowVals), 0, d.nvows * sizeof(GeasValue));
    size_t off = 0;
    for (uint32_t i = 0; i < d.nvows; i++) {
        size_t used = 0;
        Status st = decodeAt(c, vows, off, c->vowVals[i], used);
        if (st == Status::Ok && c->vowVals[i].ty != d.vows[i].ty) st = Status::Type;
        if (st != Status::Ok) return st;
        off += used;
    }
    return off == vows.len ? Status::Ok : Status::Type;
}

Status resumeErrs(GeasContract* c, const GeasString& errs) {
    size_t off = 0;
    for (uint32_t i = 0; i < c->desc->npledges; i++) {
        if (off >= errs.len) return Status::Type;
        uint8_t present = errs.ptr[off++];
        if (present > 1) return Status::Type;
        if (present == 0) continue;
        size_t used = 0;
        Status st = decodeAt(c, errs, off, c->pledgeErr[i], used);
        if (st != Status::Ok) return st;
        off += used;
    }
    return off == errs.len ? Status::Ok : Status::Type;
}

// No pledge, so both columns hold nothing, the count the descriptor gives
Status resumeLatches(GeasContract* c, const GeasString& latches, const GeasString& errs) {
    uint32_t n = c->desc->npledges;
    if (n == 0) return latches.len != 0 || errs.len != 0 ? Status::Type : Status::Ok;
    if (latches.len != n) return Status::Type;
    for (uint32_t i = 0; i < n; i++) {
        if (latches.ptr[i] > PledgeBroken) return Status::Type;
        c->pledgeState[i] = latches.ptr[i];
    }
    return resumeErrs(c, errs);
}

// Closed episodes stay closed, a rollback kept apart from a commit; park
// refuses an open one, so the reader does too
Status resumeFates(GeasContract* c, const GeasString& subtxn) {
    uint32_t n = c->desc->nsubs;
    if (n == 0) return subtxn.len != 0 ? Status::Type : Status::Ok;
    c->subTxn = allocZeroedArray<uint8_t>(n);
    if (!c->subTxn) return Status::OOM;
    if (subtxn.len != n) return Status::Type;
    for (uint32_t i = 0; i < n; i++) {
        if (subtxn.ptr[i] == TxnOpen || subtxn.ptr[i] > TxnRolledBack) return Status::Type;
        c->subTxn[i] = subtxn.ptr[i];
    }
    return Status::Ok;
}

// A signal's payload, a pledge's Ok value and Err payload
Status checkItem(const GeasContract* c, uint32_t i) {
    const GeasContractDesc& d = *c->desc;
    const Flow& f = c->flow;
    uint32_t ret = d.item_types[i].ret;
    bool isOkSet = f.pledgeOkSet && f.pledgeOkSet[i];
    if (isSignal(d, i)) return isOkSet ? checkPayload(d, i, f.pledgeOk[i]) : Status::Ok;
    if (c->pledgeErr) {
        Status st = checkStoredErr(d, ret, c->pledgeErr[i]);
        if (st != Status::Ok) return st;
    }
    return isOkSet ? checkStoredOk(d, ret, f.pledgeOk[i]) : Status::Ok;
}

// Each course slot held to the type the slot table names for it, or to the
// structural facts for GEAS_NO_TYPE and a descriptor with none; a
// together's outcomes held to their pledge's return
Status checkCourse(const GeasContract* c) {
    const Course* k = c->course;
    if (!k) return Status::Ok;
    const GeasContractDesc& d = *c->desc;
    for (uint32_t s = 0; k->frame.slots && s < k->frame.nslots; s++) {
        Status st = conform(d, courseSlotType(d, s), k->frame.slots[s]);
        if (st != Status::Ok) return st;
    }
    for (uint32_t i = 0; k->join && i < k->joinN; i++) {
        const JoinCall& call = k->join[i];
        if (call.state != JoinDone || call.status != GEAS_OK) continue;
        Status st = checkReturn(d, call.pledge, call.value);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

}  // namespace

// The flow arrays come first, since the latches live among them; the flow
// blob replays last, the signing second in place for a row that has no
// millisecond stamp. The course is built before the blob, which fills its
// frame when the row carries one; a row without a frame leaves it at step 0
Status resumeRow(GeasContract* c, const GeasStoreParkRow& row) {
    Status st = flowInit(c);
    if (st == Status::Ok) st = resumeVows(c, row.vows);
    if (st == Status::Ok) st = resumeLatches(c, row.latches, row.errs);
    if (st == Status::Ok) st = resumeFates(c, row.subtxn);
    if (st == Status::Ok) st = storeSignOpen(*c->rt, *c->desc, c->vowVals, &c->store);
    if (st == Status::Ok) st = courseInit(c);
    if (st != Status::Ok) return st;
    c->signedAt = row.signed_at;
    st = flowDecode(c, row.flow.ptr, row.flow.len, runtimeNow(*c->rt));
    c->signedMs = c->flow.signedMs;
    return st;
}

// The latch, transaction, workflow, and course storage are built for the
// registered version first, then the row is decoded against the old name
// lists and mapped in. The store opens last, since the dsn vow it reads is
// one the mapping fills
Status resumeAmended(GeasContract* c, const GeasAmendDesc& a, const GeasStoreParkRow& row) {
    const GeasContractDesc& d = *c->desc;
    Status st = flowInit(c);
    if (st == Status::Ok && d.nsubs > 0) {
        c->subTxn = allocZeroedArray<uint8_t>(d.nsubs);
        if (!c->subTxn) st = Status::OOM;
    }
    if (st == Status::Ok) st = courseInit(c);
    if (st != Status::Ok) return st;
    c->signedAt = row.signed_at;
    st = amendApply(c, a, row, runtimeNow(*c->rt));
    if (st == Status::Ok) st = storeSignOpen(*c->rt, d, c->vowVals, &c->store);
    c->signedMs = c->flow.signedMs;
    return st;
}

Status checkInstance(const GeasContract* c) {
    const GeasContractDesc& d = *c->desc;
    if (!hasTypes(d)) return Status::Ok;
    for (uint32_t j = 0; c->vowVals && j < d.nvows; j++) {
        Status st = checkVow(d, j, c->vowVals[j]);
        if (st != Status::Ok) return st;
    }
    for (uint32_t i = 0; i < d.npledges; i++) {
        Status st = checkItem(c, i);
        if (st != Status::Ok) return st;
    }
    for (uint32_t r = 0; c->flow.remedyErr && r < d.nremedies; r++) {
        Status st = checkStoredErr(d, d.remedy_types[r].ret, c->flow.remedyErr[r]);
        if (st != Status::Ok) return st;
    }
    return checkCourse(c);
}

}  // namespace geas::rt
