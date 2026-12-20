// The lifecycle every core file shares: the latch and cancel vocabulary, the
// state transition, the requirements evaluator, the gate and the attempts a
// fulfillment passes through, the terms and their clock, the break, the
// reclaim, and the remedy pass. Everything here runs under the instance lock
// unless it says otherwise.
//
// An instance runs whole here: its terms, its signals, its remedies, a
// store behind it or not, its transactional subcontracts each one all or
// nothing episode, and its course, see course.hpp. The park row and the
// handoff hang off the named hooks at the end of this header, see park.hpp
#pragma once

#include <geas/geas.h>

#include <cstdint>

#include "contract.hpp"
#include "events.hpp"
#include "status.hpp"

namespace geas::rt {

// The per pledge latch, the C runtime's PLEDGE_*
enum : uint8_t {
    PledgePending = 0,
    PledgeFulfilled = 1,
    PledgeBroken = 2,
};

// The bits of the cancel word. Ask is a request a body reads, Break and
// Release end the instance, Gone marks a reclaimed heap
enum : uint32_t {
    CancelAsk = 1u << 0,
    CancelBreak = 1u << 1,
    CancelRelease = 1u << 2,
    CancelGone = 1u << 3,
    CancelAny = CancelAsk | CancelBreak | CancelRelease,
};

inline uint32_t cancelBits(const GeasContract* c) {
    return __atomic_load_n(&c->flow.cancelBits, __ATOMIC_ACQUIRE);
}

inline bool isShuttingDown(const GeasRuntime& rt) {
    return __atomic_load_n(&rt.isShuttingDown, __ATOMIC_ACQUIRE) != 0;
}

inline bool isErrResult(const GeasValue& v) {
    return v.ty == GEAS_TY_RESULT && v.tag == 1;
}

// Signed, Partial, or Fulfilled with the heap in place
inline bool isLive(const GeasContract* c) {
    if (c->isReclaimed) return false;
    return c->state == GEAS_SIGNED || c->state == GEAS_PARTIAL || c->state == GEAS_FULFILLED;
}

// A state assignment emits only when the value changes
void setState(GeasContract* c, GeasContractState state);

// ---- the sign, core.cpp ----

// The flow arrays, the condition variables, and the cancel pair of a fresh
// instance, and their teardown
Status flowInit(GeasContract* c);
void flowFree(GeasContract* c);

// ---- cancel, core.cpp ----

// Publishes or withdraws CANCEL_* bits and wakes retry waits, no instance
// lock needed
void publishCancel(GeasContract* c, uint32_t bits);
void withdrawCancel(GeasContract* c, uint32_t bits);

// Carries a published break into the lifecycle after a body returned
void noteCancel(GeasContract* c);

// The body's poll, geas_cancel_requested
bool cancelRequested(GeasContract* c);

// ---- the pass and the reclaim, corebreak.cpp ----

GeasContractState breakState(const GeasContract* c);
void remedyDrive(GeasContract* c);
Status breakExplicit(GeasContract* c);
void reclaim(GeasContract* c);
void reclaimHeap(GeasContract* c);
bool remedyPassHere(const GeasContract* c);

// ---- the remedies, remedy.cpp ----

// The remedy due next, newest latch first, -1 when the pass is done
int32_t nextRemedy(const GeasContract* c);

// One remedy to its end: the body and its retry term, the lock released
// across each delay
void runRemedy(GeasContract* c, uint32_t r);

// A remedy a row caught in flight, owed again on a Remedying instance and
// failed on any other, before the instance publishes
void remedySettle(GeasContract* c);

// ---- the tick and the gate, coregate.cpp ----

// The lazy tick: deadlines, then the remedy pass a break made due
void tick(GeasContract* c);

// The checks a fulfillment passes before its body runs, tick included
Status fulfillGate(GeasContract* c, uint32_t pidx);

// ---- the terms, terms.cpp ----

// The sign's stamps: the time every count starts from and every item that
// waits on nothing eligible at it
void flowStart(GeasContract* c, int64_t now);

// Stamps every item whose after has landed, subcontracts first; a stamp is
// written once and never moves
void refreshEligible(GeasContract* c, int64_t now);

// A latch just moved to fulfilled: its Ok value or payload kept, its order
// taken, and what waited on it made eligible
void latched(GeasContract* c, uint32_t pidx, const GeasValue& ok);

// A broken latch whose cause is the clock
void lapsePledge(GeasContract* c, uint32_t i);

// Every deadline that passed, earliest first, while the contract is live
void termsTick(GeasContract* c);

// Whether a deadline of the instance's terms has come due and not been
// applied yet. Under the instance lock
bool deadlineDue(GeasContract* c);

// Eligibility, the lapse, and the retry wait of one pledge
Status termsGate(GeasContract* c, uint32_t pidx);

// The deadline of a pledge's within, INT64_MAX for none
int64_t pledgeDeadline(const GeasContract* c, uint32_t pidx);

// ---- retries, termsretry.cpp ----

// Whether a failed attempt earns another, and the delay before it
bool retryable(const GeasTermDesc& t, uint32_t attempt, Status st, const GeasValue& out);
uint64_t retryDelay(const GeasTermDesc& t, uint32_t attempt);

// One body and its retry term, the lock released across each delay
Status runAttempts(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame,
                   size_t nargs, GeasValue* out);

// A retry a park row saved, waited out before a resumed course runs its
// call again
Status retryHold(GeasContract* c, uint32_t pidx);

// The runtime's sleep, the host's when it set one, called with no lock
void runtimeSleep(GeasRuntime& rt, uint64_t ms);

// ---- the tick over a runtime and the ticker, tick.cpp ----

// geas_instance_tick and geas_runtime_tick
Status instanceTick(GeasContract* c);
Status runtimeTick(GeasRuntime& rt);

// The ticker thread, its stop, whether this thread is it, and the stop
// shutdown makes, no lock held
Status tickerStart(GeasRuntime& rt, uint32_t intervalMs);
Status tickerStop(GeasRuntime& rt);
bool onTicker(GeasRuntime& rt);
void tickerShutdown(GeasRuntime& rt);

// ---- the store and the episode, episode.cpp ----

// The per subcontract fate, the C runtime's TXN_*
enum : uint8_t {
    TxnNone = 0,
    TxnOpen = 1,
    TxnDone = 2,
    TxnRolledBack = 3,
};

// The store half of sign on a fresh instance: the fate slots, then the
// connection its dsn vow names with every schema reconciled
Status storeAttach(GeasContract* c);

// Whether pidx belongs to a transactional subcontract
bool pledgeInTxn(const GeasContractDesc& d, uint32_t pidx);

// Rolls back every open episode, closing the connection when a rollback
// fails, and the reclaim's close of the connection after it
void rollbackOpen(GeasContract* c);
void storeDetach(GeasContract* c);

// A transactional subcontract opens its episode lazily before the body and
// commits or rolls it back once the outcome latched
Status episodeBefore(GeasContract* c, uint32_t pidx);
Status episodeAfter(GeasContract* c, uint32_t pidx, Status st, const GeasValue* out);

// ---- requirements, req.cpp ----

bool isPledgeLoose(const GeasContractDesc& d, uint32_t i);
bool subAll(const GeasContract* c, uint32_t s, uint8_t want);
void evalPolicy(GeasContract* c);
void latchPledge(GeasContract* c, uint32_t pidx, const GeasValue& out);

// ---- bindings, bind.cpp ----

// The signed binding over a descriptor, nullptr for none
const Binding* instanceBinding(const GeasContract* c, const void* key);

// Calls a pledge body through the signed binding or the dispatch fn
Status callPledge(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame,
                  size_t nargs, GeasValue* out);

// ---- the handoff's hooks, handoffhook.cpp and handoff.cpp ----

// Whether a release was published and not withdrawn
inline bool releasePublished(const GeasContract* c) {
    return (cancelBits(c) & CancelRelease) != 0;
}

// Marks a change an armed autopark writes at the next durable point
void autoparkMark(GeasContract* c);

// Writes the row an armed autopark owes, at the outermost release of the
// instance lock, before a remedy body runs, and at a course's checkpoint and
// landing; a failure is reported on stderr and held on the course
Status autoparkFlush(GeasContract* c);

// The last row an armed autopark writes before a break reclaims
void breakLastRow(GeasContract* c);

// Carries out a release a body, a delivery, or a pass left pending
void releaseCarry(GeasContract* c);

}  // namespace geas::rt
