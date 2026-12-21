// The course shims: each checks its pointers, NULL before anything else, and
// calls into courseops.hpp, mapping the status back
#include <geas/geas.h>

#include "courselane.hpp"
#include "courseops.hpp"
#include "status.hpp"

using namespace geas::rt;

GEAS_EXPORT GeasStatus geas_course_call(void* ctx, GeasCourseFrame* f, uint32_t pledge,
                                        const GeasValue* args, size_t nargs, GeasValue* out) {
    if (!ctx || !f || !out) return GEAS_ERR_TYPE;
    return toC(courseCall(static_cast<GeasContract*>(ctx), f, pledge, args, nargs, out));
}

GEAS_EXPORT GeasStatus geas_course_await(void* ctx, GeasCourseFrame* f, uint32_t signal,
                                         int has_within, int64_t within_ms, uint32_t* ready,
                                         GeasValue* out) {
    if (!ctx || !f || !ready || !out) return GEAS_ERR_TYPE;
    auto* c = static_cast<GeasContract*>(ctx);
    return toC(courseAwait(c, f, signal, has_within != 0, within_ms, ready, out));
}

GEAS_EXPORT GeasStatus geas_course_sleep(void* ctx, GeasCourseFrame* f, int64_t duration_ms,
                                         uint32_t* ready) {
    if (!ctx || !f || !ready) return GEAS_ERR_TYPE;
    return toC(courseSleep(static_cast<GeasContract*>(ctx), f, duration_ms, ready));
}

GEAS_EXPORT GeasStatus geas_course_select(void* ctx, GeasCourseFrame* f, const GeasCourseArm* arms,
                                          size_t narms, uint32_t* ready, uint32_t* chosen,
                                          GeasValue* payload) {
    if (!ctx || !f || !ready || !chosen || !payload) return GEAS_ERR_TYPE;
    auto* c = static_cast<GeasContract*>(ctx);
    return toC(courseSelect(c, f, arms, narms, ready, chosen, payload));
}

GEAS_EXPORT GeasStatus geas_course_together(void* ctx, GeasCourseFrame* f,
                                            const GeasCourseCall* calls, size_t ncalls,
                                            uint32_t* ready, GeasValue* outs) {
    if (!ctx || !f || !ready) return GEAS_ERR_TYPE;
    auto* c = static_cast<GeasContract*>(ctx);
    return toC(courseTogether(c, f, calls, ncalls, ready, outs));
}

GEAS_EXPORT GeasStatus geas_course_checkpoint(void* ctx, GeasCourseFrame* f) {
    if (!ctx || !f) return GEAS_ERR_TYPE;
    return toC(courseCheckpoint(static_cast<GeasContract*>(ctx), f));
}

GEAS_EXPORT int64_t geas_course_now(void* ctx) {
    if (!ctx) return 0;
    return courseNow(static_cast<GeasContract*>(ctx));
}

GEAS_EXPORT GeasStatus geas_course_info(GeasContract* c, GeasCourseInfo* out) {
    if (!c || !out || !courseInfoFits(out)) return GEAS_ERR_TYPE;
    return toC(courseInfo(c, out));
}

GEAS_EXPORT GeasStatus geas_course_wait(GeasContract* c, int64_t timeout_ms, GeasCourseInfo* out) {
    if (!c || !out || !courseInfoFits(out)) return GEAS_ERR_TYPE;
    return toC(courseWait(c, timeout_ms, out));
}

GEAS_EXPORT GeasStatus geas_course_fork(void* ctx, GeasCourseFrame* f, const GeasCourseLane* lanes,
                                        size_t nlanes, uint32_t* ready, uint32_t* fired) {
    if (!ctx || !f || !ready || !fired) return GEAS_ERR_TYPE;
    auto* c = static_cast<GeasContract*>(ctx);
    return toC(courseFork(c, f, lanes, nlanes, ready, fired));
}

GEAS_EXPORT GeasStatus geas_course_lane_info(GeasContract* c, uint32_t lane,
                                             GeasCourseLaneInfo* out) {
    if (!c || !out || !laneInfoFits(out)) return GEAS_ERR_TYPE;
    return toC(laneInfo(c, lane, out));
}
