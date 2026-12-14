// The patched texts completion types a buffer through, see lsppatch.hpp
#include "lsppatch.hpp"

namespace geas::lsp {

namespace {

bool isLiteral(TokenKind kind) {
    return kind == TokenKind::Int || kind == TokenKind::Size || kind == TokenKind::Float ||
           kind == TokenKind::Duration || kind == TokenKind::String ||
           kind == TokenKind::Char || kind == TokenKind::KwTrue || kind == TokenKind::KwFalse;
}

bool isName(TokenKind kind) {
    return kind == TokenKind::Ident || isKeyword(kind);
}

// The token opening the bracket a closer at index closes, walking back
int openerOf(const Scan& scan, int close) {
    const TokenKind closer = tokenKind(scan, close);
    const TokenKind opener = closer == TokenKind::RParen     ? TokenKind::LParen
                             : closer == TokenKind::RBracket ? TokenKind::LBracket
                                                             : TokenKind::Lt;
    int depth = 0;
    for (int k = close; k >= 0; --k) {
        depth += tokenKind(scan, k) == closer ? 1 : tokenKind(scan, k) == opener ? -1 : 0;
        if (depth == 0) {
            return k;
        }
    }
    return -1;
}

// Whether a token can stand right before a call's or an index's opener
bool isCallable(TokenKind kind) {
    return kind == TokenKind::Ident || kind == TokenKind::RParen ||
           kind == TokenKind::RBracket || kind == TokenKind::Gt || kind == TokenKind::Question;
}

std::string closerOf(FrameKind kind) {
    switch (kind) {
        case FrameKind::Paren: return ")";
        case FrameKind::Bracket: return "]";
        case FrameKind::Angle: return ">";
        default: return "\n}";
    }
}

// The closers of the frames above stop, from the innermost out
std::string closers(const Scan& scan, int from, int stop) {
    std::string out;
    for (int k = from; k > stop; --k) {
        out.append(closerOf(scan.frames[static_cast<std::size_t>(k)].kind));
    }
    return out;
}

int contractFrame(const Scan& scan) {
    for (std::size_t k = 1; k < scan.frames.size(); ++k) {
        if (scan.frames[k].kind == FrameKind::Contract) {
            return static_cast<int>(k);
        }
    }
    return -1;
}

// Whether the statement before end opened a head that wants a block, an
// if, a while, a for, a match, or an else with no brace yet
bool wantsBlock(const Scan& scan, int frame, int end) {
    int depth = 0;
    bool isOpen = false;
    for (int k = scan.frames[static_cast<std::size_t>(frame)].statement; k >= 0 && k < end; ++k) {
        const TokenKind kind = tokenKind(scan, k);
        depth += kind == TokenKind::LParen || kind == TokenKind::LBracket ? 1 : 0;
        depth -= kind == TokenKind::RParen || kind == TokenKind::RBracket ? 1 : 0;
        const bool isHead = kind == TokenKind::KwIf || kind == TokenKind::KwWhile ||
                            kind == TokenKind::KwFor || kind == TokenKind::KwMatch ||
                            kind == TokenKind::KwElse;
        isOpen = depth == 0 && isHead ? true : isOpen;
    }
    return isOpen;
}

// The last clean text from the end of the member the cursor sits in
std::optional<std::string> carriedOn(const Scan& scan, const std::string* good) {
    const auto key = memberAt(scan);
    if (good == nullptr || !key) {
        return std::nullopt;
    }
    const auto end = memberEndIn(*good, *key);
    if (!end) {
        return std::nullopt;
    }
    return "\n" + good->substr(static_cast<std::size_t>(*end));
}

// A head and the two ways to end it: closing every frame from one out, or
// closing them down to the contract and carrying the clean text on
void pushEndings(std::vector<Patch>& patches, const Patch& head, const Scan& scan, int from,
                 const std::string* good) {
    const int contract = contractFrame(scan);
    const auto rest = carriedOn(scan, good);
    if (rest && contract >= 0 && contract <= from) {
        Patch spliced = head;
        spliced.text.append(closers(scan, from, contract)).append(*rest);
        patches.push_back(std::move(spliced));
    }
    Patch closed = head;
    closed.text.append(closers(scan, from, 0)).push_back('\n');
    patches.push_back(std::move(closed));
}

}  // namespace

int baseStart(const Scan& scan) {
    int at = scan.before - 1;
    while (at >= 0) {
        const TokenKind kind = tokenKind(scan, at);
        if (kind == TokenKind::RParen || kind == TokenKind::RBracket) {
            const int open = openerOf(scan, at);
            if (open < 0 || !isCallable(tokenKind(scan, open - 1))) {
                return open;
            }
            at = open - 1;
        } else if (kind == TokenKind::Question) {
            at -= 1;
        } else if (kind == TokenKind::Gt) {
            const int open = openerOf(scan, at);
            return open > 0 && tokenKind(scan, open - 1) == TokenKind::Ident ? open - 1 : -1;
        } else if (isName(kind) || isLiteral(kind)) {
            if (tokenKind(scan, at - 1) != TokenKind::Dot) {
                return at;
            }
            at -= 2;
        } else {
            return -1;
        }
    }
    return -1;
}

std::vector<Patch> basePatches(const Scan& scan, int base, const std::string* good) {
    std::vector<Patch> patches;
    if (base < 0 || scan.before < 1) {
        return patches;
    }
    const std::int64_t lo = scan.tokens[static_cast<std::size_t>(base)].lo;
    const std::int64_t hi = scan.tokens[static_cast<std::size_t>(scan.before - 1)].hi;
    const int frame = statementFrame(scan);
    const int top = static_cast<int>(scan.frames.size()) - 1;
    Patch head{std::string{scan.text.substr(0, static_cast<std::size_t>(hi))}, lo, hi};
    head.text.append(closers(scan, top, frame));
    head.text.append(wantsBlock(scan, frame, base) ? " {\n}" : "");
    pushEndings(patches, head, scan, frame, good);
    const Frame& holder = scan.frames[static_cast<std::size_t>(frame)];
    const bool isBody = holder.kind == FrameKind::Callable || holder.kind == FrameKind::Block ||
                        holder.kind == FrameKind::Course;
    if (!isBody || holder.statement < 0 || holder.statement > base) {
        return patches;
    }
    const std::int64_t cut = scan.tokens[static_cast<std::size_t>(holder.statement)].lo;
    Patch alone{std::string{scan.text.substr(0, static_cast<std::size_t>(cut))}, cut,
                cut + (hi - lo)};
    alone.text.append(scan.text.substr(static_cast<std::size_t>(lo),
                                       static_cast<std::size_t>(hi - lo)));
    pushEndings(patches, alone, scan, frame, good);
    return patches;
}

std::vector<Patch> scopePatches(const Scan& scan, bool isStart, const std::string* good) {
    std::vector<Patch> patches;
    const int frame = statementFrame(scan);
    const int statement = scan.frames[static_cast<std::size_t>(frame)].statement;
    const bool isCutAtWord = isStart || statement < 0 ||
                             scan.tokens[static_cast<std::size_t>(statement)].lo > scan.wordLo;
    const std::int64_t cut =
        isCutAtWord ? scan.wordLo : scan.tokens[static_cast<std::size_t>(statement)].lo;
    const Patch head{std::string{scan.text.substr(0, static_cast<std::size_t>(cut))}};
    pushEndings(patches, head, scan, frame, good);
    return patches;
}

}  // namespace geas::lsp
