// Lowering statements and blocks. A block opens a scope, so a binding lives
// exactly as long as the block that makes it. A let deep copies a composite
// initializer so the binding owns memory no other binding aliases, and is
// declared after its value lowers, so the value still reads the name it
// shadows. return lowers its value against the body's return type
#include "emittext.hpp"
#include "lowerbody.hpp"
#include "overloaded.hpp"

namespace geas {

LBlockId BodyLowering::lowerBlock(BlockId id) {
    LBlock block;
    pushScope();
    lowerStmts(arena().block(id).stmts, block.stmts);
    popScope();
    return out().add(std::move(block));
}

void BodyLowering::lowerStmts(const std::vector<StmtId>& stmts, std::vector<LStmtId>& into) {
    for (const StmtId stmt : stmts) {
        into.push_back(lowerStmt(stmt));
    }
}

LStmtId BodyLowering::lowerStmt(StmtId id) {
    return std::visit(
        Overloaded{
            [&](const LetStmt& s) { return lowerLet(s); },
            [&](const AssignStmt& s) { return lowerAssign(s); },
            [&](const ReturnStmt& s) { return lowerReturn(s); },
            [&](const IfStmt& s) { return lowerIf(s); },
            [&](const WhileStmt& s) { return lowerWhile(s); },
            [&](const ForStmt& s) { return lowerFor(s); },
            [&](const BreakStmt&) { return out().add(LStmt{LBreak{}}); },
            [&](const ContinueStmt&) { return out().add(LStmt{LContinue{}}); },
            [&](const ExprStmt& s) { return out().add(LStmt{LEval{lowerExpr(s.expr, TyId{})}}); },
            [&](const SleepStmt&) {
                return stmtFault(spanLo_, spanHi_, "a workflow statement in a pledge body");
            },
            [&](const TogetherStmt&) {
                return stmtFault(spanLo_, spanHi_, "a workflow statement in a pledge body");
            },
            [&](const LaneStmt&) {
                return stmtFault(spanLo_, spanHi_, "a workflow statement in a pledge body");
            },
        },
        arena().stmt(id));
}

LStmtId BodyLowering::stmtFault(std::int64_t lo, std::int64_t hi, std::string_view what) {
    return out().add(LStmt{unsupportedFault(lo, hi, what)});
}

LStmtId BodyLowering::lowerLet(const LetStmt& let) {
    TyId annotation;
    if (let.type) {
        annotation = ir_.annotation(*let.type);
    }
    const LExprId value = copyOut(lowerExpr(let.value, annotation));
    const TyId type = annotation.isSet() ? annotation : typeOf(value);
    const LocalId local = declare(let.name, LLocalKind::Let, type);
    return out().add(LStmt{LLet{local, value}});
}

LStmtId BodyLowering::lowerReturn(const ReturnStmt& ret) {
    if (!ret.value) {
        return out().add(LStmt{LReturn{}});
    }
    return out().add(LStmt{LReturn{lowerExpr(*ret.value, returnType_)}});
}

LStmtId BodyLowering::lowerIf(const IfStmt& branch) {
    const LExprId condition = lowerExpr(branch.condition, types().scalar(TyKind::Bool));
    const LBlockId thenBlock = lowerBlock(branch.thenBlock);
    std::optional<LBlockId> elseBlock;
    if (branch.elseBlock) {
        elseBlock = lowerBlock(*branch.elseBlock);
    }
    return out().add(LStmt{LIf{condition, thenBlock, elseBlock}});
}

// The condition runs again at the top of every pass
LStmtId BodyLowering::lowerWhile(const WhileStmt& loop) {
    const LExprId condition = lowerExpr(loop.condition, types().scalar(TyKind::Bool));
    const LBlockId body = lowerBlock(loop.body);
    return out().add(LStmt{LWhile{condition, body}});
}

// for over a List binds each element, over a Map each key, the loop
// variable in a scope of its own around the body
LStmtId BodyLowering::lowerFor(const ForStmt& loop) {
    const LExprId iterable = lowerExpr(loop.iterable, TyId{});
    const TyNode node = nodeOf(typeOf(iterable));
    if (node.kind != TyKind::Map && node.kind != TyKind::List) {
        LFault refused = unsupportedFault(spanLo_, spanHi_, "for over this type in a pledge body");
        refused.operands.push_back(iterable);
        return out().add(LStmt{std::move(refused)});
    }
    pushScope();
    const LocalId variable = declare(loop.variable, LLocalKind::Loop, node.args[0]);
    const LBlockId body = lowerBlock(loop.body);
    popScope();
    return out().add(LStmt{LFor{node.kind == TyKind::Map, iterable, variable, body}});
}

}  // namespace geas
