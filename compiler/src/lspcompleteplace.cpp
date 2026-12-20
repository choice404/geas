// The place a completion's cursor sits in and the keywords each place
// offers, read off the frames of a scan, see lspcomplete.hpp
#include <algorithm>
#include <array>

#include "lspcomplete.hpp"
#include "vocabulary.hpp"

namespace geas::lsp {

namespace {

bool isDeclarationFrame(FrameKind kind) {
    return kind == FrameKind::Top || kind == FrameKind::Contract ||
           kind == FrameKind::Subcontract || kind == FrameKind::Provisional;
}

bool isOpenEnded(TokenKind kind) {
    constexpr auto open = std::to_array<TokenKind>({
        TokenKind::Plus, TokenKind::Minus, TokenKind::Star, TokenKind::Slash,
        TokenKind::Percent, TokenKind::Eq, TokenKind::Ne, TokenKind::Le, TokenKind::Ge,
        TokenKind::AndAnd, TokenKind::OrOr, TokenKind::Bang, TokenKind::Assign,
        TokenKind::Arrow, TokenKind::Comma, TokenKind::Dot, TokenKind::Colon,
    });
    return std::ranges::find(open, kind) != open.end();
}

// Whether the word starts a statement of the frame holding statements
bool isStatementStart(const Scan& scan, int frame) {
    if (frame != static_cast<int>(scan.frames.size()) - 1 || scan.before < 0) {
        return frame == static_cast<int>(scan.frames.size()) - 1;
    }
    const Frame& holder = scan.frames[static_cast<std::size_t>(frame)];
    if (scan.before == holder.open) {
        return true;
    }
    const Token& last = scan.tokens[static_cast<std::size_t>(scan.before)];
    const std::string_view between = scan.text.substr(
        static_cast<std::size_t>(last.hi), static_cast<std::size_t>(scan.wordLo - last.hi));
    return between.find('\n') != std::string_view::npos && !isOpenEnded(last.kind);
}

// Whether a token of the current statement before the cursor is an '='
bool hasAssign(const Scan& scan, int from) {
    for (int k = std::max(from, 0); k <= scan.before; ++k) {
        if (tokenKind(scan, k) == TokenKind::Assign) {
            return true;
        }
    }
    return false;
}

// A colon before the cursor: a type follows it in a declaration, a value
// everywhere else
Place afterColon(const Scan& scan, int frame) {
    const int colon = scan.before;
    const TokenKind owner = tokenKind(scan, colon - 2);
    const Frame& top = scan.frames.back();
    const FrameKind holder = scan.frames[static_cast<std::size_t>(frame)].kind;
    if (owner == TokenKind::KwLet || owner == TokenKind::KwMut || owner == TokenKind::KwVow) {
        return Place::Type;
    }
    if (tokenText(scan, colon - 2) == word::attribute && holder == FrameKind::Top) {
        return Place::AttrType;
    }
    if (top.kind == FrameKind::Record) {
        return Place::Type;
    }
    const bool isParam = top.kind == FrameKind::Paren && isDeclarationFrame(holder) &&
                         static_cast<int>(scan.frames.size()) - 2 == frame &&
                         !hasAssign(scan, scan.frames[static_cast<std::size_t>(frame)].statement);
    return isParam ? Place::Type : Place::Expression;
}

Place declarationPlace(const Scan& scan, const Frame& holder, bool isStart) {
    switch (holder.kind) {
        case FrameKind::Top: return isStart ? Place::Top : Place::TopHeader;
        case FrameKind::Contract:
            if (isStart) {
                return Place::ContractStart;
            }
            return hasAssign(scan, holder.statement) ? Place::Expression : Place::ContractHeader;
        case FrameKind::Subcontract: return isStart ? Place::SubcontractStart
                                                    : Place::ContractHeader;
        case FrameKind::Record: return isStart ? Place::RecordBody : Place::Type;
        case FrameKind::Provisional: return isStart ? Place::RecordBody : Place::ContractHeader;
        case FrameKind::Requirements: return Place::Requirements;
        case FrameKind::Amends: return Place::Amends;
        default: return Place::Expression;
    }
}

// Whether the cursor is in a pledge type, its parameters or after its arrow
bool isPledgeType(const Scan& scan) {
    const Frame& top = scan.frames.back();
    const TokenKind last = tokenKind(scan, scan.before);
    const bool isParam = top.kind == FrameKind::Paren &&
                         tokenKind(scan, top.open - 1) == TokenKind::KwPledge &&
                         (last == TokenKind::LParen || last == TokenKind::Comma);
    if (isParam || last != TokenKind::Arrow || tokenKind(scan, scan.before - 1) != TokenKind::RParen) {
        return isParam;
    }
    int depth = 0;
    for (int k = scan.before - 1; k >= 0; --k) {
        depth += tokenKind(scan, k) == TokenKind::RParen ? 1 : 0;
        depth -= tokenKind(scan, k) == TokenKind::LParen ? 1 : 0;
        if (depth == 0) {
            return tokenKind(scan, k - 1) == TokenKind::KwPledge;
        }
    }
    return false;
}

// The place of a cursor that follows a token deciding it on its own
std::optional<Place> placeByToken(const Scan& scan, int frame, bool isStart) {
    const Frame& holder = scan.frames[static_cast<std::size_t>(frame)];
    const Frame& top = scan.frames.back();
    const TokenKind last = tokenKind(scan, scan.before);
    const int head = isStart ? -1 : statementHead(scan, holder.statement);
    if (holder.kind == FrameKind::Top && tokenKind(scan, head) == TokenKind::KwImport) {
        return Place::Import;
    }
    if (last == TokenKind::Dot) {
        return Place::Member;
    }
    if (holder.kind == FrameKind::Requirements) {
        return Place::Requirements;
    }
    if (top.kind == FrameKind::Angle || isPledgeType(scan)) {
        return Place::Type;
    }
    if (last == TokenKind::Colon) {
        return afterColon(scan, frame);
    }
    const bool isDeclaration = isDeclarationFrame(holder.kind);
    if (last == TokenKind::Arrow && isDeclaration && !hasAssign(scan, holder.statement)) {
        return Place::Type;
    }
    const bool isListStart = last == TokenKind::LBracket || last == TokenKind::Comma;
    if (top.kind == FrameKind::Bracket && isDeclaration && isListStart &&
        !hasAssign(scan, holder.statement)) {
        return Place::AttrKey;
    }
    if (holder.kind == FrameKind::Top && tokenText(scan, scan.before) == word::on) {
        return Place::AttrTarget;
    }
    const bool isParamList = top.kind == FrameKind::Paren && isDeclaration &&
                             (last == TokenKind::LParen || last == TokenKind::Comma);
    return isParamList && !hasAssign(scan, holder.statement) ? std::optional{Place::ParamName}
                                                             : std::nullopt;
}

bool isInCourse(const Scan& scan) {
    return std::ranges::any_of(scan.frames,
                               [](const Frame& frame) { return frame.kind == FrameKind::Course; });
}

Item keyword(std::string_view word) {
    return builtinItem(word, word, itemkind::keyword, Rank::Keyword);
}

void addWords(Items& items, std::initializer_list<std::string_view> words) {
    for (const std::string_view word : words) {
        items.push_back(keyword(word));
    }
}

void addBodyWords(Items& items, const Scan& scan, const Spot& spot) {
    if (spot.isStart) {
        addWords(items, {"let", "return", "if", "match", "while", "for", "break", "continue"});
    }
    addWords(items, {"true", "false", "match", "mut"});
    if (spot.isInCourse) {
        addWords(items, {"await", "select"});
    }
    if (spot.isInCourse && spot.isStart) {
        addWords(items, {"sleep", "together"});
    }
    const Frame& holder = scan.frames.back();
    if (spot.isStart && holder.kind == FrameKind::Block && holder.name == "together") {
        addWords(items, {word::branch});
    }
    if (scan.frames.back().kind == FrameKind::Select) {
        addWords(items, {"await", word::timeout, word::as});
    }
    const bool isInAmends = std::ranges::any_of(
        scan.frames, [](const Frame& frame) { return frame.kind == FrameKind::Amends; });
    if (isInAmends) {
        addWords(items, {word::prior});
    }
    if (tokenKind(scan, scan.before) == TokenKind::RBrace) {
        addWords(items, {"else"});
    }
    const bool isForName = tokenKind(scan, scan.before - 1) == TokenKind::KwFor;
    if (isForName) {
        addWords(items, {"in"});
    }
}

}  // namespace

Spot spotOf(const Scan& scan) {
    const int frame = statementFrame(scan);
    const bool isStart = isStatementStart(scan, frame);
    Spot spot{Place::Quiet, frame, isStart, isInCourse(scan)};
    if (scan.isQuiet) {
        return spot;
    }
    if (const auto place = placeByToken(scan, frame, isStart)) {
        spot.place = *place;
        return spot;
    }
    spot.place = declarationPlace(scan, scan.frames[static_cast<std::size_t>(frame)], isStart);
    return spot;
}

Items keywordItems(const Scan& scan, const Spot& spot) {
    Items items;
    switch (spot.place) {
        case Place::Top:
            addWords(items, {"import", "record", "contract", "provisional", "internal",
                             word::attribute});
            break;
        case Place::TopHeader:
            addWords(items, {"contract", "provisional", "clause", word::attribute, "is", "either",
                             "or", word::on});
            break;
        case Place::ContractStart:
            addWords(items, {"vow", "pledge", "clause", "subcontract", "requirements",
                             "incorporate", "schema", "remedy", "signal", "course", "amends",
                             "internal", "within", "after", "retry"});
            break;
        case Place::ContractHeader:
            addWords(items, {"for", "transactional", "within", "after", "retry", word::every,
                             word::backoff, word::cap, word::on});
            break;
        case Place::SubcontractStart:
            addWords(items, {"pledge", "signal", "within", "after", "retry"});
            break;
        case Place::RecordBody: addWords(items, {"clause"}); break;
        case Place::Requirements:
            addWords(items, {word::fulfill, word::partial, "break"});
            break;
        case Place::Amends:
            addWords(items, {"vow", word::rename, word::retire, word::latch, word::restart,
                             word::prior, "course", word::as, word::fulfilled, word::pending,
                             word::broken});
            break;
        case Place::AttrTarget:
            addWords(items, {"contract", "subcontract", "pledge", "signal", "remedy"});
            break;
        case Place::Expression: addBodyWords(items, scan, spot); break;
        default: break;
    }
    return items;
}

}  // namespace geas::lsp
