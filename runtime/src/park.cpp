// The park row written: the readiness rules for live work, the vows and Err
// payload columns, the row put through the store a dsn names, and
// geas_instance_park itself. A park leaves the instance live where it is;
// the row is the same one a resume and a claim read. Everything runs under
// the instance lock, the store opened, written, and closed while it is held
#include <cstdlib>
#include <cstring>

#include "core.hpp"
#include "future.hpp"
#include "park.hpp"
#include "store.hpp"
#include "wire.hpp"

namespace geas::rt {

namespace {

bool isZeroValue(const GeasValue& v) {
    static const GeasValue zero{};
    return memcmp(&v, &zero, sizeof(GeasValue)) == 0;
}

// The measured size of one value; no encoded value is empty, so a value
// measured as nothing is one past the node budget
Status valueSize(const GeasValue& v, size_t& need) {
    WireWriter writer;
    need = 0;
    Status st = writer.size(v, &need);
    if (st != Status::Ok) return st;
    return need == 0 ? Status::OOM : Status::Ok;
}

// n values back to back with no count, the decoder walking each one's own
// length, in one malloc'd buffer
Status encodeValues(const GeasValue* vals, size_t n, uint8_t** bufOut, size_t* lenOut) {
    size_t total = 0;
    for (size_t i = 0; i < n; i++) {
        size_t need = 0;
        Status st = valueSize(vals[i], need);
        if (st != Status::Ok) return st;
        total += need;
    }
    auto* buf = static_cast<uint8_t*>(malloc(total ? total : 1));
    if (!buf) return Status::OOM;
    size_t off = 0;
    for (size_t i = 0; i < n; i++) {
        size_t need = 0;
        (void)valueSize(vals[i], need);
        WireWriter::write(vals[i], buf + off);
        off += need;
    }
    *bufOut = buf;
    *lenOut = total;
    return Status::Ok;
}

// Per pledge a presence byte, then the Err payload when one is held
Status encodeErrs(const GeasContract* c, uint8_t** bufOut, size_t* lenOut) {
    uint32_t n = c->desc->npledges;
    size_t total = n;
    for (uint32_t i = 0; i < n; i++) {
        if (isZeroValue(c->pledgeErr[i])) continue;
        size_t need = 0;
        Status st = valueSize(c->pledgeErr[i], need);
        if (st != Status::Ok) return st;
        total += need;
    }
    auto* buf = static_cast<uint8_t*>(malloc(total ? total : 1));
    if (!buf) return Status::OOM;
    size_t off = 0;
    for (uint32_t i = 0; i < n; i++) {
        bool isPresent = !isZeroValue(c->pledgeErr[i]);
        buf[off++] = isPresent ? 1 : 0;
        if (!isPresent) continue;
        size_t need = 0;
        (void)valueSize(c->pledgeErr[i], need);
        WireWriter::write(c->pledgeErr[i], buf + off);
        off += need;
    }
    *bufOut = buf;
    *lenOut = total;
    return Status::Ok;
}

GeasString columnBytes(const uint8_t* p, size_t n) {
    return GeasString{const_cast<uint8_t*>(p), n};
}

GeasString columnText(const char* s) {
    return columnBytes(reinterpret_cast<const uint8_t*>(s), strlen(s));
}

// A receipt a park may snapshot: waited, or running in a retry wait or
// under an active remedy pass, whose state is durable already
bool receiptParks(const GeasContract* c, GeasFuture* f) {
    f->mu.lock();
    bool hasWaited = f->waited != 0;
    f->mu.unlock();
    if (hasWaited) return true;
    return f->isRunning && (c->flow.retryWaiting[f->pidx] || c->flow.isRemedyActive);
}

// The columns encoded and the row put
struct Columns {
    uint8_t* vows;
    size_t nvows;
    uint8_t* errs;
    size_t nerrs;
    uint8_t* flow;
    size_t nflow;
};

Status encodeColumns(const GeasContract* c, Columns& cols) {
    Status st = flowEncode(c, &cols.flow, &cols.nflow);
    if (st == Status::Ok && c->desc->nvows > 0) {
        st = encodeValues(c->vowVals, c->desc->nvows, &cols.vows, &cols.nvows);
    }
    if (st == Status::Ok && c->desc->npledges > 0) st = encodeErrs(c, &cols.errs, &cols.nerrs);
    return st;
}

Status putRow(GeasContract* c, GeasStore& s, const char* key, const Columns& cols) {
    const GeasContractDesc& d = *c->desc;
    GeasStoreParkRow row{};
    row.key = columnText(key);
    row.contract = columnText(d.name);
    row.version = static_cast<int64_t>(d.version);
    row.shape_hash = d.shape_hash;
    row.state = static_cast<int64_t>(c->state);
    row.signed_at = c->signedAt;
    row.vows = columnBytes(cols.vows, cols.nvows);
    row.latches = columnBytes(c->pledgeState, d.npledges);
    row.errs = columnBytes(cols.errs, cols.nerrs);
    row.subtxn = columnBytes(c->subTxn, d.nsubs);
    row.flow = columnBytes(cols.flow, cols.nflow);
    return storeParkPut(s, row);
}

}  // namespace

// An explicit break reclaimed the heap the vows and payloads live on; an
// automatic break keeps it and parks fine. A pledge body has no durable
// checkpoint until its outcome lands, while a remedy body records itself
// running and resumes owed
Status parkReady(GeasContract* c) {
    if (c->state == GEAS_UNSIGNED || eventParkBlocked(c)) return Status::State;
    if (c->desc->npledges > 0 && !c->fns) return Status::State;
    if (c->isReclaimed) return Status::State;
    if (c->flow.inThunk > 0 && !c->flow.isRemedyActive) return Status::State;
    for (GeasFuture* f = c->futures; f; f = f->next) {
        if (!receiptParks(c, f)) return Status::State;
    }
    for (uint32_t s = 0; c->subTxn && s < c->desc->nsubs; s++) {
        if (c->subTxn[s] == TxnOpen) return Status::State;
    }
    return Status::Ok;
}

Status parkWrite(GeasContract* c, const char* dsn, const char* key) {
    Columns cols{};
    Status st = encodeColumns(c, cols);
    GeasStore* s = nullptr;
    if (st == Status::Ok) st = storeOpen(*c->rt, dsn, &s);
    if (st == Status::Ok) st = putRow(c, *s, key, cols);
    storeClose(s);
    free(cols.vows);
    free(cols.errs);
    free(cols.flow);
    return st;
}

// A host thread waits while a delivery refuses the park; a snapshot during
// another thread's remedy wait goes ahead
Status instancePark(GeasContract* c, const char* dsn, const char* key) {
    InstanceGuard guard(c);
    awaitDelivery(c, Await::Park);
    tick(c);
    // A release already accepted hands the instance off and writes its own
    // last row once the body or the lane holding it ends; a park in between
    // would write a row behind that one
    Status st = c->flow.isReleasePending ? Status::State : parkReady(c);
    if (st == Status::Ok) st = parkWrite(c, dsn, key);
    if (st == Status::Ok) emitEvent(c, GEAS_EVENT_PARKED, nullptr, c->state);
    return st;
}

namespace {

// The NUL terminated copy of a String value, plain heap, nullptr on OOM
char* stringCopy(const GeasValue& v) {
    auto* p = static_cast<char*>(malloc(static_cast<size_t>(v.as.s.len) + 1));
    if (!p) return nullptr;
    if (v.as.s.len) memcpy(p, v.as.s.ptr, static_cast<size_t>(v.as.s.len));
    p[v.as.s.len] = 0;
    return p;
}

}  // namespace

Status instanceParkV(GeasContract* c, const GeasValue& dsn, const GeasValue& key) {
    char* d = stringCopy(dsn);
    char* k = stringCopy(key);
    Status st = d && k ? instancePark(c, d, k) : Status::OOM;
    free(d);
    free(k);
    return st;
}

Status instanceResumeV(GeasRuntime& rt, const GeasValue& dsn, const GeasValue& key,
                       uint64_t expectedHash, GeasContract** out) {
    char* d = stringCopy(dsn);
    char* k = stringCopy(key);
    Status st = d && k ? instanceResume(rt, d, k, expectedHash, out) : Status::OOM;
    free(d);
    free(k);
    return st;
}

}  // namespace geas::rt
