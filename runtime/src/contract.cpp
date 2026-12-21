// The lifecycle of an instance: sign, break, free, and the state read. Sign
// resolves under the runtime lock alone, builds with no lock held but the
// fresh instance's own, and publishes under the instance lock above the
// runtime lock, so the edge stays instance above runtime and never the
// reverse. The workflow, the store, and the course hang their parts here as
// the core grows them, see core.hpp
#include "contract.hpp"

#include <cstdlib>
#include <cstring>

#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "future.hpp"
#include "owned.hpp"
#include "runtime.hpp"
#include "store.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

// One fn per pledge: the host binding, then the compiled body, then a
// foreign symbol; a signal keeps a nullptr slot nothing calls
Result<GeasPledgeFn*> resolveDispatch(const GeasRuntime& rt, const GeasContractDesc& d) {
    if (d.npledges == 0) return nullptr;
    Owned<GeasPledgeFn> fns(allocZeroedArray<GeasPledgeFn>(d.npledges));
    if (!fns) return Fail(Status::OOM);
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (isSignal(d, i)) continue;
        GeasPledgeFn fn = findBinding(rt, &d.pledges[i]);
        if (!fn) fn = d.pledges[i].fn;
        if (!fn) fn = foreignPledge(d, i);
        if (!fn) return Fail(Status::Unbound);
        fns[i] = fn;
    }
    return fns.release();
}

Result<GeasPledgeFn*> resolveRemedies(const GeasRuntime& rt, const GeasContractDesc& d) {
    if (d.nremedies == 0) return nullptr;
    Owned<GeasPledgeFn> fns(allocZeroedArray<GeasPledgeFn>(d.nremedies));
    if (!fns) return Fail(Status::OOM);
    for (uint32_t i = 0; i < d.nremedies; i++) {
        GeasPledgeFn fn = findBinding(rt, &d.remedies[i]);
        if (!fn) fn = d.remedies[i].fn;
        if (!fn) fn = foreignRemedy(d, i);
        if (!fn) return Fail(Status::Unbound);
        fns[i] = fn;
    }
    return fns.release();
}

}  // namespace

void resolvedFree(Resolved& r) {
    free(r.fns);
    free(r.remedyFns);
    free(r.bindings);
}

Result<Resolved> resolveTables(GeasRuntime& rt, const GeasContractDesc* d) {
    Status st = validateWorkflow(*d);
    if (st != Status::Ok) return Fail(st);
    Resolved r{d, nullptr, nullptr, nullptr};
    Result<GeasPledgeFn*> fns = resolveDispatch(rt, *d);
    Result<GeasPledgeFn*> remedyFns = fns ? resolveRemedies(rt, *d) : Fail(fns.error());
    Result<Binding*> bindings = remedyFns ? snapshotBindings(rt) : Fail(remedyFns.error());
    if (fns) r.fns = *fns;
    if (remedyFns) r.remedyFns = *remedyFns;
    if (bindings) r.bindings = *bindings;
    if (bindings) return r;
    resolvedFree(r);
    return Fail(bindings.error());
}

Result<GeasContract*> instanceNew(GeasRuntime& rt, Resolved& r) {
    auto* c = allocZeroed<GeasContract>();
    if (!c || c->mu.init(LockRank::Instance) != Status::Ok) {
        // The dispatch stays the caller's to free
        free(c);
        free(r.remedyFns);
        free(r.bindings);
        r.remedyFns = nullptr;
        r.bindings = nullptr;
        return Fail(Status::OOM);
    }
    c->rt = &rt;
    c->desc = r.desc;
    c->remedyFns = r.remedyFns;
    c->bindings = r.bindings;
    r.remedyFns = nullptr;
    r.bindings = nullptr;
    return c;
}

Status copyDispatch(GeasContract* c, const GeasPledgeFn* fns) {
    const GeasContractDesc& d = *c->desc;
    if (d.npledges == 0) return Status::Ok;
    size_t bytes = d.npledges * sizeof(GeasPledgeFn);
    c->fns = reinterpret_cast<GeasPledgeFn*>(instanceBytes(c, bytes));
    if (!c->fns) return Status::OOM;
    memcpy(c->fns, fns, bytes);
    return Status::Ok;
}

namespace {

// Phase one, under the runtime lock alone
Result<Resolved> resolveLocked(GeasRuntime& rt, const char* name, uint64_t expectedHash) {
    const GeasContractDesc* d = findDesc(rt, name);
    if (!d) return Fail(Status::Name);
    if (expectedHash != 0 && expectedHash != d->shape_hash) return Fail(Status::Version);
    return resolveTables(rt, d);
}

// Phase two, on an instance nothing else can reach yet
Status buildInstance(GeasContract* c, const GeasPledgeFn* fns, const GeasVowBinding* vows,
                     size_t nvows) {
    Status st = copyDispatch(c, fns);
    if (st != Status::Ok) return st;
    st = bindVows(c, vows, nvows);
    if (st != Status::Ok) return st;
    st = storeAttach(c);
    if (st == Status::Ok) st = flowInit(c);
    if (st == Status::Ok) st = courseInit(c);
    return st;
}

// Phase three, the stamps and the publish. The sign's own event goes out at
// the outermost release, a body's sign after the body lets go
Status publishInstance(GeasRuntime& rt, GeasContract* c, bool isBodyOwned) {
    int64_t now = runtimeNow(rt);
    c->isBodyOwned = isBodyOwned ? 1 : 0;
    c->state = GEAS_SIGNED;
    c->shapeHash = c->desc->shape_hash;
    c->signedAt = now / 1000;
    c->signedMs = now;
    flowStart(c, now);
    lockInstance(c);
    rt.lock.lock();
    Status st = instanceAdd(rt, c, false);
    rt.lock.unlock();
    if (st == Status::Ok) {
        emitEvent(c, GEAS_EVENT_STATE_CHANGED, nullptr, GEAS_UNSIGNED);
        courseStart(c);
    }
    unlockInstance(c);
    return st;
}

}  // namespace

Status contractSign(GeasRuntime& rt, const char* name, const GeasVowBinding* vows,
                    size_t nvows, uint64_t expectedHash, GeasContract** out) {
    // Read before the build takes the fresh instance's lock, which would count
    bool isBodyOwned = inBodyHere();
    rt.lock.lock();
    Result<Resolved> resolved = resolveLocked(rt, name, expectedHash);
    rt.lock.unlock();
    if (!resolved) return resolved.error();
    Owned<GeasPledgeFn> fns(resolved->fns);
    Result<GeasContract*> made = instanceNew(rt, *resolved);
    if (!made) return made.error();
    GeasContract* c = *made;
    Status st = buildInstance(c, fns.get(), vows, nvows);
    if (st == Status::Ok) st = publishInstance(rt, c, isBodyOwned);
    if (st != Status::Ok) {
        instanceFree(c);
        return st;
    }
    *out = c;
    return Status::Ok;
}

// A hook, a body, or a write back meeting another delivery is refused before
// anything is published; a host thread goes on and waits the delivery out.
// The departure from breakCallers is this call's last write to the instance
Status contractBreak(GeasContract* c) {
    if (eventsBlocked(c) && !hostMayWait()) return Status::State;
    __atomic_add_fetch(&c->breakCallers, 1, __ATOMIC_SEQ_CST);
    publishCancel(c, CancelBreak);
    lockInstance(c);
    awaitDelivery(c, Await::All);
    Status st = Status::Ok;
    // A delivery under way carries a break accepted before its reservation.
    // A released instance was handed off, so its bit goes with the refusal
    if (eventsBlocked(c)) {
        st = Status::Ok;
    } else if (c->state == GEAS_UNSIGNED) {
        st = Status::State;
    } else if (c->flow.isReleased || c->flow.isReleasePending) {
        withdrawCancel(c, CancelBreak);
        st = Status::State;
    } else {
        st = breakExplicit(c);
    }
    auto deferred = static_cast<Status>(
        __atomic_exchange_n(&c->eventCancelStatus, static_cast<int32_t>(GEAS_OK), __ATOMIC_SEQ_CST));
    __atomic_sub_fetch(&c->breakCallers, 1, __ATOMIC_SEQ_CST);
    unlockInstance(c);
    if (st == Status::Ok && deferred != Status::Ok) st = deferred;
    return st;
}

namespace {

// Whether nothing on any thread still uses the instance: its heap
// reclaimed, no break or release call on its way out, no write back, body,
// or pass, no event queued or delivering, no course or lane function
// running, no course reader, and no receipt held or pending. A node still
// on the pool keeps its hold and finds the instance ended when it runs, so
// it never holds the free back
Status freeReady(GeasContract* c) {
    const Flow& f = c->flow;
    if (!c->isReclaimed) return Status::State;
    if (__atomic_load_n(&c->breakCallers, __ATOMIC_SEQ_CST)) return Status::State;
    if (__atomic_load_n(&c->releaseCallers, __ATOMIC_SEQ_CST)) return Status::State;
    if (c->writeBacks) return Status::State;
    if (f.inThunk || f.retrying || f.isRemedyActive || f.isReleasePending) return Status::State;
    if (c->eventHead || c->isEventEnqueued || c->isEventDelivering) return Status::State;
    if (__atomic_load_n(&c->eventOwner, __ATOMIC_ACQUIRE)) return Status::State;
    if (!courseIdle(c)) return Status::State;
    for (GeasFuture* f = c->futures; f; f = f->next) {
        if (futureHeld(f)) return Status::State;
    }
    return Status::Ok;
}

// The last entry of the table moves into the freed slot
void instanceRemove(GeasRuntime& rt, GeasContract* c) {
    GeasContract* moved = rt.instances[rt.instances.size() - 1];
    rt.instances.swapRemove(c->slot);
    moved->slot = c->slot;
}

}  // namespace

// The delivery of the instance's last events is waited out rather than
// refused, and a walker still holding the pointer frees it when it lets go
Status contractFree(GeasContract* c) {
    if (threadBusy()) return Status::State;
    // A body's frame still holds an instance the body signed
    if (c->isBodyOwned) return Status::State;
    GeasRuntime& rt = *c->rt;
    lockInstance(c);
    awaitDelivery(c, Await::All);
    Status st = freeReady(c);
    unlockInstance(c);
    if (st != Status::Ok) return st;
    rt.lock.lock();
    instanceRemove(rt, c);
    c->isDropped = 1;
    bool isNow = c->pins == 0 && __atomic_load_n(&c->poolHolds, __ATOMIC_SEQ_CST) == 0;
    rt.lock.unlock();
    if (isNow) instanceFree(c);
    return Status::Ok;
}

// Raised by a thread that holds the instance, the host before its free, the
// instance lock, or a worker's own hold, so the count never climbs back
// from 0 on a dropped instance
void poolHold(GeasContract* c) {
    __atomic_add_fetch(&c->poolHolds, 1, __ATOMIC_SEQ_CST);
}

// The drops and the free's mark meet under the runtime lock, so exactly one
// of them sees the instance dropped with no hold and no pin left
void poolDrop(GeasContract* c) {
    GeasRuntime& rt = *c->rt;
    rt.lock.lock();
    uint32_t left = __atomic_sub_fetch(&c->poolHolds, 1, __ATOMIC_SEQ_CST);
    bool isLast = left == 0 && c->isDropped && c->pins == 0;
    rt.lock.unlock();
    if (isLast) instanceFree(c);
}

GeasContractState contractState(GeasContract* c) {
    InstanceGuard guard(c);
    tick(c);
    return c->state;
}

void instanceFree(GeasContract* c) {
    GeasFuture* f = c->futures;
    while (f) {
        GeasFuture* next = f->next;
        futureFree(f);
        f = next;
    }
    c->futures = nullptr;
    storeClose(c->store);
    c->store = nullptr;
    free(c->autoparkDsn);
    free(c->autoparkKey);
    c->heap.freeAll();
    free(c->subTxn);
    free(c->bindings);
    free(c->remedyFns);
    flowFree(c);
    courseFree(c);
    c->mu.destroy();
    free(c);
}

}  // namespace geas::rt
