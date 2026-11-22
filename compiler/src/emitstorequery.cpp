// Spelling Store.query and the term arrays every predicate taking Store
// operation shares. The lowering already folded each predicate into its
// groups, an OR of AND groups with every negation in its comparisons. A
// single group keeps the where, ordered, and page primitives; more than one
// rides geas_store_select, the groups flattened into one term array beside
// a parallel array of group lengths
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

constexpr std::string_view noOrder = "GEAS_STORE_NO_ORDER";
constexpr std::string_view ascending = "0u";
constexpr std::string_view descending = "1u";
constexpr std::string_view noLimit = "NULL";

std::string unsignedText(std::int64_t value) {
    return joined(decimal(value), "u");
}

std::string countText(std::size_t count) {
    return unsignedText(static_cast<std::int64_t>(count));
}

std::string_view comparisonName(BinaryOp op) {
    switch (op) {
        case BinaryOp::Eq: return "GEAS_CMP_EQ";
        case BinaryOp::Ne: return "GEAS_CMP_NE";
        case BinaryOp::Lt: return "GEAS_CMP_LT";
        case BinaryOp::Le: return "GEAS_CMP_LE";
        case BinaryOp::Gt: return "GEAS_CMP_GT";
        default: return "GEAS_CMP_GE";
    }
}

}  // namespace

// One comparison as its GeasStoreTerm initializer, { column, comparison,
// &value }, the value in a fresh temporary the initializer borrows
std::string CEmitter::genStoreTerm(const LStoreTerm& term) {
    const CValue value = genExpr(term.value);
    return joined("{ ", unsignedText(term.column), ", ", comparisonName(term.op), ", &", value.name,
                  " }");
}

// Emits one C array declaration from initializers already formatted
void CEmitter::emitInitArray(std::string_view declaration, std::string_view array,
                             const std::vector<std::string>& items) {
    std::string text = joined(declaration, array, "[] = { ");
    for (std::size_t i = 0; i < items.size(); ++i) {
        text.append(i > 0 ? ", " : "");
        text.append(items[i]);
    }
    text.append(" };");
    line(text);
}

// One AND group as a GeasStoreTerm array, its name
std::string CEmitter::genTermArray(const std::vector<LStoreTerm>& terms) {
    std::vector<std::string> items;
    for (const LStoreTerm& term : terms) {
        items.push_back(genStoreTerm(term));
    }
    std::string array = freshName();
    emitInitArray("GeasStoreTerm ", array, items);
    return array;
}

// Every group flattened into one GeasStoreTerm array and a parallel
// uint32_t length array. Returns the term array's name and hands the length
// array's back through lengths
std::string CEmitter::genGroupArrays(const LStoreOp& op, std::string& lengths) {
    std::vector<std::string> items;
    std::vector<std::string> sizes;
    for (const std::vector<LStoreTerm>& group : op.groups) {
        for (const LStoreTerm& term : group) {
            items.push_back(genStoreTerm(term));
        }
        sizes.push_back(countText(group.size()));
    }
    std::string array = freshName();
    emitInitArray("GeasStoreTerm ", array, items);
    lengths = freshName();
    emitInitArray("uint32_t ", lengths, sizes);
    return array;
}

// A grouped predicate onto geas_store_select
void CEmitter::genStoreSelect(const LStoreOp& op, std::string_view schemaRef, std::string_view out,
                              std::string_view status, std::string_view limitRef) {
    const bool isOrdered = op.kind != LStoreKind::Where;
    const std::string order = isOrdered ? unsignedText(op.column) : std::string{noOrder};
    const std::string_view direction = op.isDescending ? descending : ascending;
    std::string lengths;
    const std::string terms = genGroupArrays(op, lengths);
    line(joined("GeasStatus ", status, " = geas_store_select(cc, ", schemaRef, ", ", terms, ", ",
                lengths, ", ", countText(op.groups.size()), ", ", order, ", ", direction, ", ",
                limitRef, ", &", out, ");"));
    returnUnlessOk(status);
}

// The query forms: a predicate, a predicate ordered by a column, those two
// bounded by a count, and the equality form
void CEmitter::genStoreQuery(const LStoreOp& op, std::string_view schemaRef, std::string_view out,
                             std::string_view status) {
    if (op.isGrouped && op.kind != LStoreKind::Page && op.kind != LStoreKind::Equal) {
        genStoreSelect(op, schemaRef, out, status, noLimit);
        return;
    }
    std::string callText;
    if (op.kind == LStoreKind::Equal) {
        const CValue value = genExpr(op.operands[0]);
        callText = joined("geas_store_query_eq(cc, ", schemaRef, ", ", unsignedText(op.column),
                          ", &", value.name, ", &", out, ");");
    } else if (op.kind == LStoreKind::Page) {
        callText = genStorePage(op, schemaRef, out, status);
        if (callText.empty()) {
            return;
        }
    } else {
        const std::string terms = genTermArray(op.groups.front());
        const std::string size = countText(op.groups.front().size());
        callText = op.kind == LStoreKind::Where
            ? joined("geas_store_query_where(cc, ", schemaRef, ", ", terms, ", ", size, ", &", out,
                     ");")
            : joined("geas_store_query_ordered(cc, ", schemaRef, ", ", terms, ", ", size, ", ",
                     unsignedText(op.column), ", ", op.isDescending ? descending : ascending, ", &",
                     out, ");");
    }
    line(joined("GeasStatus ", status, " = ", callText));
    returnUnlessOk(status);
}

// The bounded form: a grouped predicate takes the count first and lands on
// geas_store_select itself, answering empty; a single group lands its terms,
// then the count, and answers the page primitive's call
std::string CEmitter::genStorePage(const LStoreOp& op, std::string_view schemaRef,
                                   std::string_view out, std::string_view status) {
    if (op.isGrouped) {
        const CValue count = genExpr(*op.limit);
        genStoreSelect(op, schemaRef, out, status, joined("&", count.name));
        return "";
    }
    const std::string terms = genTermArray(op.groups.front());
    const CValue count = genExpr(*op.limit);
    return joined("geas_store_query_page(cc, ", schemaRef, ", ", terms, ", ",
                  countText(op.groups.front().size()), ", ", unsignedText(op.column), ", ",
                  op.isDescending ? descending : ascending, ", &", count.name, ", &", out, ");");
}

}  // namespace geas
