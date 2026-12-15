// The lifecycle every core file shares: the latch and cancel vocabulary, the
// state transition, the requirements evaluator, the gate and the attempts a
// fulfillment passes through, the break, the reclaim, and the remedy pass.
// Everything here runs under the instance lock unless it says otherwise.
//
// A host driven instance with no terms, remedies, signals, or course is what
// the core runs today, a store behind it or not, its transactional
// subcontracts each one all or nothing episode. The places the later parts
// hang off are here already and do nothing yet: termsGate and termsTick for
// the clock, retryAfter for the retry term, and nextRemedy and runRemedy for
// the pass. A sign of a contract that needs any of them is refused by
// signGate, so nothing ever signs a promise the engine cannot keep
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
    return __atomic_load_n(&c->cancelBits, __ATOMIC_ACQUIRE);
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

// The phase one refusal: a contract whose terms or course the engine does
// not keep yet answers GEAS_ERR_STATE at sign
Status signGate(const GeasContractDesc& d);

// The latch, Ok value, lapse, and remedy arrays, the condition variables,
// and the cancel pair of a fresh instance, and their teardown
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

// The remedy due next, -1 when the pass is done, and one remedy's run.
// TODO: the remedy pass fills these in; until then no remedied pledge
// latches, so no pass finds a remedy due
int32_t nextRemedy(const GeasContract* c);
void runRemedy(GeasContract* c, uint32_t r);

// ---- the tick and the gate, coregate.cpp ----

// The lazy tick: deadlines, then the remedy pass a break made due
void tick(GeasContract* c);

// The checks a fulfillment passes before its body runs, tick included
Status fulfillGate(GeasContract* c, uint32_t pidx);

// TODO: the terms hang here, eligibility and deadlines in termsGate and the
// lapses in termsTick
Status termsGate(GeasContract* c, uint32_t pidx);
void termsTick(GeasContract* c);

// One body and its retry term; the instance lock held throughout
Status runAttempts(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame,
                   size_t nargs, GeasValue* out);

// TODO: the retry term decides here whether an attempt runs again
bool retryAfter(GeasContract* c, uint32_t pidx, uint32_t attempt, Status st,
                GeasValue* out);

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

}  // namespace geas::rt
