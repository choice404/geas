// The retry term and the runtime's sleep. A body that fails is run again
// inside the same fulfillment, after a delay waited with the instance lock
// released, and the fulfillment trusts nothing about the instance when it
// takes the lock back. Only the last attempt's outcome latches. The order
// of every step is the C runtime's terms.c
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "clock.hpp"
#include "conform.hpp"
#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// The longest delay a term with no cap computes, below INT64_MAX, so the
// delay converts to a deadline and back without wrapping
constexpr double retryDelayCeilingMs = 9.0e18;

// The sleep pair, read under the runtime lock and called with it released
struct SleepFn {
    GeasSleepFn fn;
    void* user;
};

SleepFn sleepFn(GeasRuntime& rt) {
    Guard guard(rt.lock);
    return SleepFn{rt.sleepFn, rt.clockUser};
}

// Sleeps the whole duration, resuming after a signal cut it short
void defaultSleep(uint64_t ms) {
    timespec left;
    left.tv_sec = static_cast<time_t>(ms / 1000);
    left.tv_nsec = static_cast<long>(ms % 1000) * 1000000L;
    while (nanosleep(&left, &left) != 0 && errno == EINTR) {
    }
}

// A host sleep returns on its own terms; the default wakes on a cancel. The
// wait runs on the monotonic clock, so a wall clock stepped back never
// stretches it
void retrySleep(GeasContract* c, uint64_t ms) {
    SleepFn s = sleepFn(*c->rt);
    if (cancelRequested(c)) return;
    if (s.fn) {
        s.fn(s.user, ms);
        return;
    }
    timespec until = monotonicAfter(ms > static_cast<uint64_t>(INT64_MAX)
                                        ? INT64_MAX
                                        : static_cast<int64_t>(ms));
    Flow& f = c->flow;
    Guard guard(f.cancelMu);
    while (!cancelRequested(c)) {
        int rc = f.cancelCv.waitUntil(f.cancelMu.native(), until);
        if (rc == ETIMEDOUT) break;
        if (rc == 0) continue;
        fprintf(stderr, "[libgeasrt] retry wait failed: %s\n", strerror(rc));
        break;
    }
}

// The delay as it is waited: never past the pledge's own deadline
uint64_t delayToDeadline(const GeasContract* c, uint32_t pidx, const GeasTermDesc& t,
                         uint64_t delay) {
    if (t.within_ms == 0) return delay;
    int64_t at = msAfter(c->flow.pledgeEligibleMs[pidx], t.within_ms);
    uint64_t left = msUntil(at, runtimeNow(*c->rt));
    return delay < left ? delay : left;
}

// The pledge's own deadline, read here as well, since the tick stands down
// underneath an outer body on this instance
void lapseOwnDeadline(GeasContract* c, uint32_t pidx) {
    const GeasTermDesc* t = pledgeTerm(*c->desc, pidx);
    if (!t || t->within_ms == 0 || c->pledgeState[pidx] != PledgePending) return;
    if (runtimeNow(*c->rt) < msAfter(c->flow.pledgeEligibleMs[pidx], t->within_ms)) return;
    lapsePledge(c, pidx);
    evalPolicy(c);
}

// Whether the fulfillment may go on after the lock was out of its hands or
// the clock moved: the heap there, the contract live, the pledge not lapsed.
// Another thread's delivery is waited out first, by a host's fulfillment on
// its worker and by a call of the course or of a together alike
bool attemptMayContinue(GeasContract* c, uint32_t pidx) {
    settleDelivery(c);
    if (cancelRequested(c)) return false;
    if (eventsBlocked(c)) return false;
    if (c->isReclaimed) return false;
    tick(c);
    if (c->isReclaimed || !isLive(c)) return false;
    lapseOwnDeadline(c, pidx);
    return isLive(c) && !c->flow.pledgeLapsed[pidx];
}

// A break, a release, or a shutdown ends the instance's work; a plain
// request does not
bool cancelEnds(const GeasContract* c) {
    if (isShuttingDown(*c->rt)) return true;
    return (cancelBits(c) & (CancelBreak | CancelRelease)) != 0;
}

// inThunk marks the instance as inside a body for exactly the span of the
// call, so a tick never breaks it underneath and a break never reclaims its
// frame. The body of a together call runs with the instance lock released,
// still counted in inThunk, so the calls of one together run at once
Status runBody(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame, size_t nargs,
               GeasValue* out) {
    memset(static_cast<void*>(out), 0, sizeof(*out));
    c->flow.inThunk++;
    bool isReleased = joinRelease(c);
    Status st = callPledge(c, pidx, fn, frame, nargs, out);
    if (isReleased) joinRetake(c);
    c->flow.inThunk--;
    return st;
}

// One delay with the lock released, the attempts and the due time recorded
// first so a park can take the wait. False when the fulfillment ends here
bool waitRetry(GeasContract* c, uint32_t pidx, const GeasTermDesc& t, uint32_t attempt) {
    Flow& f = c->flow;
    uint64_t delay = delayToDeadline(c, pidx, t, retryDelay(t, attempt));
    f.retryAttempts[pidx] = attempt + 1;
    f.retryDueMs[pidx] = msAfter(runtimeNow(*c->rt), delay);
    autoparkMark(c);
    f.retryWaiting[pidx] = 1;
    f.retrying++;
    unlockInstance(c);
    if (delay > 0) retrySleep(c, delay);
    lockInstance(c);
    settleDelivery(c);
    f.retrying--;
    f.retryWaiting[pidx] = 0;
    return attemptMayContinue(c, pidx);
}

// A break, a release, or a shutdown published while the body ran latches
// the outcome it returned; a plain request answers a retryable outcome
// GEAS_ERR_STATE unlatched. An answer that does not conform to the declared
// return is that attempt's GEAS_ERR_TYPE and goes nowhere
Status attempts(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame, size_t nargs,
                GeasValue* out) {
    const GeasTermDesc* t = pledgeTerm(*c->desc, pidx);
    for (uint32_t attempt = c->flow.retryAttempts[pidx];; attempt++) {
        Status st = runBody(c, pidx, fn, frame, nargs, out);
        if (c->isReclaimed) return Status::State;
        if (st == Status::Ok) st = checkReturn(*c->desc, pidx, *out);
        if (st == Status::Type) memset(static_cast<void*>(out), 0, sizeof(*out));
        if (cancelEnds(c)) return st;
        if (!t || !retryable(*t, attempt, st, *out)) return st;
        if (!attemptMayContinue(c, pidx)) {
            memset(static_cast<void*>(out), 0, sizeof(*out));
            return Status::State;
        }
        if (!waitRetry(c, pidx, *t, attempt)) return Status::State;
    }
}

}  // namespace

void runtimeSleep(GeasRuntime& rt, uint64_t ms) {
    SleepFn s = sleepFn(rt);
    if (s.fn) s.fn(s.user, ms);
    else defaultSleep(ms);
}

// A status always earns a retry while any remain; an Err only when its
// payload is a variant of a declared sum the term's on list names
bool retryable(const GeasTermDesc& t, uint32_t attempt, Status st, const GeasValue& out) {
    if (attempt >= t.retry_count) return false;
    if (st != Status::Ok) return true;
    if (!isErrResult(out) || !out.as.box) return false;
    const auto* payload = static_cast<const GeasValue*>(out.as.box);
    if (payload->ty != GEAS_TY_SUM) return false;
    for (uint32_t i = 0; i < t.nretry_on; i++) {
        if (t.retry_on[i] == payload->tag) return true;
    }
    return false;
}

// every times backoff to the attempt, held at the cap. The power is taken
// by repeated squaring and stops the moment it passes the cap, so the cost
// never grows with the attempt and the growth never runs off a double
uint64_t retryDelay(const GeasTermDesc& t, uint32_t attempt) {
    double backoff = t.retry_backoff > 0.0 ? t.retry_backoff : 1.0;
    double ceiling = t.retry_cap_ms > 0 ? static_cast<double>(t.retry_cap_ms) : retryDelayCeilingMs;
    double delay = static_cast<double>(t.retry_every_ms);
    if (delay <= 0.0) return 0;
    if (delay >= ceiling) return static_cast<uint64_t>(ceiling);
    double factor = backoff;
    for (uint32_t bits = attempt; bits && backoff != 1.0; bits >>= 1) {
        if (bits & 1u) {
            delay *= factor;
            if (delay >= ceiling) return static_cast<uint64_t>(ceiling);
            // Under a millisecond a backoff below 1 waits nothing
            if (delay < 1.0) return 0;
        }
        factor *= factor;
    }
    return static_cast<uint64_t>(delay);
}

// A course resumed at a call parked in its retry wait goes on where the row
// left it, the rest of the wait waited out with the lock released
Status retryHold(GeasContract* c, uint32_t pidx) {
    Flow& f = c->flow;
    if (pidx >= c->desc->npledges || !f.retryAttempts[pidx]) return Status::Ok;
    if (f.retryWaiting[pidx]) return Status::State;
    int64_t now = runtimeNow(*c->rt);
    if (now >= f.retryDueMs[pidx]) return Status::Ok;
    uint64_t delay = msUntil(f.retryDueMs[pidx], now);
    f.retryWaiting[pidx] = 1;
    f.retrying++;
    unlockInstance(c);
    retrySleep(c, delay);
    lockInstance(c);
    settleDelivery(c);
    f.retrying--;
    f.retryWaiting[pidx] = 0;
    return attemptMayContinue(c, pidx) ? Status::Ok : Status::State;
}

// Retry progress belongs to this fulfillment until it ends
Status runAttempts(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame,
                   size_t nargs, GeasValue* out) {
    Status st = attempts(c, pidx, fn, frame, nargs, out);
    c->flow.retryAttempts[pidx] = 0;
    c->flow.retryDueMs[pidx] = 0;
    return st;
}

}  // namespace geas::rt
