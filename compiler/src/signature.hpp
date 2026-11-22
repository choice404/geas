// The lowered signature vocabulary every stage shares: a named field with
// its checked type, and the parameter and return types of a pledge, clause,
// signal, or remedy. Plain values over the type arena, so the checker's
// tables and the contract IR both hold them
#pragma once

#include <string>
#include <vector>

#include "types.hpp"

namespace geas {

struct FieldSig {
    std::string name;
    TyId type;
};

// The lowered signature of a pledge, clause, signal, or remedy. A signal
// returns Unit
struct CallableSig {
    std::vector<TyId> params;
    TyId ret;
};

}  // namespace geas
