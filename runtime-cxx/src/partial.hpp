// The partial result: which items landed, which wait, which broke, the
// errors they carry, the lapses, and the remedy records. Every read takes
// the instance lock and runs the lazy tick first, the C runtime's order
#pragma once

#include <geas/geas.h>

#include <cstddef>

#include "status.hpp"

namespace geas::rt {

size_t partialCount(GeasContract* c, GeasItemState k);
const char* partialName(GeasContract* c, GeasItemState k, size_t i);
size_t partialErrorCount(GeasContract* c);
Status partialError(GeasContract* c, size_t i, const char** name, const GeasValue** err);
Status partialValue(GeasContract* c, GeasContract* owner, GeasValue* out);

// The lapse reads, all zero until the terms run a clock
bool partialLapsed(GeasContract* c, const char* name);
bool termLapsed(GeasContract* c);

// The remedy records, empty until the remedy pass runs one. partialremedy.cpp
GeasRemedyState remedyState(GeasContract* c, const char* name);
size_t remedyFailedCount(GeasContract* c);
const char* remedyFailedName(GeasContract* c, size_t i);
Status remedyFailedStatus(GeasContract* c, size_t i);
bool remedyFailedLapsed(GeasContract* c, size_t i);
Status remedyFailedError(GeasContract* c, size_t i, const GeasValue** err);

}  // namespace geas::rt
