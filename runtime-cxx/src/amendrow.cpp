// A park row read against the shape it was written under, the C runtime's
// amendrow.c. Nothing here reads the registered descriptor's tables: the
// counts come from the amends block's old name lists, and every column is
// decoded into an image indexed the way version N indexed it.
//
// The checks are the ones a plain resume runs that need no descriptor:
// latch, presence, and fate bytes in range, an open episode refused, a
// lapse only on a broken latch, a due time only with attempts saved, a
// course state the park writes, and nothing left over anywhere. A row whose
// counts disagree with the old lists, or whose bytes do not decode, is
// GEAS_ERR_TYPE
#include <cstdlib>
#include <cstring>

#include "amend.hpp"
#include "core.hpp"
#include "owned.hpp"
#include "wire.hpp"

namespace geas::rt {

namespace {

// A read past the end sticks and answers zero, so a section checks once at
// its end
struct RowIn {
    const uint8_t* buf;
    size_t len;
    size_t off;
    bool isBad;

    const uint8_t* take(size_t n) {
        if (isBad || len - off < n) {
            isBad = true;
            return nullptr;
        }
        const uint8_t* at = buf + off;
        off += n;
        return at;
    }
    uint8_t u8() {
        const uint8_t* at = take(1);
        return at ? at[0] : 0;
    }
    uint32_t u32() {
        const uint8_t* at = take(4);
        uint32_t v = 0;
        for (int i = 0; at && i < 4; i++) v |= static_cast<uint32_t>(at[i]) << (8 * i);
        return v;
    }
    uint64_t u64() {
        const uint8_t* at = take(8);
        uint64_t v = 0;
        for (int i = 0; at && i < 8; i++) v |= static_cast<uint64_t>(at[i]) << (8 * i);
        return v;
    }
    int64_t i64() { return static_cast<int64_t>(u64()); }
};

RowIn rowIn(const GeasString& s) {
    return RowIn{s.ptr, static_cast<size_t>(s.len), 0, false};
}

// One wire value onto the instance heap. A value that does not decode is a
// row that disagrees with its shape, GEAS_ERR_TYPE, unless memory ran out
Status inWire(RowIn& in, GeasContract* c, GeasValue& v) {
    if (in.isBad) return Status::Type;
    WireReader reader(c, in.buf + in.off, in.len - in.off);
    Status st = reader.read(v);
    if (st == Status::OOM) return st;
    if (st != Status::Ok) {
        memset(static_cast<void*>(&v), 0, sizeof(v));
        return Status::Type;
    }
    in.off = in.len - reader.left();
    return Status::Ok;
}

// A presence byte, then the value when present
Status inValue(RowIn& in, GeasContract* c, GeasValue& v, uint8_t* presentOut) {
    uint8_t present = in.u8();
    if (in.isBad || present > 1) return Status::Type;
    if (presentOut) *presentOut = present;
    if (!present) return Status::Ok;
    return inWire(in, c, v);
}

// n zeroed elements, nullptr for none; a failure sets isOOM
template <class T>
T* zalloc(size_t n, bool& isOOM) {
    if (n == 0) return nullptr;
    T* p = allocZeroedArray<T>(n);
    if (!p) isOOM = true;
    return p;
}

Status imageAlloc(AmendImage& img, const GeasAmendDesc& a) {
    bool isOOM = false;
    size_t items = a.nold_items;
    img.vows = zalloc<GeasValue>(a.nold_vows, isOOM);
    img.errs = zalloc<GeasValue>(items, isOOM);
    img.eligibleMs = zalloc<int64_t>(items, isOOM);
    img.lapsed = zalloc<uint8_t>(items, isOOM);
    img.latchSeq = zalloc<uint32_t>(items, isOOM);
    img.ok = zalloc<GeasValue>(items, isOOM);
    img.okSet = zalloc<uint8_t>(items, isOOM);
    img.retryAttempts = zalloc<uint32_t>(items, isOOM);
    img.retryDueMs = zalloc<int64_t>(items, isOOM);
    img.subEligibleMs = zalloc<int64_t>(a.nold_subs, isOOM);
    img.remedyState = zalloc<uint8_t>(a.nold_remedies, isOOM);
    img.remedyStatus = zalloc<int32_t>(a.nold_remedies, isOOM);
    img.remedyLapsed = zalloc<uint8_t>(a.nold_remedies, isOOM);
    img.remedyErr = zalloc<GeasValue>(a.nold_remedies, isOOM);
    return isOOM ? Status::OOM : Status::Ok;
}

// ---- the plain columns ----

Status decodeVows(GeasContract* c, const GeasAmendDesc& a, const GeasString& b, AmendImage& img) {
    RowIn in = rowIn(b);
    for (uint32_t i = 0; i < a.nold_vows; i++) {
        Status st = inWire(in, c, img.vows[i]);
        if (st != Status::Ok) return st;
    }
    return in.off == in.len ? Status::Ok : Status::Type;
}

// One latch byte per item, then one presence byte and an optional Err
// payload per item
Status decodeLatches(GeasContract* c, const GeasAmendDesc& a, const GeasStoreParkRow& row,
                     AmendImage& img) {
    if (row.latches.len != a.nold_items) return Status::Type;
    for (uint32_t i = 0; i < a.nold_items; i++) {
        if (row.latches.ptr[i] > PledgeBroken) return Status::Type;
    }
    img.latches = row.latches.ptr;
    RowIn in = rowIn(row.errs);
    for (uint32_t i = 0; i < a.nold_items; i++) {
        Status st = inValue(in, c, img.errs[i], nullptr);
        if (st != Status::Ok) return st;
    }
    return in.off == in.len ? Status::Ok : Status::Type;
}

// One fate byte per subcontract; an open episode never parks
Status decodeSubtxn(const GeasAmendDesc& a, const GeasStoreParkRow& row, AmendImage& img) {
    if (row.subtxn.len != a.nold_subs) return Status::Type;
    for (uint32_t s = 0; s < a.nold_subs; s++) {
        uint8_t fate = row.subtxn.ptr[s];
        if (fate == TxnOpen || fate > TxnRolledBack) return Status::Type;
    }
    img.subtxn = row.subtxn.ptr;
    return Status::Ok;
}

// ---- the workflow blob ----

// Through version 4 any negative stamp is the item not eligible yet, from
// version 5 that is INT64_MIN and every other stamp is verbatim
int64_t readStamp(int64_t stamp, uint32_t version) {
    if (version <= 4 && stamp < 0) return notEligible;
    return stamp;
}

Status checkItem(const AmendImage& img, uint32_t i) {
    if (img.lapsed[i] > 1) return Status::Type;
    if (img.lapsed[i] && img.latches[i] != PledgeBroken) return Status::Type;
    if (!img.retryAttempts[i] && img.retryDueMs[i]) return Status::Type;
    return Status::Ok;
}

Status decodeItems(GeasContract* c, const GeasAmendDesc& a, RowIn& in, uint32_t version,
                   AmendImage& img) {
    uint32_t n = in.u32();
    if (in.isBad || n != a.nold_items) return Status::Type;
    for (uint32_t i = 0; i < n; i++) {
        img.eligibleMs[i] = readStamp(in.i64(), version);
        img.lapsed[i] = in.u8();
        img.latchSeq[i] = in.u32();
        Status st = inValue(in, c, img.ok[i], &img.okSet[i]);
        if (st != Status::Ok) return st;
        if (version >= 3) {
            img.retryAttempts[i] = in.u32();
            img.retryDueMs[i] = in.i64();
        }
        st = checkItem(img, i);
        if (st != Status::Ok) return st;
    }
    return in.isBad ? Status::Type : Status::Ok;
}

// A remedy recorded as running stays running here and is settled once the
// resumed instance has its state
Status decodeRemedies(GeasContract* c, const GeasAmendDesc& a, RowIn& in, AmendImage& img) {
    uint32_t n = in.u32();
    if (in.isBad || n != a.nold_remedies) return Status::Type;
    for (uint32_t r = 0; r < n; r++) {
        uint8_t state = in.u8();
        img.remedyStatus[r] = static_cast<int32_t>(in.u32());
        img.remedyLapsed[r] = in.u8();
        Status st = inValue(in, c, img.remedyErr[r], nullptr);
        if (st != Status::Ok) return st;
        if (state > GEAS_REMEDY_FAILED || img.remedyLapsed[r] > 1) return Status::Type;
        img.remedyState[r] = state;
    }
    return in.isBad ? Status::Type : Status::Ok;
}

Status decodeCall(GeasContract* c, const GeasAmendDesc& a, RowIn& in, AmendCall& call) {
    call.item = in.u32();
    call.hasOutcome = in.u8();
    if (in.isBad || call.hasOutcome > 1 || call.item >= a.nold_items) return Status::Type;
    if (!call.hasOutcome) return Status::Ok;
    call.status = static_cast<GeasStatus>(in.u32());
    uint8_t present = 0;
    Status st = inValue(in, c, call.value, &present);
    if (st != Status::Ok) return st;
    if ((call.status == GEAS_OK) != (present == 1)) return Status::Type;
    return Status::Ok;
}

// The together in flight, its calls by N's item index; every call carries
// at least its item and its outcome byte
Status decodeJoin(GeasContract* c, const GeasAmendDesc& a, RowIn& in, AmendImage& img) {
    uint32_t step = in.u32();
    uint32_t n = in.u32();
    if (in.isBad) return Status::Type;
    if (n == 0) return step == 0 ? Status::Ok : Status::Type;
    if (n > (in.len - in.off) / 5) return Status::Type;
    img.join = allocZeroedArray<AmendCall>(n);
    if (!img.join) return Status::OOM;
    img.joinStep = step;
    img.njoin = n;
    for (uint32_t i = 0; i < n; i++) {
        Status st = decodeCall(c, a, in, img.join[i]);
        if (st != Status::Ok) return st;
    }
    return in.isBad ? Status::Type : Status::Ok;
}

// Every slot carries at least its presence byte, and every one is present
Status decodeSlots(GeasContract* c, RowIn& in, uint32_t nslots, AmendImage& img) {
    if (nslots > in.len - in.off) return Status::Type;
    if (nslots > 0) {
        img.frame.slots = allocZeroedArray<GeasValue>(nslots);
        if (!img.frame.slots) return Status::OOM;
    }
    img.frame.nslots = nslots;
    for (uint32_t i = 0; i < nslots; i++) {
        uint8_t isPresent = 0;
        Status st = inValue(in, c, img.frame.slots[i], &isPresent);
        if (st != Status::Ok) return st;
        if (!isPresent) return Status::Type;
    }
    return Status::Ok;
}

// The course frame, its slot count read from the frame itself since N's
// descriptor is not here; amend.cpp holds it against the registered one. A
// clock below zero sets a deadline below zero from version 5
Status decodeFrame(GeasContract* c, const GeasAmendDesc& a, RowIn& in, uint32_t version,
                   AmendImage& img) {
    uint8_t present = in.u8();
    if (in.isBad || present > 1) return Status::Type;
    if (!present) return Status::Ok;
    img.hasFrame = 1;
    img.courseHash = in.u64();
    img.courseState = in.u8();
    img.frame.step = in.u32();
    img.frame.status = in.u32();
    img.frame.wait_due_ms = in.i64();
    img.frame.wait_step = in.u32();
    uint32_t nslots = in.u32();
    if (in.isBad) return Status::Type;
    if (img.courseState < GEAS_COURSE_RUNNING || img.courseState > GEAS_COURSE_CANCELLED) {
        return Status::Type;
    }
    if (version <= 4 && img.frame.wait_due_ms < 0) return Status::Type;
    Status st = decodeSlots(c, in, nslots, img);
    if (st != Status::Ok) return st;
    st = decodeJoin(c, a, in, img);
    if (st != Status::Ok || version < 6) return st;
    return forkDecode(in.buf, in.len, in.off, img.frame.step, img.njoin, img.fork);
}

Status decodeHeader(RowIn& in, uint32_t& version, AmendImage& img) {
    const uint8_t* magic = in.take(4);
    if (!magic || memcmp(magic, "GFLW", 4) != 0) return Status::Type;
    version = in.u32();
    if (in.isBad || version < 2 || version > 6) return Status::Type;
    img.hasFlow = 1;
    img.signedMs = in.i64();
    img.termLapsed = in.u8();
    img.nextSeq = in.u32();
    if (in.isBad || img.termLapsed > 1) return Status::Type;
    return Status::Ok;
}

Status decodeFlow(GeasContract* c, const GeasAmendDesc& a, const GeasString& b, AmendImage& img) {
    if (b.len == 0) return Status::Ok;
    RowIn in = rowIn(b);
    uint32_t version = 0;
    Status st = decodeHeader(in, version, img);
    if (st == Status::Ok) st = decodeItems(c, a, in, version, img);
    if (st != Status::Ok) return st;
    uint32_t nsubs = in.u32();
    if (in.isBad || nsubs != a.nold_subs) return Status::Type;
    for (uint32_t s = 0; s < nsubs; s++) img.subEligibleMs[s] = readStamp(in.i64(), version);
    st = decodeRemedies(c, a, in, img);
    if (st == Status::Ok && version >= 4) st = decodeFrame(c, a, in, version, img);
    if (st != Status::Ok) return st;
    return in.off == in.len ? Status::Ok : Status::Type;
}

}  // namespace

void amendImageFree(AmendImage& img) {
    free(img.vows);
    free(img.errs);
    free(img.eligibleMs);
    free(img.lapsed);
    free(img.latchSeq);
    free(img.ok);
    free(img.okSet);
    free(img.retryAttempts);
    free(img.retryDueMs);
    free(img.subEligibleMs);
    free(img.remedyState);
    free(img.remedyStatus);
    free(img.remedyLapsed);
    free(img.remedyErr);
    free(img.frame.slots);
    free(img.join);
    free(img.fork.lanes);
    memset(static_cast<void*>(&img), 0, sizeof(img));
}

Status amendDecode(GeasContract* c, const GeasAmendDesc& a, const GeasStoreParkRow& row,
                   AmendImage& img) {
    memset(static_cast<void*>(&img), 0, sizeof(img));
    Status st = imageAlloc(img, a);
    if (st == Status::Ok) st = decodeVows(c, a, row.vows, img);
    if (st == Status::Ok) st = decodeLatches(c, a, row, img);
    if (st == Status::Ok) st = decodeSubtxn(a, row, img);
    if (st == Status::Ok) st = decodeFlow(c, a, row.flow, img);
    return st;
}

}  // namespace geas::rt
