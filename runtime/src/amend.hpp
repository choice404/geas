// A parked instance resumed as a later version. A contract at version M
// carries one amends block per earlier version N it resumes, and a park row
// written under N, whose version and shape hash match a block, stands back
// up as an ordinary version M instance through it. Blocks do not chain:
// each maps N straight to M.
//
// amendrow.cpp decodes the row against N's counts into an image indexed
// the way N indexed it, and amend.cpp maps the image through the block's
// tables onto a fresh instance built for M, all or nothing, in the C
// runtime's fixed order: the course frame checked, the vows, the contract's
// own fields, the items, the subcontracts, the remedies, the seeds of the
// items M adds, eligibility under M's terms, and the course frame kept,
// dropped, or left for a fresh start. Whatever maps to -1 is dropped.
// Everything runs on an instance nothing else can reach yet
#pragma once

#include <geas/geas.h>
#include <geas/geas_store.h>

#include <cstdint>

#include "courselane.hpp"
#include "status.hpp"

namespace geas::rt {

// One call of a together a row caught in flight, by N's item index
struct AmendCall {
    uint32_t item;
    uint8_t hasOutcome;
    GeasStatus status;
    GeasValue value;
};

// The row as N wrote it. Values live on the new instance's heap; the arrays
// are plain heap amendImageFree releases. hasFlow is 0 for a row with no
// workflow blob, hasFrame marks a course frame of frame.nslots slots
struct AmendImage {
    GeasValue* vows;
    const uint8_t* latches;
    GeasValue* errs;
    const uint8_t* subtxn;
    uint8_t hasFlow;
    int64_t signedMs;
    uint8_t termLapsed;
    uint32_t nextSeq;
    int64_t* eligibleMs;
    uint8_t* lapsed;
    uint32_t* latchSeq;
    GeasValue* ok;
    uint8_t* okSet;
    uint32_t* retryAttempts;
    int64_t* retryDueMs;
    int64_t* subEligibleMs;
    uint8_t* remedyState;
    int32_t* remedyStatus;
    uint8_t* remedyLapsed;
    GeasValue* remedyErr;
    uint8_t hasFrame;
    uint64_t courseHash;
    uint8_t courseState;
    GeasCourseFrame frame;
    uint32_t joinStep;
    uint32_t njoin;
    AmendCall* join;
    ForkRow fork;
};

// The row decoded onto c's heap against a's old name lists, GEAS_ERR_TYPE
// for counts or bytes that disagree with them. amendrow.cpp
Status amendDecode(GeasContract* c, const GeasAmendDesc& a, const GeasStoreParkRow& row,
                   AmendImage& img);
void amendImageFree(AmendImage& img);

// The amends block for a row's version and shape hash, nullptr when none
const GeasAmendDesc* amendFind(const GeasContractDesc& d, int64_t version, uint64_t hash);

// Decodes the row, maps it onto c, runs vows_fn, seeds the added items, and
// settles eligibility and the course frame. On any status but Ok the
// caller discards the instance. amend.cpp
Status amendApply(GeasContract* c, const GeasAmendDesc& a, const GeasStoreParkRow& row,
                  int64_t now);

// The stamps an amended instance keeps, held to M's terms, terms.cpp
void recheckEligible(GeasContract* c, int64_t now);

}  // namespace geas::rt
