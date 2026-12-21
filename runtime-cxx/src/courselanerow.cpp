// The fork section of a park row, the C runtime's courselanerow.c. A flow
// blob of version 6 carries it after the together section: the fork's step
// and each lane's state, step, status, and the two wait fields of its own
// frame. Both readers of the blob take it here, the plain resume in
// flowread.cpp and the amended one in amendrow.cpp, so the two hold a row
// to the same rules: a fork stands at the frame's own step, beside no
// together, every lane in one of its states, a status only on a lane that
// stopped, and wait fields only on a lane that rests at a wait or owes its
// run from inside one, naming that lane's own step; a waiting lane always
// names it. Integers are little endian at fixed widths. No lock, the
// instance is not published yet
#include "courselane.hpp"

#include <cstring>

#include "owned.hpp"

namespace geas::rt {

namespace {

// u8 state, u32 step, u32 status, i64 wait_due_ms, u32 wait_step
constexpr size_t laneRowBytes = 21;

uint32_t readU32(const uint8_t* at) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(at[i]) << (8 * i);
    return v;
}

uint64_t readU64(const uint8_t* at) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= static_cast<uint64_t>(at[i]) << (8 * i);
    return v;
}

// Whether a lane in this state may carry wait fields: one resting at a
// wait, or one entered again at its step that stood inside one
bool mayHoldWait(uint32_t state) {
    return state == GEAS_LANE_WAITING || state == GEAS_LANE_ENTERED ||
           state == GEAS_LANE_CANCELLED;
}

// The wait fields held to the lane: a deadline needs its step, the step is
// the lane's own, and a waiting lane always names it
Status waitCheck(const LaneRow& lane) {
    if (lane.waitDueMs != 0 && lane.waitStep == 0) return Status::Type;
    if (lane.state == GEAS_LANE_WAITING && lane.waitStep == 0) return Status::Type;
    if (lane.waitStep == 0) return Status::Ok;
    if (!mayHoldWait(lane.state) || lane.waitStep != lane.step) return Status::Type;
    return Status::Ok;
}

// One lane's bytes, held to the lane states
Status laneRead(const uint8_t* at, LaneRow& lane) {
    lane.state = at[0];
    lane.step = readU32(at + 1);
    lane.status = readU32(at + 5);
    lane.waitDueMs = static_cast<int64_t>(readU64(at + 9));
    lane.waitStep = readU32(at + 17);
    if (lane.state > GEAS_LANE_WAITING) return Status::Type;
    bool hasStatus = lane.status != GEAS_OK;
    if (hasStatus != (lane.state == GEAS_LANE_STOPPED)) return Status::Type;
    return waitCheck(lane);
}

}  // namespace

Status forkDecode(const uint8_t* buf, size_t len, size_t& off, uint32_t frameStep,
                  uint32_t njoin, ForkRow& out) {
    memset(static_cast<void*>(&out), 0, sizeof(out));
    if (off > len || len - off < 8) return Status::Type;
    uint32_t step = readU32(buf + off);
    uint32_t n = readU32(buf + off + 4);
    off += 8;
    if (step == 0) return n == 0 ? Status::Ok : Status::Type;
    if (step != frameStep || njoin != 0 || n == 0 || n == UINT32_MAX) return Status::Type;
    if (n > (len - off) / laneRowBytes) return Status::Type;
    out.lanes = allocZeroedArray<LaneRow>(n);
    if (!out.lanes) return Status::OOM;
    out.step = step;
    out.n = n;
    for (uint32_t i = 0; i < n; i++) {
        Status st = laneRead(buf + off, out.lanes[i]);
        if (st != Status::Ok) return st;
        off += laneRowBytes;
    }
    return Status::Ok;
}

}  // namespace geas::rt
