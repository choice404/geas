// The instance surface of geas.h the arena lifecycle answers: sign, break,
// free, and the reads that need no tick
#include <cstring>

#include "attrs.hpp"
#include "contract.hpp"
#include "status.hpp"

using namespace geas::rt;

GEAS_EXPORT GeasStatus geas_contract_sign(GeasRuntime* rt, const char* contract_name,
                                          const GeasVowBinding* vows, size_t nvows,
                                          uint64_t expected_hash, GeasContract** out) {
    if (!rt || !contract_name || !out) return GEAS_ERR_TYPE;
    if (nvows > 0 && !vows) return GEAS_ERR_TYPE;
    return toC(contractSign(*rt, contract_name, vows, nvows, expected_hash, out));
}

GEAS_EXPORT GeasStatus geas_contract_break(GeasContract* c) {
    if (!c) return GEAS_ERR_TYPE;
    return toC(contractBreak(c));
}

GEAS_EXPORT GeasStatus geas_contract_free(GeasContract* c) {
    if (!c) return GEAS_ERR_TYPE;
    return toC(contractFree(c));
}

GEAS_EXPORT GeasContractState geas_contract_state(const GeasContract* c) {
    if (!c) return GEAS_UNSIGNED;
    return contractState(const_cast<GeasContract*>(c));
}

GEAS_EXPORT uint64_t geas_contract_hash(const GeasContract* c) {
    return c ? c->shapeHash : 0;
}

GEAS_EXPORT int64_t geas_contract_signed_at(const GeasContract* c) {
    return c ? c->signedAt : 0;
}

GEAS_EXPORT GeasRuntime* geas_instance_runtime(const GeasContract* c) {
    return c ? c->rt : nullptr;
}

GEAS_EXPORT uint32_t geas_contract_amended_from(GeasContract* c) {
    return c ? c->amendedFrom : 0;
}

GEAS_EXPORT const GeasValue* geas_vow_ref(GeasContract* c, const char* name) {
    if (!c || !name) return nullptr;
    return vowRef(c, name);
}

GEAS_EXPORT const char* geas_state_name(GeasContractState s) {
    switch (s) {
    case GEAS_UNSIGNED: return "Unsigned";
    case GEAS_SIGNED: return "Signed";
    case GEAS_FULFILLED: return "Fulfilled";
    case GEAS_PARTIAL: return "Partial";
    case GEAS_BROKEN: return "Broken";
    case GEAS_REMEDYING: return "Remedying";
    }
    return "Unknown";
}

GEAS_EXPORT GeasValue geas_state_value(const GeasContract* c) {
    const char* n = geas_state_name(geas_contract_state(c));
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_STRING;
    v.as.s.ptr = reinterpret_cast<uint8_t*>(const_cast<char*>(n));
    v.as.s.len = strlen(n);
    return v;
}

GEAS_EXPORT GeasStatus geas_state_value_into(const GeasContract* c, GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    *out = geas_state_value(c);
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_instance_attr_count(const GeasContract* c, size_t* count) {
    if (!count) return GEAS_ERR_TYPE;
    *count = 0;
    if (!c) return GEAS_ERR_TYPE;
    *count = c->desc->nattrs;
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_instance_attr_at(const GeasContract* c, size_t index,
                                             GeasAttrInfo* out) {
    if (!out) return GEAS_ERR_TYPE;
    memset(out, 0, sizeof(*out));
    if (!c) return GEAS_ERR_TYPE;
    return toC(attrAt(*c->desc, index, out));
}

GEAS_EXPORT GeasStatus geas_instance_attr(const GeasContract* c, const char* item, const char* key,
                                          const GeasValue** out) {
    if (!out) return GEAS_ERR_TYPE;
    *out = nullptr;
    if (!c || !key) return GEAS_ERR_TYPE;
    return toC(attrFind(*c->desc, item, key, out));
}
