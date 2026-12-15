// The runtime surface of geas.h: the lifecycle, the registrar, the iname
// table, the clock, the bindings, the event hook, and the declared
// attributes
#include <cstring>

#include "attrs.hpp"
#include "events.hpp"
#include "runtime.hpp"
#include "status.hpp"

using namespace geas::rt;

namespace {

constexpr uint32_t poolDefaultThreads = 4;
constexpr uint32_t poolMaxThreads = 256;

}  // namespace

GEAS_EXPORT GeasStatus geas_runtime_init(const GeasRuntimeConfig* cfg, GeasRuntime** out) {
    if (!out) return GEAS_ERR_TYPE;
    uint32_t nworkers = poolDefaultThreads;
    if (cfg && cfg->max_threads != 0) {
        if (cfg->max_threads > poolMaxThreads) return GEAS_ERR_TYPE;
        nworkers = cfg->max_threads;
    }
    Result<GeasRuntime*> rt = runtimeCreate(nworkers);
    if (!rt) return toC(rt.error());
    *out = *rt;
    return GEAS_OK;
}

GEAS_EXPORT void geas_runtime_shutdown(GeasRuntime* rt) {
    if (!rt) return;
    runtimeShutdown(rt);
}

GEAS_EXPORT GeasStatus geas_runtime_set_event_hook(GeasRuntime* rt, GeasEventFn fn, void* user) {
    if (!rt) return GEAS_ERR_TYPE;
    setEventHook(*rt, fn, user);
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_pledge_bind(GeasRuntime* rt, const char* pledge_name, GeasPledgeFn fn) {
    if (!rt || !pledge_name || !fn) return GEAS_ERR_TYPE;
    return toC(bindBody(*rt, pledge_name, fn, nullptr, nullptr));
}

GEAS_EXPORT GeasStatus geas_pledge_bind_user(GeasRuntime* rt, const char* pledge_name,
                                             GeasPledgeUserFn fn, void* user) {
    if (!rt || !pledge_name || !fn) return GEAS_ERR_TYPE;
    return toC(bindBody(*rt, pledge_name, nullptr, fn, user));
}

// The counter a testing build fails event allocations through, which the
// events gate sets from its own code
#ifdef GEAS_RUNTIME_TESTING
GEAS_EXPORT uint32_t geas_test_event_alloc_failures = 0;

uint32_t* geas::rt::eventAllocFailuresCounter() {
    return &geas_test_event_alloc_failures;
}
#endif

GEAS_EXPORT GeasStatus geas_module_load(GeasRuntime* rt, const char* so_path) {
    if (!rt || !so_path) return GEAS_ERR_TYPE;
    return toC(loadModule(*rt, so_path));
}

GEAS_EXPORT GeasStatus geas_register_contract_sized(GeasRuntime* rt, const GeasContractDesc* desc,
                                                    size_t desc_size) {
    if (!rt || !desc) return GEAS_ERR_TYPE;
    return toC(registerContract(*rt, *desc, desc_size));
}

// The V1 symbol reads the V1 prefix alone; the parentheses keep the header's
// macro from rewriting the name
GEAS_EXPORT GeasStatus(geas_register_contract)(GeasRuntime* rt, const GeasContractDesc* desc) {
    return geas_register_contract_sized(rt, desc, GEAS_CONTRACT_DESC_V1_SIZE);
}

GEAS_EXPORT GeasStatus geas_runtime_freeze(GeasRuntime* rt) {
    if (!rt) return GEAS_ERR_TYPE;
    Guard guard(rt->lock);
    rt->isFrozen = 1;
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_runtime_set_clock(GeasRuntime* rt, GeasClockFn now_fn,
                                              GeasSleepFn sleep_fn, void* user) {
    if (!rt) return GEAS_ERR_TYPE;
    Guard guard(rt->lock);
    rt->nowFn = now_fn;
    rt->sleepFn = sleep_fn;
    rt->clockUser = user;
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_iname_lookup(GeasRuntime* rt, const char* mangled,
                                         GeasInameEntry* out) {
    if (!rt || !mangled || !out) return GEAS_ERR_TYPE;
    Guard guard(rt->lock);
    return toC(rt->inames.lookup(mangled, out));
}

GEAS_EXPORT size_t geas_iname_count(GeasRuntime* rt) {
    if (!rt) return 0;
    Guard guard(rt->lock);
    return rt->inames.count();
}

GEAS_EXPORT GeasStatus geas_iname_at(GeasRuntime* rt, size_t i, GeasInameEntry* out) {
    if (!rt || !out) return GEAS_ERR_TYPE;
    Guard guard(rt->lock);
    return toC(rt->inames.at(i, out));
}

GEAS_EXPORT GeasStatus geas_iname_dump(GeasRuntime* rt, char* buf, size_t cap, size_t* need) {
    if (!rt || !need) return GEAS_ERR_TYPE;
    Guard guard(rt->lock);
    return toC(rt->inames.dump(buf, cap, need));
}

GEAS_EXPORT GeasStatus geas_attr_count(GeasRuntime* rt, const char* contract, size_t* count) {
    if (!count) return GEAS_ERR_TYPE;
    *count = 0;
    if (!rt || !contract) return GEAS_ERR_TYPE;
    const GeasContractDesc* d = attrContract(*rt, contract);
    if (!d) return GEAS_ERR_NAME;
    *count = d->nattrs;
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_attr_at(GeasRuntime* rt, const char* contract, size_t index,
                                    GeasAttrInfo* out) {
    if (!out) return GEAS_ERR_TYPE;
    memset(out, 0, sizeof(*out));
    if (!rt || !contract) return GEAS_ERR_TYPE;
    const GeasContractDesc* d = attrContract(*rt, contract);
    if (!d) return GEAS_ERR_NAME;
    return toC(attrAt(*d, index, out));
}

GEAS_EXPORT GeasStatus geas_contract_attr(GeasRuntime* rt, const char* contract, const char* key,
                                          const GeasValue** out) {
    if (!out) return GEAS_ERR_TYPE;
    *out = nullptr;
    if (!rt || !contract || !key) return GEAS_ERR_TYPE;
    const GeasContractDesc* d = attrContract(*rt, contract);
    if (!d) return GEAS_ERR_NAME;
    return toC(attrFind(*d, nullptr, key, out));
}

GEAS_EXPORT GeasStatus geas_item_attr(GeasRuntime* rt, const char* contract, const char* item,
                                      const char* key, const GeasValue** out) {
    if (!out) return GEAS_ERR_TYPE;
    *out = nullptr;
    if (!rt || !contract || !item || !key) return GEAS_ERR_TYPE;
    const GeasContractDesc* d = attrContract(*rt, contract);
    if (!d) return GEAS_ERR_NAME;
    return toC(attrFind(*d, item, key, out));
}
