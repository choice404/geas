/* lane_util.h: what the two fork gates share, the helpers a handwritten
 * course in the emitted shape leans on and the reads a host makes of a
 * course and its lanes. Include workflow_util.h first, it carries CHECK, the
 * fake clock, and the value builders. */

#ifndef GEAS_TEST_LANE_UTIL_H
#define GEAS_TEST_LANE_UTIL_H

#include <stddef.h>
#include <unistd.h>

/* The state lane_of reads when the lane read is refused, past every state */
#define LANE_REFUSED (GEAS_LANE_WAITING + 1)

/* Real time a gate waits on a course before calling it lost */
#define LANE_WAIT_MS 5000

#define STOP_ON(st)                                   \
    do {                                              \
        if ((st) != GEAS_OK) {                        \
            f->status = (st);                         \
            return GEAS_COURSE_STOPPED;               \
        }                                             \
    } while (0)

/* The layouts docs/abi.md promises for LP64 */
_Static_assert(sizeof(GeasCourseLane) == 16, "GeasCourseLane is 16 bytes");
_Static_assert(offsetof(GeasCourseLane, fn) == 0, "fn opens GeasCourseLane");
_Static_assert(offsetof(GeasCourseLane, first_step) == 8, "first_step at 8");
_Static_assert(offsetof(GeasCourseLane, last_step) == 12, "last_step at 12");
_Static_assert(sizeof(GeasCourseLaneInfo) == 16, "GeasCourseLaneInfo is 16 bytes");
_Static_assert(offsetof(GeasCourseLaneInfo, state) == 4, "state at 4");
_Static_assert(offsetof(GeasCourseLaneInfo, step) == 8, "step at 8");
_Static_assert(offsetof(GeasCourseLaneInfo, status) == 12, "status at 12");
_Static_assert(GEAS_COURSE_FIRED == 3, "FIRED follows STOPPED");
_Static_assert(GEAS_LANE_CANCELLED == 5, "CANCELLED keeps its number");
_Static_assert(GEAS_LANE_WAITING == 6, "WAITING follows CANCELLED");

/* The ? on a Result slot: Err ends the lane, Ok unwraps in place */
UNUSED_OK static int unwrap_ok(GeasValue* slot) {
    if (slot->ty != GEAS_TY_RESULT) return 1;
    if (slot->tag == 1) return 0;
    *slot = *(const GeasValue*)slot->as.box;
    return 1;
}

UNUSED_OK static GeasCourseInfo info_of(GeasContract* c) {
    GeasCourseInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    CHECK(geas_course_info(c, &info) == GEAS_OK, "course info reads");
    return info;
}

/* One lane of the fork in flight, state LANE_REFUSED when the read is
 * refused */
UNUSED_OK static GeasCourseLaneInfo lane_of(GeasContract* c, uint32_t lane) {
    GeasCourseLaneInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (geas_course_lane_info(c, lane, &info) != GEAS_OK) info.state = LANE_REFUSED;
    return info;
}

/* Waits for the course to settle and answers its state */
UNUSED_OK static uint32_t settle(GeasContract* c) {
    GeasCourseInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    CHECK(geas_course_wait(c, LANE_WAIT_MS, &info) == GEAS_OK, "course wait answers");
    CHECK(info.state != GEAS_COURSE_RUNNING, "course settles in time");
    return info.state;
}

/* Waits in real time until the course reads want, answering the last read */
UNUSED_OK static uint32_t settle_to(GeasContract* c, uint32_t want) {
    uint32_t state = GEAS_COURSE_NONE;
    for (int i = 0; i < LANE_WAIT_MS; i++) {
        state = settle(c);
        if (state == want) return state;
        usleep(1000);
    }
    return state;
}

/* Waits in real time until the course ended, past every wait at its fork,
 * and answers how it ended */
UNUSED_OK static uint32_t settle_end(GeasContract* c) {
    uint32_t state = GEAS_COURSE_NONE;
    for (int i = 0; i < LANE_WAIT_MS; i++) {
        state = settle(c);
        if (state != GEAS_COURSE_WAITING) return state;
        usleep(1000);
    }
    return state;
}

/* Spins in real time until flag reads at least want, 1 when it does */
UNUSED_OK static int spin_until(atomic_int* flag, int want) {
    for (int i = 0; i < LANE_WAIT_MS && atomic_load(flag) < want; i++) usleep(1000);
    return atomic_load(flag) >= want;
}

UNUSED_OK static GeasRuntime* lane_runtime(uint32_t workers) {
    GeasRuntimeConfig cfg = { .max_threads = workers };
    GeasRuntime* rt = NULL;
    if (geas_runtime_init(&cfg, &rt) != GEAS_OK) return NULL;
    if (geas_runtime_set_clock(rt, fake_now, fake_sleep, NULL) != GEAS_OK) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

UNUSED_OK static GeasContract* lane_sign(GeasRuntime* rt, const char* name) {
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, name, NULL, 0, 0, &c) == GEAS_OK, "contract signs");
    return c;
}

#endif /* GEAS_TEST_LANE_UTIL_H */
