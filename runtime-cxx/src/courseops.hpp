// The calls behind the nine geas_course_* symbols, past the shims' NULL
// checks: the operations a course function makes on its own frame,
// courseops.cpp and coursejoin.cpp, and the host's reads and the
// checkpoint, coursehost.cpp
#pragma once

#include <geas/geas.h>

#include <cstddef>
#include <cstdint>

#include "status.hpp"

namespace geas::rt {

Status courseCall(GeasContract* c, GeasCourseFrame* f, uint32_t pledge, const GeasValue* args,
                  size_t nargs, GeasValue* out);
Status courseAwait(GeasContract* c, GeasCourseFrame* f, uint32_t signal, bool hasWithin,
                   int64_t withinMs, uint32_t* ready, GeasValue* out);
Status courseSleep(GeasContract* c, GeasCourseFrame* f, int64_t durationMs, uint32_t* ready);
Status courseSelect(GeasContract* c, GeasCourseFrame* f, const GeasCourseArm* arms, size_t narms,
                    uint32_t* ready, uint32_t* chosen, GeasValue* payload);
Status courseTogether(GeasContract* c, GeasCourseFrame* f, const GeasCourseCall* calls,
                      size_t ncalls, uint32_t* ready, GeasValue* outs);
Status courseCheckpoint(GeasContract* c, GeasCourseFrame* f);
int64_t courseNow(GeasContract* c);

// The host surface: the published block read with a lazy tick, and the wait
// for the course to settle. out->size is already checked
Status courseInfo(GeasContract* c, GeasCourseInfo* out);
Status courseWait(GeasContract* c, int64_t timeoutMs, GeasCourseInfo* out);

// Whether out is large enough to carry the state
bool courseInfoFits(const GeasCourseInfo* out);

// One pledge of a course, the course's own call or one call of a together
// on its worker, run under the caller's single instance hold, fulfill.cpp
Status courseFulfill(GeasContract* c, uint32_t pidx, const GeasValue* args, size_t nargs,
                     GeasValue* out);

}  // namespace geas::rt
