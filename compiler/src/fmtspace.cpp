// The space between two atoms on one line. Most pairs take one space; the
// pairs below take none: inside parentheses and brackets, before a comma, a
// colon, a "?", or a ".", around type arguments, after a unary operator
// unless a second "-" follows, an empty "{}", and a "(" or index "[" that
// follows what it applies to, mut(x) among them
#include "fmtlayout.hpp"

namespace geas {

namespace {

// Whether a "(" after this token calls it, or opens a pledge type's list
bool isCallee(const Atom& atom) {
    if (atom.role == Role::Member || atom.role == Role::GenericClose) {
        return true;
    }
    switch (atom.token) {
        case TokenKind::Ident:
        case TokenKind::RParen:
        case TokenKind::RBracket:
        case TokenKind::Question:
        case TokenKind::KwPledge:
        case TokenKind::KwMut:
            return true;
        default:
            return false;
    }
}

bool isTight(TokenKind kind) {
    return kind == TokenKind::Comma || kind == TokenKind::Question || kind == TokenKind::Dot ||
           kind == TokenKind::Colon;
}

int tokenSpace(const Atom& left, const Atom& right) {
    const TokenKind l = left.token;
    const TokenKind r = right.token;
    if (l == TokenKind::LParen || l == TokenKind::LBracket) {
        return 0;
    }
    if (r == TokenKind::RParen || r == TokenKind::RBracket || isTight(r) || l == TokenKind::Dot) {
        return 0;
    }
    if (l == TokenKind::LBrace && r == TokenKind::RBrace) {
        return 0;
    }
    if (left.role == Role::GenericOpen || right.role == Role::GenericOpen ||
        right.role == Role::GenericClose) {
        return 0;
    }
    if (left.role == Role::UnaryMinus && r == TokenKind::Minus) {
        return 1;
    }
    if (left.role == Role::UnaryMinus || l == TokenKind::Bang) {
        return 0;
    }
    if (r == TokenKind::LParen) {
        return isCallee(left) ? 0 : 1;
    }
    if (r == TokenKind::LBracket) {
        return right.role == Role::IndexOpen ? 0 : 1;
    }
    return 1;
}

}  // namespace

int spaceBetween(const Atom& left, const Atom& right) {
    const bool isAfterOpen = left.token == TokenKind::LParen || left.token == TokenKind::LBracket;
    const bool isBeforeClose =
        right.token == TokenKind::RParen || right.token == TokenKind::RBracket;
    if (isAfterOpen || isBeforeClose) {
        return 0;
    }
    if (left.kind != AtomKind::Token || right.kind != AtomKind::Token) {
        return 1;
    }
    return tokenSpace(left, right);
}

}  // namespace geas
