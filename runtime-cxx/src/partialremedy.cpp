// The remedy records on the partial surface: where each remedy stands, and
// the failed ones in declaration order with their status, lapse, and Err
// payload. The records are written by the remedy pass, so every read here
// finds them empty until that pass runs one
#include <cstring>

#include "core.hpp"
#include "partial.hpp"

namespace geas::rt {

namespace {

// The descriptor index of the i-th failed remedy, -1 when fewer failed
int32_t failedRemedy(const GeasContract* c, size_t i) {
    size_t n = 0;
    for (uint32_t r = 0; r < c->desc->nremedies; r++) {
        if (c->flow.remedyState[r] != GEAS_REMEDY_FAILED) continue;
        if (n++ == i) return static_cast<int32_t>(r);
    }
    return -1;
}

}  // namespace

GeasRemedyState remedyState(GeasContract* c, const char* name) {
    InstanceGuard guard(c);
    tick(c);
    for (uint32_t r = 0; r < c->desc->nremedies; r++) {
        if (strcmp(c->desc->remedies[r].name, name) != 0) continue;
        return static_cast<GeasRemedyState>(c->flow.remedyState[r]);
    }
    return GEAS_REMEDY_IDLE;
}

size_t remedyFailedCount(GeasContract* c) {
    size_t n = 0;
    InstanceGuard guard(c);
    tick(c);
    for (uint32_t r = 0; r < c->desc->nremedies; r++) {
        if (c->flow.remedyState[r] == GEAS_REMEDY_FAILED) n++;
    }
    return n;
}

const char* remedyFailedName(GeasContract* c, size_t i) {
    InstanceGuard guard(c);
    tick(c);
    int32_t r = failedRemedy(c, i);
    return r >= 0 ? c->desc->remedies[r].name : nullptr;
}

Status remedyFailedStatus(GeasContract* c, size_t i) {
    InstanceGuard guard(c);
    tick(c);
    int32_t r = failedRemedy(c, i);
    return r >= 0 ? static_cast<Status>(c->flow.remedyStatus[r]) : Status::Name;
}

bool remedyFailedLapsed(GeasContract* c, size_t i) {
    InstanceGuard guard(c);
    tick(c);
    int32_t r = failedRemedy(c, i);
    return r >= 0 && c->flow.remedyLapsed[r] != 0;
}

Status remedyFailedError(GeasContract* c, size_t i, const GeasValue** err) {
    InstanceGuard guard(c);
    tick(c);
    int32_t r = failedRemedy(c, i);
    if (r < 0) return Status::Name;
    if (err) *err = &c->flow.remedyErr[r];
    return Status::Ok;
}

}  // namespace geas::rt
