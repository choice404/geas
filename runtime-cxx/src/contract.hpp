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

#include "heap.hpp"
#include "status.hpp"
#include "sync.hpp"

struct GeasStore;

namespace geas::rt {
struct Binding;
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

    // The first Ok value per pledge and the 1 based order of the fulfilled
    // latches, the order a remedy pass runs backwards. Plain heap
    GeasValue* pledgeOk;
    uint8_t* pledgeOkSet;
    uint32_t* latchSeq;
    uint32_t nextSeq;

    // The lapse marks and the remedy records the partial surface reads.
    // Nothing lapses and no remedy runs on a host driven instance without
    // terms, so they stay zero; the terms and the remedy pass fill them
    uint8_t* pledgeLapsed;
    uint8_t termLapsed;
    uint8_t* remedyState;
    int32_t* remedyStatus;
    uint8_t* remedyLapsed;
    GeasValue* remedyErr;

    // The binding snapshot sign took, ended by a null key, plain heap a
    // reclaim frees
    geas::rt::Binding* bindings;

    // Receipts until release or shutdown, under the instance lock
    GeasFuture* futures;

    // The lifecycle under the instance lock: bodies running, a break left
    // for the outermost fulfillment, and the remedy pass and its owner
    uint32_t inThunk;
    uint8_t isBreakPending;
    uint8_t isRemedyActive;
    pthread_t remedyOwner;
    geas::rt::CondVar remedyCv;
    geas::rt::CondVar deliveryCv;
    uint8_t isFlowReady;

    // The cancel word, CANCEL_* bits read and written atomically and
    // published before the instance lock; cancelMu and cancelCv are a leaf
    // pair the retry waits sleep on
    uint32_t cancelBits;
    geas::rt::Mutex cancelMu;
    geas::rt::CondVar cancelCv;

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

}  // namespace geas::rt
