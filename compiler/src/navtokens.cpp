// The program wide token stream of the name index, see navbuilder.hpp
#include <algorithm>

#include "navbuilder.hpp"

namespace geas::nav {

namespace {

bool isSpaceOnly(std::string_view text) {
    return std::ranges::all_of(text, [](char c) { return c == ' ' || c == '\t' || c == '\r' ||
                                                         c == '\n'; });
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

bool isOpener(TokenKind kind) {
    return kind == TokenKind::LParen || kind == TokenKind::LBracket;
}

bool isCloser(TokenKind kind) {
    return kind == TokenKind::RParen || kind == TokenKind::RBracket;
}

// Whether a signature line ends before this token
bool endsLine(const Token& token, int depth, bool keepsBrackets) {
    if (token.kind == TokenKind::Eof || depth > 0) {
        return token.kind == TokenKind::Eof;
    }
    const bool isBracket = token.kind == TokenKind::LBracket && !keepsBrackets;
    return token.hasNewlineBefore || token.kind == TokenKind::LBrace ||
           token.kind == TokenKind::Assign || isBracket;
}

bool hasSpaceBefore(TokenKind previous, TokenKind kind) {
    const bool isTight = kind == TokenKind::RParen || kind == TokenKind::RBracket ||
                         kind == TokenKind::Comma || kind == TokenKind::Colon ||
                         kind == TokenKind::Dot || kind == TokenKind::Question ||
                         kind == TokenKind::Lt || kind == TokenKind::Gt;
    const bool opensCall = kind == TokenKind::LParen &&
                           (previous == TokenKind::Ident || isKeyword(previous));
    const bool followsOpener = previous == TokenKind::LParen || previous == TokenKind::LBracket ||
                               previous == TokenKind::Lt || previous == TokenKind::Dot;
    return !isTight && !opensCall && !followsOpener;
}

std::vector<FileRange> rangesOf(const Program& program) {
    std::vector<FileRange> ranges;
    for (const LoadedFile& file : program.files) {
        ranges.push_back(FileRange{file.base, file.length});
    }
    return ranges;
}

}  // namespace

std::vector<std::string> commentLines(std::string_view body, bool isBlock) {
    std::vector<std::string> lines;
    if (!isBlock) {
        body.remove_prefix(std::min<std::size_t>(2, body.size()));
        lines.emplace_back(trimmed(body));
        return lines;
    }
    body.remove_prefix(std::min<std::size_t>(2, body.size()));
    if (body.size() >= 2 && body.substr(body.size() - 2) == "*/") {
        body.remove_suffix(2);
    }
    for (std::size_t start = 0; start <= body.size();) {
        const std::size_t end = std::min(body.find('\n', start), body.size());
        std::string_view line = trimmed(body.substr(start, end - start));
        if (!line.empty() && line.front() == '*') {
            line = trimmed(line.substr(1));
        }
        lines.emplace_back(line);
        start = end + 1;
    }
    while (!lines.empty() && lines.back().empty()) {
        lines.pop_back();
    }
    while (!lines.empty() && lines.front().empty()) {
        lines.erase(lines.begin());
    }
    return lines;
}

TokenView::TokenView(const Program& program) : TokenView{program.text, rangesOf(program)} {}

TokenView::TokenView(std::string_view text, const std::vector<FileRange>& files) : text_{text} {
    for (const FileRange& file : files) {
        const std::string_view source = between(file.base, file.base + file.length);
        LexResult lexed = lex(source);
        for (Token token : lexed.tokens) {
            if (token.kind != TokenKind::Eof) {
                tokens_.push_back(Token{token.kind, token.lo + file.base, token.hi + file.base,
                                        token.hasNewlineBefore});
            }
        }
        for (const CommentSpan& comment : lexed.comments) {
            comments_.push_back(
                CommentSpan{comment.lo + file.base, comment.hi + file.base, comment.isBlock});
        }
    }
    std::ranges::sort(tokens_, {}, &Token::lo);
    std::ranges::sort(comments_, {}, &CommentSpan::lo);
}

std::string_view TokenView::between(std::int64_t lo, std::int64_t hi) const {
    const auto size = static_cast<std::int64_t>(text_.size());
    const std::int64_t from = std::clamp<std::int64_t>(lo, 0, size);
    const std::int64_t to = std::clamp<std::int64_t>(hi, from, size);
    return text_.substr(static_cast<std::size_t>(from), static_cast<std::size_t>(to - from));
}

std::string_view TokenView::text(const Token& token) const {
    return between(token.lo, token.hi);
}

std::string_view TokenView::text(int index) const {
    if (index < 0 || index >= count()) {
        return {};
    }
    return text(tokens_[static_cast<std::size_t>(index)]);
}

TokenKind TokenView::kind(int index) const {
    if (index < 0 || index >= count()) {
        return TokenKind::Eof;
    }
    return tokens_[static_cast<std::size_t>(index)].kind;
}

int TokenView::firstAtOrAfter(std::int64_t offset) const {
    const auto found =
        std::ranges::partition_point(tokens_, [&](const Token& t) { return t.lo < offset; });
    return static_cast<int>(found - tokens_.begin());
}

int TokenView::lastBefore(std::int64_t offset) const {
    return firstAtOrAfter(offset) - 1;
}

int TokenView::startingAt(std::int64_t offset) const {
    const int index = firstAtOrAfter(offset);
    return index < count() && tokens_[static_cast<std::size_t>(index)].lo == offset ? index : -1;
}

// The first name token in [lo, hi] that spells name, -1 when none does
int TokenView::findName(std::int64_t lo, std::int64_t hi, std::string_view name) const {
    for (int i = firstAtOrAfter(lo); i < count(); ++i) {
        const Token& token = tokens_[static_cast<std::size_t>(i)];
        if (token.lo >= hi) {
            break;
        }
        if (token.kind == TokenKind::Ident && text(token) == name) {
            return i;
        }
    }
    return -1;
}

// The token closing the bracket opened at open, the last token when it
// never closes
int TokenView::closerOf(int open) const {
    const TokenKind opener = kind(open);
    const TokenKind closer = opener == TokenKind::LParen     ? TokenKind::RParen
                             : opener == TokenKind::LBracket ? TokenKind::RBracket
                             : opener == TokenKind::LBrace   ? TokenKind::RBrace
                                                             : TokenKind::Gt;
    int depth = 0;
    for (int i = open; i < count(); ++i) {
        depth += kind(i) == opener ? 1 : kind(i) == closer ? -1 : 0;
        if (depth == 0) {
            return i;
        }
    }
    return count() - 1;
}

// One past the last token of the type starting at index
int TokenView::skipType(int index) const {
    if (kind(index) == TokenKind::KwPledge && kind(index + 1) == TokenKind::LParen) {
        const int after = closerOf(index + 1) + 1;
        return kind(after) == TokenKind::Arrow ? skipType(after + 1) : after;
    }
    if (kind(index) != TokenKind::Ident) {
        return index;
    }
    return kind(index + 1) == TokenKind::Lt ? closerOf(index + 1) + 1 : index + 1;
}

// The tokens [begin, end) on one line, spaced the way a signature reads
std::string TokenView::join(int begin, int end) const {
    std::string out;
    for (int i = std::max(begin, 0); i < std::min(end, count()); ++i) {
        if (i > begin && hasSpaceBefore(kind(i - 1), kind(i))) {
            out.push_back(' ');
        }
        out.append(text(i));
    }
    return out;
}

// The declaration line from start: up to the line's end outside every
// bracket, a body brace, a default, or, unless kept, an attribute list
std::string TokenView::lineSignature(int start, bool keepsBrackets) const {
    int depth = 0;
    int end = start + 1;
    depth += isOpener(kind(start)) ? 1 : 0;
    for (; end < count(); ++end) {
        const Token& token = tokens_[static_cast<std::size_t>(end)];
        if (endsLine(token, depth, keepsBrackets)) {
            break;
        }
        depth += isOpener(token.kind) ? 1 : isCloser(token.kind) ? -1 : 0;
        depth = std::max(depth, 0);
    }
    return join(start, end);
}

// A name and its type, name: Type
std::string TokenView::fieldSignature(int name) const {
    if (kind(name + 1) != TokenKind::Colon) {
        return std::string{text(name)};
    }
    return join(name, skipType(name + 2));
}

bool TokenView::isLineStart(std::int64_t offset) const {
    const std::size_t lineBreak = text_.substr(0, static_cast<std::size_t>(offset)).rfind('\n');
    const std::size_t from = lineBreak == std::string_view::npos ? 0 : lineBreak + 1;
    return isSpaceOnly(between(static_cast<std::int64_t>(from), offset));
}

// The comment lines right above the line the anchor token sits on, each on
// a line of its own with nothing but space between them and the anchor
std::string TokenView::docAbove(int anchor) const {
    if (anchor < 0 || anchor >= count()) {
        return {};
    }
    std::int64_t cursor = tokens_[static_cast<std::size_t>(anchor)].lo;
    std::vector<const CommentSpan*> taken;
    auto it = std::ranges::partition_point(comments_,
                                           [&](const CommentSpan& c) { return c.hi <= cursor; });
    while (it != comments_.begin()) {
        const CommentSpan& comment = *--it;
        const std::string_view space = between(comment.hi, cursor);
        if (!isSpaceOnly(space) || std::ranges::count(space, '\n') != 1 ||
            !isLineStart(comment.lo)) {
            break;
        }
        taken.push_back(&comment);
        cursor = comment.lo;
    }
    std::string out;
    for (auto c = taken.rbegin(); c != taken.rend(); ++c) {
        for (const std::string& line : commentLines(between((*c)->lo, (*c)->hi), (*c)->isBlock)) {
            out.append(out.empty() ? "" : "\n").append(line);
        }
    }
    return out;
}

}  // namespace geas::nav
