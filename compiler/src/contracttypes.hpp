// The type table of one contract as plain data: the nodes the checked
// boundary walks, and the index every vow, item, remedy, and course slot
// carries into them. typetable.hpp builds it and says what each part means;
// the contract IR holds one per contract and every emitter reads it there
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace geas {

// The index a slot carries when its type has no spelling in the table, the
// GEAS_NO_TYPE of the ABI, and the return of every signal
inline constexpr std::uint32_t noTypeIndex = 0xFFFFFFFFu;

// One variant of a sum: its name and the table index of each payload field
struct TypeTableVariant {
    std::string name;
    std::vector<std::uint32_t> fields;
};

// One node of the table. tag is the GeasTypeTag spelling, name the record or
// sum name and empty otherwise, variants filled for a sum alone
struct TypeTableNode {
    std::string_view tag;
    std::vector<std::uint32_t> kids;
    std::string name;
    std::vector<TypeTableVariant> variants;
};

// The parameter indices and the return index of one item
struct TypeTableItem {
    std::vector<std::uint32_t> params;
    std::uint32_t ret = noTypeIndex;
};

// The whole table of one contract. items lists the pledges then the
// signals, the pledges table's order; remedies holds the 0 or 1 parameter
// the remedy thunk is handed and the remedy's return; courseSlots holds one
// index per slot of the course frame, empty for a contract with no course
struct ContractTypes {
    std::vector<TypeTableNode> nodes;
    std::vector<TypeTableItem> items;
    std::vector<std::uint32_t> vows;
    std::vector<TypeTableItem> remedies;
    std::vector<std::uint32_t> courseSlots;
};

}  // namespace geas
