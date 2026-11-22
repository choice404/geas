// Spelling statements and blocks. A let gives its local a C variable of its
// own, never its initializer's, so an assignment to it leaves the
// initializer alone; while and for land on real C loops so break and
// continue map one to one; and return writes the value through the out
// parameter and reports GEAS_OK, the one exit convention every thunk shares
#include <utility>

#include "emitc.hpp"
#include "emittext.hpp"
#include "overloaded.hpp"

namespace geas {

void CEmitter::genBlock(LBlockId id) {
    for (const LStmtId stmt : lowered().block(id).stmts) {
        genStmt(stmt);
    }
}

void CEmitter::genStmt(LStmtId id) {
    std::visit(Overloaded{
                   [&](const LLet& s) { genLet(s); },
                   [&](const LAssign& s) { genAssign(s); },
                   [&](const LMapSet& s) { genMapSet(s); },
                   [&](const LReturn& s) { genReturn(s); },
                   [&](const LIf& s) { genIf(s); },
                   [&](const LWhile& s) { genWhile(s); },
                   [&](const LFor& s) { genFor(s); },
                   [&](const LBreak&) { line("break;"); },
                   [&](const LContinue&) { line("continue;"); },
                   [&](const LEval& s) { genExpr(s.value); },
                   [&](const LFault& s) { genFault(s); },
               },
               lowered().stmt(id));
}

void CEmitter::genLet(const LLet& let) {
    const CValue value = genExpr(let.value);
    std::string variable = freshName();
    line(joined("GeasValue ", variable, " = ", value.name, ";"));
    bindLocal(let.local, std::move(variable));
}

void CEmitter::genReturn(const LReturn& ret) {
    if (!ret.value) {
        line("out->ty = GEAS_TY_UNIT;");
        line("return GEAS_OK;");
        return;
    }
    const CValue value = genExpr(*ret.value);
    line(joined("*out = ", value.name, ";"));
    line("return GEAS_OK;");
}

void CEmitter::genIf(const LIf& branch) {
    const CValue condition = genExpr(branch.condition);
    line(joined("if (", condition.name, ".as.b) {"));
    ++indent_;
    genBlock(branch.thenBlock);
    --indent_;
    if (branch.elseBlock) {
        line("} else {");
        ++indent_;
        genBlock(*branch.elseBlock);
        --indent_;
    }
    line("}");
}

// An unconditional C loop with the condition evaluated at the top of every
// pass, since the condition may take several statements to compute
void CEmitter::genWhile(const LWhile& loop) {
    line("for (;;) {");
    ++indent_;
    const CValue condition = genExpr(loop.condition);
    line(joined("if (!", condition.name, ".as.b) break;"));
    genBlock(loop.body);
    --indent_;
    line("}");
}

// A List is a counted loop over the element array. A Map steps its flat
// [k0,v0,k1,v1,...] store two slots at a time, the entry count snapshotted
// before the loop so a key the body inserts does not join the current pass
void CEmitter::genFor(const LFor& loop) {
    const CValue iterable = genExpr(loop.iterable);
    if (loop.isMap) {
        const std::string length = freshName();
        line(joined("uint64_t ", length, " = ", iterable.name, ".as.list.len;"));
        const std::string index = freshName();
        line(joined("for (uint64_t ", index, " = 0; ", index, " < ", length, "; ", index,
                    " += 2) {"));
        genForBody(loop, iterable.name, index);
        return;
    }
    const std::string index = freshName();
    line(joined("for (uint64_t ", index, " = 0; ", index, " < ", iterable.name, ".as.list.len; ",
                index, "++) {"));
    genForBody(loop, iterable.name, index);
}

// The loop variable is a struct copy of the slot the index names
void CEmitter::genForBody(const LFor& loop, std::string_view iterable, std::string_view index) {
    ++indent_;
    std::string variable = freshName();
    line(joined("GeasValue ", variable, " = ((const GeasValue*)", iterable, ".as.list.data)[",
                index, "];"));
    bindLocal(loop.variable, std::move(variable));
    genBlock(loop.body);
    --indent_;
    line("}");
}

}  // namespace geas
