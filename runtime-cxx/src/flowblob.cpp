// The flow blob written: the eleventh column of the park row, the workflow
// state an instance keeps beside its latches. It opens with "GFLW" and the
// version, 6 while a fork is in flight and 5 otherwise, then the signing time in milliseconds, the term lapse, the
// latch count, each pledge's eligibility stamp, lapse, latch order, Ok
// value, and saved retry, each subcontract's stamp, each remedy's outcome,
// and the course frame behind its presence byte: the course hash, state,
// step, status, wait, every slot, the together in flight, and at version 6
// the fork in flight. Integers are little endian at fixed widths and values
// the wire codec's canonical bytes, the same the vows and errs columns hold
#include <cstdlib>
#include <cstring>

#include "core.hpp"
#include "course.hpp"
#include "courselane.hpp"
#include "park.hpp"
#include "wire.hpp"

namespace geas::rt {

namespace {

constexpr uint32_t flowVersion = 6;

// The version a blob with no fork in flight is written at, byte for byte
// the blob it always was; flowVersion is written only with a fork
constexpr uint32_t flowPlain = 5;

// A growable byte buffer. A failed growth sticks and every later put does
// nothing, so the encoder checks once at the end
struct FlowOut {
    uint8_t* buf;
    size_t len;
    size_t cap;
    bool isOOM;

    uint8_t* room(size_t n);
    void bytes(const void* p, size_t n);
    void u8(uint8_t v) { bytes(&v, 1); }
    void u32(uint32_t v);
    void u64(uint64_t v);
    void i64(int64_t v) { u64(static_cast<uint64_t>(v)); }
};

uint8_t* FlowOut::room(size_t n) {
    if (isOOM) return nullptr;
    if (n > SIZE_MAX - len) {
        isOOM = true;
        return nullptr;
    }
    if (len + n > cap) {
        size_t grown = cap ? cap : 256;
        while (grown < len + n) {
            if (grown > SIZE_MAX / 2) {
                isOOM = true;
                return nullptr;
            }
            grown *= 2;
        }
        auto* next = static_cast<uint8_t*>(realloc(buf, grown));
        if (!next) {
            isOOM = true;
            return nullptr;
        }
        buf = next;
        cap = grown;
    }
    uint8_t* at = buf + len;
    len += n;
    return at;
}

void FlowOut::bytes(const void* p, size_t n) {
    uint8_t* at = room(n);
    if (at) memcpy(at, p, n);
}

void FlowOut::u32(uint32_t v) {
    uint8_t b[4];
    for (int i = 0; i < 4; i++) b[i] = static_cast<uint8_t>(v >> (8 * i));
    bytes(b, 4);
}

void FlowOut::u64(uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = static_cast<uint8_t>(v >> (8 * i));
    bytes(b, 8);
}

bool isZeroValue(const GeasValue& v) {
    static const GeasValue zero{};
    return memcmp(&v, &zero, sizeof(GeasValue)) == 0;
}

// A presence byte, then the value's wire bytes when present. No encoded
// value is empty, so a value the writer measures as nothing is one past the
// node budget that no resume could read back
Status putValue(FlowOut& o, const GeasValue& v, bool isPresent) {
    o.u8(isPresent ? 1 : 0);
    if (!isPresent) return Status::Ok;
    WireWriter writer;
    size_t need = 0;
    Status st = writer.size(v, &need);
    if (st != Status::Ok) return st;
    if (need == 0) return Status::OOM;
    uint8_t* at = o.room(need);
    if (!at) return Status::OOM;
    WireWriter::write(v, at);
    return Status::Ok;
}

Status putPledges(const GeasContract* c, FlowOut& o) {
    const Flow& f = c->flow;
    uint32_t n = c->desc->npledges;
    o.u32(n);
    for (uint32_t i = 0; i < n; i++) {
        o.i64(f.pledgeEligibleMs[i]);
        o.u8(f.pledgeLapsed[i]);
        o.u32(f.latchSeq[i]);
        Status st = putValue(o, f.pledgeOk[i], f.pledgeOkSet[i] != 0);
        if (st != Status::Ok) return st;
        o.u32(f.retryAttempts[i]);
        o.i64(f.retryDueMs[i]);
    }
    return Status::Ok;
}

Status putRemedies(const GeasContract* c, FlowOut& o) {
    const Flow& f = c->flow;
    uint32_t n = c->desc->nremedies;
    o.u32(n);
    for (uint32_t r = 0; r < n; r++) {
        o.u8(f.remedyState[r]);
        o.u32(static_cast<uint32_t>(f.remedyStatus[r]));
        o.u8(f.remedyLapsed[r]);
        Status st = putValue(o, f.remedyErr[r], !isZeroValue(f.remedyErr[r]));
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

// The calls of the together in flight: each one's pledge, and the outcome
// of the ones that have it. A call still queued or running is written as
// having none and runs again after a resume
Status putJoin(const Course& k, FlowOut& o) {
    uint32_t n = k.join ? k.joinN : 0;
    o.u32(n ? k.joinStep : 0);
    o.u32(n);
    for (uint32_t i = 0; i < n; i++) {
        const JoinCall& call = k.join[i];
        o.u32(call.pledge);
        bool hasOutcome = call.state == JoinDone;
        o.u8(hasOutcome ? 1 : 0);
        if (!hasOutcome) continue;
        o.u32(static_cast<uint32_t>(call.status));
        Status st = putValue(o, call.value, call.status == GEAS_OK);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

// Whether a lane's wait fields go into the row: a lane resting at a wait,
// or one owed at a step whose wait it already polled
bool laneKeepsWait(const Lane& lane) {
    uint32_t state = lane.state;
    if (state != GEAS_LANE_WAITING && state != GEAS_LANE_ENTERED &&
        state != GEAS_LANE_CANCELLED) return false;
    return lane.frame.wait_step != 0 && lane.frame.wait_step == lane.frame.step;
}

// The fork in flight, written only when there is one: its step, then each
// lane's state, step, status, and wait fields
void putFork(const Course& k, FlowOut& o) {
    o.u32(k.forkStep);
    o.u32(k.forkN);
    for (uint32_t i = 0; i < k.forkN; i++) {
        const Lane& lane = k.fork[i];
        bool isStopped = lane.state == GEAS_LANE_STOPPED;
        bool keepsWait = laneKeepsWait(lane);
        o.u8(static_cast<uint8_t>(lane.state));
        o.u32(lane.frame.step);
        o.u32(isStopped ? lane.frame.status : static_cast<uint32_t>(GEAS_OK));
        o.i64(keepsWait ? lane.frame.wait_due_ms : 0);
        o.u32(keepsWait ? lane.frame.wait_step : 0);
    }
}

// The course frame, one presence byte first. A slot holding a value the
// wire codec refuses, an instance handle, makes the park GEAS_ERR_TYPE
Status putCourse(const GeasContract* c, FlowOut& o) {
    const Course* k = c->course;
    o.u8(k ? 1 : 0);
    if (!k) return Status::Ok;
    const GeasCourseFrame& f = k->frame;
    o.u64(c->desc->course_hash);
    o.u8(static_cast<uint8_t>(k->state));
    o.u32(f.step);
    o.u32(f.status);
    o.i64(f.wait_due_ms);
    o.u32(f.wait_step);
    o.u32(f.nslots);
    for (uint32_t i = 0; i < f.nslots; i++) {
        Status st = putValue(o, f.slots[i], true);
        if (st != Status::Ok) return st;
    }
    Status st = putJoin(*k, o);
    if (st == Status::Ok && k->fork) putFork(*k, o);
    return st;
}

Status putFlow(const GeasContract* c, FlowOut& o) {
    const Flow& f = c->flow;
    o.bytes("GFLW", 4);
    o.u32(c->course && c->course->fork ? flowVersion : flowPlain);
    o.i64(f.signedMs);
    o.u8(f.termLapsed);
    o.u32(f.nextSeq);
    Status st = putPledges(c, o);
    if (st != Status::Ok) return st;
    o.u32(c->desc->nsubs);
    for (uint32_t s = 0; s < c->desc->nsubs; s++) o.i64(f.subEligibleMs[s]);
    st = putRemedies(c, o);
    if (st == Status::Ok) st = putCourse(c, o);
    if (st != Status::Ok) return st;
    return o.isOOM ? Status::OOM : Status::Ok;
}

}  // namespace

Status flowEncode(const GeasContract* c, uint8_t** bufOut, size_t* lenOut) {
    FlowOut o{};
    Status st = putFlow(c, o);
    if (st != Status::Ok) {
        free(o.buf);
        return st;
    }
    *bufOut = o.buf;
    *lenOut = o.len;
    return Status::Ok;
}

}  // namespace geas::rt
