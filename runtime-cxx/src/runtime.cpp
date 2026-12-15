// The runtime's registry and its arena teardown. The pool, the ticker, and
// shutdown's order of joins are the core's, see README.md
#include "runtime.hpp"

#include <dlfcn.h>

#include <cstdlib>
#include <cstring>

#include "clock.hpp"
#include "contract.hpp"
#include "owned.hpp"

namespace geas::rt {

const GeasContractDesc* findDesc(const GeasRuntime& rt, const char* name) {
    for (const GeasContractDesc* d : rt.descs) {
        if (strcmp(d->name, name) == 0) return d;
    }
    return nullptr;
}

// TODO: the bindings table arrives with geas_pledge_bind
GeasPledgeFn findBinding(const GeasRuntime&, const void*) {
    return nullptr;
}

int64_t runtimeNow(GeasRuntime& rt) {
    rt.lock.lock();
    GeasClockFn fn = rt.nowFn;
    void* user = rt.clockUser;
    rt.lock.unlock();
    return fn ? fn(user) : realtimeMs();
}

Result<GeasRuntime*> runtimeCreate(uint32_t nworkers) {
    auto* rt = allocZeroed<GeasRuntime>();
    if (!rt) return Fail(Status::OOM);
    if (rt->lock.init(LockRank::Runtime) != Status::Ok) {
        free(rt);
        return Fail(Status::OOM);
    }
    rt->nworkers = nworkers;
    return rt;
}

// Every instance with its heap, then the descriptor copies and the iname
// table, then the modules in the order they loaded
void runtimeFree(GeasRuntime* rt) {
    for (GeasContract* c : rt->instances) instanceFree(c);
    rt->instances.freeAll();
    for (GeasContractDesc* d : rt->descs) free(d);
    rt->descs.freeAll();
    rt->inames.freeAll();
    for (void* handle : rt->modules) dlclose(handle);
    rt->modules.freeAll();
    rt->lock.destroy();
    free(rt);
}

}  // namespace geas::rt
