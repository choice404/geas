// The questions completion asks of a scan: the tokens, the word at the
// cursor, whether it sits in a string or a comment, the member it sits in,
// and where that member ends in another text of the file, see lspscan.hpp
#include <algorithm>
#include <array>

#include "lspscan.hpp"

namespace geas::lsp {

namespace {

bool isBraceFrame(FrameKind kind) {
    return kind != FrameKind::Paren && kind != FrameKind::Bracket && kind != FrameKind::Angle;
}

bool isWordKind(TokenKind kind) {
    return kind == TokenKind::Ident || isKeyword(kind);
}

bool isInComment(const LexResult& lexed, std::string_view text, std::int64_t cursor) {
    for (const CommentSpan& comment : lexed.comments) {
        const bool isOpen = !comment.isBlock || !std::string_view{text}
                                                     .substr(static_cast<std::size_t>(comment.lo),
                                                             static_cast<std::size_t>(
                                                                 comment.hi - comment.lo))
                                                     .ends_with("*/");
        if (comment.lo < cursor && (cursor < comment.hi || (cursor == comment.hi && isOpen))) {
            return true;
        }
    }
    return false;
}

// Whether a string or char literal ends in its closing quote
bool isClosedQuote(std::string_view text, const Token& token) {
    const std::string_view body =
        text.substr(static_cast<std::size_t>(token.lo), static_cast<std::size_t>(token.hi - token.lo));
    if (body.size() < 2 || body.back() != body.front()) {
        return false;
    }
    std::size_t slashes = 0;
    for (std::size_t k = body.size() - 1; k > 1 && body[k - 1] == '\\'; --k) {
        ++slashes;
    }
    return slashes % 2 == 0;
}

bool isInString(const Scan& scan) {
    for (const Token& token : scan.tokens) {
        if (token.kind != TokenKind::String && token.kind != TokenKind::Char) {
            continue;
        }
        const bool isInside = token.lo < scan.cursor && scan.cursor < token.hi;
        const bool isAtOpenEnd = scan.cursor == token.hi && !isClosedQuote(scan.text, token);
        if (isInside || (token.lo < scan.cursor && isAtOpenEnd)) {
            return true;
        }
    }
    return false;
}

}  // namespace

int statementHead(const Scan& scan, int statement) {
    return tokenKind(scan, statement) == TokenKind::KwInternal ? statement + 1 : statement;
}

std::string memberNameAt(const Scan& scan, int head) {
    const TokenKind next = tokenKind(scan, head + 1);
    if (next == TokenKind::Ident || next == TokenKind::Int) {
        return std::string{tokenText(scan, head + 1)};
    }
    return {};
}

std::string_view tokenText(const Scan& scan, int index) {
    if (index < 0 || index >= static_cast<int>(scan.tokens.size())) {
        return {};
    }
    const Token& token = scan.tokens[static_cast<std::size_t>(index)];
    return scan.text.substr(static_cast<std::size_t>(token.lo),
                            static_cast<std::size_t>(token.hi - token.lo));
}

TokenKind tokenKind(const Scan& scan, int index) {
    if (index < 0 || index >= static_cast<int>(scan.tokens.size())) {
        return TokenKind::Eof;
    }
    return scan.tokens[static_cast<std::size_t>(index)].kind;
}

Scan scanAt(std::string_view text, std::int64_t cursor) {
    Scan scan;
    scan.text = text;
    scan.cursor = std::clamp<std::int64_t>(cursor, 0, static_cast<std::int64_t>(text.size()));
    LexResult lexed = lex(text);
    for (const Token& token : lexed.tokens) {
        if (token.kind != TokenKind::Eof) {
            scan.tokens.push_back(token);
        }
    }
    scan.isQuiet = isInComment(lexed, text, scan.cursor) || isInString(scan);
    scan.wordLo = scan.cursor;
    for (std::size_t i = 0; i < scan.tokens.size(); ++i) {
        const Token& token = scan.tokens[i];
        if (token.lo < scan.cursor && scan.cursor <= token.hi && isWordKind(token.kind)) {
            scan.wordLo = token.lo;
        }
        if (token.hi <= scan.wordLo && token.lo < scan.cursor) {
            scan.before = static_cast<int>(i);
        }
    }
    walkFrames(scan);
    return scan;
}

int statementFrame(const Scan& scan) {
    for (int k = static_cast<int>(scan.frames.size()) - 1; k > 0; --k) {
        const FrameKind kind = scan.frames[static_cast<std::size_t>(k)].kind;
        if (isBraceFrame(kind) && kind != FrameKind::Literal) {
            return k;
        }
    }
    return 0;
}

bool isMemberKeyword(TokenKind kind) {
    constexpr auto members = std::to_array<TokenKind>({
        TokenKind::KwVow, TokenKind::KwPledge, TokenKind::KwClause, TokenKind::KwSubcontract,
        TokenKind::KwRequirements, TokenKind::KwIncorporate, TokenKind::KwSchema,
        TokenKind::KwRemedy, TokenKind::KwSignal, TokenKind::KwCourse, TokenKind::KwAmends,
        TokenKind::KwInternal,
    });
    return std::ranges::find(members, kind) != members.end();
}

std::optional<MemberKey> memberAt(const Scan& scan) {
    for (std::size_t k = 1; k < scan.frames.size(); ++k) {
        const Frame& frame = scan.frames[k];
        if (frame.kind != FrameKind::Contract || frame.statement < 0) {
            continue;
        }
        const int head = statementHead(scan, frame.statement);
        if (!isMemberKeyword(tokenKind(scan, head))) {
            return std::nullopt;
        }
        return MemberKey{frame.name, tokenKind(scan, head), memberNameAt(scan, head)};
    }
    return std::nullopt;
}

namespace {

// The member at a contract statement's start, as memberAt names it
bool isMemberMatch(const Scan& scan, int start, const MemberKey& key) {
    const int head = statementHead(scan, start);
    return tokenKind(scan, head) == key.keyword && memberNameAt(scan, head) == key.name;
}

}  // namespace

std::optional<std::int64_t> memberEndIn(std::string_view text, const MemberKey& key) {
    Scan scan;
    scan.text = text;
    scan.tokens = lex(text).tokens;
    int depth = 0;
    bool isInContract = false;
    bool isFound = false;
    for (int i = 0; i < static_cast<int>(scan.tokens.size()); ++i) {
        const Token& token = scan.tokens[static_cast<std::size_t>(i)];
        const TokenKind kind = token.kind;
        if (depth == 0 && kind == TokenKind::KwContract && tokenText(scan, i + 1) == key.contract) {
            isInContract = true;
        }
        const bool isStart = isInContract && depth == 1 && token.hasNewlineBefore &&
                             isMemberKeyword(kind);
        if (isStart && isFound) {
            return token.lo;
        }
        isFound = isFound || (isStart && isMemberMatch(scan, i, key));
        depth += kind == TokenKind::LBrace || kind == TokenKind::LParen ||
                         kind == TokenKind::LBracket ? 1 : 0;
        depth -= kind == TokenKind::RBrace || kind == TokenKind::RParen ||
                         kind == TokenKind::RBracket ? 1 : 0;
        if (isInContract && depth == 0 && kind == TokenKind::RBrace) {
            return isFound ? std::optional{token.lo} : std::nullopt;
        }
    }
    return std::nullopt;
}

}  // namespace geas::lsp
