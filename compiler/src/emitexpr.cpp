// Spelling one lowered expression in C. Every node becomes a fresh
// GeasValue temporary built by a few statements over its children's
// temporaries, in the order the node lists its children, and the spelling
// hands back the temporary beside the node's type. The ABI tag and union
// field a node's type maps to are the only facts read off a type here; every
// decision a Geas type rule makes was made by the body lowering
#include "emitc.hpp"
#include "emittext.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

std::string_view operatorText(BinaryOp op) {
    switch (op) {
        case BinaryOp::Eq: return "==";
        case BinaryOp::Ne: return "!=";
        case BinaryOp::Lt: return "<";
        case BinaryOp::Le: return "<=";
        case BinaryOp::Gt: return ">";
        default: return ">=";
    }
}

}  // namespace

// Every value comes back carrying its node's type
CValue CEmitter::genExpr(LExprId id) {
    const LExpr& expr = lowered().expr(id);
    CValue value = genExprKind(expr.kind, expr.type);
    value.type = expr.type;
    return value;
}

CValue CEmitter::genExprKind(const LExprKind& kind, TyId type) {
    return std::visit(
        Overloaded{
            [&](const LLiteral& n) { return genLiteral(n, type); },
            [&](const LString& n) { return genString(n); },
            [&](const LUnit&) { return genTagged("GEAS_TY_UNIT", type); },
            [&](const LNone&) { return genTagged("GEAS_TY_OPTION", type); },
            [&](const LLocalRead& n) { return CValue{localName(n.local), type}; },
            [&](const LSlotRead& n) { return CValue{slotText(n.slot), type}; },
            [&](const LVowRead& n) { return genVowRead(n, type); },
            [&](const LPriorVow& n) {
                std::string value = freshName();
                line(joined("GeasValue ", value, " = prior_vows[", decimal(n.index), "];"));
                return CValue{std::move(value), type};
            },
            [&](const LNow&) { return genNow(); },
            [&](const LDeepCopy& n) {
                return CValue{genDeepCopy(genExpr(n.value).name), type};
            },
            [&](const LCopyHome& n) { return genCopyHome(n, type); },
            [&](const LField& n) { return genField(n, type); },
            [&](const LListIndex& n) { return genListIndex(n, type); },
            [&](const LBytesIndex& n) { return genBytesIndex(n, type); },
            [&](const LMapLookup& n) { return genMapLookup(n, type); },
            [&](const LArith& n) { return genArith(n, type); },
            [&](const LNegate& n) { return genNegate(n, type); },
            [&](const LNot& n) { return genNot(n); },
            [&](const LCompare& n) { return genCompare(n); },
            [&](const LEqual& n) { return genEqual(n); },
            [&](const LConcat& n) { return genConcat(n, type); },
            [&](const LShortCircuit& n) { return genShortCircuit(n); },
            [&](const LBox& n) { return genBox(n, type); },
            [&](const LListNew& n) { return genListNew(n, type); },
            [&](const LTupleNew& n) { return genTupleNew(n, type); },
            [&](const LRecordNew& n) { return genRecordNew(n, type); },
            [&](const LVariantNew& n) { return genVariantNew(n, type); },
            [&](const LMapNew& n) { return genMapNew(n, type); },
            [&](const LRecast& n) { return CValue{genExpr(n.value).name, type}; },
            [&](const LPropagate& n) { return genPropagate(n, type); },
            [&](const LLen& n) { return genLen(n, type); },
            [&](const LBytesConvert& n) { return genBytesConvert(n, type); },
            [&](const LProcessRun& n) { return genProcessRun(n, type); },
            [&](const LClauseCall& n) { return genClauseCall(n, type); },
            [&](const LSign& n) { return genSign(n, type); },
            [&](const LResume& n) { return genResume(n, type); },
            [&](const LFulfill& n) { return genFulfill(n, type); },
            [&](const LFulfillValue& n) { return genFulfillValue(n, type); },
            [&](const LPledgeValue& n) { return genPledgeValue(n, type); },
            [&](const LInstanceVow& n) { return genInstanceVow(n); },
            [&](const LInstanceCall& n) { return genInstanceCall(n, type); },
            [&](const LSignal& n) { return genSignal(n, type); },
            [&](const LStoreOp& n) { return genStoreOp(n, type); },
            [&](const LMatch& n) { return genMatch(n, type); },
            [&](const LFault& n) { return genFaultValue(n); },
        },
        kind);
}

// A scalar literal: a fresh value, its tag, and its one union field
CValue CEmitter::genLiteral(const LLiteral& literal, TyId type) {
    std::string text;
    switch (literal.kind) {
        case LLiteralKind::Integer: text = cInteger(literal.value); break;
        case LLiteralKind::Scalar: text = decimal(literal.value); break;
        case LLiteralKind::Float: text = cFloat(literal.spelling); break;
        case LLiteralKind::Bool: text = literal.value != 0 ? "1" : "0"; break;
    }
    std::string value = newValue();
    setTag(value, lookup_.tagOf(type));
    line(joined(value, ".as.", lookup_.unionFieldOf(type), " = ", text, ";"));
    return CValue{std::move(value), type};
}

CValue CEmitter::genString(const LString& literal) {
    const CString lowered = cBytes(literal.bytes);
    std::string value = newValue();
    setTag(value, "GEAS_TY_STRING");
    line(joined(value, ".as.s.ptr = (uint8_t*)", lowered.literal, ";"));
    line(joined(value, ".as.s.len = ", decimal(lowered.length), ";"));
    return CValue{std::move(value), TyId{}};
}

// A value that is its tag alone, Unit or the empty Option
CValue CEmitter::genTagged(std::string_view tag, TyId type) {
    std::string value = newValue();
    setTag(value, tag);
    return CValue{std::move(value), type};
}

// A vow of the running instance borrowed through geas_vow_ref, a struct
// copy of the locked value
CValue CEmitter::genVowRead(const LVowRead& read, TyId type) {
    const std::string borrowed = freshName();
    line(joined("const GeasValue* ", borrowed, " = geas_vow_ref(cc, \"", read.name, "\");"));
    line(joined("if (!", borrowed, ") ", failExit("GEAS_ERR_NAME")));
    std::string value = freshName();
    line(joined("GeasValue ", value, " = *", borrowed, ";"));
    return CValue{std::move(value), type};
}

// now() reads the runtime clock once where it runs
CValue CEmitter::genNow() {
    std::string value = newValue();
    setTag(value, "GEAS_TY_INT");
    line(joined(value, ".as.i = geas_course_now(ctx);"));
    return CValue{std::move(value), TyId{}};
}

CValue CEmitter::genNot(const LNot& negation) {
    const CValue operand = genExpr(negation.operand);
    std::string value = newValue();
    setTag(value, "GEAS_TY_BOOL");
    line(joined(value, ".as.b = !", operand.name, ".as.b;"));
    return CValue{std::move(value), TyId{}};
}

CValue CEmitter::genCompare(const LCompare& compare) {
    const CValue lhs = genExpr(compare.lhs);
    const CValue rhs = genExpr(compare.rhs);
    const std::string_view field = lookup_.unionFieldOf(compare.operand);
    std::string value = newValue();
    setTag(value, "GEAS_TY_BOOL");
    line(joined(value, ".as.b = (", lhs.name, ".as.", field, " ", operatorText(compare.op), " ",
                rhs.name, ".as.", field, ");"));
    return CValue{std::move(value), TyId{}};
}

// Equality: Strings through geas_string_eq, composites and handles through
// the structural geas_value_eq, Unit as a constant, scalars on their field
CValue CEmitter::genEqual(const LEqual& equal) {
    const CValue lhs = genExpr(equal.lhs);
    const CValue rhs = genExpr(equal.rhs);
    std::string value = newValue();
    setTag(value, "GEAS_TY_BOOL");
    const std::string_view bang = equal.isNegated ? "!" : "";
    if (equal.mode == LEqualMode::String || equal.mode == LEqualMode::Deep) {
        const std::string_view helper =
            equal.mode == LEqualMode::String ? "geas_string_eq(&" : "geas_value_eq(&";
        line(joined(value, ".as.b = ", bang, helper, lhs.name, ", &", rhs.name, ");"));
        return CValue{std::move(value), TyId{}};
    }
    if (equal.mode == LEqualMode::Unit) {
        line(joined(value, ".as.b = ", equal.isNegated ? "0" : "1", ";"));
        return CValue{std::move(value), TyId{}};
    }
    const std::string_view field = lookup_.unionFieldOf(equal.operand);
    line(joined(value, ".as.b = (", lhs.name, ".as.", field, " ",
                equal.isNegated ? "!=" : "==", " ", rhs.name, ".as.", field, ");"));
    return CValue{std::move(value), TyId{}};
}

// String and Bytes concatenation through the runtime helper, which allocates
// the result on the running instance
CValue CEmitter::genConcat(const LConcat& concat, TyId type) {
    const CValue lhs = genExpr(concat.lhs);
    const CValue rhs = genExpr(concat.rhs);
    std::string value = newValue();
    setTag(value, lookup_.tagOf(type));
    const std::string_view helper = concat.isBytes ? "geas_bytes_concat" : "geas_string_concat";
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = ", helper, "(cc, &", lhs.name, ", &", rhs.name, ", &",
                value, ");"));
    returnUnlessOk(status);
    return CValue{std::move(value), type};
}

// The right operand's statements sit inside a guard, so they run only when
// the left has not already decided the answer
CValue CEmitter::genShortCircuit(const LShortCircuit& circuit) {
    const CValue lhs = genExpr(circuit.lhs);
    std::string value = newValue();
    setTag(value, "GEAS_TY_BOOL");
    line(joined(value, ".as.b = ", lhs.name, ".as.b;"));
    line(joined("if (", circuit.isAnd ? "" : "!", value, ".as.b) {"));
    ++indent_;
    const CValue rhs = genExpr(circuit.rhs);
    line(joined(value, ".as.b = ", rhs.name, ".as.b;"));
    --indent_;
    line("}");
    return CValue{std::move(value), TyId{}};
}

// An empty map carrying its key tag, nothing allocated
CValue CEmitter::genMapNew(const LMapNew& ctor, TyId type) {
    std::string value = freshName();
    line(joined("GeasValue ", value, " = geas_map_new(cc, ", lookup_.tagOf(ctor.key), ");"));
    return CValue{std::move(value), type};
}

// A refused construct: the values lowered before it, then the fault
CValue CEmitter::genFaultValue(const LFault& fault) {
    genFault(fault);
    return badValue();
}

void CEmitter::genFault(const LFault& fault) {
    for (const LExprId operand : fault.operands) {
        genExpr(operand);
    }
    lookup_.fault(fault.lo, fault.hi, fault.message);
}

}  // namespace geas
