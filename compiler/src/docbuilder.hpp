// The insides of geas doc, see doc.hpp. The facts are read in two passes.
// The first, docfacts.cpp, runs over the checked tree before the IR builder
// takes it, and keeps what only the source spells, already rendered. The
// second, docprogram.cpp and doccontract.cpp, runs over the contract IR and
// a token view of the same program buffer, the one the name index reads, so
// a declaration's comment and line come out the way a hover shows them
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "check.hpp"
#include "doc.hpp"
#include "ir.hpp"
#include "navbuilder.hpp"

namespace geas::doc {

// What the checked tree alone knows about one contract of the root file
struct ContractFacts {
    std::string name;
    std::vector<std::string> incorporates;
    Requirements written;
    std::vector<Amends> amends;
};

// The root file as the first pass leaves it: its facts with the records'
// fields and the sums' variants still to come from the IR, and its contracts'
// source facts
struct SourceFacts {
    File file;
    std::int64_t rootBase = 0;
    std::int64_t rootLength = 0;
    std::vector<ContractFacts> contracts;
};

/**
 * Reads the first pass's facts off a checked program.
 * @params checked - the checked program, path - the root file as named
 * @returns {SourceFacts} - the root file's source facts
 */
SourceFacts collectFacts(const CheckedProgram& checked, std::string_view path);

/**
 * Reads one contract's facts off the IR.
 * @params ir - the module IR, view - tokens over its buffer, contract - the contract,
 * facts - what the first pass found for it
 * @returns {Contract} - the contract's facts
 */
Contract describeContract(const ModuleIR& ir, const nav::TokenView& view,
                          const IRContract& contract, const ContractFacts& facts);

/**
 * The numbered steps of a lowered course.
 * @params ir - the module IR, view - tokens over its buffer, contract - a contract with a course
 * @returns {Course} - the outline
 */
Course describeCourse(const ModuleIR& ir, const nav::TokenView& view, const IRContract& contract);

/**
 * The tokens inside a span as written, one space wherever the source had
 * any space between two of them, comments left out.
 * @params view - the token view, lo and hi - the span
 * @returns {std::string} - the text on one line
 */
std::string spanText(const nav::TokenView& view, std::int64_t lo, std::int64_t hi);

/**
 * The comment written right above the line a span starts on.
 * @params view - the token view, lo - the span's start
 * @returns {std::string} - the comment's lines, empty when none
 */
std::string docAt(const nav::TokenView& view, std::int64_t lo);

/**
 * The one based line an offset of the program buffer sits on in its file.
 * @params text - the program buffer, files - each file's range, offset - the offset
 * @returns {int} - the line, 0 for an offset in no file
 */
int lineAt(std::string_view text, const std::vector<nav::FileRange>& files, std::int64_t offset);

/**
 * The ranges of every file the IR's buffer holds.
 * @params source - the IR's source map
 * @returns {std::vector<nav::FileRange>} - one range per file
 */
std::vector<nav::FileRange> rangesOf(const IRSource& source);

}  // namespace geas::doc
