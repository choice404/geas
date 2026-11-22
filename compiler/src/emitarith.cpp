// Integer arithmetic and the copies in the emitted C. A checked operation
// that leaves the range of its type, a division or remainder by zero, and
// the least Int over minus one leave the body with the status an index out
// of range reports, through the same exit, so a thunk returns it and a
// course records it and stops. The checks are spelled with the overflow
// builtins and explicit tests, never left to the C compiler's flags. A
// deep copy and a copy home are both geas_value_deep_copy onto the running
// instance, the first from a value, the second from what another instance
// owns
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

// The status an arithmetic fault reports, the one a list index out of range does
constexpr std::string_view arithmeticFault = "GEAS_ERR_TYPE";

// The overflow builtin behind one of + - *, empty for any other operator
std::string_view overflowBuiltin(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "__builtin_add_overflow";
        case BinaryOp::Sub: return "__builtin_sub_overflow";
        case BinaryOp::Mul: return "__builtin_mul_overflow";
        default: return "";
    }
}

// The C operator of one arithmetic operator, spaced
std::string_view arithmeticText(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return " + ";
        case BinaryOp::Sub: return " - ";
        case BinaryOp::Mul: return " * ";
        case BinaryOp::Div: return " / ";
        default: return " % ";
    }
}

}  // namespace

CValue CEmitter::genArith(const LArith& arith, TyId type) {
    const CValue lhs = genExpr(arith.lhs);
    const CValue rhs = genExpr(arith.rhs);
    std::string value = newValue();
    setTag(value, lookup_.tagOf(type));
    genCheckedArithmetic(arith, lhs, rhs, lookup_.unionFieldOf(type), value);
    return CValue{std::move(value), type};
}

/**
 * Spells one arithmetic operation on two scalar operands.
 * @params arith - the node, lhs and rhs - its operands, field - their union field,
 * value - the zeroed result temporary
 */
void CEmitter::genCheckedArithmetic(const LArith& arith, const CValue& lhs, const CValue& rhs,
                                    std::string_view field, std::string_view value) {
    const std::string left = joined(lhs.name, ".as.", field);
    const std::string right = joined(rhs.name, ".as.", field);
    const std::string result = joined(value, ".as.", field);
    if (arith.mode == LArithMode::Float) {
        line(joined(result, " = ", left, arithmeticText(arith.op), right, ";"));
        return;
    }
    const std::string_view builtin = overflowBuiltin(arith.op);
    if (!builtin.empty()) {
        line(joined("if (", builtin, "(", left, ", ", right, ", &", result, ")) ",
                    failExit(arithmeticFault)));
        return;
    }
    // Division and remainder: a zero divisor faults, and with the least
    // guard so does the least Int over minus one
    std::string guard = joined(right, " == 0");
    if (arith.hasLeastGuard) {
        guard.append(joined(" || (", right, " == -1 && ", left, " == INT64_MIN)"));
    }
    line(joined("if (", guard, ") ", failExit(arithmeticFault)));
    line(joined(result, " = ", left, arithmeticText(arith.op), right, ";"));
}

// A negation, checked unless it is a Float's
CValue CEmitter::genNegate(const LNegate& negate, TyId type) {
    const CValue operand = genExpr(negate.operand);
    const std::string_view field = lookup_.unionFieldOf(type);
    std::string value = newValue();
    setTag(value, lookup_.tagOf(type));
    const std::string source = joined(operand.name, ".as.", field);
    const std::string result = joined(value, ".as.", field);
    if (negate.mode == LArithMode::Float) {
        line(joined(result, " = -", source, ";"));
    } else {
        line(joined("if (__builtin_sub_overflow((int64_t)0, ", source, ", &", result, ")) ",
                    failExit(arithmeticFault)));
    }
    return CValue{std::move(value), type};
}

// A deep copy of the value in source into a fresh temporary, its name
std::string CEmitter::genDeepCopy(std::string_view source) {
    std::string copy = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_value_deep_copy(cc, &", source, ", &", copy, ");"));
    returnUnlessOk(status);
    return copy;
}

// The copy home of a value another instance owns, borrowed or answered
CValue CEmitter::genCopyHome(const LCopyHome& copy, TyId type) {
    const CValue source = genExpr(copy.source);
    std::string home = newValue();
    const std::string status = freshName();
    const std::string from = source.isPointer ? source.name : joined("&", source.name);
    line(joined("GeasStatus ", status, " = geas_value_deep_copy(cc, ", from, ", &", home, ");"));
    returnUnlessOk(status);
    return CValue{std::move(home), type};
}

}  // namespace geas
