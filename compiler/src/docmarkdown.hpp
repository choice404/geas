// The Markdown writer geas doc renders through, see doc.hpp. Every block
// is followed by one blank line and the document ends in one newline, so
// the same facts always come out as the same bytes
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "doc.hpp"

namespace geas::doc {

class Markdown {
public:
    void heading(int level, std::string_view text);
    void paragraph(std::string_view text);
    void bullets(const std::vector<std::string>& items);
    void codeBlock(std::string_view text);
    void table(const std::vector<std::string>& header,
               const std::vector<std::vector<std::string>>& rows);
    std::string finish() &&;

private:
    std::string out_;
};

/**
 * A code span holding text as written, wide enough for any backtick in it.
 * @params text - the text
 * @returns {std::string} - the span
 */
std::string code(std::string_view text);

/**
 * The code spans of each text, joined with commas.
 * @params items - the texts
 * @returns {std::string} - the list, empty for no items
 */
std::string codeList(const std::vector<std::string>& items);

/**
 * The line a callable reads as in the source: keyword, name, the target of
 * a remedy, the parameters, and the return type.
 * @params item - the callable
 * @returns {std::string} - the line
 */
std::string signatureLine(const Item& item);

/**
 * Renders one contract's section.
 * @params out - the writer, contract - the contract
 */
void renderContract(Markdown& out, const Contract& contract);

/**
 * Renders a contract's course, amends blocks, and host names.
 * @params out - the writer, contract - the contract
 */
void renderCourse(Markdown& out, const Contract& contract);

/**
 * The terms of a declaration, one bullet each.
 * @params terms - the terms
 * @returns {std::vector<std::string>} - the bullets
 */
std::vector<std::string> termBullets(const Terms& terms);

}  // namespace geas::doc
