// The attribute reads the shims in abi_runtime.cpp answer through
#pragma once

#include <geas/geas.h>

#include <cstddef>

#include "status.hpp"

namespace geas::rt {

// The registered descriptor under name, taken under the runtime lock
const GeasContractDesc* attrContract(GeasRuntime& rt, const char* name);

// The row at index; Name past the end
Status attrAt(const GeasContractDesc& d, size_t index, GeasAttrInfo* out);

// The value key names on item, nullptr item the contract itself. Name for an
// item the descriptor does not carry, Ok with *out untouched for an absent key
Status attrFind(const GeasContractDesc& d, const char* item, const char* key,
                const GeasValue** out);

}  // namespace geas::rt
