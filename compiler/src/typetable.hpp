// The type table of one contract, the deep description of every value its
// boundary carries. The runtime holds an argument, a return, a signal
// payload, a vow binding, and a remedy's value to the declared type all the
// way down by walking this table, so it spells each type the way the value
// layout stores it.
//
// The walk starts at the vows in declaration order, then each pledge's
// parameters and return, then each signal's parameters, then each remedy's
// parameter and return, the order the descriptor tables list them in, then
// the type of every slot of the course frame, hidden ones included: a for
// loop's collection copy is its List or Map, its position an Int, a select's
// chosen arm an Int, and every other slot the type of the value it holds. A
// type takes its index the first time the walk meets it, before its kids are
// walked, so a recursive type refers back to its own index. Every distinct
// type appears once, distinct as a conforming value sees it: Duration, Time,
// and Int share one node.
//
// Each node carries the tag a conforming value has: Duration and Time are
// Int, a declared record is a Record whose kids are its fields in
// declaration order, a schema row is the Record of its columns, and a
// declared sum is a Sum whose variants list their payload fields. A contract
// instance and a first class pledge never reach the table, the checker keeps
// both out of every boundary position. A name no declaration owns has no
// layout the table could spell, so a slot whose type reaches one carries
// noTypeIndex and its value is held to the structural facts alone
#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "contracttypes.hpp"
#include "irlookup.hpp"

namespace geas {

/**
 * Builds the type table of one contract. A contract instance or pledge type
 * reached at the boundary is a build fault recorded through the lookup. The
 * IR builder runs it once per contract and keeps the table in the IR.
 * @params lookup - the IR lookups, contract - the contract
 * @returns {ContractTypes} - the table, every index in range or noTypeIndex
 */
ContractTypes buildContractTypes(const IRLookup& lookup, const IRContract& contract);

/**
 * The debug listing behind geas dump-types: for every contract that is not
 * internal, each node of its type table with its index, tag, name, kids, and
 * variants, then the parameter and return indices of every pledge, signal,
 * and remedy and the index of every vow, each read off the table the IR
 * carries.
 * @params ir - the contract IR
 * @returns {std::expected<std::string, std::vector<Diagnostic>>} - the listing, or the build
 * faults a table met
 */
std::expected<std::string, std::vector<Diagnostic>> dumpTypes(const ModuleIR& ir);

/**
 * The short name of a node's tag, its GeasTypeTag spelling without the
 * GEAS_TY_ prefix.
 * @params tag - the GeasTypeTag spelling
 * @returns {std::string_view} - the short name
 */
std::string_view shortTagName(std::string_view tag);

}  // namespace geas
