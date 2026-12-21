// The tick a host calls and the ticker that calls it on time. An instance
// tick waits out another thread's delivery; a runtime tick never waits, it
// passes over an instance another thread is delivering and the next tick
// reaches it. The instance table is copied out under the runtime lock and
// walked with it released, every instance pinned for the walk, so no
// instance lock is ever taken under the runtime lock and one freed meanwhile
// keeps its memory until the walk lets go
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

struct Pinned {
    GeasContract** list;
    size_t n;
};

Result<Pinned> instancesPin(GeasRuntime& rt) {
    Guard guard(rt.lock);
    size_t n = rt.instances.size();
    if (n == 0) return Pinned{nullptr, 0};
    auto** list = static_cast<GeasContract**>(malloc(n * sizeof(GeasContract*)));
    if (!list) return Fail(Status::OOM);
    for (size_t i = 0; i < n; i++) {
        list[i] = rt.instances[i];
        list[i]->pins++;
    }
    return Pinned{list, n};
}

// The ones freed while pinned gather at the front, freed with the lock
// released; one the pool still holds is freed by its last worker
void instancesUnpin(GeasRuntime& rt, Pinned pinned) {
    size_t nfree = 0;
    rt.lock.lock();
    for (size_t i = 0; i < pinned.n; i++) {
        GeasContract* c = pinned.list[i];
        c->pins--;
        bool isPoolHeld = __atomic_load_n(&c->poolHolds, __ATOMIC_SEQ_CST) != 0;
        if (c->pins == 0 && c->isDropped && !isPoolHeld) pinned.list[nfree++] = c;
    }
    rt.lock.unlock();
    for (size_t i = 0; i < nfree; i++) instanceFree(pinned.list[i]);
    free(pinned.list);
}

// A hook may stop the ticker, which joins it, so the ticker never waits on
// that hook's delivery
void tickPassing(GeasContract* c) {
    InstanceGuard guard(c);
    tick(c);
}

// Waits one interval of real time on the leaf pair, false once stopped.
// Under tickerMu
bool tickerWait(GeasRuntime& rt) {
    timespec until = monotonicAfter(rt.tickerMs);
    int rc = 0;
    while (!rt.isTickerStop && rc == 0) rc = rt.tickerCv.waitUntil(rt.tickerMu.native(), until);
    if (rt.isTickerStop) return false;
    if (rc != ETIMEDOUT) fprintf(stderr, "[libgeasrt] ticker wait failed: %s\n", strerror(rc));
    return true;
}

void* tickerMain(void* arg) {
    auto& rt = *static_cast<GeasRuntime*>(arg);
    rt.tickerMu.lock();
    while (tickerWait(rt)) {
        rt.tickerMu.unlock();
        Status st = runtimeTick(rt);
        if (st != Status::Ok) fprintf(stderr, "[libgeasrt] ticker tick failed: %d\n", toC(st));
        rt.tickerMu.lock();
    }
    rt.tickerMu.unlock();
    return nullptr;
}

// The lock pair and the thread, under the runtime lock, which the new
// thread never takes while it holds tickerMu
Status tickerSpawn(GeasRuntime& rt, uint32_t intervalMs) {
    if (rt.tickerMu.init(LockRank::Leaf) != Status::Ok) return Status::OOM;
    if (rt.tickerCv.init() != Status::Ok) {
        rt.tickerMu.destroy();
        return Status::OOM;
    }
    rt.tickerMs = intervalMs;
    rt.isTickerStop = 0;
    if (pthread_create(&rt.ticker, nullptr, tickerMain, &rt) == 0) return Status::Ok;
    rt.tickerCv.destroy();
    rt.tickerMu.destroy();
    return Status::OOM;
}

}  // namespace

// A host thread's tick waits out another thread's delivery first; a hook
// or a body keeps the stand down tick makes during a delivery
Status instanceTick(GeasContract* c) {
    InstanceGuard guard(c);
    awaitDelivery(c, Await::Live);
    tick(c);
    return Status::Ok;
}

Status runtimeTick(GeasRuntime& rt) {
    Result<Pinned> pinned = instancesPin(rt);
    if (!pinned) return pinned.error();
    for (size_t i = 0; i < pinned->n; i++) tickPassing(pinned->list[i]);
    instancesUnpin(rt, *pinned);
    return Status::Ok;
}

Status tickerStart(GeasRuntime& rt, uint32_t intervalMs) {
    Guard guard(rt.lock);
    if (rt.isTickerRunning || rt.isTickerStopping) return Status::State;
    Status st = tickerSpawn(rt, intervalMs);
    if (st == Status::Ok) rt.isTickerRunning = 1;
    return st;
}

// Refused on the ticker itself, which would join its own thread, and on a
// thread holding an instance lock a tick in progress may wait for. The pair
// is destroyed only once the join succeeded
Status tickerStop(GeasRuntime& rt) {
    if (holdsInstance()) return Status::State;
    rt.lock.lock();
    if (!rt.isTickerRunning || rt.isTickerStopping || pthread_equal(rt.ticker, pthread_self())) {
        rt.lock.unlock();
        return Status::State;
    }
    rt.isTickerStopping = 1;
    rt.tickerMu.lock();
    rt.isTickerStop = 1;
    rt.tickerCv.broadcast();
    rt.tickerMu.unlock();
    pthread_t thread = rt.ticker;
    rt.lock.unlock();
    int rc = pthread_join(thread, nullptr);
    if (rc != 0) {
        fprintf(stderr, "[libgeasrt] ticker join failed: %s\n", strerror(rc));
        return Status::State;
    }
    Guard guard(rt.lock);
    rt.tickerCv.destroy();
    rt.tickerMu.destroy();
    rt.isTickerRunning = 0;
    rt.isTickerStopping = 0;
    return Status::Ok;
}

bool onTicker(GeasRuntime& rt) {
    Guard guard(rt.lock);
    return rt.isTickerRunning && pthread_equal(rt.ticker, pthread_self());
}

void tickerShutdown(GeasRuntime& rt) {
    rt.lock.lock();
    bool isRunning = rt.isTickerRunning;
    rt.lock.unlock();
    if (isRunning) tickerStop(rt);
}

}  // namespace geas::rt
