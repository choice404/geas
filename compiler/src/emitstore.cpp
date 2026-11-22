// Spelling the Store operations onto their runtime primitives. The schema
// is the descriptor entry the op's index names, and the op's result and
// status temporaries open before any operand, the way every Store call
// lands. Each primitive runs in the thunk's exit convention and lands its
// Ok(...) answer in the result temporary. This file carries the keyed
// operations and the aggregates; the query forms and the term arrays live
// in emitstorequery.cpp
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string unsignedText(std::int64_t value) {
    return joined(decimal(value), "u");
}

std::string countText(std::size_t count) {
    return unsignedText(static_cast<std::int64_t>(count));
}

// The aggregate selector geas_store_agg_any reads
std::string_view aggregateKind(LStoreKind kind) {
    switch (kind) {
        case LStoreKind::Max: return "1u";
        case LStoreKind::Avg: return "2u";
        default: return "0u";
    }
}

// The primitive behind a keyed operation
std::string_view keyedPrimitive(LStoreKind kind) {
    switch (kind) {
        case LStoreKind::Update: return "geas_store_update";
        case LStoreKind::Delete: return "geas_store_delete";
        default: return "geas_store_find";
    }
}

}  // namespace

CValue CEmitter::genStoreOp(const LStoreOp& op, TyId type) {
    const std::string schemaRef =
        joined("&", contractStem(contract_->name), "_schemas[", decimal(op.schema), "]");
    std::string out = newValue();
    const std::string status = freshName();
    if (op.fault) {
        genFault(*op.fault);
        return badValue();
    }
    genStoreBody(op, schemaRef, out, status);
    return CValue{std::move(out), type};
}

// One operation: its operands, then the primitive and its status check
void CEmitter::genStoreBody(const LStoreOp& op, std::string_view schemaRef, std::string_view out,
                            std::string_view status) {
    std::string callText;
    switch (op.kind) {
        case LStoreKind::Find:
        case LStoreKind::Update:
        case LStoreKind::Delete: callText = genStoreKeyed(op, schemaRef, out); break;
        case LStoreKind::Insert: {
            const CValue row = genExpr(op.operands[0]);
            callText = joined("geas_store_insert(cc, ", schemaRef, ", &", row.name, ", &", out, ");");
            break;
        }
        case LStoreKind::Count:
        case LStoreKind::Sum: callText = genStoreGrouped(op, schemaRef, out); break;
        case LStoreKind::Min:
        case LStoreKind::Max:
        case LStoreKind::Avg: callText = genStoreAggregate(op, schemaRef, out); break;
        default: genStoreQuery(op, schemaRef, out, status); return;
    }
    line(joined("GeasStatus ", status, " = ", callText));
    returnUnlessOk(status);
}

// find, update, and delete: the primary key, then the row for an update
std::string CEmitter::genStoreKeyed(const LStoreOp& op, std::string_view schemaRef,
                                    std::string_view out) {
    const CValue key = genExpr(op.operands[0]);
    std::string callText = joined(keyedPrimitive(op.kind), "(cc, ", schemaRef, ", &", key.name);
    if (op.operands.size() > 1) {
        const CValue row = genExpr(op.operands[1]);
        callText.append(joined(", &", row.name));
    }
    callText.append(joined(", &", out, ");"));
    return callText;
}

// count and sum, a grouped predicate riding the group aware primitive and a
// single group the where primitive. sum totals one column, an empty set
// summing to the column's own zero
std::string CEmitter::genStoreGrouped(const LStoreOp& op, std::string_view schemaRef,
                                      std::string_view out) {
    const bool isSum = op.kind == LStoreKind::Sum;
    const std::string head =
        isSum ? joined("(cc, ", schemaRef, ", ", unsignedText(op.column), ", ")
              : joined("(cc, ", schemaRef, ", ");
    const std::string_view name = isSum ? "geas_store_sum" : "geas_store_count";
    if (op.isGrouped) {
        std::string lengths;
        const std::string terms = genGroupArrays(op, lengths);
        return joined(name, "_any", head, terms, ", ", lengths, ", ", countText(op.groups.size()),
                      ", &", out, ");");
    }
    const std::string terms = genTermArray(op.groups.front());
    return joined(name, "_where", head, terms, ", ", countText(op.groups.front().size()), ", &",
                  out, ");");
}

// min, max, and avg always ride the one group aware primitive, a pure &&
// predicate being a single group; the runtime fills Some on a match and
// None on the empty set
std::string CEmitter::genStoreAggregate(const LStoreOp& op, std::string_view schemaRef,
                                        std::string_view out) {
    std::string lengths;
    const std::string terms = genGroupArrays(op, lengths);
    return joined("geas_store_agg_any(cc, ", schemaRef, ", ", aggregateKind(op.kind), ", ",
                  unsignedText(op.column), ", ", terms, ", ", lengths, ", ",
                  countText(op.groups.size()), ", &", out, ");");
}

}  // namespace geas
