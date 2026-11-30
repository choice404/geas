// The formatter's driver, see fmt.hpp. The layout runs, every line past the
// limit folds, and the layout runs again until nothing folds. The result is
// then lexed and parsed again: the same tokens with the same spellings, the
// same comments with the same text, and the same tree, or it is refused
#include "fmt.hpp"

#include "astdump.hpp"
#include "fmtatom.hpp"
#include "fmtlayout.hpp"
#include "lexer.hpp"
#include "parser.hpp"

namespace geas {

namespace {

std::string_view spanOf(std::string_view text, std::int64_t lo, std::int64_t hi) {
    return text.substr(static_cast<std::size_t>(lo), static_cast<std::size_t>(hi - lo));
}

bool hasSameTokens(std::string_view before, const LexResult& a, std::string_view after,
                   const LexResult& b) {
    if (a.tokens.size() != b.tokens.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.tokens.size(); ++i) {
        const Token& x = a.tokens[i];
        const Token& y = b.tokens[i];
        if (x.kind != y.kind || spanOf(before, x.lo, x.hi) != spanOf(after, y.lo, y.hi)) {
            return false;
        }
    }
    return true;
}

bool hasSameComments(std::string_view before, const LexResult& a, std::string_view after,
                     const LexResult& b) {
    if (a.comments.size() != b.comments.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.comments.size(); ++i) {
        const CommentSpan& x = a.comments[i];
        const CommentSpan& y = b.comments[i];
        if (spanOf(before, x.lo, x.hi) != spanOf(after, y.lo, y.hi)) {
            return false;
        }
    }
    return true;
}

// Whether the formatted text keeps the source's tokens, comments, and tree
bool keepsMeaning(std::string_view text, const LexResult& lexed, const ParseResult& parsed,
                  std::string_view out) {
    const LexResult relexed = lex(out);
    if (!relexed.diagnostics.empty() || !hasSameTokens(text, lexed, out, relexed) ||
        !hasSameComments(text, lexed, out, relexed)) {
        return false;
    }
    const ParseResult reparsed = parse(out, relexed.tokens);
    return reparsed.diagnostics.empty() && dumpAst(reparsed.ast) == dumpAst(parsed.ast);
}

std::string layoutAndFold(AtomStream& stream) {
    std::vector<Line> lines = layoutLines(stream);
    while (foldLongLines(stream, lines, formatWidth)) {
        lines = layoutLines(stream);
    }
    return renderFile(stream, lines);
}

}  // namespace

std::expected<std::string, FormatFault> formatSource(std::string_view text) {
    const LexResult lexed = lex(text);
    const ParseResult parsed = parse(text, lexed.tokens);
    if (!lexed.diagnostics.empty() || !parsed.diagnostics.empty()) {
        return std::unexpected(FormatFault{lexed.diagnostics, parsed.diagnostics, false});
    }
    AtomStream stream = buildAtoms(text, lexed);
    std::string out = layoutAndFold(stream);
    if (!keepsMeaning(text, lexed, parsed, out)) {
        return std::unexpected(FormatFault{{}, {}, true});
    }
    return out;
}

}  // namespace geas
