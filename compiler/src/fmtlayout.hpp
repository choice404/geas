// The formatter's layout: the atom stream cut into lines, each line given
// its indent, and each line rendered with the canonical space between its
// atoms. A line breaks where the source broke or where a fold asked for a
// break, nowhere else, so the line structure of a file is the author's and
// the layout only settles the whitespace inside and in front of it
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "fmtatom.hpp"

namespace geas {

// The spaces one indent level is worth
inline constexpr int indentWidth = 4;

// One output line, the atoms [first, last) and how it sits
struct Line {
    std::size_t first;
    std::size_t last;
    int indent;
    // What the innermost open bracket holds at the start of the line
    BracketKind context;
    bool hasBlankBefore;
};

// One rendered line and the width of its code, a trailing comment left out
struct RenderedLine {
    std::string text;
    std::int64_t codeWidth;
    bool hasMultilineComment;
};

/**
 * Cuts the atoms into lines and gives each its indent and blank line.
 * @params stream - the atoms, with their source and fold breaks
 * @returns {std::vector<Line>} - the lines in order
 */
std::vector<Line> layoutLines(const AtomStream& stream);

/**
 * Renders one line: its indent, its atoms with the canonical spaces between
 * them, and a trailing comment at its kept column.
 * @params stream - the atoms, line - the line to render
 * @returns {RenderedLine} - the text, no line break, and its code width
 */
RenderedLine renderLine(const AtomStream& stream, const Line& line);

/**
 * Renders the whole file, every line ending in one line break.
 * @params stream - the atoms, lines - their layout
 * @returns {std::string} - the formatted source
 */
std::string renderFile(const AtomStream& stream, const std::vector<Line>& lines);

/**
 * The spaces between two atoms that share a line, a trailing line comment
 * aside, which renderLine places itself.
 * @params left - the earlier atom, right - the later one
 * @returns {int} - 0 or 1
 */
int spaceBetween(const Atom& left, const Atom& right);

/**
 * Folds every line wider than the limit that has a place to fold, an
 * argument, parameter, or literal list, or a requirements line, by adding
 * fold breaks to the atoms.
 * @params stream - the atoms to mark, lines - their current layout, width - the line limit
 * @returns {bool} - true when any line was folded, so the layout must run again
 */
bool foldLongLines(AtomStream& stream, const std::vector<Line>& lines, std::int64_t width);

}  // namespace geas
