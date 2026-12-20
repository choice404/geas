// The lanes of a together. branch is a word of its own only at the head of
// a statement directly inside a together, where branch Block opens a lane
// and let [mut] NAME = branch Block opens one that binds its value.
// Anywhere else branch is a plain name, and branch Block at the head of
// any other statement is a fault that names the word
#include "parser.hpp"

#include <utility>

#include "vocabulary.hpp"

namespace geas {

// The kind of the token offset places after the current one, nothing past
// the end of the stream
std::optional<TokenKind> Parser::kindAhead(std::size_t offset) const {
    if (pos_ + offset >= tokens_.size()) {
        return std::nullopt;
    }
    return tokens_[pos_ + offset].kind;
}

// branch {
bool Parser::atLane() const {
    return atIdentText(word::branch) && nextIs(TokenKind::LBrace);
}

// let [mut] NAME = branch {
bool Parser::atBoundLane() const {
    if (!at(TokenKind::KwLet)) {
        return false;
    }
    const std::size_t name = kindAhead(1) == TokenKind::KwMut ? 2 : 1;
    if (kindAhead(name) != TokenKind::Ident || kindAhead(name + 1) != TokenKind::Assign ||
        kindAhead(name + 3) != TokenKind::LBrace) {
        return false;
    }
    const Token& word = tokens_[pos_ + name + 2];
    return word.kind == TokenKind::Ident && tokenText(word) == word::branch;
}

// A statement directly inside a together: a lane, a bound lane, or any
// statement the checker then holds to the together's rules
StmtId Parser::parseTogetherStmt() {
    if (atLane()) {
        return parseLane(std::nullopt, false);
    }
    if (atBoundLane()) {
        return parseBoundLane();
    }
    return parseStmt();
}

// branch Block, the current token the branch word
StmtId Parser::parseLane(std::optional<std::string> name, bool isMutable) {
    const std::int64_t lo = current().lo;
    const std::int64_t hi = current().hi;
    bump();
    const BlockId body = parseBlock();
    return ast_.addStmt(LaneStmt{std::move(name), isMutable, body, lo, hi});
}

// let [mut] NAME = branch Block
StmtId Parser::parseBoundLane() {
    bump();
    const bool isMutable = eat(TokenKind::KwMut);
    std::string name = ident();
    expect(TokenKind::Assign, "'=' in the let binding");
    return parseLane(std::move(name), isMutable);
}

// branch Block where no together holds it directly, read as a lane so the
// rest of the block parses
StmtId Parser::parseStrayLane() {
    error("'branch' opens a lane only as a statement directly inside a together");
    return parseLane(std::nullopt, false);
}

}  // namespace geas
