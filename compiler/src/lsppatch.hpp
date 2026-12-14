// The texts completion hands the front end in place of a buffer that does
// not parse, so the checker types what sits left of a dot and the name
// index sees the declarations around the cursor. Each one keeps the buffer
// byte for byte up to a cut, then closes every frame open there, a brace on
// a line of its own, and, when the buffer's last clean text is known and the
// cursor sits in a contract, carries on with that text from the end of the
// member the cursor is in, so the members and declarations after it are
// read as they last stood
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "lspscan.hpp"

namespace geas::lsp {

// A patched text and where the base of a member read sits in it, an empty
// span when the patch reads no base
struct Patch {
    std::string text;
    std::int64_t baseLo = 0;
    std::int64_t baseHi = 0;
};

/**
 * The first token of the expression a dot at the cursor reads a member of:
 * a name, a call, an index, a '?', a literal, a generic constructor, or a
 * chain of them.
 * @params scan - a scan whose before token is the dot
 * @returns {int} - the token index, -1 when no expression sits there
 */
int baseStart(const Scan& scan);

/**
 * The texts that may type the base of a member read, the most faithful
 * first: the buffer cut right after the base, and the buffer cut at the
 * statement's start with the base alone as the statement, each with the
 * last clean text carried on after it and without.
 * @params scan - the scan, base - the base's first token, good - the last clean text, or null
 * @returns {std::vector<Patch>} - the patches
 */
std::vector<Patch> basePatches(const Scan& scan, int base, const std::string* good);

/**
 * The texts that hold the declarations in scope at the cursor: the buffer
 * cut at the start of the cursor's statement, with the last clean text
 * carried on after it and without.
 * @params scan - the scan, isStart - whether the word starts its statement, good - the last
 * clean text, or null
 * @returns {std::vector<Patch>} - the patches
 */
std::vector<Patch> scopePatches(const Scan& scan, bool isStart, const std::string* good);

}  // namespace geas::lsp
