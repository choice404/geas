// The atom stream, see fmtatom.hpp. The merge walks the tokens and the
// comments side by side, both already in source order. The role pass then
// walks the tokens once with a stack of open brackets, the open type
// argument lists, and the start of the statement it is in, which is all a
// token's spacing ever needs to know about its surroundings
#include "fmtatom.hpp"

#include <array>
#include <cstddef>
#include <optional>

namespace geas {

namespace {

constexpr int continuationByteMask = 0xC0;
constexpr int continuationByteTag = 0x80;

// The five names that take type arguments, the only ones a "<" opens after
constexpr std::array<std::string_view, 5> genericNames{"List", "Map", "Option", "Result", "Tuple"};

// Line breaks in text[lo, hi)
int countBreaks(std::string_view text, std::int64_t lo, std::int64_t hi) {
    int breaks = 0;
    for (std::int64_t i = lo; i < hi; ++i) {
        if (text[static_cast<std::size_t>(i)] == '\n') {
            ++breaks;
        }
    }
    return breaks;
}

// The scalar column of a byte offset, counted from the line start
std::int64_t columnOf(std::string_view text, std::int64_t offset) {
    std::int64_t column = 0;
    for (std::int64_t i = offset - 1; i >= 0; --i) {
        const int byte = static_cast<unsigned char>(text[static_cast<std::size_t>(i)]);
        if (byte == '\n') {
            break;
        }
        if ((byte & continuationByteMask) != continuationByteTag) {
            ++column;
        }
    }
    return column;
}

Atom makeAtom(AtomKind kind, TokenKind token, std::int64_t lo, std::int64_t hi, bool isNewline) {
    return Atom{kind, token, lo, hi, 0, 0, isNewline, false, Role::Plain, BracketKind::None,
                false};
}

// Tokens and comments merged by offset, the end of input token dropped
std::vector<Atom> mergeAtoms(const LexResult& lexed) {
    std::vector<Atom> atoms;
    std::size_t c = 0;
    for (const Token& token : lexed.tokens) {
        while (c < lexed.comments.size() && lexed.comments[c].lo < token.lo) {
            const CommentSpan& comment = lexed.comments[c++];
            const AtomKind kind = comment.isBlock ? AtomKind::BlockComment : AtomKind::LineComment;
            atoms.push_back(makeAtom(kind, TokenKind::Eof, comment.lo, comment.hi, false));
        }
        if (token.kind != TokenKind::Eof) {
            atoms.push_back(makeAtom(AtomKind::Token, token.kind, token.lo, token.hi,
                                     token.hasNewlineBefore));
        }
    }
    return atoms;
}

// The walk state of the role pass
struct RoleWalk {
    const AtomStream& stream;
    std::vector<Atom>& atoms;
    std::vector<BracketKind> open;
    std::vector<std::size_t> generics;
    std::optional<std::size_t> previous;
    std::optional<std::size_t> beforePrevious;
    TokenKind statementHead = TokenKind::Eof;
    bool hasAssign = false;
};

BracketKind innermost(const RoleWalk& walk) {
    return walk.open.empty() ? BracketKind::None : walk.open.back();
}

// What the innermost brace holds, the parentheses and brackets skipped
BracketKind innermostBrace(const RoleWalk& walk) {
    for (auto it = walk.open.rbegin(); it != walk.open.rend(); ++it) {
        if (*it != BracketKind::Paren && *it != BracketKind::Bracket) {
            return *it;
        }
    }
    return BracketKind::None;
}

bool isGrouped(BracketKind kind) {
    return kind == BracketKind::Paren || kind == BracketKind::Bracket ||
           kind == BracketKind::Fields;
}

std::optional<std::size_t> nextToken(const RoleWalk& walk, std::size_t from) {
    for (std::size_t i = from + 1; i < walk.atoms.size(); ++i) {
        if (walk.atoms[i].kind == AtomKind::Token) {
            return i;
        }
    }
    return std::nullopt;
}

TokenKind kindAt(const RoleWalk& walk, std::optional<std::size_t> index) {
    return index ? walk.atoms[*index].token : TokenKind::Eof;
}

bool isGenericName(const RoleWalk& walk, std::optional<std::size_t> index) {
    if (kindAt(walk, index) != TokenKind::Ident) {
        return false;
    }
    const std::string_view name = atomText(walk.stream, walk.atoms[*index]);
    for (const std::string_view generic : genericNames) {
        if (generic == name) {
            return true;
        }
    }
    return false;
}

// A brace after a name opens fields when the name follows record or schema,
// or when the brace reads as a record literal: empty, or a name and a colon
bool opensFields(const RoleWalk& walk, std::size_t at) {
    if (kindAt(walk, walk.previous) != TokenKind::Ident) {
        return false;
    }
    const TokenKind head = kindAt(walk, walk.beforePrevious);
    if (head == TokenKind::KwRecord || head == TokenKind::KwSchema) {
        return true;
    }
    if (head == TokenKind::KwContract || head == TokenKind::KwSubcontract ||
        head == TokenKind::KwClause) {
        return false;
    }
    const std::optional<std::size_t> first = nextToken(walk, at);
    if (kindAt(walk, first) == TokenKind::RBrace) {
        return true;
    }
    return first && kindAt(walk, first) == TokenKind::Ident &&
           kindAt(walk, nextToken(walk, *first)) == TokenKind::Colon;
}

// A declaration whose terms may stack under its signature, so its body
// brace can sit on a line that carries the signature on
bool isDeclarationHead(TokenKind head) {
    switch (head) {
        case TokenKind::KwContract:
        case TokenKind::KwSubcontract:
        case TokenKind::KwProvisional:
        case TokenKind::KwInternal:
        case TokenKind::KwPledge:
        case TokenKind::KwClause:
        case TokenKind::KwRemedy:
        case TokenKind::KwSignal:
            return true;
        default:
            return false;
    }
}

BracketKind braceKind(const RoleWalk& walk, std::size_t at) {
    if (opensFields(walk, at)) {
        return BracketKind::Fields;
    }
    switch (walk.statementHead) {
        case TokenKind::KwContract:
        case TokenKind::KwSubcontract:
        case TokenKind::KwProvisional:
        case TokenKind::KwInternal:
            return BracketKind::Members;
        case TokenKind::KwRequirements:
            return BracketKind::Requirements;
        default:
            return BracketKind::Statements;
    }
}

// Whether a token opens a statement: the first token, the first after a
// block's "{", or the first on a line that does not carry the line above on
bool startsStatement(const RoleWalk& walk, const Atom& atom) {
    if (!walk.previous) {
        return true;
    }
    const Atom& previous = walk.atoms[*walk.previous];
    if (previous.token == TokenKind::LBrace) {
        return previous.bracket != BracketKind::Fields;
    }
    if (!atom.hasNewlineBefore || isGrouped(innermost(walk)) || isCloser(atom.token)) {
        return false;
    }
    if (atom.token == TokenKind::KwElse || startsContinuation(atom.token)) {
        return false;
    }
    return !continuesLine(previous, innermost(walk));
}

Role minusRole(const RoleWalk& walk, const Atom& atom) {
    const bool isLineStart = atom.hasNewlineBefore && !isGrouped(innermost(walk));
    if (isLineStart || !walk.previous || !endsValue(walk.atoms[*walk.previous])) {
        return Role::UnaryMinus;
    }
    return Role::Plain;
}

// A "[" after an operand opens attributes at the member or top level of a
// declaration, before any "=", and indexes everywhere else
Role bracketRole(const RoleWalk& walk) {
    if (!walk.previous || !endsValue(walk.atoms[*walk.previous])) {
        return Role::Plain;
    }
    const BracketKind brace = innermostBrace(walk);
    const bool isDeclarationLevel = brace == BracketKind::None || brace == BracketKind::Members;
    const bool isOutsideGroups = innermost(walk) == brace;
    if (isDeclarationLevel && isOutsideGroups && !walk.hasAssign) {
        return Role::AttributeOpen;
    }
    return Role::IndexOpen;
}

Role roleOf(RoleWalk& walk, const Atom& atom) {
    if (kindAt(walk, walk.previous) == TokenKind::Dot) {
        return Role::Member;
    }
    switch (atom.token) {
        case TokenKind::Lt:
            return isGenericName(walk, walk.previous) ? Role::GenericOpen : Role::Plain;
        case TokenKind::Gt:
            return !walk.generics.empty() && walk.generics.back() == walk.open.size()
                       ? Role::GenericClose
                       : Role::Plain;
        case TokenKind::Minus:
            return minusRole(walk, atom);
        case TokenKind::LBracket:
            return bracketRole(walk);
        default:
            return Role::Plain;
    }
}

// Pushes or pops the bracket a token opens or closes, and the type
// argument list a generic "<" or ">" opens or closes
void trackBrackets(RoleWalk& walk, Atom& atom, std::size_t at) {
    if (atom.role == Role::GenericOpen) {
        walk.generics.push_back(walk.open.size());
    } else if (atom.role == Role::GenericClose) {
        walk.generics.pop_back();
    }
    if (atom.token == TokenKind::LParen) {
        atom.bracket = BracketKind::Paren;
    } else if (atom.token == TokenKind::LBracket) {
        atom.bracket = BracketKind::Bracket;
    } else if (atom.token == TokenKind::LBrace) {
        atom.bracket = braceKind(walk, at);
        atom.isAnchored = isDeclarationHead(walk.statementHead);
    } else if (isCloser(atom.token) && !walk.open.empty()) {
        atom.bracket = walk.open.back();
        walk.open.pop_back();
        while (!walk.generics.empty() && walk.generics.back() > walk.open.size()) {
            walk.generics.pop_back();
        }
        return;
    }
    if (isOpener(atom.token)) {
        walk.open.push_back(atom.bracket);
    }
}

void assignRoles(RoleWalk& walk) {
    for (std::size_t i = 0; i < walk.atoms.size(); ++i) {
        Atom& atom = walk.atoms[i];
        if (atom.kind != AtomKind::Token) {
            continue;
        }
        if (startsStatement(walk, atom)) {
            walk.statementHead = atom.token;
            walk.hasAssign = false;
        }
        atom.role = roleOf(walk, atom);
        if (atom.token == TokenKind::Assign) {
            walk.hasAssign = true;
        }
        trackBrackets(walk, atom, i);
        walk.beforePrevious = walk.previous;
        walk.previous = i;
    }
}

}  // namespace

AtomStream buildAtoms(std::string_view text, const LexResult& lexed) {
    AtomStream stream{text, mergeAtoms(lexed)};
    std::int64_t previousHi = 0;
    for (Atom& atom : stream.atoms) {
        atom.breaksBefore = countBreaks(text, previousHi, atom.lo);
        atom.sourceColumn = columnOf(text, atom.lo);
        previousHi = atom.hi;
    }
    RoleWalk walk{stream, stream.atoms, {}, {}, std::nullopt, std::nullopt};
    assignRoles(walk);
    return stream;
}

std::string_view atomText(const AtomStream& stream, const Atom& atom) {
    return stream.text.substr(static_cast<std::size_t>(atom.lo),
                              static_cast<std::size_t>(atom.hi - atom.lo));
}

bool isOpener(TokenKind kind) {
    return kind == TokenKind::LParen || kind == TokenKind::LBracket || kind == TokenKind::LBrace;
}

bool isCloser(TokenKind kind) {
    return kind == TokenKind::RParen || kind == TokenKind::RBracket || kind == TokenKind::RBrace;
}

bool endsValue(const Atom& atom) {
    if (atom.kind != AtomKind::Token) {
        return false;
    }
    if (atom.role == Role::Member || atom.role == Role::GenericClose) {
        return true;
    }
    switch (atom.token) {
        case TokenKind::Ident:
        case TokenKind::Int:
        case TokenKind::Size:
        case TokenKind::Float:
        case TokenKind::Duration:
        case TokenKind::String:
        case TokenKind::Char:
        case TokenKind::KwTrue:
        case TokenKind::KwFalse:
        case TokenKind::RParen:
        case TokenKind::RBracket:
        case TokenKind::RBrace:
        case TokenKind::Question:
        case TokenKind::Underscore:
            return true;
        default:
            return false;
    }
}

bool continuesLine(const Atom& atom, BracketKind inner) {
    if (atom.role != Role::Plain) {
        return false;
    }
    switch (atom.token) {
        case TokenKind::Plus:
        case TokenKind::Minus:
        case TokenKind::Star:
        case TokenKind::Slash:
        case TokenKind::Percent:
        case TokenKind::Eq:
        case TokenKind::Ne:
        case TokenKind::Lt:
        case TokenKind::Le:
        case TokenKind::Gt:
        case TokenKind::Ge:
        case TokenKind::AndAnd:
        case TokenKind::OrOr:
        case TokenKind::Assign:
        case TokenKind::Arrow:
        case TokenKind::Dot:
        case TokenKind::Colon:
        case TokenKind::KwIs:
        case TokenKind::KwEither:
            return true;
        case TokenKind::Comma:
            return !isGrouped(inner);
        default:
            return false;
    }
}

bool startsContinuation(TokenKind kind) {
    return kind == TokenKind::KwWithin || kind == TokenKind::KwAfter ||
           kind == TokenKind::KwRetry || kind == TokenKind::KwOr;
}

}  // namespace geas
