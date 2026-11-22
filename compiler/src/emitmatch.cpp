// Spelling the match expression. The scrutinee lands once in a temporary,
// the result rides an out temporary the arms assign, and the arms become a
// nested if else chain, first arm outermost, so tests run lazily in source
// order. A refutable arm's test program runs inside a do while zero block:
// every failing test breaks out, and only a walk that reaches the end
// raises the arm's hit flag. Test code contains no user statements, so that
// break can never capture a loop break written in an arm body; the bodies
// sit in plain if blocks where break and continue still mean the enclosing
// loop. Bindings hoist as zeroed GeasValue locals above the test so the
// body reads them in scope. A match nothing catches leaves the zeroed Unit
// result, a case a checked program cannot reach
#include "emitc.hpp"
#include "emittext.hpp"
#include "overloaded.hpp"

namespace geas {

// Gives every hoisted binding of an arm its C local, in binding order
void CEmitter::nameBinds(const LArmTest& test) {
    for (const LocalId bind : test.binds) {
        bindLocal(bind, freshName());
    }
}

// One step of a test program over the pattern values opened so far
void CEmitter::genPatternOp(const LPatternOp& op, std::vector<std::string>& values) {
    const auto valueAt = [&](std::int32_t index) -> const std::string& {
        return values[static_cast<std::size_t>(index)];
    };
    std::visit(
        Overloaded{
            [&](const LTagTest& n) {
                line(joined("if (", valueAt(n.value), ".tag != ", decimal(n.tag), ") break;"));
            },
            [&](const LUnboxRead& n) {
                std::string payload = freshName();
                line(joined("GeasValue ", payload, " = *(const GeasValue*)", valueAt(n.value),
                            ".as.box;"));
                values.push_back(std::move(payload));
            },
            [&](const LFieldRead& n) {
                std::string payload = freshName();
                line(joined("GeasValue ", payload, " = ((const GeasValue*)", valueAt(n.value),
                            ".as.list.data)[", decimal(n.index), "];"));
                values.push_back(std::move(payload));
            },
            [&](const LLiteralTest& n) {
                const CValue literal = genExpr(n.literal);
                const std::string& value = valueAt(n.value);
                if (n.mode == LEqualMode::Scalar) {
                    const std::string_view field = lookup_.unionFieldOf(n.type);
                    line(joined("if (!(", value, ".as.", field, " == ", literal.name, ".as.", field,
                                ")) break;"));
                    return;
                }
                const std::string_view helper =
                    n.mode == LEqualMode::String ? "geas_string_eq" : "geas_value_eq";
                line(joined("if (!", helper, "(&", value, ", &", literal.name, ")) break;"));
            },
            [&](const LBindValue& n) {
                line(joined(localName(n.local), " = ", valueAt(n.value), ";"));
            },
            [&](const LFault& n) { genFault(n); },
        },
        op);
}

// The hoisted bindings, the hit flag, and the test program in its do while
// zero block; the arm runs when hit is raised
void CEmitter::genArmTest(const LArmTest& test, std::string_view scrutinee, std::string_view hit) {
    line(joined("int ", hit, " = 0;"));
    line("do {");
    ++indent_;
    std::vector<std::string> values{std::string{scrutinee}};
    for (const LPatternOp& op : test.ops) {
        genPatternOp(op, values);
    }
    line(joined(hit, " = 1;"));
    --indent_;
    line("} while (0);");
}

// One arm body, its value landing in the match result
void CEmitter::genArmBody(const LArm& arm, std::string_view result) {
    genBlock(arm.block);
    if (arm.value) {
        const CValue value = genExpr(*arm.value);
        line(joined(result, " = ", value.name, ";"));
    }
}

// The arms from index on as a nested if else chain
void CEmitter::genArms(const std::vector<LArm>& arms, const CValue& scrutinee,
                       std::string_view result, std::size_t index) {
    if (index >= arms.size()) {
        return;
    }
    const LArm& arm = arms[index];
    if (arm.test.isIrrefutable) {
        if (arm.test.alias) {
            bindLocal(*arm.test.alias, scrutinee.name);
        }
        genArmBody(arm, result);
        return;
    }
    nameBinds(arm.test);
    for (const LocalId bind : arm.test.binds) {
        line(joined("GeasValue ", localName(bind), " = {0};"));
    }
    const std::string hit = freshName();
    genArmTest(arm.test, scrutinee.name, hit);
    line(joined("if (", hit, ") {"));
    ++indent_;
    genArmBody(arm, result);
    --indent_;
    if (index + 1 < arms.size()) {
        line("} else {");
        ++indent_;
        genArms(arms, scrutinee, result, index + 1);
        --indent_;
    }
    line("}");
}

// The result temporary starts zeroed, Unit
CValue CEmitter::genMatch(const LMatch& match, TyId type) {
    const CValue scrutinee = genExpr(match.scrutinee);
    std::string result = newValue();
    genArms(match.arms, scrutinee, result, 0);
    return CValue{std::move(result), type};
}

}  // namespace geas
