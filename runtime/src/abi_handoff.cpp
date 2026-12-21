// The park row and handoff surface of geas.h: park, resume, and their
// String forms, the release, the claim, and autopark
#include "contract.hpp"
#include "park.hpp"
#include "status.hpp"

using namespace geas::rt;

GEAS_EXPORT GeasStatus geas_instance_park(GeasContract* c, const char* dsn, const char* key) {
    if (!c || !dsn || !key) return GEAS_ERR_TYPE;
    return toC(instancePark(c, dsn, key));
}

GEAS_EXPORT GeasStatus geas_instance_park_v(GeasContract* c, const GeasValue* dsn,
                                            const GeasValue* key) {
    if (!c || !dsn || !key) return GEAS_ERR_TYPE;
    if (dsn->ty != GEAS_TY_STRING || key->ty != GEAS_TY_STRING) return GEAS_ERR_TYPE;
    return toC(instanceParkV(c, *dsn, *key));
}

GEAS_EXPORT GeasStatus geas_instance_resume(GeasRuntime* rt, const char* dsn, const char* key,
                                            uint64_t expected_hash, GeasContract** out) {
    if (!rt || !dsn || !key || !out) return GEAS_ERR_TYPE;
    return toC(instanceResume(*rt, dsn, key, expected_hash, out));
}

GEAS_EXPORT GeasStatus geas_instance_resume_v(GeasRuntime* rt, const GeasValue* dsn,
                                              const GeasValue* key, uint64_t expected_hash,
                                              GeasContract** out) {
    if (!rt || !dsn || !key || !out) return GEAS_ERR_TYPE;
    if (dsn->ty != GEAS_TY_STRING || key->ty != GEAS_TY_STRING) return GEAS_ERR_TYPE;
    return toC(instanceResumeV(*rt, *dsn, *key, expected_hash, out));
}

GEAS_EXPORT GeasStatus geas_contract_release(GeasContract* c) {
    if (!c) return GEAS_ERR_TYPE;
    return toC(contractRelease(c));
}

GEAS_EXPORT GeasStatus geas_instance_claim(GeasRuntime* rt, const char* dsn, const char* key,
                                           uint64_t expected_hash, GeasContract** out) {
    if (!rt || !dsn || !key || !out) return GEAS_ERR_TYPE;
    return toC(instanceClaim(*rt, dsn, key, expected_hash, out));
}

GEAS_EXPORT GeasStatus geas_contract_set_autopark(GeasContract* c, const char* dsn,
                                                  const char* key) {
    if (!c) return GEAS_ERR_TYPE;
    if (dsn && !key) return GEAS_ERR_TYPE;
    return toC(setAutopark(c, dsn, key));
}
