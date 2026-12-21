// Flow, the workflow state of one instance: everything the terms, the
// signals, the remedies, and the cancel word keep beside the latches. The
// latches themselves and their Err payloads are the contract's, the park
// row's latches and errs columns; what is here is the flow blob of that row
// plus the moving parts no row ever holds.
//
// Every array is plain heap freed at the instance's free, never the
// instance heap, so the partial surface stays readable after a break. The
// value structs point into the instance heap, so a reclaim zeroes them when
// it frees that heap. Everything is touched under the instance lock, but
// for the cancel word, which is atomic and published before that lock.
//
// Each field names the flow blob field it is written to, see the park row
// in docs/abi.md, blob version 5. A field marked "not parked" is process
// local and starts at zero on every sign, resume, and claim
#pragma once

#include <geas/geas.h>

#include <pthread.h>

#include <cstdint>

#include "sync.hpp"

namespace geas::rt {

// The stamp of an item not yet eligible, the one clock reading the runtime
// keeps for itself, the blob's INT64_MIN
inline constexpr int64_t notEligible = INT64_MIN;

struct Flow {
    // ---- the blob header ----

    // Sign time on the runtime clock, the count every contract term and
    // every item with no after starts from. Blob signed_ms
    int64_t signedMs;
    // The contract term ran out. Blob term_lapsed
    uint8_t termLapsed;
    // Fulfilled latches so far. Blob next_seq
    uint32_t nextSeq;

    // ---- per pledge, npledges entries, signals included ----

    // The moment the pledge became eligible, notEligible until then. Blob
    // per pledge eligible_ms
    int64_t* pledgeEligibleMs;
    // The broken latch is a lapse. Blob per pledge lapsed
    uint8_t* pledgeLapsed;
    // 1 based order of the fulfilled latch, 0 if none. Blob per pledge
    // latch_seq
    uint32_t* latchSeq;
    // The first Ok value, or a delivered signal's payload, and whether it is
    // held. Blob per pledge ok_present and its wire value
    GeasValue* pledgeOk;
    uint8_t* pledgeOkSet;
    // Attempts completed before a retry, and the absolute time on the
    // runtime clock the next one is due, valid with attempts. Blob per
    // pledge retry_attempts and retry_due_ms
    uint32_t* retryAttempts;
    int64_t* retryDueMs;
    // A live fulfillment of the pledge waits out its delay. Not parked
    uint8_t* retryWaiting;

    // ---- per subcontract, nsubs entries ----

    // The subcontract became eligible, notEligible until then. Blob per
    // subcontract eligible_ms
    int64_t* subEligibleMs;

    // ---- per remedy, nremedies entries ----

    // GeasRemedyState: idle, running, done, failed. Blob per remedy state
    uint8_t* remedyState;
    // The last attempt's GeasStatus when failed. Blob per remedy status
    int32_t* remedyStatus;
    // The remedy's within stopped it. Blob per remedy lapsed
    uint8_t* remedyLapsed;
    // The Err payload of a remedy that failed by value. Blob per remedy
    // err_present and its wire value
    GeasValue* remedyErr;

    // ---- the lifecycle, not parked ----

    // Depth of pledge and remedy bodies running on the instance
    uint32_t inThunk;
    // Fulfillments waiting out a retry delay with the lock released
    uint32_t retrying;
    // An explicit break waits on the pass or the outermost fulfillment
    uint8_t isBreakPending;
    // The heap went with a release and the obligation lives on in its row,
    // and a release waiting on a body, a delivery, or a pass to end. The
    // heap's own end is GeasContract::isReclaimed, which a break and a
    // release both set; the park row writes state, never these
    uint8_t isReleased;
    uint8_t isReleasePending;
    // A thread runs the remedy pass, and which one
    uint8_t isRemedyActive;
    pthread_t remedyOwner;
    // Broadcast when the pass ends, and whenever a delivery of the
    // instance's events ends, a reservation is let go, or a pass starts
    CondVar remedyCv;
    CondVar deliveryCv;
    uint8_t isFlowReady;

    // ---- the cancel word, not parked ----

    // Why the instance is asked to stop, CANCEL_* bits, read and written
    // atomically. A fresh sign or resume starts with none. cancelMu and
    // cancelCv are a leaf pair the default retry wait sleeps on
    uint32_t cancelBits;
    Mutex cancelMu;
    CondVar cancelCv;
};

}  // namespace geas::rt
