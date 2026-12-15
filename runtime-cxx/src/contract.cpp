// The arena lifecycle of an instance: sign over vows, break, free, and the
// reads that need no tick. Sign resolves under the runtime lock alone, builds
// with no lock held but the fresh instance's own, and publishes under the
// runtime lock, so the edge stays instance above runtime and never the
// reverse. The workflow, the events, the store, and the course hang their
// parts here as the core grows them, see README.md
#include "contract.hpp"

#include <cstdlib>
#include <cstring>

#include "conform.hpp"
#include "desc.hpp"
#include "owned.hpp"
#include "runtime.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

const GeasVowDesc* findVowDesc(const GeasContractDesc& d, const char* name) {
    for (uint32_t i = 0; i < d.nvows; i++) {
        if (strcmp(d.vows[i].name, name) == 0) return &d.vows[i];
    }
    return nullptr;
}

// A vow is a value locked at sign; an instance handle is neither
Status copyVowValue(GeasContract* c, const GeasValue& src, GeasValue& dst) {
    if (src.ty == GEAS_TY_INSTANCE) return Status::Type;
    return deepCopy(c, src, dst);
}

Status bindOverrides(GeasContract* c, const GeasVowBinding* vows, size_t nvows, uint8_t* bound) {
    const GeasContractDesc& d = *c->desc;
    for (size_t i = 0; i < nvows; i++) {
        if (!vows[i].name) return Status::Name;
        const GeasVowDesc* vd = findVowDesc(d, vows[i].name);
        if (!vd) return Status::Name;
        if (vows[i].value.ty != vd->ty) return Status::Type;
        size_t slot = static_cast<size_t>(vd - d.vows);
        Status st = copyVowValue(c, vows[i].value, c->vowVals[slot]);
        if (st != Status::Ok) return st;
        bound[slot] = 1;
    }
    return Status::Ok;
}

// The overrides first, a default for every vow left, then every vow held to
// its declared type in the copy the instance keeps
Status bindVows(GeasContract* c, const GeasVowBinding* vows, size_t nvows) {
    const GeasContractDesc& d = *c->desc;
    if (d.nvows == 0) return nvows == 0 ? Status::Ok : Status::Name;
    uint64_t bytes = static_cast<uint64_t>(d.nvows) * sizeof(GeasValue);
    c->vowVals = reinterpret_cast<GeasValue*>(instanceBytes(c, bytes));
    if (!c->vowVals) return Status::OOM;
    memset(static_cast<void*>(c->vowVals), 0, static_cast<size_t>(bytes));
    Owned<uint8_t> bound(static_cast<uint8_t*>(calloc(d.nvows, 1)));
    if (!bound) return Status::OOM;
    Status st = bindOverrides(c, vows, nvows, bound.get());
    for (uint32_t j = 0; st == Status::Ok && j < d.nvows; j++) {
        if (bound[j]) continue;
        if (!d.vows[j].has_default) st = Status::Unbound;
        else st = copyVowValue(c, d.vows[j].default_value, c->vowVals[j]);
    }
    for (uint32_t j = 0; st == Status::Ok && j < d.nvows; j++) st = checkVow(d, j, c->vowVals[j]);
    return st;
}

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

struct Resolved {
    const GeasContractDesc* desc;
    GeasPledgeFn* fns;
    GeasPledgeFn* remedyFns;
};

// Phase one, under the runtime lock alone
Result<Resolved> resolveLocked(GeasRuntime& rt, const char* name, uint64_t expectedHash) {
    const GeasContractDesc* d = findDesc(rt, name);
    if (!d) return Fail(Status::Name);
    if (expectedHash != 0 && expectedHash != d->shape_hash) return Fail(Status::Version);
    Status st = validateWorkflow(*d);
    if (st != Status::Ok) return Fail(st);
    Result<GeasPledgeFn*> fns = resolveDispatch(rt, *d);
    if (!fns) return Fail(fns.error());
    Result<GeasPledgeFn*> remedyFns = resolveRemedies(rt, *d);
    if (!remedyFns) {
        free(*fns);
        return Fail(remedyFns.error());
    }
    return Resolved{d, *fns, *remedyFns};
}

// Phase two, on an instance nothing else can reach yet
Status buildInstance(GeasContract* c, GeasPledgeFn* fns, const GeasVowBinding* vows, size_t nvows) {
    const GeasContractDesc& d = *c->desc;
    if (d.npledges > 0) {
        size_t bytes = d.npledges * sizeof(GeasPledgeFn);
        c->fns = reinterpret_cast<GeasPledgeFn*>(instanceBytes(c, bytes));
        if (!c->fns) return Status::OOM;
        memcpy(c->fns, fns, bytes);
    }
    Status st = bindVows(c, vows, nvows);
    if (st != Status::Ok) return st;
    // A store connection and a course are the core's to open and start
    if (d.nschemas > 0 || d.course_fn) return Status::State;
    return Status::Ok;
}

// Phase three, the stamps and the publish
Status publishInstance(GeasRuntime& rt, GeasContract* c) {
    int64_t now = runtimeNow(rt);
    c->state = GEAS_SIGNED;
    c->shapeHash = c->desc->shape_hash;
    c->signedAt = now / 1000;
    c->signedMs = now;
    lockInstance(c);
    rt.lock.lock();
    c->slot = rt.instances.size();
    Status st = rt.instances.push(c);
    rt.lock.unlock();
    unlockInstance(c);
    return st;
}

}  // namespace

void lockInstance(GeasContract* c) {
    c->mu.lock();
}

void unlockInstance(GeasContract* c) {
    c->mu.unlock();
}

Status contractSign(GeasRuntime& rt, const char* name, const GeasVowBinding* vows,
                    size_t nvows, uint64_t expectedHash, GeasContract** out) {
    rt.lock.lock();
    Result<Resolved> resolved = resolveLocked(rt, name, expectedHash);
    rt.lock.unlock();
    if (!resolved) return resolved.error();
    Owned<GeasPledgeFn> fns(resolved->fns);
    auto* c = allocZeroed<GeasContract>();
    if (!c) {
        free(resolved->remedyFns);
        return Status::OOM;
    }
    if (c->mu.init(LockRank::Instance) != Status::Ok) {
        free(resolved->remedyFns);
        free(c);
        return Status::OOM;
    }
    c->rt = &rt;
    c->desc = resolved->desc;
    c->remedyFns = resolved->remedyFns;
    Status st = buildInstance(c, fns.get(), vows, nvows);
    if (st == Status::Ok) st = publishInstance(rt, c);
    if (st != Status::Ok) {
        instanceFree(c);
        return st;
    }
    *out = c;
    return Status::Ok;
}

// No pledge latched, so no remedy is due and Signed or Partial breaks
// straight to Broken; the heap goes and the vow pointers with it
Status contractBreak(GeasContract* c) {
    InstanceGuard guard(c);
    if (c->state == GEAS_UNSIGNED) return Status::State;
    c->heap.freeAll();
    c->vowVals = nullptr;
    c->fns = nullptr;
    c->isReclaimed = 1;
    c->state = GEAS_BROKEN;
    return Status::Ok;
}

Status contractFree(GeasContract* c) {
    lockInstance(c);
    bool isReady = c->isReclaimed;
    unlockInstance(c);
    if (!isReady) return Status::State;
    GeasRuntime& rt = *c->rt;
    rt.lock.lock();
    // The last entry moves into the freed slot
    GeasContract* moved = rt.instances[rt.instances.size() - 1];
    rt.instances.swapRemove(c->slot);
    moved->slot = c->slot;
    rt.lock.unlock();
    instanceFree(c);
    return Status::Ok;
}

GeasContractState contractState(GeasContract* c) {
    InstanceGuard guard(c);
    return c->state;
}

const GeasValue* vowRef(GeasContract* c, const char* name) {
    InstanceGuard guard(c);
    if (!c->vowVals) return nullptr;
    const GeasVowDesc* vd = findVowDesc(*c->desc, name);
    return vd ? &c->vowVals[vd - c->desc->vows] : nullptr;
}

void instanceFree(GeasContract* c) {
    c->heap.freeAll();
    free(c->remedyFns);
    c->mu.destroy();
    free(c);
}

}  // namespace geas::rt
