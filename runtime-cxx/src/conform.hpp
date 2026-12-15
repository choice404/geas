// The checked boundary. A contract whose descriptor carries a type table
// holds every value that crosses into its code or into the runtime's keeping
// to the declared type all the way down. One walk serves every boundary; the
// hooks below name the type each is held to. A table index holds the value
// to that type, GEAS_NO_TYPE holds it to the structural facts every value
// keeps whatever its type. Nothing here locks or touches an instance heap
#pragma once

#include <geas/geas.h>

#include <cstdint>

#include "status.hpp"

namespace geas::rt {

// The walk from the outermost value, depth 0
Status conform(const GeasContractDesc& d, uint32_t ty, const GeasValue& v);

// The walk from a value depth levels down in what is parked
Status conformAt(const GeasContractDesc& d, uint32_t ty, const GeasValue& v, uint32_t depth);

// A fulfillment's frame, a body's return, a signal's payload, a vow, and a
// remedy's argument and return. Each passes untouched with no type table
Status checkArgs(const GeasContractDesc& d, uint32_t pidx, const GeasValue* frame, size_t nargs);
Status checkReturn(const GeasContractDesc& d, uint32_t pidx, const GeasValue& out);
Status checkPayload(const GeasContractDesc& d, uint32_t pidx, const GeasValue& payload);
Status checkVow(const GeasContractDesc& d, uint32_t j, const GeasValue& v);
Status checkRemedyArg(const GeasContractDesc& d, uint32_t r, const GeasValue& arg);
Status checkRemedyReturn(const GeasContractDesc& d, uint32_t r, const GeasValue& out);

// What a park row brought back for one item: an Err payload, all zero for
// absent, and an Ok value, each against the item's return index ret
Status checkStoredErr(const GeasContractDesc& d, uint32_t ret, const GeasValue& err);
Status checkStoredOk(const GeasContractDesc& d, uint32_t ret, const GeasValue& ok);

// ---- the course slot types, courseslot.cpp ----

// The type a course slot is held to, GEAS_NO_TYPE with no slot table
uint32_t courseSlotType(const GeasContractDesc& d, uint32_t slot);

// Every slot at the smallest value of its type, onto the instance heap
Status courseSlotsZero(GeasContract* c, GeasValue* slots, uint32_t nslots);

}  // namespace geas::rt
