// The frame walk completion reads a buffer by, see lspscan.hpp
#include "lspscan.hpp"

#include <algorithm>
#include <array>

#include "vocabulary.hpp"

namespace geas::lsp {

namespace {

bool isBraceFrame(FrameKind kind) {
    return kind != FrameKind::Paren && kind != FrameKind::Bracket && kind != FrameKind::Angle;
}

// Whether a line ending in this token goes on onto the next
bool isOpenEnded(TokenKind kind) {
    constexpr auto open = std::to_array<TokenKind>({
        TokenKind::Plus, TokenKind::Minus, TokenKind::Star, TokenKind::Slash,
        TokenKind::Percent, TokenKind::Eq, TokenKind::Ne, TokenKind::Le, TokenKind::Ge,
        TokenKind::AndAnd, TokenKind::OrOr, TokenKind::Bang, TokenKind::Assign,
        TokenKind::Arrow, TokenKind::Comma, TokenKind::Dot, TokenKind::Colon,
    });
    return std::ranges::find(open, kind) != open.end();
}

// Whether a line starting with this token goes on from the line above
bool isContinuation(TokenKind kind) {
    return kind == TokenKind::KwWithin || kind == TokenKind::KwAfter ||
           kind == TokenKind::KwRetry || kind == TokenKind::KwElse || kind == TokenKind::KwOr;
}

class Walker {
public:
    explicit Walker(Scan& scan) : scan_{scan} {}

    void run(int last) {
        for (int i = 0; i <= last && i < static_cast<int>(scan_.tokens.size()); ++i) {
            step(i);
        }
    }

private:
    void step(int i);
    void markStatement(int i);
    void openBrace(int i);
    FrameKind braceKind(int i, std::string& name);
    FrameKind memberBrace(const Frame& parent, int head, int i, std::string& name) const;
    FrameKind bodyBrace(const Frame& parent, int i, std::string& name);
    void closeBrace();
    void closeTo(FrameKind kind);
    Frame& bindingFrame();
    void bindLet(int i);
    void bindArm(int arrow);
    void bindParams(int from, int to);

    Scan& scan_;
    std::vector<Binding> pending_;
};

void Walker::step(int i) {
    if (isBraceFrame(scan_.frames.back().kind)) {
        markStatement(i);
    }
    const Frame& top = scan_.frames.back();
    switch (tokenKind(scan_, i)) {
        case TokenKind::LBrace: return openBrace(i);
        case TokenKind::RBrace: return closeBrace();
        case TokenKind::LParen: return scan_.frames.push_back(Frame{FrameKind::Paren, i, -1, {}, {}, 0});
        case TokenKind::LBracket: return scan_.frames.push_back(Frame{FrameKind::Bracket, i, -1, {}, {}, 0});
        case TokenKind::RParen: return closeTo(FrameKind::Paren);
        case TokenKind::RBracket: return closeTo(FrameKind::Bracket);
        case TokenKind::KwLet: return bindLet(i);
        case TokenKind::Comma: ++scan_.frames.back().commas; return;
        case TokenKind::Lt:
            if (std::ranges::find(builtinComposites, tokenText(scan_, i - 1)) !=
                builtinComposites.end()) {
                scan_.frames.push_back(Frame{FrameKind::Angle, i, -1, {}, {}, 0});
            }
            return;
        case TokenKind::Gt:
            if (top.kind == FrameKind::Angle) {
                scan_.frames.pop_back();
            }
            return;
        case TokenKind::Arrow:
            if (top.kind == FrameKind::Match || top.kind == FrameKind::Select) {
                bindArm(i);
            }
            return;
        default: return;
    }
}

// A token on a new line starts a statement unless the line above was left
// open or the token carries that line on; a new arm drops the last one's names
void Walker::markStatement(int i) {
    Frame& top = scan_.frames.back();
    const Token& token = scan_.tokens[static_cast<std::size_t>(i)];
    const bool isNew = top.statement < 0 ||
                       (token.hasNewlineBefore && !isOpenEnded(tokenKind(scan_, i - 1)) &&
                        !isContinuation(token.kind));
    if (!isNew) {
        return;
    }
    top.statement = i;
    if (top.kind == FrameKind::Match || top.kind == FrameKind::Select) {
        top.binds.clear();
    }
}

void Walker::openBrace(int i) {
    pending_.clear();
    std::string name;
    const FrameKind kind = braceKind(i, name);
    scan_.frames.push_back(Frame{kind, i, -1, std::move(name), std::move(pending_), 0});
    pending_.clear();
}

FrameKind Walker::braceKind(int i, std::string& name) {
    const Frame& parent = scan_.frames.back();
    const int head = statementHead(scan_, parent.statement);
    switch (parent.kind) {
        case FrameKind::Top:
        case FrameKind::Contract:
        case FrameKind::Subcontract: {
            const FrameKind kind = memberBrace(parent, head, i, name);
            if (kind == FrameKind::Callable) {
                bindParams(parent.statement, i);
            }
            return kind;
        }
        case FrameKind::Record:
        case FrameKind::Provisional:
        case FrameKind::Requirements: return FrameKind::Block;
        default: break;
    }
    return bodyBrace(parent, i, name);
}

// A brace opened by a declaration: what the declaration's keyword says
FrameKind Walker::memberBrace(const Frame& parent, int head, int i, std::string& name) const {
    name = memberNameAt(scan_, head);
    switch (tokenKind(scan_, head)) {
        case TokenKind::KwContract: return FrameKind::Contract;
        case TokenKind::KwRecord:
        case TokenKind::KwSchema: return FrameKind::Record;
        case TokenKind::KwProvisional: return FrameKind::Provisional;
        case TokenKind::KwSubcontract: return FrameKind::Subcontract;
        case TokenKind::KwRequirements: return FrameKind::Requirements;
        case TokenKind::KwCourse: return FrameKind::Course;
        case TokenKind::KwAmends: return FrameKind::Amends;
        case TokenKind::KwPledge:
        case TokenKind::KwClause:
        case TokenKind::KwRemedy: return parent.kind == FrameKind::Top ? FrameKind::Block
                                                                        : FrameKind::Callable;
        default: break;
    }
    // A vow's composite default, the one brace a declaration holds otherwise
    const bool followsName = tokenKind(scan_, i - 1) == TokenKind::Ident;
    name = followsName ? std::string{tokenText(scan_, i - 1)} : std::string{};
    return followsName ? FrameKind::Literal : FrameKind::Block;
}

// A brace inside a body: a match's arms, a select's, a record literal after
// a name, and any other a block, a for's variable bound in it
FrameKind Walker::bodyBrace(const Frame& parent, int i, std::string& name) {
    TokenKind last = TokenKind::Eof;
    int lastAt = -1;
    int depth = 0;
    for (int k = std::max(parent.statement, parent.open + 1); k >= 0 && k < i; ++k) {
        const TokenKind kind = tokenKind(scan_, k);
        depth += kind == TokenKind::LParen || kind == TokenKind::LBracket ? 1 : 0;
        depth -= kind == TokenKind::RParen || kind == TokenKind::RBracket ? 1 : 0;
        const bool isStructural = kind == TokenKind::KwMatch || kind == TokenKind::KwIf ||
                                  kind == TokenKind::KwWhile || kind == TokenKind::KwFor ||
                                  kind == TokenKind::KwElse || kind == TokenKind::Arrow;
        if (depth == 0 && isStructural) {
            last = kind;
            lastAt = k;
        }
    }
    if (tokenKind(scan_, i - 1) == TokenKind::KwSelect) {
        return FrameKind::Select;
    }
    // A together group binds into the scope around it
    if (tokenKind(scan_, i - 1) == TokenKind::KwTogether) {
        name = "together";
        return FrameKind::Block;
    }
    // A branch directly inside a together is a block with a scope of its own
    const bool isInTogether = parent.kind == FrameKind::Block && parent.name == "together";
    if (isInTogether && tokenText(scan_, i - 1) == word::branch) {
        name = std::string{word::branch};
        return FrameKind::Block;
    }
    if (last == TokenKind::KwMatch) {
        return FrameKind::Match;
    }
    if (last == TokenKind::KwFor && tokenKind(scan_, lastAt + 1) == TokenKind::Ident) {
        const Token& variable = scan_.tokens[static_cast<std::size_t>(lastAt + 1)];
        pending_.push_back(Binding{std::string{tokenText(scan_, lastAt + 1)}, variable.lo});
    }
    const bool isHead = last == TokenKind::KwIf || last == TokenKind::KwWhile ||
                        last == TokenKind::KwFor || last == TokenKind::KwElse;
    const bool followsName = tokenKind(scan_, i - 1) == TokenKind::Ident &&
                             !scan_.tokens[static_cast<std::size_t>(i)].hasNewlineBefore;
    if (followsName && !isHead) {
        name = std::string{tokenText(scan_, i - 1)};
        return FrameKind::Literal;
    }
    return parent.kind == FrameKind::Course ? FrameKind::Course : FrameKind::Block;
}

// The parameters of a declaration header, each name before a colon inside
// the first parenthesis of the header
void Walker::bindParams(int from, int to) {
    int open = from;
    while (open >= 0 && open < to && tokenKind(scan_, open) != TokenKind::LParen) {
        ++open;
    }
    int depth = 0;
    for (int k = open; k >= 0 && k < to; ++k) {
        const TokenKind kind = tokenKind(scan_, k);
        depth += kind == TokenKind::LParen ? 1 : kind == TokenKind::RParen ? -1 : 0;
        if (depth == 0) {
            return;
        }
        if (depth == 1 && kind == TokenKind::Ident && tokenKind(scan_, k + 1) == TokenKind::Colon) {
            pending_.push_back(Binding{std::string{tokenText(scan_, k)},
                                       scan_.tokens[static_cast<std::size_t>(k)].lo});
        }
    }
}

void Walker::closeBrace() {
    while (scan_.frames.size() > 1) {
        const FrameKind kind = scan_.frames.back().kind;
        scan_.frames.pop_back();
        if (isBraceFrame(kind)) {
            return;
        }
    }
}

// Closes up to the innermost frame of a kind, when one is open above the
// nearest brace; a stray closer is left alone
void Walker::closeTo(FrameKind kind) {
    for (auto frame = scan_.frames.rbegin(); frame != scan_.frames.rend(); ++frame) {
        if (frame->kind == kind) {
            scan_.frames.erase(std::next(frame).base(), scan_.frames.end());
            return;
        }
        if (isBraceFrame(frame->kind)) {
            return;
        }
    }
}

Frame& Walker::bindingFrame() {
    for (auto frame = scan_.frames.rbegin(); frame != scan_.frames.rend(); ++frame) {
        const bool isTogether = frame->kind == FrameKind::Block && frame->name == "together";
        if (isBraceFrame(frame->kind) && frame->kind != FrameKind::Literal && !isTogether) {
            return *frame;
        }
    }
    return scan_.frames.front();
}

void Walker::bindLet(int i) {
    const int name = tokenKind(scan_, i + 1) == TokenKind::KwMut ? i + 2 : i + 1;
    if (tokenKind(scan_, name) != TokenKind::Ident) {
        return;
    }
    bindingFrame().binds.push_back(Binding{std::string{tokenText(scan_, name)},
                                           scan_.tokens[static_cast<std::size_t>(name)].lo});
}

// The names an arm's pattern binds: in a select the name after as, in a
// match every name that opens no payload; a variant's name among them is
// told apart by what completion knows of the program
void Walker::bindArm(int arrow) {
    Frame& top = scan_.frames.back();
    for (int k = std::max(top.statement, 0); k < arrow; ++k) {
        if (tokenKind(scan_, k) != TokenKind::Ident) {
            continue;
        }
        const bool isSelectBind = tokenText(scan_, k - 1) == word::as;
        const bool isMatchBind = top.kind == FrameKind::Match &&
                                 tokenKind(scan_, k + 1) != TokenKind::LParen &&
                                 tokenKind(scan_, k - 1) != TokenKind::Dot;
        if (isSelectBind || isMatchBind) {
            top.binds.push_back(Binding{std::string{tokenText(scan_, k)},
                                        scan_.tokens[static_cast<std::size_t>(k)].lo});
        }
    }
}

}  // namespace

void walkFrames(Scan& scan) {
    scan.frames.assign(1, Frame{FrameKind::Top, -1, -1, {}, {}, 0});
    Walker{scan}.run(scan.before);
}

}  // namespace geas::lsp
