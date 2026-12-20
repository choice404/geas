// The two fulfillment paths. The receipt path validates and copies in on
// the caller's thread under the instance lock, then hands the future to the
// pool; the worker runs the gate, the body, the latch, the policy, and the
// remedy pass under the same lock, delivers the events that recorded, and
// only then publishes the outcome. A synchronous call from a pool worker,
// which is a call from inside a body, runs the same walk inline instead of
// parking the worker on work only the pool can run
#include "fulfill.hpp"

#include <cstring>

#include "core.hpp"
#include "course.hpp"
#include "courseops.hpp"
#include "desc.hpp"
#include "future.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// The checks every host call makes before the pledge is known: the counts,
// the state, the name, the kind. Answers the pledge index or the status
Result<uint32_t> admitCall(GeasContract* c, const char* name, const GeasValue* args,
                           size_t nargs, const GeasRef* refs, size_t nrefs) {
    if ((nargs > 0 && !args) || (nrefs > 0 && !refs)) return Fail(Status::Type);
    // A course runs its contract's pledges; the host delivers signals
    if (!isLive(c) || eventsBlocked(c) || c->course) return Fail(Status::State);
    const GeasContractDesc& d = *c->desc;
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (strcmp(d.pledges[i].name, name) != 0) continue;
        // A signal is delivered through geas_signal, never fulfilled
        if (isSignal(d, i)) return Fail(Status::Type);
        // Compared without the sum, which a host's counts could wrap
        if (nargs > d.pledges[i].nargs || nrefs != d.pledges[i].nargs - nargs) {
            return Fail(Status::Type);
        }
        return i;
    }
    return Fail(Status::Name);
}

// The outcome of one run under the instance lock: the cancel noted, the
// latch, the policy, the episode, and the pass a break made due
Status settleOutcome(GeasContract* c, uint32_t pidx, Status st, const GeasValue& out) {
    noteCancel(c);
    if (st == Status::Ok) {
        latchPledge(c, pidx, out);
        evalPolicy(c);
    }
    st = episodeAfter(c, pidx, st, &out);
    remedyDrive(c);
    return st;
}

// The receipt's task fields, on the caller's thread under the lock
Status prepareTask(GeasFuture* f, uint32_t pidx, const GeasValue* args, size_t nargs,
                   const GeasRef* refs, size_t nrefs) {
    GeasContract* c = f->c;
    if (nrefs > 0) {
        f->refs = reinterpret_cast<GeasRef*>(instanceBytes(c, nrefs * sizeof(GeasRef)));
        if (!f->refs) return Status::OOM;
        memcpy(f->refs, refs, nrefs * sizeof(GeasRef));
        f->nrefs = nrefs;
    }
    GeasValue* frame = nullptr;
    Status st = prepareFrame(c, pidx, args, nargs, refs, nrefs, &frame);
    if (st != Status::Ok) return st;
    f->fn = c->fns[pidx];
    f->pidx = pidx;
    f->frame = frame;
    f->frameNargs = c->desc->pledges[pidx].nargs;
    f->refSlots = (nrefs > 0 && frame) ? frame + nargs : nullptr;
    return Status::Ok;
}

// The run both inline paths share, once the call passed its checks. out
// receives the value on Ok only
Status fulfillLocked(GeasContract* c, uint32_t pidx, const GeasValue* args, size_t nargs,
                     const GeasRef* refs, size_t nrefs, WriteBackSet& set, GeasValue* out) {
    Status st = fulfillGate(c, pidx);
    if (st != Status::Ok) return st;
    GeasValue* frame = nullptr;
    st = prepareFrame(c, pidx, args, nargs, refs, nrefs, &frame);
    if (st != Status::Ok) return st;
    st = episodeBefore(c, pidx);
    if (st != Status::Ok) return st;
    GeasValue res{};
    st = runAttempts(c, pidx, c->fns[pidx], frame, nargs + nrefs, &res);
    st = settleOutcome(c, pidx, st, res);
    // A host break that waited out the pass reclaimed the frame and result
    if (c->isReclaimed) return Status::State;
    if (st != Status::Ok) return st;
    if (nrefs > 0 && frame) {
        st = writeBackTake(c, refs, frame + nargs, nrefs, set);
        if (st != Status::Ok) return st;
    }
    *out = res;
    return Status::Ok;
}

Status fulfillInline(GeasContract* c, const char* name, const GeasValue* args, size_t nargs,
                     const GeasRef* refs, size_t nrefs, GeasValue* out) {
    WriteBackSet set{nullptr, 0};
    lockInstance(c);
    // A host thread waits out another thread's delivery; a hook, a body, or
    // a write back keeps the refusal
    awaitDelivery(c, Await::Live);
    tick(c);
    Result<uint32_t> pidx = admitCall(c, name, args, nargs, refs, nrefs);
    Status st = pidx ? fulfillLocked(c, *pidx, args, nargs, refs, nrefs, set, out) : pidx.error();
    unlockInstance(c);
    writeBackRun(c, set);
    return st;
}

}  // namespace

// The caller holds the instance lock exactly once and this adds no hold of
// its own, so the retry delay and the gaps between remedies release it for
// real. A retry a park row saved is waited out first, and another thread's
// delivery before anything is read, the lock given up for the wait
Status courseFulfill(GeasContract* c, uint32_t pidx, const GeasValue* args, size_t nargs,
                     GeasValue* out) {
    settleDelivery(c);
    tick(c);
    if (c->isReclaimed) return Status::State;
    if (nargs > 0 && !args) return Status::Type;
    if (!isLive(c) || eventsBlocked(c)) return Status::State;
    const GeasContractDesc& d = *c->desc;
    if (pidx >= d.npledges) return Status::Name;
    if (isSignal(d, pidx)) return Status::Type;
    if (nargs != d.pledges[pidx].nargs) return Status::Type;
    Status st = retryHold(c, pidx);
    if (st != Status::Ok) return st;
    WriteBackSet set{nullptr, 0};
    return fulfillLocked(c, pidx, args, nargs, nullptr, 0, set, out);
}

// The outermost release delivers this fulfillment's events, and only then
// is the outcome published, so a host whose wait returned has seen them
void runTask(GeasFuture* f) {
    GeasContract* c = f->c;
    setRunningFuture(f);
    lockInstance(c);
    Status gate = fulfillGate(c, f->pidx);
    if (gate == Status::Ok) gate = episodeBefore(c, f->pidx);
    if (gate != Status::Ok) {
        unlockInstance(c);
        futureFinish(f, toC(gate), nullptr);
        setRunningFuture(nullptr);
        return;
    }
    GeasValue out{};
    f->isRunning = 1;
    Status st = runAttempts(c, f->pidx, f->fn, f->frame, f->frameNargs, &out);
    st = settleOutcome(c, f->pidx, st, out);
    f->isRunning = 0;
    unlockInstance(c);
    futureFinish(f, toC(st), &out);
    setRunningFuture(nullptr);
}

// Every failure short of the receipt itself is delivered through the wait
GeasFuture* pledgeFulfill(GeasContract* c, const char* name, const GeasValue* args, size_t nargs,
                          const GeasRef* refs, size_t nrefs) {
    GeasFuture* f = futureNew(c);
    if (!f) return nullptr;
    lockInstance(c);
    awaitDelivery(c, Await::Live);
    tick(c);
    Result<uint32_t> pidx = admitCall(c, name, args, nargs, refs, nrefs);
    Status st = pidx ? prepareTask(f, *pidx, args, nargs, refs, nrefs) : pidx.error();
    // The pool's hold is taken while the instance lock is held, so a break
    // and a free between the unlock and the enqueue find the receipt held
    GeasRuntime& rt = *c->rt;
    if (st == Status::Ok) {
        Guard guard(f->mu);
        f->refcnt = 2;
    }
    unlockInstance(c);
    if (st != Status::Ok) {
        futureFinish(f, toC(st), nullptr);
        return f;
    }
    poolEnqueue(rt, f);
    return f;
}

// Exactly fulfill plus wait on the same path, the receipt released before
// returning; inline on a pool worker
Status pledgeFulfillSync(GeasContract* c, const char* name, const GeasValue* args, size_t nargs,
                         const GeasRef* refs, size_t nrefs, GeasValue* out) {
    memset(static_cast<void*>(out), 0, sizeof(*out));
    if (onPoolWorker()) return fulfillInline(c, name, args, nargs, refs, nrefs, out);
    GeasFuture* f = pledgeFulfill(c, name, args, nargs, refs, nrefs);
    if (!f) return Status::OOM;
    Status st = futureWait(f, out);
    Status released = futureRelease(f);
    if (released != Status::Ok) return released;
    return st;
}

}  // namespace geas::rt
