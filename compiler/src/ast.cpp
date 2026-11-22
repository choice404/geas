// The arena helpers of the syntax tree and the body arenas, see ast.hpp and
// bodyarena.hpp
#include "ast.hpp"

#include <utility>

namespace geas {

namespace {

// Pushes a node and returns its slot as a typed id
template <typename Id, typename Node>
Id pushNode(std::vector<Node>& arena, Node node) {
    const auto index = static_cast<std::int32_t>(arena.size());
    arena.push_back(std::move(node));
    return Id{index};
}

template <typename Node, typename Id>
const Node& nodeAt(const std::vector<Node>& arena, Id id) {
    return arena[static_cast<std::size_t>(id.index)];
}

}  // namespace

ExprId BodyArena::addExpr(Expr node) {
    return pushNode<ExprId>(exprs, std::move(node));
}

StmtId BodyArena::addStmt(Stmt node) {
    return pushNode<StmtId>(stmts, std::move(node));
}

TypeId BodyArena::addType(Type node) {
    return pushNode<TypeId>(types, std::move(node));
}

PatternId BodyArena::addPattern(Pattern node) {
    return pushNode<PatternId>(patterns, std::move(node));
}

BlockId BodyArena::addBlock(Block node) {
    return pushNode<BlockId>(blocks, std::move(node));
}

ReqId Ast::addReq(ReqNode node) {
    return pushNode<ReqId>(reqs, std::move(node));
}

const Expr& BodyArena::expr(ExprId id) const {
    return nodeAt(exprs, id);
}

const Stmt& BodyArena::stmt(StmtId id) const {
    return nodeAt(stmts, id);
}

const Type& BodyArena::type(TypeId id) const {
    return nodeAt(types, id);
}

const Pattern& BodyArena::pattern(PatternId id) const {
    return nodeAt(patterns, id);
}

const Block& BodyArena::block(BlockId id) const {
    return nodeAt(blocks, id);
}

const ReqNode& Ast::req(ReqId id) const {
    return nodeAt(reqs, id);
}

}  // namespace geas
