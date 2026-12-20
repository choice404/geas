// The park row and the handoff: the flow blob, the row a park writes, the
// resume's read, build, and publish, the claim's take, the release, and
// autopark. The row is the C runtime's, column for column and byte for byte,
// see the park row in docs/abi.md; the order of every check is that of
// runtime.c, flowpark.c, coursepark.c, and handoff.c.
//
// Files: flowblob.cpp writes the blob, flowread.cpp reads it, park.cpp
// writes the row, resumerow.cpp decodes a row onto a fresh instance,
// resume.cpp reads, builds, and publishes it, handoff.cpp carries the
// release and the claim, and handoffhook.cpp the autopark and the last row
#pragma once

#include <geas/geas.h>
#include <geas/geas_store.h>

#include <cstddef>
#include <cstdint>

#include "status.hpp"

namespace geas::rt {

// ---- the flow blob, flowblob.cpp and flowread.cpp ----

// The blob of c at version 5 in one malloc'd buffer the caller frees. Under
// the instance lock
Status flowEncode(const GeasContract* c, uint8_t** bufOut, size_t* lenOut);

// The blob of a row onto a fresh instance whose latches and signing second
// are already in place, versions 2 through 5, an empty blob rebuilding the
// workflow state from the latches. now is the runtime clock at the resume
Status flowDecode(GeasContract* c, const uint8_t* buf, size_t len, int64_t now);

// ---- the row, park.cpp ----

// Whether c can be written down as it stands, and the write itself. Under
// the instance lock
Status parkReady(GeasContract* c);
Status parkWrite(GeasContract* c, const char* dsn, const char* key);

// geas_instance_park past its NULL checks, and the String forms of the
// park, resume, and claim calls, the values copied to C strings
Status instancePark(GeasContract* c, const char* dsn, const char* key);
Status instanceParkV(GeasContract* c, const GeasValue& dsn, const GeasValue& key);
Status instanceResumeV(GeasRuntime& rt, const GeasValue& dsn, const GeasValue& key,
                       uint64_t expectedHash, GeasContract** out);

// ---- the resume, resume.cpp and resumerow.cpp ----

struct ParkChunk;

// One row read and the instance built from it: every column copied into an
// arena the struct keeps, so the build and a claim's take read the same
// bytes, and the built instance, unpublished, nullptr until the build
struct Resumed {
    ParkChunk* arena;
    GeasStoreParkRow row;
    GeasContract* c;
    // The amends block a row of an earlier version resumes through,
    // nullptr for a row of the registered version
    const GeasAmendDesc* amend;
};

// The read: NAME for a key with no row, TYPE for a state outside the
// parkable ones
Status resumeRead(GeasRuntime& rt, const char* dsn, const char* key, Resumed& r);

// The build: the registered descriptor resolved and the row decoded onto a
// fresh instance nothing else can reach
Status resumeBuild(GeasRuntime& rt, uint64_t expectedHash, Resumed& r);

// The publish: the instance enters the table, a held slot when isReserved,
// and announces the resume
Status resumePublish(Resumed& r, bool isReserved);

// Frees what the read and a build that did not publish left
void resumeDiscard(Resumed& r);

// The columns of a row decoded onto c, vows, latches, errs, the
// transactional fates, the store, and the flow, then held to the type table;
// a row of an earlier version is mapped through its amends block instead
Status resumeRow(GeasContract* c, const GeasStoreParkRow& row);
Status resumeAmended(GeasContract* c, const GeasAmendDesc& a, const GeasStoreParkRow& row);
Status checkInstance(const GeasContract* c);

Status instanceResume(GeasRuntime& rt, const char* dsn, const char* key, uint64_t expectedHash,
                      GeasContract** out);

// ---- the handoff, handoff.cpp and handoffhook.cpp ----

Status contractRelease(GeasContract* c);
Status instanceClaim(GeasRuntime& rt, const char* dsn, const char* key, uint64_t expectedHash,
                     GeasContract** out);
Status setAutopark(GeasContract* c, const char* dsn, const char* key);

// The claim's take: the row r read deleted when it is still that row,
// generation included
Status claimTake(GeasRuntime& rt, const char* dsn, const Resumed& r, bool& isTaken);

// The release under the instance lock once nothing holds it back
Status releaseLocked(GeasContract* c);

// The last row an armed autopark writes before a release or a break ends
// the heap, put back as it stood once written
Status lastRow(GeasContract* c, bool isBreak);

}  // namespace geas::rt
