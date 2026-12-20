// Handing an obligation from one process to another: the release and the
// claim, the C runtime's handoff.c.
//
// The release ends the instance in this process the way an explicit break
// ends it, the cancel published, the running body waited out, the episode
// rolled back, the futures forfeited, and the heap reclaimed, except that no
// remedy runs and the state never moves. The obligation goes on in its park
// row, which an armed autopark writes one last time first.
//
// The claim resumes a row and takes it out of the store, so a row hands its
// obligation to exactly one claimer: the row is read and the instance built
// unpublished, a table slot is held for it, and one DELETE matching the row
// on every column and its generation takes it; only the claimer whose
// delete took the row publishes. A build that fails leaves the row as it
// was.
//
// Locks: the release takes the instance lock once and waits under it on
// deliveryCv and remedyCv; the claim holds no instance lock while it talks
// to the store, takes the runtime lock alone to hold a slot, and publishes
// with the instance lock above the runtime lock
#include <cstdio>
#include <cstring>

#include "core.hpp"
#include "courselane.hpp"
#include "course.hpp"
#include "park.hpp"
#include "runtime.hpp"
#include "store.hpp"

namespace geas::rt {

namespace {

// How many times a claim reads again a row rewritten between its read and
// its delete before it answers GEAS_ERR_STATE
constexpr int claimRounds = 8;

// Refused on an instance that is over or already handed to a break, left
// pending inside a body or a delivery, which carries it out when it ends,
// and carried out here otherwise. Withdraws its own bit when it refuses
Status releaseBegin(GeasContract* c) {
    Flow& f = c->flow;
    if (c->isReclaimed || f.isReleasePending) return Status::State;
    if (c->state == GEAS_UNSIGNED || f.isBreakPending) {
        withdrawCancel(c, CancelRelease);
        return Status::State;
    }
    // Inside a body or a lane the heap is in use, and a delivery holds the
    // instance; the fulfillment, the last lane, or the delivery carries the
    // release out when it ends
    if (eventsBlocked(c) || f.inThunk > 0 || lanesBusy(c)) {
        f.isReleasePending = 1;
        return Status::Ok;
    }
    return releaseLocked(c);
}

}  // namespace

// This thread's own pass carries the release at its end; a pass on another
// thread finishes first and the release starts none of its own
Status releaseLocked(GeasContract* c) {
    Flow& f = c->flow;
    if (f.isRemedyActive && pthread_equal(f.remedyOwner, pthread_self())) {
        f.isReleasePending = 1;
        return Status::Ok;
    }
    while (f.isRemedyActive) f.remedyCv.wait(c->mu.native());
    f.isReleasePending = 0;
    if (c->isReclaimed) return Status::State;
    Status st = lastRow(c, false);
    if (st != Status::Ok) {
        withdrawCancel(c, CancelRelease);
        courseUnrelease(c);
        return st;
    }
    auto state = static_cast<uint32_t>(c->state);
    reclaimHeap(c);
    f.isReleased = 1;
    // A course not running now is dropped after the heap is marked gone, so
    // its landing writes nothing
    if (c->course) courseStop(c);
    emitEvent(c, GEAS_EVENT_RELEASED, nullptr, state);
    return Status::Ok;
}

// A failure goes to a release caller still inside its call and to nobody
// else: a break never answers for a release
void releaseCarry(GeasContract* c) {
    // A lane of a fork inside its function keeps the release pending; the
    // last lane to end carries it
    if (lanesBusy(c)) return;
    Status st = releaseLocked(c);
    if (st == Status::Ok) return;
    if (__atomic_load_n(&c->releaseCallers, __ATOMIC_SEQ_CST)) {
        __atomic_store_n(&c->releaseStatus, static_cast<int32_t>(st), __ATOMIC_SEQ_CST);
        return;
    }
    fprintf(stderr, "[libgeasrt] deferred release of %s failed: %d\n", c->desc->name,
            static_cast<int>(st));
}

// A hook, a body, or a write back meeting another delivery is refused; a
// host thread waits it out under the lock. The cancel is published before
// the lock, so a polling body returns and a retry wait wakes meanwhile. The
// carried status is read and the caller departs under the lock releaseCarry
// answers under, the departure being this call's last write to the instance
Status contractRelease(GeasContract* c) {
    if (eventsBlocked(c) && !hostMayWait()) return Status::State;
    if (cancelBits(c) & CancelGone) return Status::State;
    __atomic_add_fetch(&c->releaseCallers, 1, __ATOMIC_SEQ_CST);
    publishCancel(c, CancelRelease);
    lockInstance(c);
    awaitDelivery(c, Await::All);
    Status st = releaseBegin(c);
    auto deferred = static_cast<Status>(
        __atomic_exchange_n(&c->releaseStatus, static_cast<int32_t>(GEAS_OK), __ATOMIC_SEQ_CST));
    __atomic_sub_fetch(&c->releaseCallers, 1, __ATOMIC_SEQ_CST);
    unlockInstance(c);
    if (st == Status::Ok && deferred != Status::Ok) st = deferred;
    return st;
}

// The row the build read, matched on every column and its generation in one
// compare and delete; a row another claimer took, or one parked again since
// the read, matches nothing and isTaken stays 0
Status claimTake(GeasRuntime& rt, const char* dsn, const Resumed& r, bool& isTaken) {
    isTaken = false;
    GeasStore* s = nullptr;
    Status st = storeOpen(rt, dsn, &s);
    if (st != Status::Ok) return st;
    int taken = 0;
    st = storeParkTake(*s, r.row, taken);
    storeClose(s);
    isTaken = taken != 0;
    return st;
}

namespace {

// A slot held for the instance built but not yet published, so the row is
// never taken for an instance with nowhere to go
Status claimReserve(GeasRuntime& rt) {
    Guard guard(rt.lock);
    return instanceReserve(rt);
}

void claimUnreserve(GeasRuntime& rt) {
    Guard guard(rt.lock);
    instanceUnreserve(rt);
}

// One round: read, build, hold, take, publish. isRetry is set when the row
// matched nothing but may still be there, rewritten since the read
Status claimRound(GeasRuntime& rt, const char* dsn, const char* key, uint64_t expectedHash,
                  GeasContract** out, bool& isRetry) {
    isRetry = false;
    Resumed r;
    Status st = resumeRead(rt, dsn, key, r);
    if (st == Status::Ok) st = resumeBuild(rt, expectedHash, r);
    if (st == Status::Ok) st = claimReserve(rt);
    if (st != Status::Ok) {
        resumeDiscard(r);
        return st;
    }
    bool isTaken = false;
    st = claimTake(rt, dsn, r, isTaken);
    if (st != Status::Ok || !isTaken) {
        claimUnreserve(rt);
        resumeDiscard(r);
        isRetry = st == Status::Ok;
        return st;
    }
    GeasContract* c = r.c;
    st = resumePublish(r, true);
    resumeDiscard(r);
    if (st == Status::Ok) *out = c;
    return st;
}

}  // namespace

// A row another claimer took reads GEAS_ERR_NAME on the next round
Status instanceClaim(GeasRuntime& rt, const char* dsn, const char* key, uint64_t expectedHash,
                     GeasContract** out) {
    *out = nullptr;
    for (int round = 0; round < claimRounds; round++) {
        bool isRetry = false;
        Status st = claimRound(rt, dsn, key, expectedHash, out, isRetry);
        if (!isRetry) return st;
    }
    fprintf(stderr, "[libgeasrt] claim of %s kept losing to rewrites of its row\n", key);
    return Status::State;
}

}  // namespace geas::rt
