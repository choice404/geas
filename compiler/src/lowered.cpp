// The lowered body arena's add helpers, see lowered.hpp
#include "lowered.hpp"

#include <utility>

namespace geas {

namespace {

template <typename Id, typename Node>
Id append(std::vector<Node>& nodes, Node node) {
    nodes.push_back(std::move(node));
    return Id{static_cast<std::int32_t>(nodes.size() - 1)};
}

}  // namespace

LExprId LoweredArena::add(LExpr expr) {
    return append<LExprId>(exprs, std::move(expr));
}

LStmtId LoweredArena::add(LStmt stmt) {
    return append<LStmtId>(stmts, std::move(stmt));
}

LBlockId LoweredArena::add(LBlock block) {
    return append<LBlockId>(blocks, std::move(block));
}

LPlaceId LoweredArena::add(LPlace place) {
    return append<LPlaceId>(places, std::move(place));
}

LocalId LoweredArena::add(LLocal local) {
    return append<LocalId>(locals, std::move(local));
}

}  // namespace geas
