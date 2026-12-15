// Reads over a registered descriptor and the checks the registrar and the
// sign run on one. Every check answers Status::Ok or the status the C
// runtime answers for the same table, in the same order
#pragma once

#include <geas/geas.h>

#include <cstdint>

#include "status.hpp"

namespace geas::rt {

inline bool isSignal(const GeasContractDesc& d, uint32_t i) {
    return d.pledge_kinds && d.pledge_kinds[i] == GEAS_KIND_SIGNAL;
}

inline const GeasTermDesc* pledgeTerm(const GeasContractDesc& d, uint32_t i) {
    return d.pledge_terms ? &d.pledge_terms[i] : nullptr;
}

inline const GeasTermDesc* subTerm(const GeasContractDesc& d, uint32_t s) {
    return d.sub_terms ? &d.sub_terms[s] : nullptr;
}

inline bool hasTypes(const GeasContractDesc& d) {
    return d.ntypes > 0;
}

// Declared attributes, attrs.cpp
Status validateAttrs(const GeasContractDesc& d);

// The amends blocks, amendcheck.cpp
Status validateAmends(const GeasContractDesc& d);

// The type table, conform.cpp
Status validateTypes(const GeasContractDesc& d);

// The course slot types, courseslot.cpp
Status validateSlotTypes(const GeasContractDesc& d);

// The foreign symbol tables, foreign.cpp
Status validateSymbols(const GeasContractDesc& d);

// The workflow tables a sign refuses, termscheck.cpp
Status validateWorkflow(const GeasContractDesc& d);

// The function an abstract pledge's or remedy's foreign symbol names in the
// global scope of the process, nullptr for none, foreign.cpp
GeasPledgeFn foreignPledge(const GeasContractDesc& d, uint32_t i);
GeasPledgeFn foreignRemedy(const GeasContractDesc& d, uint32_t r);

}  // namespace geas::rt
