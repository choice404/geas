// geas fmt, the canonical layout of a source file. The formatter reads the
// tokens and the comments of a file and writes them back with canonical
// whitespace: four space indents from the bracket structure, one space or
// none between tokens by a fixed table, at most one blank line in a row and
// none just inside a bracket, the author's line breaks kept, and a line past
// the width limit folded one item to a line. It never adds, drops, or moves
// a token or a comment, and before it hands a result back it parses that
// result again and holds its tree and its comments to the source's, so a
// file it cannot keep the meaning of is refused rather than rewritten
#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics.hpp"

namespace geas {

// The widest a formatted line may run before it folds, in scalars
inline constexpr std::int64_t formatWidth = 100;

// Why a file was not formatted: its lex and parse faults, or a result that
// would not have kept its meaning
struct FormatFault {
    std::vector<Diagnostic> lexFaults;
    std::vector<Diagnostic> parseFaults;
    bool isMeaningMoved;
};

/**
 * Formats one source file.
 * @params text - the source, valid UTF-8
 * @returns {std::expected<std::string, FormatFault>} - the formatted text, or why there is none
 */
std::expected<std::string, FormatFault> formatSource(std::string_view text);

/**
 * Runs geas fmt over files and directories, rewriting in place, or with
 * --check listing the files that are not canonical, or with --stdout
 * printing the formatted text.
 * @params args - the arguments after "fmt"
 * @returns {int} - the process exit code, 0 when every file was canonical or was written
 */
int runFormat(std::span<char*> args);

/**
 * The hidden fmt-verify command: formats every file twice and holds the
 * second pass to the first, on top of the checks every format runs.
 * @params args - the files and directories after "fmt-verify"
 * @returns {int} - the process exit code, 0 when every parsed file held
 */
int runFormatVerify(std::span<char*> args);

}  // namespace geas
