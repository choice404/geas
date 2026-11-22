// The listings read off the contract IR: geas dump-ir, the whole IR as
// readable text, and the two older debug listings dump-shape and
// dump-course, which read the same IR the emitters do. Every listing is
// deterministic, names sorted wherever the IR keeps a map, and carries no
// path, pointer, or time, so a golden diffs it byte for byte. The dump-ir
// text is a tool, not a surface: its layout follows the IR and changes
// between versions, see docs/ir.md
#pragma once

#include <string>

#include "ir.hpp"

namespace geas {

/**
 * The whole contract IR as an indented listing.
 * @params ir - the contract IR
 * @returns {std::string} - the listing, one node a line, with a trailing newline
 */
std::string dumpIR(const ModuleIR& ir);

/**
 * The debug listing behind geas dump-shape: for every contract that is not
 * internal, its shape string as a comment, its shape hash, and the mangled
 * name of each pledge and remedy, spelled the way the C header spells them.
 * @params ir - the contract IR
 * @returns {std::string} - the dump-shape listing
 */
std::string dumpShapes(const ModuleIR& ir);

/**
 * Prints slots, source ordered resume steps, and lowered instructions
 * @params ir - the contract IR holding the lowered courses
 * @returns {std::string} - a deterministic indented listing with a trailing newline
 */
std::string dumpCourses(const ModuleIR& ir);

}  // namespace geas
