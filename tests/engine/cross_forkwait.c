/* cross_forkwait: the contract whose lanes wait, diff_courselanewait.c,
 * parked by one engine while lanes rest and stood back up by the other. The
 * park run signs one instance for each scenario and parks it where its
 * script leaves it: every lane resting, the first lane done and the second
 * resting at its sleep, a within half run down, the select's signal arm
 * taken, and a release with an autopark armed whose last row carries lanes
 * cut at their waits. Every row is version 6 with the wait fields set. The
 * take run resumes every key, then claims it, signals go, moves the clock
 * past every deadline, and parks it back, so a row parked by either engine
 * goes on the same way under either.
 *
 * The rows run writes variants of the resting row: wait fields that do not
 * hold up, refused alike, and wait fields that do, among them a row with
 * every wait field 0 the way a lane ENTERED at its step reads in a row
 * from before lanes waited, and a stale deadline the lane's next poll
 * drops. One worker and a clock moved by hand, so both engines print the
 * same text and leave the same rows.
 *
 *   cross_flow wait-park STORE
 *   cross_flow wait-take STORE
 *   cross_flow wait-rows STORE */
#include "cross.h"
#include "cross_flow.h"
#include "diff_course.h"

#include <stdio.h>
#include <string.h>

/* Every take starts a little past the park run's clock, which signs at
 * 5000 and moves 30 at most, so a takes it before its within lapses */
enum { LANE_BYTES = 21, TAKE_CLOCK = 5040 };

typedef struct Scenario {
    const char* key;
    const char* ops;
} Scenario;

static const Scenario k_scenarios[] = {
    { "wrest", "rip" },
    { "wmixed", "rgip" },
    { "wdrift", "r3ip" },
    { "wstop", "rsip" },
    { "wrelease", "raie" },
};
enum { NSCENARIOS = sizeof(k_scenarios) / sizeof(k_scenarios[0]) };

static CourseHost g_host;
static const char* g_dsn;

static int start(const char* dsn) {
    g_dsn = dsn;
    dc_clock_set(5000);
    if (!dc_start(&g_host)) return 0;
    dc_lane_wait_register(g_host.rt);
    return dc_ready(&g_host);
}

static int finish(void) {
    dc_stop(&g_host);
    printf("done\n");
    return cross_dump_rows(g_dsn) < 0 ? 2 : 0;
}

/* One script over key from no handle, closed at its end */
static void script(const char* key, const char* ops) {
    printf("script %s %s\n", key, ops);
    GeasContract* c = dc_lane_wait_ops(&g_host, NULL, g_dsn, key, ops);
    dc_lane_wait_close(&g_host, c);
}

int cross_wait_park(const char* dsn) {
    if (!start(dsn)) return 2;
    for (uint32_t i = 0; i < NSCENARIOS; i++) {
        printf("scenario %s\n", k_scenarios[i].key);
        char ops[32];
        snprintf(ops, sizeof(ops), "n%s", k_scenarios[i].ops);
        script(k_scenarios[i].key, ops);
        cross_dump_key(dsn, k_scenarios[i].key);
    }
    return finish();
}

/* A resume let go, then a claim driven past every wait and parked back */
static void take_key(const char* key) {
    dc_clock_set(TAKE_CLOCK);
    printf("take %s\n", key);
    script(key, "Ri");
    script(key, "Cig9i9ipk");
}

int cross_wait_take(const char* dsn) {
    if (!start(dsn)) return 2;
    for (uint32_t i = 0; i < NSCENARIOS; i++) take_key(k_scenarios[i].key);
    return finish();
}

/* ---- the variants of the resting row ---- */

static void put_u32(uint8_t* at, uint32_t v) {
    for (int i = 0; i < 4; i++) at[i] = (uint8_t)(v >> (8 * i));
}

static void put_u64(uint8_t* at, uint64_t v) {
    for (int i = 0; i < 8; i++) at[i] = (uint8_t)(v >> (8 * i));
}

/* Lane i's state byte, step, status, deadline, and wait step */
static uint8_t* lane_at(uint8_t* fork, uint32_t i) {
    return fork + 8 + i * LANE_BYTES;
}

static void set_wait(uint8_t* lane, uint64_t due, uint32_t step) {
    put_u64(lane + 9, due);
    put_u32(lane + 17, step);
}

/* The resting row stands lane 0 at step 2, lane 1 at 4, lane 2 at 6 */
static void mutate(uint8_t* fork, int which) {
    uint8_t* lane0 = lane_at(fork, 0);
    uint8_t* lane1 = lane_at(fork, 1);
    uint8_t* lane2 = lane_at(fork, 2);
    switch (which) {
    case 0: put_u32(lane0 + 17, 0); break;
    case 1: put_u32(lane1 + 17, 0); break;
    case 2: put_u32(lane1 + 17, 5); break;
    case 3: lane0[0] = GEAS_LANE_DONE; break;
    case 4: lane0[0] = 7; break;
    case 5: lane1[0] = GEAS_LANE_IDLE; break;
    case 6: lane2[0] = GEAS_LANE_STOPPED, put_u32(lane2 + 5, 2); break;
    case 7: lane0[0] = GEAS_LANE_ENTERED; break;
    case 8: lane2[0] = GEAS_LANE_CANCELLED; break;
    case 9:
        for (uint32_t i = 0; i < 3; i++) lane_at(fork, i)[0] = GEAS_LANE_ENTERED;
        for (uint32_t i = 0; i < 3; i++) set_wait(lane_at(fork, i), 0, 0);
        break;
    case 10: set_wait(lane0, 1, 2); break;
    case 11: put_u32(lane0 + 1, 4), put_u32(lane0 + 17, 4); break;
    default: set_wait(lane2, 0, 6), set_wait(lane1, 0, 4); break;
    }
}

static const char* const k_names[] = {
    "waiting with no wait step", "deadline with no wait step", "wait step off the lane step",
    "done lane with wait fields", "state past waiting", "idle lane with wait fields",
    "stopped lane with wait fields", "entered lane with its wait", "cancelled lane with its wait",
    "every lane entered with no wait fields", "stale deadline on a wait with none",
    "waiting lane off its own steps", "waits with no deadline",
};
enum { VARIANTS = sizeof(k_names) / sizeof(k_names[0]) };

int cross_wait_rows(const char* dsn) {
    if (!cross_fork_write_rows(dsn, "wrest", "wbad", VARIANTS, mutate)) return 1;
    if (!start(dsn)) return 2;
    for (int i = 0; i < VARIANTS; i++) {
        char key[16];
        snprintf(key, sizeof(key), "wbad%02d", i);
        dc_clock_set(TAKE_CLOCK);
        printf("variant %s %s\n", key, k_names[i]);
        script(key, "Ri");
        script(key, "Cig9i");
    }
    return finish();
}
