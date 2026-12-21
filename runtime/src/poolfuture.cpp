// The receipt's life: made and linked onto its instance, held by the host
// and by the pool, finished once, forfeited by a break, delivered once by a
// wait that writes the refs back, and released. The lock order is the
// instance's above the future's, the order a break and a delivery share
#include <cstdlib>
#include <cstring>

#include "core.hpp"
#include "fulfill.hpp"
#include "future.hpp"
#include "owned.hpp"

namespace geas::rt {

namespace {

// The receipt this pool worker runs, from its gate until its outcome is
// published after the delivery of its events
thread_local GeasFuture* t_runningFuture;

void publishDone(GeasFuture* f) {
    __atomic_store_n(&f->done, 1, __ATOMIC_RELEASE);
    f->cv.broadcast();
}

// The lazy tick, only tried: a waiter never queues behind an instance
void tryTick(GeasContract* c) {
    if (!tryLockInstance(c)) return;
    tick(c);
    unlockInstance(c);
}

// The delivery proper: marked waited under both locks, the default write
// backs under the instance lock, the callbacks after it
Status deliver(GeasFuture* f, GeasValue* out) {
    GeasContract* c = f->c;
    lockInstance(c);
    f->mu.lock();
    if (f->waited) {
        f->mu.unlock();
        unlockInstance(c);
        return Status::State;
    }
    f->waited = 1;
    Status st = fromC(f->status);
    GeasValue value = f->value;
    f->mu.unlock();
    WriteBackSet set{nullptr, 0};
    if (st == Status::Ok && f->nrefs > 0 && f->refSlots) {
        Status wb = c->isReclaimed ? Status::State
                                   : writeBackTake(c, f->refs, f->refSlots, f->nrefs, set);
        if (wb != Status::Ok) {
            unlockInstance(c);
            return wb;
        }
    }
    *out = value;
    unlockInstance(c);
    writeBackRun(c, set);
    return st;
}

}  // namespace

GeasFuture* runningFuture() {
    return t_runningFuture;
}

void setRunningFuture(GeasFuture* f) {
    t_runningFuture = f;
}

void futureFree(GeasFuture* f) {
    f->mu.destroy();
    f->cv.destroy();
    free(f);
}

GeasFuture* futureNew(GeasContract* c) {
    auto* f = allocZeroed<GeasFuture>();
    if (!f) return nullptr;
    if (f->mu.init(LockRank::Future) != Status::Ok) {
        free(f);
        return nullptr;
    }
    if (f->cv.init() != Status::Ok) {
        f->mu.destroy();
        free(f);
        return nullptr;
    }
    f->c = c;
    f->refcnt = 1;
    InstanceGuard guard(c);
    f->next = c->futures;
    c->futures = f;
    return f;
}

void futureUnref(GeasFuture* f) {
    f->mu.lock();
    uint32_t left = --f->refcnt;
    f->mu.unlock();
    if (left == 0) futureFree(f);
}

void futureFinish(GeasFuture* f, GeasStatus st, const GeasValue* val) {
    Guard guard(f->mu);
    if (__atomic_load_n(&f->done, __ATOMIC_RELAXED)) return;
    // A receipt its own body's break forfeited keeps that GEAS_ERR_STATE
    if (!f->isForfeited) {
        f->status = st;
        if (val) f->value = *val;
    }
    publishDone(f);
}

// The fulfillment running on this thread, whose own body broke the
// instance, is published by its worker once that ending's events are out
void futureForfeit(GeasFuture* f) {
    Guard guard(f->mu);
    if (f->waited) return;
    f->status = GEAS_ERR_STATE;
    memset(static_cast<void*>(&f->value), 0, sizeof(f->value));
    f->frame = nullptr;
    f->refs = nullptr;
    f->refSlots = nullptr;
    f->nrefs = 0;
    if (f == t_runningFuture) f->isForfeited = 1;
    else publishDone(f);
}

bool futureHeld(GeasFuture* f) {
    Guard guard(f->mu);
    return f->refcnt > 1 || !__atomic_load_n(&f->done, __ATOMIC_RELAXED);
}

// A hook delivering this receipt's own events runs before its outcome is
// published, so waiting here would wait on this very thread
Status futureWait(GeasFuture* f, GeasValue* out) {
    if (f == t_runningFuture) return Status::State;
    tryTick(f->c);
    f->mu.lock();
    while (!__atomic_load_n(&f->done, __ATOMIC_RELAXED)) f->cv.wait(f->mu.native());
    f->mu.unlock();
    return deliver(f, out);
}

// A waited receipt, or one a reclaim forfeited, leaves the instance's list
// under its lock and drops the receipt's hold; a queued worker keeps its own
Status futureRelease(GeasFuture* f) {
    GeasContract* c = f->c;
    lockInstance(c);
    f->mu.lock();
    bool canRelease = __atomic_load_n(&f->done, __ATOMIC_RELAXED) && (f->waited || c->isReclaimed);
    f->mu.unlock();
    GeasFuture** entry = &c->futures;
    while (canRelease && *entry && *entry != f) entry = &(*entry)->next;
    if (!canRelease || !*entry) {
        unlockInstance(c);
        return Status::State;
    }
    *entry = f->next;
    unlockInstance(c);
    futureUnref(f);
    return Status::Ok;
}

}  // namespace geas::rt
