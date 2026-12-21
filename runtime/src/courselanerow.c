/* courselanerow.c: the fork section of a park row. A flow blob of version 6
 * carries it after the together section, the fork's step and each lane's
 * state, step, status, and the two wait fields of its own frame. Both readers of the blob take it
 * here, the plain resume in flowpark.c and the amended one in amendrow.c,
 * so the two hold a row to the same rules: a fork stands at the frame's own
 * step, beside no together, every lane in one of its states, a status only
 * on a lane that stopped, and wait fields only on a lane that rests at a
 * wait or owes its run from inside one, naming that lane's own step; a
 * waiting lane always names it. Integers are little endian at fixed widths.
 * No lock, the instance is not published yet. */

#include "runtime_internal.h"

#include <stdlib.h>
#include <string.h>

/* u8 state, u32 step, u32 status, i64 wait_due_ms, u32 wait_step */
#define LANE_ROW_BYTES 21u

static uint32_t read_u32(const uint8_t* at) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)at[i] << (8 * i);
    return v;
}

static uint64_t read_u64(const uint8_t* at) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)at[i] << (8 * i);
    return v;
}

/* Whether a lane in this state may carry wait fields: one resting at a wait,
 * or one entered again at its step that stood inside one */
static int may_hold_wait(uint32_t state) {
    return state == GEAS_LANE_WAITING || state == GEAS_LANE_ENTERED ||
           state == GEAS_LANE_CANCELLED;
}

/* The wait fields held to the lane: a deadline needs its step, the step is
 * the lane's own, and a waiting lane always names it */
static GeasStatus wait_check(const GeasLaneRow* lane) {
    if (lane->wait_due_ms != 0 && lane->wait_step == 0) return GEAS_ERR_TYPE;
    if (lane->state == GEAS_LANE_WAITING && lane->wait_step == 0) return GEAS_ERR_TYPE;
    if (lane->wait_step == 0) return GEAS_OK;
    if (!may_hold_wait(lane->state) || lane->wait_step != lane->step) return GEAS_ERR_TYPE;
    return GEAS_OK;
}

/* One lane's bytes, held to the lane states */
static GeasStatus lane_read(const uint8_t* at, GeasLaneRow* lane) {
    lane->state = at[0];
    lane->step = read_u32(at + 1);
    lane->status = read_u32(at + 5);
    lane->wait_due_ms = (int64_t)read_u64(at + 9);
    lane->wait_step = read_u32(at + 17);
    if (lane->state > GEAS_LANE_WAITING) return GEAS_ERR_TYPE;
    if ((lane->status != GEAS_OK) != (lane->state == GEAS_LANE_STOPPED)) return GEAS_ERR_TYPE;
    return wait_check(lane);
}

GeasStatus geas_rt_fork_decode(const uint8_t* buf, size_t len, size_t* off,
                               uint32_t frame_step, uint32_t njoin, GeasForkRow* out) {
    memset(out, 0, sizeof(*out));
    if (*off > len || len - *off < 8) return GEAS_ERR_TYPE;
    uint32_t step = read_u32(buf + *off);
    uint32_t n = read_u32(buf + *off + 4);
    *off += 8;
    if (step == 0) return n == 0 ? GEAS_OK : GEAS_ERR_TYPE;
    if (step != frame_step || njoin != 0 || n == 0 || n == UINT32_MAX) return GEAS_ERR_TYPE;
    if (n > (len - *off) / LANE_ROW_BYTES) return GEAS_ERR_TYPE;
    out->lanes = calloc(n, sizeof(GeasLaneRow));
    if (!out->lanes) return GEAS_ERR_OOM;
    out->step = step;
    out->n = n;
    for (uint32_t i = 0; i < n; i++) {
        GeasStatus st = lane_read(buf + *off, &out->lanes[i]);
        if (st != GEAS_OK) return st;
        *off += LANE_ROW_BYTES;
    }
    return GEAS_OK;
}
