// The runtime's registry, its bring up, and the ordered shutdown. The pool
// lives in pool.cpp and the bindings in bind.cpp
#include "runtime.hpp"

#include <dlfcn.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "clock.hpp"
#include "contract.hpp"
#include "core.hpp"
#include "course.hpp"
#include "events.hpp"
#include "owned.hpp"

namespace geas::rt {

const GeasContractDesc* findDesc(const GeasRuntime& rt, const char* name) {
    for (const GeasContractDesc* d : rt.descs) {
        if (strcmp(d->name, name) == 0) return d;
    }
    return nullptr;
}

int64_t runtimeNow(GeasRuntime& rt) {
    rt.lock.lock();
    GeasClockFn fn = rt.nowFn;
    void* user = rt.clockUser;
    rt.lock.unlock();
    return fn ? fn(user) : realtimeMs();
}

StoreSchemes* runtimeSchemes(GeasRuntime& rt) {
    return &rt.schemes;
}

void setEventHook(GeasRuntime& rt, GeasEventFn fn, void* user) {
    Guard guard(rt.lock);
    rt.eventUser = user;
    __atomic_store_n(&rt.eventFn, fn, __ATOMIC_RELEASE);
}

namespace {

// Room for the instances in the table, the held slots, and need more
Status instanceRoom(GeasRuntime& rt, size_t need) {
    size_t used = rt.instances.size() + rt.nreserved;
    if (need > SIZE_MAX - used) return Status::OOM;
    return rt.instances.reserve(used + need);
}

}  // namespace

Status instanceReserve(GeasRuntime& rt) {
    Status st = instanceRoom(rt, 1);
    if (st == Status::Ok) rt.nreserved++;
    return st;
}

void instanceUnreserve(GeasRuntime& rt) {
    rt.nreserved--;
}

// A held slot is room already had, so its push cannot fail
Status instanceAdd(GeasRuntime& rt, GeasContract* c, bool isReserved) {
    if (isReserved) {
        rt.nreserved--;
    } else {
        Status st = instanceRoom(rt, 1);
        if (st != Status::Ok) return st;
    }
    c->slot = rt.instances.size();
    return rt.instances.push(c);
}

Result<GeasRuntime*> runtimeCreate(uint32_t nworkers) {
    auto* rt = allocZeroed<GeasRuntime>();
    if (!rt) return Fail(Status::OOM);
    if (rt->lock.init(LockRank::Runtime) != Status::Ok) {
        free(rt);
        return Fail(Status::OOM);
    }
    rt->nworkers = nworkers;
    if (storeSchemesInit(rt->schemes) != Status::Ok) {
        rt->lock.destroy();
        free(rt);
        return Fail(Status::OOM);
    }
    Status st = poolStart(*rt);
    if (st != Status::Ok) {
        storeSchemesFree(rt->schemes);
        rt->lock.destroy();
        free(rt);
        return Fail(st);
    }
    return rt;
}

// Every instance with its heap, then the descriptor copies and the iname
// table, then the modules in the order they loaded. The pool is joined
void runtimeFree(GeasRuntime* rt) {
    for (GeasContract* c : rt->instances) instanceFree(c);
    rt->instances.freeAll();
    for (GeasContractDesc* d : rt->descs) free(d);
    rt->descs.freeAll();
    rt->inames.freeAll();
    for (void* handle : rt->modules) dlclose(handle);
    rt->modules.freeAll();
    rt->bindings.freeAll();
    storeSchemesFree(rt->schemes);
    rt->qcv.destroy();
    rt->qmu.destroy();
    rt->lock.destroy();
    free(rt);
}

namespace {

// Every retry wait wakes to read the flag; cancelMu is a leaf, so it is
// taken under the runtime lock
void wakeRetryWaits(GeasRuntime& rt) {
    Guard guard(rt.lock);
    for (GeasContract* c : rt.instances) {
        Guard cancel(c->flow.cancelMu);
        c->flow.cancelCv.broadcast();
    }
}

}  // namespace

// The flag first, so a body polling it lets its instance go, then the
// waits, the pool, and only then the single threaded teardown
void runtimeShutdown(GeasRuntime* rt) {
    if (threadBusy() || inJoinBody() || inWriteBack() || onTicker(*rt)) {
        fprintf(stderr, "[libgeasrt] geas_runtime_shutdown refused: called from a body, a "
                        "hook, a write back, the ticker, or a thread holding an instance "
                        "lock\n");
        return;
    }
    __atomic_store_n(&rt->isShuttingDown, 1, __ATOMIC_RELEASE);
    wakeRetryWaits(*rt);
    // A tick waiting on an instance lock gets it and ends before the join
    tickerShutdown(*rt);
    poolStop(*rt);
    runtimeFree(rt);
}

}  // namespace geas::rt
