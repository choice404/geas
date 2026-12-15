// What the instance's Store calls share between storeops.cpp and
// storeagg.cpp: the argument checks in the C runtime's order, the parameter
// frame, the Ok wrapping on the instance heap, and the scratch arena an
// aggregate reads its one row into
#pragma once

#include <geas/geas.h>
#include <geas/geas_store.h>

#include "owned.hpp"
#include "status.hpp"
#include "store.hpp"

namespace geas::rt {

// Every term names a column, a known comparison, and a value of the
// column's tag, TYPE at the first that does not
Status checkTerms(const GeasSchemaDesc& s, const GeasStoreTerm* terms, uint32_t nterms);

// The term count of the groups, TYPE for an empty group or a sum past
// UINT32_MAX
Status groupTotal(const uint32_t* groupLens, uint32_t ngroups, uint32_t& total);

// The term values in order, then the limit when there is one, on plain heap
GeasValue* termParams(const GeasStoreTerm* terms, uint32_t nterms, const GeasValue* limit);

// Lands Ok(payload) in out, the payload moved into a box on c's heap
Status storeOk(GeasContract* c, const GeasValue& payload, GeasValue& out);

// The scratch arena behind a GeasStoreAlloc, a chain of malloc'd blocks
// freed whole
struct alignas(16) ScratchBlock {
    ScratchBlock* next;
};

struct Scratch {
    ScratchBlock* blocks;
};

GeasStoreAlloc scratchAlloc(Scratch& scratch);
void scratchFree(Scratch& scratch);

// The fields of the one row of width columns rows must hold, nullptr when it
// holds anything else
const GeasValue* singleRow(const GeasValue& rows, uint64_t width);

}  // namespace geas::rt
