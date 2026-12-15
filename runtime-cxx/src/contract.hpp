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

#include <cstdint>

#include "heap.hpp"
#include "status.hpp"
#include "sync.hpp"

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
};

namespace geas::rt {

void lockInstance(GeasContract* c);
void unlockInstance(GeasContract* c);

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
// reads that need no tick
Status contractSign(GeasRuntime& rt, const char* name, const GeasVowBinding* vows,
                    size_t nvows, uint64_t expectedHash, GeasContract** out);
Status contractBreak(GeasContract* c);
Status contractFree(GeasContract* c);
GeasContractState contractState(GeasContract* c);
const GeasValue* vowRef(GeasContract* c, const char* name);

// Frees everything the instance holds and the struct itself, no lock taken:
// nothing else can reach it
void instanceFree(GeasContract* c);

}  // namespace geas::rt
