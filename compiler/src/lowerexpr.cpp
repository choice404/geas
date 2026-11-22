// Lowering one expression. The type the position expects rides down as
// want, unset when the position asks for nothing, and decides what the
// checker decided with it: an integer literal is Int unless the position
// asked for UInt or Byte, and an empty Option or list takes its shape from
// the position. Every node comes back typed, and the parent reads that type
// to decide its own operation
#include "emittext.hpp"
#include "lowerbody.hpp"
#include "overloaded.hpp"
#include "strbody.hpp"

namespace geas {

namespace {

// The name of the Unit value, the checker's rule
constexpr std::string_view unitValueName = "Unit";

std::string_view operatorText(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "+";
        case BinaryOp::Sub: return "-";
        case BinaryOp::Mul: return "*";
        case BinaryOp::Div: return "/";
        case BinaryOp::Mod: return "%";
        case BinaryOp::Eq: return "==";
        case BinaryOp::Ne: return "!=";
        case BinaryOp::Lt: return "<";
        case BinaryOp::Le: return "<=";
        case BinaryOp::Gt: return ">";
        case BinaryOp::Ge: return ">=";
        case BinaryOp::And: return "&&";
        case BinaryOp::Or: return "||";
    }
    return "||";
}

bool isEquality(BinaryOp op) {
    return op == BinaryOp::Eq || op == BinaryOp::Ne;
}

bool isOrdering(BinaryOp op) {
    return op == BinaryOp::Lt || op == BinaryOp::Le || op == BinaryOp::Gt || op == BinaryOp::Ge;
}

}  // namespace

LExprId BodyLowering::lowerExpr(ExprId id, TyId want) {
    if (std::optional<LExprId> value = courseValue(id)) {
        return *value;
    }
    const Expr& expr = arena().expr(id);
    spanLo_ = expr.lo;
    spanHi_ = expr.hi;
    return lowerExprKind(expr, want);
}

LExprId BodyLowering::lowerExprKind(const Expr& expr, TyId want) {
    return std::visit(
        Overloaded{
            [&](const IntLiteral& e) { return lowerInt(e, want); },
            [&](const FloatLiteral& e) {
                return literal(LLiteralKind::Float, 0, e.spelling, TyKind::Float);
            },
            [&](const StringLiteral& e) { return lowerString(e); },
            [&](const CharLiteral& e) {
                return literal(LLiteralKind::Scalar, e.scalar, {}, TyKind::Char);
            },
            [&](const BoolLiteral& e) {
                return literal(LLiteralKind::Bool, e.value ? 1 : 0, {}, TyKind::Bool);
            },
            [&](const Identifier& e) { return lowerIdentifier(expr, e); },
            [&](const UnaryExpr& e) { return lowerUnary(expr, e); },
            [&](const BinaryExpr& e) { return lowerBinary(expr, e, want); },
            [&](const CallExpr& e) { return lowerCall(expr, e); },
            [&](const IndexExpr& e) { return lowerIndex(expr, e); },
            [&](const MemberExpr& e) { return lowerMember(expr, e); },
            [&](const QuestionExpr& e) { return lowerQuestion(expr, e); },
            [&](const TupleExpr& e) { return lowerTuple(e.elements, want); },
            [&](const ListExpr& e) { return lowerList(e.elements, want); },
            [&](const RecordLiteral& e) { return lowerRecord(expr, e); },
            [&](const MatchExpr& e) { return lowerMatch(e, want); },
            [&](const WrapExpr& e) { return lowerWrap(e, want); },
            [&](const NoneExpr&) { return lowerNone(want); },
            [&](const MapNewExpr& e) { return lowerMapNew(e); },
            [&](const auto&) { return lowerWorkflow(expr); },
        },
        expr.kind);
}

// An integer literal, Int unless the position asked for UInt or Byte
LExprId BodyLowering::lowerInt(const IntLiteral& value, TyId want) {
    const TyKind wanted = kindOf(want);
    const TyKind kind = wanted == TyKind::UInt || wanted == TyKind::Byte ? wanted : TyKind::Int;
    return literal(LLiteralKind::Integer, value.value, {}, kind);
}

LExprId BodyLowering::literal(LLiteralKind kind, std::int64_t value, std::string spelling,
                              TyKind type) {
    return make(types().scalar(type), LLiteral{kind, value, std::move(spelling)});
}

LExprId BodyLowering::lowerString(const StringLiteral& value) {
    return make(types().scalar(TyKind::String), LString{decodeStringBody(value.body)});
}

// A parameter, a let binding, a vow of the enclosing contract, a bare sum
// variant, which the parser leaves as an identifier on purpose, or Unit
LExprId BodyLowering::lowerIdentifier(const Expr& expr, const Identifier& identifier) {
    if (const std::optional<LocalId> local = lookupLocal(identifier.name)) {
        return readLocal(*local);
    }
    const IRMember* member = contract_->member(identifier.name);
    if (member != nullptr && member->kind == IRMemberKind::Vow && member->index >= 0) {
        return lowerVowRead(contract_->vows[static_cast<std::size_t>(member->index)]);
    }
    const IRGlobal* global = ir_.global(identifier.name);
    if (global != nullptr && global->kind == IRGlobalKind::Variant) {
        return lowerVariant(expr, identifier.name, {});
    }
    if (global == nullptr && identifier.name == unitValueName) {
        return make(types().scalar(TyKind::Unit), LUnit{});
    }
    return unsupported(expr, joined("the name '", identifier.name, "' in a pledge body"));
}

// A vow of the running instance, borrowed; a binding that keeps it copies it
LExprId BodyLowering::lowerVowRead(const IRVow& vow) {
    return make(vow.type, LVowRead{vow.name});
}

LExprId BodyLowering::lowerUnary(const Expr& expr, const UnaryExpr& unary) {
    const LExprId operand = lowerExpr(unary.operand, TyId{});
    if (unary.op == UnaryOp::Not) {
        return make(types().scalar(TyKind::Bool), LNot{operand});
    }
    const TyId type = typeOf(operand);
    const std::string_view field = lookup_.unionFieldOf(type);
    if (field.empty()) {
        return unsupported(expr, "unary '-' on this type", {operand});
    }
    const LArithMode mode = field == "f" ? LArithMode::Float : LArithMode::Checked;
    return make(type, LNegate{mode, operand});
}

// Both operands lower, the left first; rhs runs only when lhs leaves the
// answer open
LExprId BodyLowering::lowerShortCircuit(const BinaryExpr& binary) {
    const TyId boolean = types().scalar(TyKind::Bool);
    const LExprId lhs = lowerExpr(binary.lhs, boolean);
    const LExprId rhs = lowerExpr(binary.rhs, boolean);
    return make(boolean, LShortCircuit{binary.op == BinaryOp::And, lhs, rhs});
}

LExprId BodyLowering::lowerBinary(const Expr& expr, const BinaryExpr& binary, TyId want) {
    const BinaryOp op = binary.op;
    if (op == BinaryOp::And || op == BinaryOp::Or) {
        return lowerShortCircuit(binary);
    }
    // Arithmetic operands take the position's type, a comparison's take none
    const bool takesWant =
        want.isSet() && kindOf(want) != TyKind::Bool && !isEquality(op) && !isOrdering(op);
    const LExprId lhs = lowerExpr(binary.lhs, takesWant ? want : TyId{});
    const LExprId rhs = lowerExpr(binary.rhs, typeOf(lhs));
    const TyId operand = kindOf(typeOf(lhs)) == TyKind::Unknown ? typeOf(rhs) : typeOf(lhs);
    if (op == BinaryOp::Add &&
        (kindOf(operand) == TyKind::String || kindOf(operand) == TyKind::Bytes)) {
        return make(typeOf(lhs), LConcat{kindOf(typeOf(lhs)) == TyKind::Bytes, lhs, rhs});
    }
    if (isEquality(op)) {
        return lowerEquality(expr, binary, lhs, rhs, operand);
    }
    const std::string_view field = lookup_.unionFieldOf(operand);
    if (field.empty()) {
        return unsupported(expr, joined("operator '", operatorText(op), "' on this type"),
                           {lhs, rhs});
    }
    if (isOrdering(op)) {
        return make(types().scalar(TyKind::Bool), LCompare{op, operand, lhs, rhs});
    }
    return lowerArith(expr, binary, lhs, rhs, operand);
}

// A checked integer operation, or IEEE on a Float. Time minus Time is the
// Duration between them, every other pairing keeps the operand's type
LExprId BodyLowering::lowerArith(const Expr& expr, const BinaryExpr& binary, LExprId lhs,
                                 LExprId rhs, TyId operand) {
    const std::string_view field = lookup_.unionFieldOf(operand);
    if (binary.op == BinaryOp::Mod && field == "f") {
        return unsupported(expr, "'%' on Float", {lhs, rhs});
    }
    const LArithMode mode = field == "f" ? LArithMode::Float : LArithMode::Checked;
    const bool isSpan = binary.op == BinaryOp::Sub && kindOf(typeOf(lhs)) == TyKind::Time &&
                        kindOf(typeOf(rhs)) == TyKind::Time;
    const TyId type = isSpan ? types().scalar(TyKind::Duration) : operand;
    // Only a signed division or remainder can meet the least Int over minus one
    const bool isDivision = binary.op == BinaryOp::Div || binary.op == BinaryOp::Mod;
    return make(type, LArith{binary.op, mode, isDivision && field == "i", lhs, rhs});
}

// Equality: a String by bytes, a composite, Bytes, or instance handle
// structurally, Unit as a constant, and a scalar on its union field
LExprId BodyLowering::lowerEquality(const Expr& expr, const BinaryExpr& binary, LExprId lhs,
                                    LExprId rhs, TyId operand) {
    const TyId boolean = types().scalar(TyKind::Bool);
    const bool isNegated = binary.op == BinaryOp::Ne;
    const std::string_view field = lookup_.unionFieldOf(operand);
    const bool isString = kindOf(operand) == TyKind::String;
    const bool isDeep = kindOf(operand) == TyKind::Contract ||
                        kindOf(operand) == TyKind::Bytes || isComposite(operand);
    if (isString || (field.empty() && isDeep)) {
        const LEqualMode mode = isString ? LEqualMode::String : LEqualMode::Deep;
        return make(boolean, LEqual{isNegated, mode, operand, lhs, rhs});
    }
    if (kindOf(operand) == TyKind::Unit) {
        return make(boolean, LEqual{isNegated, LEqualMode::Unit, operand, lhs, rhs});
    }
    if (field.empty()) {
        return unsupported(expr, "'==' on this type", {lhs, rhs});
    }
    return make(boolean, LEqual{isNegated, LEqualMode::Scalar, operand, lhs, rhs});
}

// Map<K, V>(): an empty map carrying its key tag
LExprId BodyLowering::lowerMapNew(const MapNewExpr& ctor) {
    const TyId type = ir_.annotation(ctor.type);
    const TyNode node = nodeOf(type);
    const TyId key = node.args.empty() ? TyId{} : node.args[0];
    return make(type, LMapNew{key});
}

// A duration literal is an Int of milliseconds, a generic constructor
// builds the value its annotation names, and the course forms never reach
// a body, the checker holds them to a course
LExprId BodyLowering::lowerWorkflow(const Expr& expr) {
    if (const auto* duration = std::get_if<DurationLiteral>(&expr.kind)) {
        return literal(LLiteralKind::Integer, duration->milliseconds, {}, TyKind::Duration);
    }
    if (const auto* ctor = std::get_if<GenericNewExpr>(&expr.kind)) {
        return lowerGenericNew(expr, *ctor);
    }
    return unsupported(expr, "a workflow expression in a pledge body");
}

// List<T>(v, ...) is the list literal of its values, Option<T>() is None and
// Option<T>(v) is Some(v), Result<T, E>(r) is r itself seen as the
// annotation, and Tuple<A, B>(a, b) is the tuple literal, each typed by the
// annotation rather than the values
LExprId BodyLowering::lowerGenericNew(const Expr& expr, const GenericNewExpr& ctor) {
    const TyId type = ir_.annotation(ctor.type);
    const TyNode node = nodeOf(type);
    std::vector<ExprId> values;
    for (const Argument& arg : ctor.args) {
        values.push_back(arg.value);
    }
    switch (node.kind) {
        case TyKind::List: return lowerList(values, type);
        case TyKind::Tuple: return lowerTuple(values, type);
        case TyKind::Result: return make(type, LRecast{lowerExpr(values.front(), type)});
        case TyKind::Option: {
            if (values.empty()) {
                return lowerNone(type);
            }
            const LExprId payload = lowerExpr(values.front(), node.args[0]);
            return box(payload, LBoxKind::Option, 1, type);
        }
        default: break;
    }
    return unsupported(expr, "a generic constructor of this type");
}

// The two expressions a course reads its own way: a slot read is the slot,
// and now() reads the runtime clock once where it runs
std::optional<LExprId> BodyLowering::courseValue(ExprId id) {
    if (course_ == nullptr) {
        return std::nullopt;
    }
    const auto index = static_cast<std::size_t>(id.index);
    const CourseSlotId slot = course_->exprSlots[index];
    if (slot.index >= 0) {
        return make(slotType(slot), LSlotRead{slot.index});
    }
    if (course_->exprUses[index] != ExprUse::NowCall) {
        return std::nullopt;
    }
    return make(types().scalar(TyKind::Time), LNow{});
}

}  // namespace geas
