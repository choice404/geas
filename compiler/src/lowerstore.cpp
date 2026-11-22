// Lowering the Store operations. The schema a call names resolves to its
// row of the contract's schemas table, the key and row lower against the
// types the schema fixes, and a column name resolves to its index. A
// predicate is a tree of comparisons under &&, ||, and !, and every ! is
// eliminated here: a pending negation rides down the tree, a && or || under
// it becomes the other joiner, De Morgan's law, and a comparison under it
// flips its operator. Schema columns are never null, so the rewrite is
// exact. What comes out is the disjunctive normal form, an OR of AND groups
#include "emittext.hpp"
#include "lowerbody.hpp"

namespace geas {

namespace {

constexpr std::size_t whereArgs = 2;
constexpr std::size_t orderedArgs = 3;
constexpr std::size_t pageArgs = 4;

// Flips a comparison operator to its own negation, so a ! over a leaf is
// still one comparison
BinaryOp flipComparison(BinaryOp op) {
    switch (op) {
        case BinaryOp::Eq: return BinaryOp::Ne;
        case BinaryOp::Ne: return BinaryOp::Eq;
        case BinaryOp::Lt: return BinaryOp::Ge;
        case BinaryOp::Le: return BinaryOp::Gt;
        case BinaryOp::Gt: return BinaryOp::Le;
        case BinaryOp::Ge: return BinaryOp::Lt;
        default: return op;
    }
}

// A && multiplies the two sides, every left group joined with every right
PredicateGroups productOf(const PredicateGroups& left, const PredicateGroups& right) {
    PredicateGroups out;
    for (const std::vector<PredicateTerm>& leftGroup : left) {
        for (const std::vector<PredicateTerm>& rightGroup : right) {
            std::vector<PredicateTerm> group = leftGroup;
            group.insert(group.end(), rightGroup.begin(), rightGroup.end());
            out.push_back(std::move(group));
        }
    }
    return out;
}

// The keyed and aggregate operations by name, Where for query, which the
// argument shapes refine
std::optional<LStoreKind> storeKindOf(std::string_view operation) {
    constexpr std::pair<std::string_view, LStoreKind> kinds[] = {
        {"find", LStoreKind::Find},     {"query", LStoreKind::Where},
        {"count", LStoreKind::Count},   {"sum", LStoreKind::Sum},
        {"min", LStoreKind::Min},       {"max", LStoreKind::Max},
        {"avg", LStoreKind::Avg},       {"insert", LStoreKind::Insert},
        {"update", LStoreKind::Update}, {"delete", LStoreKind::Delete},
    };
    for (const auto& [name, kind] : kinds) {
        if (name == operation) {
            return kind;
        }
    }
    return std::nullopt;
}

}  // namespace

// Resolves the schema, then lowers the operation's own operands. A fault
// before the schema resolves is a bare fault; one after it rides the op, so
// a backend opens the op's result first the way it does for every Store call
LExprId BodyLowering::lowerStoreOp(const Expr& expr, const CallExpr& call,
                                   std::string_view operation) {
    const auto* schemaName =
        call.args.empty() ? nullptr
                          : std::get_if<Identifier>(&arena().expr(call.args[0].value).kind);
    const std::vector<IRSchema>& schemas = contract_->schemas;
    std::size_t index = 0;
    while (index < schemas.size() &&
           (schemaName == nullptr || schemas[index].name != schemaName->name)) {
        ++index;
    }
    if (index == schemas.size()) {
        return unsupported(expr, "a Store operation on an unknown schema");
    }
    LStoreOp op{};
    op.schema = static_cast<std::int64_t>(index);
    const std::optional<LStoreKind> kind = storeKindOf(operation);
    if (!kind) {
        op.kind = LStoreKind::Find;
        op.fault = unsupportedFault(expr.lo, expr.hi,
                                    joined("the Store operation '", operation, "' in a pledge body"));
        return make(unknown(), std::move(op));
    }
    op.kind = *kind;
    lowerStoreBody(op, call);
    if (op.fault) {
        op.fault->lo = expr.lo;
        op.fault->hi = expr.hi;
        return make(unknown(), std::move(op));
    }
    const IRRecord* row = ir_.record(schemas[index].name);
    const TyId answer = storeAnswer(op, row);
    return make(types().result(answer, types().named("StoreError")), std::move(op));
}

// The operands of one operation, in the order they lower
void BodyLowering::lowerStoreBody(LStoreOp& op, const CallExpr& call) {
    const std::string& schema = contract_->schemas[static_cast<std::size_t>(op.schema)].name;
    const IRRecord* row = ir_.record(schema);
    const TyId rowType = types().named(schema);
    const bool hasKey = row != nullptr && !row->fields.empty();
    const TyId keyType = hasKey ? row->fields[0].type : unknown();
    switch (op.kind) {
        case LStoreKind::Find:
        case LStoreKind::Delete: op.operands.push_back(lowerExpr(call.args[1].value, keyType)); break;
        case LStoreKind::Update:
            op.operands.push_back(lowerExpr(call.args[1].value, keyType));
            op.operands.push_back(lowerExpr(call.args[2].value, rowType));
            break;
        case LStoreKind::Insert: op.operands.push_back(lowerExpr(call.args[1].value, rowType)); break;
        case LStoreKind::Count: lowerStoreGroups(op, call.args[1].value); break;
        case LStoreKind::Where: lowerStoreQuery(op, call); break;
        default: lowerStoreAggregate(op, call, op.kind); break;
    }
}

// sum, min, max, and avg over one column of the rows the predicate accepts
void BodyLowering::lowerStoreAggregate(LStoreOp& op, const CallExpr& call, LStoreKind kind) {
    const std::string& schema = contract_->schemas[static_cast<std::size_t>(op.schema)].name;
    const std::optional<FieldSlot> column = columnOf(ir_.record(schema), call.args[1].value);
    if (!column) {
        const std::string_view what = kind == LStoreKind::Sum ? "a Store.sum on an unknown column"
                                                              : "a Store aggregate on an unknown column";
        op.fault = unsupportedFault(0, 0, what);
        return;
    }
    op.column = column->index;
    lowerStoreGroups(op, call.args[2].value);
}

// query takes four shapes by argument count: a predicate, a predicate then
// asc(column) or desc(column), those two then limit(count), and the bare
// column and value of the equality form
void BodyLowering::lowerStoreQuery(LStoreOp& op, const CallExpr& call) {
    const std::vector<Argument>& args = call.args;
    if (args.size() == whereArgs) {
        lowerStoreGroups(op, args[1].value);
        return;
    }
    if (args.size() == pageArgs) {
        lowerStorePage(op, call);
        return;
    }
    const auto* order =
        args.size() == orderedArgs ? std::get_if<CallExpr>(&arena().expr(args[2].value).kind)
                                   : nullptr;
    const auto* direction =
        order == nullptr ? nullptr : std::get_if<Identifier>(&arena().expr(order->callee).kind);
    if (direction != nullptr && (direction->name == "asc" || direction->name == "desc")) {
        lowerStoreOrdered(op, call, *order, direction->name);
        return;
    }
    op.kind = LStoreKind::Equal;
    const std::string& schema = contract_->schemas[static_cast<std::size_t>(op.schema)].name;
    const std::optional<FieldSlot> column = columnOf(ir_.record(schema), args[1].value);
    if (!column) {
        op.fault = unsupportedFault(0, 0, "a Store.query on an unknown column");
        return;
    }
    op.column = column->index;
    op.operands.push_back(lowerExpr(args[2].value, column->type));
}

void BodyLowering::lowerStoreOrdered(LStoreOp& op, const CallExpr& call, const CallExpr& order,
                                     std::string_view direction) {
    op.kind = LStoreKind::Ordered;
    const std::string& schema = contract_->schemas[static_cast<std::size_t>(op.schema)].name;
    const std::optional<FieldSlot> column = columnOf(ir_.record(schema), order.args.front().value);
    if (!column) {
        op.fault = unsupportedFault(0, 0, "a Store.query ordered by an unknown column");
        return;
    }
    op.column = column->index;
    op.isDescending = direction == "desc";
    lowerStoreGroups(op, call.args[1].value);
}

// The bounded form; the count lowers before the terms when the predicate
// carries a || and after them when it does not, the order the primitives
// read them in
void BodyLowering::lowerStorePage(LStoreOp& op, const CallExpr& call) {
    op.kind = LStoreKind::Page;
    const std::vector<Argument>& args = call.args;
    const auto* order = std::get_if<CallExpr>(&arena().expr(args[2].value).kind);
    const auto* limit = std::get_if<CallExpr>(&arena().expr(args[3].value).kind);
    const auto* direction =
        order == nullptr ? nullptr : std::get_if<Identifier>(&arena().expr(order->callee).kind);
    const std::string& schema = contract_->schemas[static_cast<std::size_t>(op.schema)].name;
    const std::optional<FieldSlot> column =
        order == nullptr ? std::nullopt : columnOf(ir_.record(schema), order->args.front().value);
    if (!column || limit == nullptr) {
        op.fault = unsupportedFault(0, 0, "a Store.query ordered by an unknown column");
        return;
    }
    op.column = column->index;
    op.isDescending = direction != nullptr && direction->name == "desc";
    const PredicateGroups groups = predicateGroups(args[1].value, false);
    const TyId integer = types().scalar(TyKind::Int);
    if (groups.size() > 1) {
        op.limit = lowerExpr(limit->args.front().value, integer);
        lowerStoreGroups(op, args[1].value);
        return;
    }
    lowerStoreGroups(op, args[1].value);
    op.limit = lowerExpr(limit->args.front().value, integer);
}

// The predicate's groups, each comparison's value lowered against its
// column, a term repeated across groups lowered once per group
void BodyLowering::lowerStoreGroups(LStoreOp& op, ExprId predicate) {
    const std::string& schema = contract_->schemas[static_cast<std::size_t>(op.schema)].name;
    const IRRecord* row = ir_.record(schema);
    const PredicateGroups groups = predicateGroups(predicate, false);
    for (const std::vector<PredicateTerm>& group : groups) {
        std::vector<LStoreTerm> terms;
        for (const PredicateTerm& term : group) {
            const std::optional<FieldSlot> column = columnOf(row, term.column);
            const LExprId value = lowerExpr(term.value, column ? column->type : unknown());
            terms.push_back(LStoreTerm{column ? column->index : -1, term.op, value});
        }
        op.groups.push_back(std::move(terms));
    }
    op.isGrouped = op.groups.size() > 1;
}

// The disjunctive normal form of a Store predicate with every ! eliminated.
// The checker already proved every leaf a comparison
PredicateGroups BodyLowering::predicateGroups(ExprId id, bool isNegated) const {
    const Expr& expr = arena().expr(id);
    if (const auto* unary = std::get_if<UnaryExpr>(&expr.kind)) {
        if (unary->op == UnaryOp::Not) {
            return predicateGroups(unary->operand, !isNegated);
        }
    }
    const auto* binary = std::get_if<BinaryExpr>(&expr.kind);
    if (binary == nullptr) {
        return PredicateGroups{{}};
    }
    const bool isJoiner = binary->op == BinaryOp::And || binary->op == BinaryOp::Or;
    if (!isJoiner) {
        const BinaryOp op = isNegated ? flipComparison(binary->op) : binary->op;
        return PredicateGroups{{PredicateTerm{op, binary->lhs, binary->rhs}}};
    }
    PredicateGroups left = predicateGroups(binary->lhs, isNegated);
    const PredicateGroups right = predicateGroups(binary->rhs, isNegated);
    if ((binary->op == BinaryOp::And) != isNegated) {
        return productOf(left, right);
    }
    left.insert(left.end(), right.begin(), right.end());
    return left;
}

// The schema column a bare name resolves to
std::optional<FieldSlot> BodyLowering::columnOf(const IRRecord* row, ExprId column) const {
    const auto* name = std::get_if<Identifier>(&arena().expr(column).kind);
    std::optional<FieldSlot> slot;
    for (std::size_t i = 0; name != nullptr && row != nullptr && i < row->fields.size(); ++i) {
        if (row->fields[i].name == name->name) {
            slot = FieldSlot{static_cast<std::int64_t>(i), row->fields[i].type};
        }
    }
    return slot;
}

// The Ok type of an operation: the row Option of find, Unit of the writes,
// Int of count, the column's scalar of sum, an Option of it for min and
// max, an Option of Float for avg, and the rows of every query
TyId BodyLowering::storeAnswer(const LStoreOp& op, const IRRecord* row) const {
    const std::string& schema = contract_->schemas[static_cast<std::size_t>(op.schema)].name;
    const TyId rowType = types().named(schema);
    const auto columnType = [&]() {
        return row != nullptr ? row->fields[static_cast<std::size_t>(op.column)].type : unknown();
    };
    switch (op.kind) {
        case LStoreKind::Find: return types().option(rowType);
        case LStoreKind::Update:
        case LStoreKind::Delete:
        case LStoreKind::Insert: return types().scalar(TyKind::Unit);
        case LStoreKind::Count: return types().scalar(TyKind::Int);
        case LStoreKind::Sum: return columnType();
        case LStoreKind::Min:
        case LStoreKind::Max: return types().option(columnType());
        case LStoreKind::Avg: return types().option(types().scalar(TyKind::Float));
        default: return types().list(rowType);
    }
}

}  // namespace geas
