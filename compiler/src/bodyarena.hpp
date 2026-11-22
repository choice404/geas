// The arenas every body level node lives in: expressions, statements,
// surface types, patterns, and blocks, each named by its typed id. The
// syntax tree holds one beside its declarations, a lowered course holds one
// of its own, and the contract IR takes the tree's over whole once the
// checker is done with it, so every id the checker handed out keeps its
// meaning. A node is added through the add helpers, which hand back the id
// of the new slot
#pragma once

#include <vector>

#include "astnode.hpp"

namespace geas {

struct BodyArena {
    std::vector<Expr> exprs;
    std::vector<Stmt> stmts;
    std::vector<Type> types;
    std::vector<Pattern> patterns;
    std::vector<Block> blocks;

    ExprId addExpr(Expr expr);
    StmtId addStmt(Stmt stmt);
    TypeId addType(Type type);
    PatternId addPattern(Pattern pattern);
    BlockId addBlock(Block block);

    const Expr& expr(ExprId id) const;
    const Stmt& stmt(StmtId id) const;
    const Type& type(TypeId id) const;
    const Pattern& pattern(PatternId id) const;
    const Block& block(BlockId id) const;
};

}  // namespace geas
