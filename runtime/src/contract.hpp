// GeasContract, one signed instance. The fields here are the ones the
// values, the registry, and the arena lifecycle need: the descriptor, the
// state, the heap every value the instance owns lives on, the vows, the
// dispatch, and the instance lock. The latches, the flow, the futures, the
// events, the course, and the store connection are the core's and the
// store's to add below the marked line.
//
// The heap is touched only under the instance lock. lockInstance and
// unlockInstance are the one door to it, so the core can hang its event
// delivery and autopark on the outermost release without the value code
// knowing
#pragma once

#include <geas/geas.h>

#include <pthread.h>

#include <cstdint>

#include "flow.hpp"
#include "heap.hpp"
#include "status.hpp"
#include "sync.hpp"

struct GeasStore;

namespace geas::rt {
struct Binding;
struct Course;
struct EventNode;
}  // namespace geas::rt

struct GeasContract {
    GeasRuntime* rt;
    const GeasContractDesc* desc;
    GeasContractState state;
    geas::rt::Heap heap;

    // One per descriptor vow, on the heap
    GeasValue* vowVals;
    // The dispatch tables resolved at sign, plain heap
    GeasPledgeFn* fns;
    GeasPledgeFn* remedyFns;

    uint64_t shapeHash;
    int64_t signedAt;
    int64_t signedMs;
    uint32_t amendedFrom;

    // An explicit break freed the heap
    uint8_t isReclaimed;

    // The instance's index in its runtime's table, under the runtime lock
    size_t slot;

    // The instance lock, recursive, rank Instance
    geas::rt::RecursiveMutex mu;

    // ---- the core's fields from here on ----

    // The latches, one PLEDGE_* per descriptor pledge, and the first Err
    // payload of each broken one. Plain heap that outlives a reclaim, so the
    // partial surface still reads which pledges landed; the payload structs
    // point into the heap and a reclaim zeroes them
    uint8_t* pledgeState;
    GeasValue* pledgeErr;

    // The workflow state: the terms, the signals, the remedies, the
    // lifecycle flags, and the cancel word, see flow.hpp
    geas::rt::Flow flow;

    // The binding snapshot sign took, ended by a null key, plain heap a
    // reclaim frees
    geas::rt::Binding* bindings;

    // Receipts until release or shutdown, under the instance lock
    GeasFuture* futures;

    // The event queue, owned by its producer thread until delivery ends;
    // eventOwner is atomic so a refusal reads it without the lock
    void* eventOwner;
    geas::rt::EventNode* eventHead;
    geas::rt::EventNode* eventTail;
    GeasContract* eventNext;
    uint64_t eventSeq;
    uint32_t eventLost;
    GeasEvent eventLostValue;
    uint8_t isEventEnqueued;
    uint8_t isEventDelivering;
    uint8_t isEventCancelled;
    uint32_t breakCallers;
    int32_t eventCancelStatus;

    // Walkers holding the pointer with the runtime lock released, and the
    // mark geas_contract_free left when one still held it. Runtime lock
    uint32_t pins;
    uint8_t isDropped;

    // Pool nodes of the instance on the queue or on a worker, receipts,
    // course entries, together calls, and lanes alike, each one a hold on
    // the instance's memory until its worker lets it go. Atomic, raised by
    // the enqueue and dropped under the runtime lock
    uint32_t poolHolds;

    // A body signed it, so its frame holds the handle until shutdown
    uint8_t isBodyOwned;

    // Ref write back callbacks running with the lock released
    uint32_t writeBacks;

    // The store connection a schema bearing contract opens at sign and
    // closes at reclaim, nullptr for one with no schema, and one TXN_* fate
    // per descriptor subcontract, plain heap that outlives a reclaim. Both
    // under the instance lock, so the connection stays single threaded
    GeasStore* store;
    uint8_t* subTxn;

    // The course of an engine driven contract, plain heap, nullptr for a
    // host driven one, see course.hpp
    geas::rt::Course* course;

    // ---- the handoff's fields from here on ----

    // The store and key an armed autopark writes to, plain heap, nullptr
    // when none is armed; a change not yet written, and a write under way so
    // the releases inside it write nothing again. Under the instance lock
    char* autoparkDsn;
    char* autoparkKey;
    uint8_t isAutoparkDirty;
    uint8_t isAutoparkFlushing;

    // Release calls still inside geas_contract_release, and the status a
    // deferred release that failed leaves for one of them, both atomic
    uint32_t releaseCallers;
    int32_t releaseStatus;
};

namespace geas::rt {

void lockInstance(GeasContract* c);
void unlockInstance(GeasContract* c);
bool tryLockInstance(GeasContract* c);

class InstanceGuard {
public:
    explicit InstanceGuard(GeasContract* c) : c_(c) { lockInstance(c_); }
    ~InstanceGuard() { unlockInstance(c_); }
    InstanceGuard(const InstanceGuard&) = delete;
    InstanceGuard& operator=(const InstanceGuard&) = delete;

private:
    GeasContract* c_;
};

// n bytes on the instance heap, nullptr on OOM, under the instance lock
uint8_t* instanceBytes(GeasContract* c, uint64_t n);

// The arena lifecycle, contract.cpp: sign over vows, break, free, and the
// state read
Status contractSign(GeasRuntime& rt, const char* name, const GeasVowBinding* vows,
                    size_t nvows, uint64_t expectedHash, GeasContract** out);
Status contractBreak(GeasContract* c);
Status contractFree(GeasContract* c);
GeasContractState contractState(GeasContract* c);

// The vows, vow.cpp
Status bindVows(GeasContract* c, const GeasVowBinding* vows, size_t nvows);
const GeasValue* vowRef(GeasContract* c, const char* name);

// Frees everything the instance holds and the struct itself, no lock taken:
// nothing else can reach it
void instanceFree(GeasContract* c);

// The pool's hold on c, raised as a node of it is queued and dropped by its
// worker once nothing of the task touches c again; the last drop of a
// dropped instance frees it. Drop takes the runtime lock, no instance lock
// held
void poolHold(GeasContract* c);
void poolDrop(GeasContract* c);

// What a sign and a resume resolve for one registered descriptor: the
// dispatch, the remedies, and the binding snapshot, plain heap
struct Resolved {
    const GeasContractDesc* desc;
    GeasPledgeFn* fns;
    GeasPledgeFn* remedyFns;
    Binding* bindings;
};

void resolvedFree(Resolved& r);

// The workflow tables checked and the three resolved, under the runtime lock
Result<Resolved> resolveTables(GeasRuntime& rt, const GeasContractDesc* d);

// A fresh unpublished instance taking the remedies and the bindings of r;
// on a failure those two are freed and the dispatch stays the caller's
Result<GeasContract*> instanceNew(GeasRuntime& rt, Resolved& r);

// The dispatch copied onto the instance heap
Status copyDispatch(GeasContract* c, const GeasPledgeFn* fns);

}  // namespace geas::rt
