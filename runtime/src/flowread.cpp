// The flow blob read back, versions 2 through 6. Version 2 lacks the saved
// retries, which resume as zero with a full budget; version 3 ends after the
// remedies; version 4 adds the course frame at the tail; version 5 spells an
// item not yet eligible as INT64_MIN, every other stamp being the clock
// reading it was, where version 4 and older spell it as any negative stamp;
// version 6 is version 5 with the fork in flight after the together.
// An empty blob is a row from before the workflow state, and the state is
// rebuilt from the latches and the signing second the row does hold.
//
// Nothing is taken on trust: a count that disagrees with the registered
// descriptor, a flag past 1, a lapse on a latch that is not broken, a retry
// past its budget, or a byte left over is GEAS_ERR_TYPE, and a course frame
// written by another course, or on a contract with no course, is
// GEAS_ERR_VERSION. Everything runs on an
// instance nothing else can reach yet
#include <cstdlib>
#include <cstring>

#include "clock.hpp"
#include "core.hpp"
#include "course.hpp"
#include "courselane.hpp"
#include "desc.hpp"
#include "owned.hpp"
#include "park.hpp"
#include "wire.hpp"

namespace geas::rt {

namespace {

constexpr uint32_t flowVersion = 6;

// The last version whose stamps spell not eligible as any negative number
constexpr uint32_t flowNegativeUnstamped = 4;

// A cursor over the blob. A read past the end sticks and answers zero, so
// the decoder checks once per section
struct FlowIn {
    const uint8_t* buf;
    size_t len;
    size_t off;
    bool isBad;

    const uint8_t* take(size_t n);
    uint8_t u8();
    uint32_t u32();
    uint64_t u64();
    int64_t i64() { return static_cast<int64_t>(u64()); }
};

const uint8_t* FlowIn::take(size_t n) {
    if (isBad || len - off < n) {
        isBad = true;
        return nullptr;
    }
    const uint8_t* at = buf + off;
    off += n;
    return at;
}

uint8_t FlowIn::u8() {
    const uint8_t* at = take(1);
    return at ? at[0] : 0;
}

uint32_t FlowIn::u32() {
    const uint8_t* at = take(4);
    uint32_t v = 0;
    for (int i = 0; at && i < 4; i++) v |= static_cast<uint32_t>(at[i]) << (8 * i);
    return v;
}

uint64_t FlowIn::u64() {
    const uint8_t* at = take(8);
    uint64_t v = 0;
    for (int i = 0; at && i < 8; i++) v |= static_cast<uint64_t>(at[i]) << (8 * i);
    return v;
}

// A presence byte, then the value decoded onto the instance heap
Status getValue(FlowIn& in, GeasContract* c, GeasValue& v, uint8_t* presentOut) {
    uint8_t present = in.u8();
    if (in.isBad || present > 1) return Status::Type;
    if (presentOut) *presentOut = present;
    if (!present) return Status::Ok;
    WireReader reader(c, in.buf + in.off, in.len - in.off);
    Status st = reader.read(v);
    if (st != Status::Ok) {
        memset(static_cast<void*>(&v), 0, sizeof(v));
        return st;
    }
    in.off = in.len - reader.left();
    return Status::Ok;
}

int64_t readStamp(int64_t stamp, uint32_t version) {
    if (version <= flowNegativeUnstamped && stamp < 0) return notEligible;
    return stamp;
}

// A row cannot hold a pledge in its retry wait longer than the term itself
// would: now plus the delay the term gives the attempt the row says is next
Status getRetry(GeasContract* c, FlowIn& in, uint32_t i, int64_t now) {
    Flow& f = c->flow;
    f.retryAttempts[i] = in.u32();
    f.retryDueMs[i] = in.i64();
    const GeasTermDesc* t = pledgeTerm(*c->desc, i);
    uint32_t attempts = f.retryAttempts[i];
    if (attempts && (!t || attempts > t->retry_count || isSignal(*c->desc, i))) {
        return Status::Type;
    }
    if (!attempts && f.retryDueMs[i]) return Status::Type;
    if (!attempts) return Status::Ok;
    int64_t bound = msAfter(now, retryDelay(*t, attempts - 1));
    if (f.retryDueMs[i] > bound) f.retryDueMs[i] = bound;
    return Status::Ok;
}

Status getPledge(GeasContract* c, FlowIn& in, uint32_t i, uint32_t version, int64_t now) {
    Flow& f = c->flow;
    f.pledgeEligibleMs[i] = readStamp(in.i64(), version);
    f.pledgeLapsed[i] = in.u8();
    f.latchSeq[i] = in.u32();
    Status st = getValue(in, c, f.pledgeOk[i], &f.pledgeOkSet[i]);
    if (st != Status::Ok) return st;
    if (version >= 3) {
        st = getRetry(c, in, i, now);
        if (st != Status::Ok) return st;
    }
    // A lapse is a broken latch and nothing else
    if (f.pledgeLapsed[i] > 1) return Status::Type;
    if (f.pledgeLapsed[i] && c->pledgeState[i] != PledgeBroken) return Status::Type;
    return Status::Ok;
}

Status getPledges(GeasContract* c, FlowIn& in, uint32_t version, int64_t now) {
    uint32_t n = in.u32();
    if (in.isBad || n != c->desc->npledges) return Status::Type;
    for (uint32_t i = 0; i < n; i++) {
        Status st = getPledge(c, in, i, version, now);
        if (st != Status::Ok) return st;
    }
    return in.isBad ? Status::Type : Status::Ok;
}

// A remedy recorded as running stays running here; remedySettle decides
// what it resumes as once the instance has the row's state
Status getRemedies(GeasContract* c, FlowIn& in) {
    Flow& f = c->flow;
    uint32_t n = in.u32();
    if (in.isBad || n != c->desc->nremedies) return Status::Type;
    for (uint32_t r = 0; r < n; r++) {
        uint8_t state = in.u8();
        f.remedyStatus[r] = static_cast<int32_t>(in.u32());
        f.remedyLapsed[r] = in.u8();
        Status st = getValue(in, c, f.remedyErr[r], nullptr);
        if (st != Status::Ok) return st;
        if (state > GEAS_REMEDY_FAILED || f.remedyLapsed[r] > 1) return Status::Type;
        f.remedyState[r] = state;
    }
    return in.isBad ? Status::Type : Status::Ok;
}

// One call of a together the row caught in flight. A call with its
// outcome comes back done; one without comes back idle and starts again
// when the course polls the together at its step
Status getJoinCall(GeasContract* c, FlowIn& in, JoinCall& call) {
    call.pledge = in.u32();
    uint8_t hasOutcome = in.u8();
    if (in.isBad || hasOutcome > 1) return Status::Type;
    const GeasContractDesc& d = *c->desc;
    if (call.pledge >= d.npledges || isSignal(d, call.pledge)) return Status::Type;
    if (!hasOutcome) return Status::Ok;
    call.status = static_cast<GeasStatus>(in.u32());
    uint8_t present = 0;
    Status st = getValue(in, c, call.value, &present);
    if (st != Status::Ok) return st;
    if ((call.status == GEAS_OK) != (present == 1)) return Status::Type;
    call.state = JoinDone;
    c->course->joinDone++;
    return Status::Ok;
}

// Every call carries at least its pledge and its outcome byte
Status getJoin(GeasContract* c, FlowIn& in) {
    Course* k = c->course;
    uint32_t step = in.u32();
    uint32_t n = in.u32();
    if (in.isBad) return Status::Type;
    if (n == 0) return step == 0 ? Status::Ok : Status::Type;
    if (n > (in.len - in.off) / 5) return Status::Type;
    k->join = allocZeroedArray<JoinCall>(n);
    if (!k->join) return Status::OOM;
    k->joinStep = step;
    k->joinN = n;
    for (uint32_t i = 0; i < n; i++) {
        Status st = getJoinCall(c, in, k->join[i]);
        if (st != Status::Ok) return st;
    }
    return in.isBad ? Status::Type : Status::Ok;
}

// The fork a version 6 row caught in flight. Its lanes come back with their
// states and steps, and the course's next poll of the fork names their
// functions
Status getFork(GeasContract* c, FlowIn& in) {
    Course* k = c->course;
    ForkRow row{};
    Status st = forkDecode(in.buf, in.len, in.off, k->frame.step, k->joinN, row);
    if (st == Status::Ok) st = forkRestore(k, row);
    free(row.lanes);
    return st;
}

// The slots, every one present and decoded onto the instance heap
Status getSlots(GeasContract* c, FlowIn& in, GeasCourseFrame& f) {
    for (uint32_t i = 0; i < f.nslots; i++) {
        uint8_t isPresent = 0;
        Status st = getValue(in, c, f.slots[i], &isPresent);
        if (st != Status::Ok) return st;
        if (!isPresent) return Status::Type;
    }
    return Status::Ok;
}

// A frame written by a course other than the registered one, or for a
// contract that has no course now, is GEAS_ERR_VERSION; a frame that
// disagrees with the descriptor in any other way is GEAS_ERR_TYPE. A
// deadline below zero is one a clock below zero set, from version 5, and
// the course's first poll after the resume holds it to the duration the
// course function passes again
Status getCourse(GeasContract* c, FlowIn& in, uint32_t version) {
    uint8_t present = in.u8();
    if (in.isBad || present > 1) return Status::Type;
    if (!present) return Status::Ok;
    uint64_t hash = in.u64();
    if (in.isBad) return Status::Type;
    Course* k = c->course;
    if (!k || hash != c->desc->course_hash) return Status::Version;
    GeasCourseFrame& f = k->frame;
    uint8_t state = in.u8();
    f.step = in.u32();
    f.status = in.u32();
    f.wait_due_ms = in.i64();
    f.wait_step = in.u32();
    uint32_t nslots = in.u32();
    if (in.isBad || nslots != f.nslots) return Status::Type;
    if (state < GEAS_COURSE_RUNNING || state > GEAS_COURSE_CANCELLED) return Status::Type;
    if (version <= flowNegativeUnstamped && f.wait_due_ms < 0) return Status::Type;
    Status st = getSlots(c, in, f);
    if (st != Status::Ok) return st;
    k->state = state;
    k->isRestored = 1;
    st = getJoin(c, in);
    if (st != Status::Ok || version < flowVersion) return st;
    return getFork(c, in);
}

// The latest stamps of a row with no blob: an item that waits on nothing
// was eligible at sign, its deadline counting from the one time the row
// kept, and an item whose after has landed is stamped with the resume
void rebuildStamps(GeasContract* c, int64_t now) {
    const GeasContractDesc& d = *c->desc;
    Flow& f = c->flow;
    refreshEligible(c, now);
    for (uint32_t s = 0; s < d.nsubs; s++) {
        const GeasTermDesc* t = subTerm(d, s);
        if (!t || t->nafter == 0) f.subEligibleMs[s] = f.signedMs;
    }
    for (uint32_t i = 0; i < d.npledges; i++) {
        const GeasTermDesc* t = pledgeTerm(d, i);
        if (t && t->nafter > 0) continue;
        if (f.pledgeEligibleMs[i] == notEligible) continue;
        f.pledgeEligibleMs[i] = isPledgeLoose(d, i) ? f.signedMs
                                                     : f.subEligibleMs[d.pledges[i].sub];
    }
}

// The signing second stands for the millisecond stamp, and the fulfilled
// latches are ordered by declaration, the only order the row can offer. No
// latch reads as a lapse and no Ok value exists
Status rebuildFromLatches(GeasContract* c, int64_t now) {
    Flow& f = c->flow;
    // A signing second no clock could have produced is a corrupt row
    if (c->signedAt > INT64_MAX / 1000 || c->signedAt < INT64_MIN / 1000) return Status::Type;
    f.signedMs = c->signedAt * 1000;
    rebuildStamps(c, now);
    for (uint32_t i = 0; i < c->desc->npledges; i++) {
        if (c->pledgeState[i] == PledgeFulfilled) f.latchSeq[i] = ++f.nextSeq;
    }
    return Status::Ok;
}

Status getHeader(GeasContract* c, FlowIn& in, uint32_t& version) {
    const uint8_t* magic = in.take(4);
    if (!magic || memcmp(magic, "GFLW", 4) != 0) return Status::Type;
    version = in.u32();
    if (version < 2 || version > flowVersion || in.isBad) return Status::Type;
    Flow& f = c->flow;
    f.signedMs = in.i64();
    f.termLapsed = in.u8();
    f.nextSeq = in.u32();
    if (in.isBad || f.termLapsed > 1) return Status::Type;
    return Status::Ok;
}

Status getSubs(GeasContract* c, FlowIn& in, uint32_t version) {
    uint32_t nsubs = in.u32();
    if (in.isBad || nsubs != c->desc->nsubs) return Status::Type;
    for (uint32_t s = 0; s < nsubs; s++) {
        c->flow.subEligibleMs[s] = readStamp(in.i64(), version);
    }
    return Status::Ok;
}

}  // namespace

Status flowDecode(GeasContract* c, const uint8_t* buf, size_t len, int64_t now) {
    if (len == 0) return rebuildFromLatches(c, now);
    FlowIn in{buf, len, 0, false};
    uint32_t version = 0;
    Status st = getHeader(c, in, version);
    if (st == Status::Ok) st = getPledges(c, in, version, now);
    if (st == Status::Ok) st = getSubs(c, in, version);
    if (st == Status::Ok) st = getRemedies(c, in);
    if (st == Status::Ok && version >= 4) st = getCourse(c, in, version);
    if (st != Status::Ok) return st;
    // The blob holds exactly what the descriptor declares
    return in.off == len ? Status::Ok : Status::Type;
}

}  // namespace geas::rt
