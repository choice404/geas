// The IR builder, the one place the checked program becomes the contract
// IR, see ir.hpp. It reads the tree, the resolver's tables, the lowered
// signatures, the checker's side tables, the contract shapes, and the
// lowered courses, and folds every fact a backend needs into plain values:
// names resolve to table indices, terms to rows, requirements to postfix
// programs, amends plans to their maps and seeds, and each contract's type
// table is built once here. The body arenas move into the IR whole, so the
// ids the checker handed out keep their meaning, and the checked program is
// consumed, nothing of it outliving the call
#pragma once

#include "check.hpp"
#include "ir.hpp"

namespace geas {

/**
 * Builds the contract IR of a checked program, consuming it.
 * @params checked - the checked program, its courses lowered
 * @returns {ModuleIR} - the IR, every contract in declaration order
 */
ModuleIR buildIR(CheckedProgram&& checked);

}  // namespace geas
