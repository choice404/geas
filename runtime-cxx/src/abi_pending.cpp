// The public symbols the C++ engine answers before their parts arrive, so
// the library carries every symbol geas.h, geas_wire.h, and geas_store.h
// declare and any host links against it. Each answers GEAS_ERR_STATE or its
// return type's zero value. A part that lands deletes its entries here and
// in the list below, and the list stays the record of what is still owed
//
// course (9):
//   geas_course_await geas_course_call geas_course_checkpoint geas_course_info geas_course_now
//   geas_course_select geas_course_sleep geas_course_together geas_course_wait
// handoff (7):
//   geas_contract_release geas_contract_set_autopark geas_instance_claim geas_instance_park
//   geas_instance_park_v geas_instance_resume geas_instance_resume_v

#include <geas/geas.h>

#include "status.hpp"

// ---- course ----

GEAS_EXPORT GeasStatus geas_course_await(void*, GeasCourseFrame*, uint32_t, int, int64_t, uint32_t*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_call(void*, GeasCourseFrame*, uint32_t, const GeasValue*, size_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_checkpoint(void*, GeasCourseFrame*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_info(GeasContract*, GeasCourseInfo*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT int64_t geas_course_now(void*) {
    return 0;
}

GEAS_EXPORT GeasStatus geas_course_select(void*, GeasCourseFrame*, const GeasCourseArm*, size_t, uint32_t*, uint32_t*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_sleep(void*, GeasCourseFrame*, int64_t, uint32_t*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_together(void*, GeasCourseFrame*, const GeasCourseCall*, size_t, uint32_t*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_wait(GeasContract*, int64_t, GeasCourseInfo*) {
    return GEAS_ERR_STATE;
}

// ---- handoff ----

GEAS_EXPORT GeasStatus geas_contract_release(GeasContract*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_contract_set_autopark(GeasContract*, const char*, const char*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_claim(GeasRuntime*, const char*, const char*, uint64_t, GeasContract**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_park(GeasContract*, const char*, const char*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_park_v(GeasContract*, const GeasValue*, const GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_resume(GeasRuntime*, const char*, const char*, uint64_t, GeasContract**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_resume_v(GeasRuntime*, const GeasValue*, const GeasValue*, uint64_t, GeasContract**) {
    return GEAS_ERR_STATE;
}
