// Lines, indents, and rendering, see fmtlayout.hpp. The indent walk keeps a
// stack of the open brackets, each remembering the indent of the line that
// opened it. The lines inside a bracket sit one level in from that line, a
// declaration's body brace counting from where the declaration started so
// terms stacked under a signature do not push the body in, and a line that
// carries the statement above on sits one level in from the lines around it
#include "fmtlayout.hpp"

#include <optional>

namespace geas {

namespace {

constexpr int continuationByteMask = 0xC0;
constexpr int continuationByteTag = 0x80;

// An open bracket and the indent its closing line takes, the indent of the
// line that opened it, or for a declaration body where that declaration
// started
struct OpenBracket {
    BracketKind kind;
    int closeIndent;
};

int contentIndent(const OpenBracket& open) {
    return open.closeIndent + 1;
}

// The indent walk's state between lines
struct IndentWalk {
    std::vector<OpenBracket> open;
    std::optional<std::size_t> lastToken;
    std::vector<std::size_t> pendingComments;
};

BracketKind innermost(const IndentWalk& walk) {
    return walk.open.empty() ? BracketKind::None : walk.open.back().kind;
}

std::optional<std::size_t> firstToken(const AtomStream& stream, const Line& line) {
    for (std::size_t i = line.first; i < line.last; ++i) {
        if (stream.atoms[i].kind == AtomKind::Token) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> lastTokenOf(const AtomStream& stream, const Line& line) {
    for (std::size_t i = line.last; i > line.first; --i) {
        if (stream.atoms[i - 1].kind == AtomKind::Token) {
            return i - 1;
        }
    }
    return std::nullopt;
}

std::vector<Line> splitLines(const AtomStream& stream) {
    std::vector<Line> lines;
    for (std::size_t i = 0; i < stream.atoms.size(); ++i) {
        const Atom& atom = stream.atoms[i];
        if (lines.empty() || atom.breaksBefore > 0 || atom.isFoldBreak) {
            lines.push_back(Line{i, i + 1, 0, BracketKind::None, false});
            continue;
        }
        lines.back().last = i + 1;
    }
    return lines;
}

// Moves the bracket stack past the tokens of one line
void walkBrackets(const AtomStream& stream, IndentWalk& walk, const Line& line, int indent,
                  int anchor) {
    for (std::size_t i = line.first; i < line.last; ++i) {
        const Atom& atom = stream.atoms[i];
        if (atom.kind != AtomKind::Token) {
            continue;
        }
        if (isCloser(atom.token) && !walk.open.empty()) {
            walk.open.pop_back();
        } else if (isOpener(atom.token)) {
            walk.open.push_back(OpenBracket{atom.bracket, atom.isAnchored ? anchor : indent});
        }
    }
}

// Gives the comment only lines held back the indent of the code after them
void settleComments(std::vector<Line>& lines, IndentWalk& walk, int indent) {
    for (const std::size_t index : walk.pendingComments) {
        lines[index].indent = indent;
    }
    walk.pendingComments.clear();
}

void indentCodeLine(const AtomStream& stream, std::vector<Line>& lines, std::size_t index,
                    IndentWalk& walk, std::size_t first) {
    Line& line = lines[index];
    const Atom& lead = stream.atoms[first];
    line.context = innermost(walk);
    int indent = 0;
    int anchor = 0;
    if (isCloser(lead.token) && !walk.open.empty()) {
        indent = walk.open.back().closeIndent;
        anchor = indent;
        settleComments(lines, walk, contentIndent(walk.open.back()));
    } else {
        anchor = walk.open.empty() ? 0 : contentIndent(walk.open.back());
        const bool isContinued =
            (walk.lastToken && continuesLine(stream.atoms[*walk.lastToken], line.context)) ||
            startsContinuation(lead.token);
        indent = anchor + (isContinued ? 1 : 0);
        settleComments(lines, walk, indent);
    }
    line.indent = indent;
    walkBrackets(stream, walk, line, indent, anchor);
    walk.lastToken = lastTokenOf(stream, line);
}

// A blank line survives where the source had one, but never right after an
// opening bracket or right before a closing one
void markBlankLines(const AtomStream& stream, std::vector<Line>& lines) {
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const Atom& lead = stream.atoms[lines[i].first];
        if (lead.breaksBefore < 2) {
            continue;
        }
        const std::optional<std::size_t> above = lastTokenOf(stream, lines[i - 1]);
        const bool isAfterOpener = above && stream.atoms[*above].kind == AtomKind::Token &&
                                   isOpener(stream.atoms[*above].token) &&
                                   *above + 1 == lines[i - 1].last;
        const bool isBeforeCloser = lead.kind == AtomKind::Token && isCloser(lead.token);
        lines[i].hasBlankBefore = !isAfterOpener && !isBeforeCloser;
    }
}

std::int64_t scalarCount(std::string_view text) {
    std::int64_t count = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & continuationByteMask) != continuationByteTag) {
            ++count;
        }
    }
    return count;
}

// The column after appending text at column, a line break starting over
std::int64_t advanceColumn(std::int64_t column, std::string_view text) {
    const std::size_t lastBreak = text.rfind('\n');
    if (lastBreak == std::string_view::npos) {
        return column + scalarCount(text);
    }
    return scalarCount(text.substr(lastBreak + 1));
}

// Where a trailing line comment goes: one space after the code, or the
// column it was aligned to in the source when the code still leaves room
// and the line was not folded
std::int64_t commentGap(const AtomStream& stream, const Line& line, const Atom& left,
                        const Atom& comment, std::int64_t column) {
    const bool isFolded = stream.atoms[line.first].isFoldBreak;
    const std::string_view between = stream.text.substr(
        static_cast<std::size_t>(left.hi), static_cast<std::size_t>(comment.lo - left.hi));
    const bool isAligned = between.size() > 1 && between.find('\n') == std::string_view::npos;
    if (isFolded || !isAligned || comment.sourceColumn <= column + 1) {
        return 1;
    }
    return comment.sourceColumn - column;
}

}  // namespace

std::vector<Line> layoutLines(const AtomStream& stream) {
    std::vector<Line> lines = splitLines(stream);
    IndentWalk walk;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::optional<std::size_t> first = firstToken(stream, lines[i]);
        if (!first) {
            lines[i].context = innermost(walk);
            walk.pendingComments.push_back(i);
            continue;
        }
        indentCodeLine(stream, lines, i, walk, *first);
    }
    settleComments(lines, walk, walk.open.empty() ? 0 : contentIndent(walk.open.back()));
    markBlankLines(stream, lines);
    return lines;
}

RenderedLine renderLine(const AtomStream& stream, const Line& line) {
    RenderedLine rendered{std::string(static_cast<std::size_t>(line.indent * indentWidth), ' '),
                          0, false};
    std::int64_t column = line.indent * indentWidth;
    for (std::size_t i = line.first; i < line.last; ++i) {
        const Atom& atom = stream.atoms[i];
        if (i > line.first) {
            const Atom& left = stream.atoms[i - 1];
            const std::int64_t gap = atom.kind == AtomKind::LineComment
                                         ? commentGap(stream, line, left, atom, column)
                                         : spaceBetween(left, atom);
            rendered.text.append(static_cast<std::size_t>(gap), ' ');
            column += gap;
        }
        const std::string_view text = atomText(stream, atom);
        rendered.text.append(text);
        if (text.find('\n') != std::string_view::npos) {
            rendered.hasMultilineComment = true;
        }
        column = advanceColumn(column, text);
        if (atom.kind != AtomKind::LineComment) {
            rendered.codeWidth = column;
        }
    }
    return rendered;
}

std::string renderFile(const AtomStream& stream, const std::vector<Line>& lines) {
    std::string out;
    for (const Line& line : lines) {
        if (line.hasBlankBefore) {
            out.push_back('\n');
        }
        out.append(renderLine(stream, line).text);
        out.push_back('\n');
    }
    return out;
}

}  // namespace geas
