// The instance surface of geas.h: sign, break, free, the cancel flag, the
// fulfillment and its receipts, the state and vow reads, the partial result,
// and the declared attributes of a signed instance
#include <cstring>

#include "attrs.hpp"
#include "contract.hpp"
#include "core.hpp"
#include "fulfill.hpp"
#include "future.hpp"
#include "partial.hpp"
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

GEAS_EXPORT int geas_cancel_requested(void* ctx) {
    if (!ctx) return 0;
    return cancelRequested(static_cast<GeasContract*>(ctx)) ? 1 : 0;
}

GEAS_EXPORT GeasStatus geas_contract_request_cancel(GeasContract* c) {
    if (!c) return GEAS_ERR_TYPE;
    if (cancelBits(c) & CancelGone) return GEAS_ERR_STATE;
    publishCancel(c, CancelAsk);
    return GEAS_OK;
}

// ---- fulfillment and receipts ----

GEAS_EXPORT GeasFuture* geas_pledge_fulfill(GeasContract* c, const char* pledge_name,
                                            const GeasValue* args, size_t nargs,
                                            const GeasRef* refs, size_t nrefs) {
    if (!c || !pledge_name) return nullptr;
    return pledgeFulfill(c, pledge_name, args, nargs, refs, nrefs);
}

GEAS_EXPORT GeasStatus geas_pledge_fulfill_sync(GeasContract* c, const char* pledge_name,
                                                const GeasValue* args, size_t nargs,
                                                const GeasRef* refs, size_t nrefs,
                                                GeasValue* out) {
    if (!c || !pledge_name || !out) return GEAS_ERR_TYPE;
    return toC(pledgeFulfillSync(c, pledge_name, args, nargs, refs, nrefs, out));
}

GEAS_EXPORT GeasStatus geas_future_poll(GeasFuture* fut, int* ready) {
    if (!fut || !ready) return GEAS_ERR_TYPE;
    *ready = __atomic_load_n(&fut->done, __ATOMIC_ACQUIRE) ? 1 : 0;
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_future_wait(GeasFuture* f, GeasValue* out) {
    if (!f || !out) return GEAS_ERR_TYPE;
    return toC(futureWait(f, out));
}

GEAS_EXPORT GeasStatus geas_future_release(GeasFuture* fut) {
    if (!fut) return GEAS_ERR_TYPE;
    return toC(futureRelease(fut));
}

// ---- reads ----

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

// ---- the partial result ----

GEAS_EXPORT size_t geas_partial_count(GeasContract* c, GeasItemState k) {
    return c ? partialCount(c, k) : 0;
}

GEAS_EXPORT const char* geas_partial_name(GeasContract* c, GeasItemState k, size_t i) {
    return c ? partialName(c, k, i) : nullptr;
}

GEAS_EXPORT size_t geas_partial_nerrors(GeasContract* c) {
    return c ? partialErrorCount(c) : 0;
}

GEAS_EXPORT GeasStatus geas_partial_error(GeasContract* c, size_t i, const char** pledge_name,
                                          const GeasValue** err) {
    if (!c) return GEAS_ERR_TYPE;
    return toC(partialError(c, i, pledge_name, err));
}

GEAS_EXPORT GeasStatus geas_partial_value(GeasContract* c, GeasContract* owner, GeasValue* out) {
    if (!c || !owner || !out) return GEAS_ERR_TYPE;
    return toC(partialValue(c, owner, out));
}

GEAS_EXPORT int geas_partial_lapsed(GeasContract* c, const char* name) {
    if (!c || !name) return 0;
    return partialLapsed(c, name) ? 1 : 0;
}

GEAS_EXPORT int geas_contract_term_lapsed(GeasContract* c) {
    return c && termLapsed(c) ? 1 : 0;
}

GEAS_EXPORT GeasRemedyState geas_remedy_state(GeasContract* c, const char* remedy_name) {
    if (!c || !remedy_name) return GEAS_REMEDY_IDLE;
    return remedyState(c, remedy_name);
}

GEAS_EXPORT size_t geas_partial_remedy_count(GeasContract* c) {
    return c ? remedyFailedCount(c) : 0;
}

GEAS_EXPORT const char* geas_partial_remedy_name(GeasContract* c, size_t i) {
    return c ? remedyFailedName(c, i) : nullptr;
}

GEAS_EXPORT GeasStatus geas_partial_remedy_status(GeasContract* c, size_t i) {
    if (!c) return GEAS_ERR_TYPE;
    return toC(remedyFailedStatus(c, i));
}

GEAS_EXPORT int geas_partial_remedy_lapsed(GeasContract* c, size_t i) {
    return c && remedyFailedLapsed(c, i) ? 1 : 0;
}

GEAS_EXPORT GeasStatus geas_partial_remedy_error(GeasContract* c, size_t i, const GeasValue** err) {
    if (!c) return GEAS_ERR_TYPE;
    return toC(remedyFailedError(c, i, err));
}

// ---- declared attributes ----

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
