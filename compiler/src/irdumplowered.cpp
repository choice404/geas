// The lowered expressions of the dump-ir listing, one node a line with its
// type, children indented under it in the order they run. A local prints as
// %N and its source name, the same local carrying the same number wherever
// it is bound or read, see irdumper.hpp
#include <array>

#include "emittext.hpp"
#include "irdumper.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

constexpr std::array arithNames = {"add", "sub", "mul", "div", "mod", "eq", "ne",
                                   "lt",  "le",  "gt",  "ge",  "and", "or"};

constexpr std::array equalModes = {"scalar", "string", "deep", "unit"};

constexpr std::array storeKinds = {"find", "update", "delete", "insert", "count",
                                   "sum",  "min",    "max",    "avg",    "where",
                                   "ordered", "page", "equal"};

constexpr int hexBase = 16;
constexpr unsigned char firstPrintable = 32;
constexpr unsigned char lastPrintable = 126;

std::string_view opName(BinaryOp op) {
    return arithNames[static_cast<std::size_t>(op)];
}

// Raw bytes quoted, printable ASCII as itself and every other byte as \xHH
std::string bytesText(std::string_view bytes) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out{"\""};
    for (const char c : bytes) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= firstPrintable && byte <= lastPrintable && byte != '"' && byte != '\\') {
            out.push_back(c);
            continue;
        }
        out.append("\\x");
        out.push_back(digits[byte / hexBase]);
        out.push_back(digits[byte % hexBase]);
    }
    out.push_back('"');
    return out;
}

std::string literalText(const LLiteral& literal) {
    switch (literal.kind) {
        case LLiteralKind::Integer: return joined("int ", decimal(literal.value));
        case LLiteralKind::Scalar: return joined("char ", decimal(literal.value));
        case LLiteralKind::Float: return joined("float ", literal.spelling);
        case LLiteralKind::Bool: return literal.value != 0 ? "bool true" : "bool false";
    }
    return "int";
}

std::string_view instanceOpName(LInstanceOp op) {
    switch (op) {
        case LInstanceOp::Break: return "break";
        case LInstanceOp::Status: return "status";
        case LInstanceOp::Park: return "park";
        case LInstanceOp::Partial: return "partial";
    }
    return "break";
}

std::string_view bytesOpName(LBytesOp op) {
    switch (op) {
        case LBytesOp::FromList: return "bytes";
        case LBytesOp::Text: return "text";
        case LBytesOp::ToList: return "byte_list";
    }
    return "bytes";
}

std::string_view lenName(LLenMode mode) {
    switch (mode) {
        case LLenMode::List: return "len list";
        case LLenMode::Map: return "len map";
        case LLenMode::Bytes: return "len bytes";
    }
    return "len list";
}

}  // namespace

std::string IRDumper::localText(LocalId local) const {
    const LLocal& entry = ir_.lowered.local(local);
    return joined("%", decimal(local.index), entry.name.empty() ? "" : " ", entry.name);
}

// The head of one lowered expression line, its operation and its own leaves
std::string IRDumper::loweredHead(const LExprKind& kind) const {
    return std::visit(
        Overloaded{
            [](const LLiteral& n) { return literalText(n); },
            [](const LString& n) { return joined("string ", bytesText(n.bytes)); },
            [](const LUnit&) { return std::string{"unit"}; },
            [](const LNone&) { return std::string{"none"}; },
            [this](const LLocalRead& n) { return joined("local ", localText(n.local)); },
            [](const LSlotRead& n) { return joined("slot ", decimal(n.slot)); },
            [](const LVowRead& n) { return joined("vow ", n.name, " borrowed"); },
            [](const LPriorVow& n) { return joined("prior vow ", decimal(n.index)); },
            [](const LNow&) { return std::string{"now"}; },
            [](const LDeepCopy&) { return std::string{"deep copy"}; },
            [](const LCopyHome&) { return std::string{"copy home"}; },
            [](const LField& n) { return joined("field ", decimal(n.index)); },
            [](const LListIndex&) { return std::string{"list index checked"}; },
            [](const LBytesIndex&) { return std::string{"bytes index checked"}; },
            [](const LMapLookup&) { return std::string{"map lookup copied"}; },
            [](const LArith& n) {
                const bool isFloat = n.mode == LArithMode::Float;
                return joined(isFloat ? "float " : "checked ", opName(n.op),
                              n.hasLeastGuard && !isFloat ? " least guard" : "");
            },
            [](const LNegate& n) {
                return std::string{n.mode == LArithMode::Float ? "float negate" : "checked negate"};
            },
            [](const LNot&) { return std::string{"not"}; },
            [this](const LCompare& n) {
                return joined("compare ", opName(n.op), " on ", typeText(n.operand));
            },
            [](const LEqual& n) {
                return joined(n.isNegated ? "not equal " : "equal ",
                              equalModes[static_cast<std::size_t>(n.mode)]);
            },
            [](const LConcat& n) { return std::string{n.isBytes ? "concat bytes" : "concat string"}; },
            [](const LShortCircuit& n) { return std::string{n.isAnd ? "and then" : "or else"}; },
            [](const LBox& n) {
                return joined("box ", n.kind == LBoxKind::Option ? "option" : "result", " tag ",
                              decimal(n.variant));
            },
            [this](const LListNew& n) { return joined("list new tag ", typeText(n.elementTag)); },
            [](const LTupleNew&) { return std::string{"tuple new"}; },
            [](const LRecordNew& n) { return joined("record new slots ", decimal(n.count)); },
            [](const LVariantNew& n) {
                return joined("variant new tag ", decimal(n.tag), " fields ", decimal(n.fieldCount));
            },
            [this](const LMapNew& n) { return joined("map new key ", typeText(n.key)); },
            [](const LRecast&) { return std::string{"recast"}; },
            [this](const LPropagate& n) {
                return joined("propagate fail tag ", decimal(n.failTag),
                              n.endsLane     ? " ends lane"
                              : n.endsCourse ? " ends course"
                                             : joined(" returns as ", typeText(n.returnAs)));
            },
            [](const LLen& n) { return std::string{lenName(n.mode)}; },
            [](const LBytesConvert& n) { return joined("convert ", bytesOpName(n.op)); },
            [](const LProcessRun&) { return std::string{"process run"}; },
            [](const LClauseCall& n) { return joined("clause call ", n.clause); },
            [](const LSign& n) { return joined("sign ", n.contract); },
            [](const LResume& n) { return joined("resume ", n.contract); },
            [](const LFulfill& n) { return joined("fulfill ", n.pledge); },
            [](const LFulfillValue&) { return std::string{"fulfill through value"}; },
            [](const LPledgeValue& n) { return joined("pledge value ", n.pledge); },
            [](const LInstanceVow& n) { return joined("instance vow ", n.name, " borrowed"); },
            [](const LInstanceCall& n) { return joined("instance ", instanceOpName(n.op)); },
            [](const LSignal& n) { return joined("signal ", n.signal); },
            [](const LStoreOp& n) {
                return joined("store ", storeKinds[static_cast<std::size_t>(n.kind)], " schema ",
                              decimal(n.schema), n.column >= 0 ? joined(" column ", decimal(n.column)) : "",
                              n.isDescending ? " desc" : "", n.isGrouped ? " grouped" : "");
            },
            [](const LMatch&) { return std::string{"match"}; },
            [](const LFault& n) { return joined("fault ", n.message); },
        },
        kind);
}

void IRDumper::dumpLowered(int level, LExprId id) {
    const LExpr& expr = ir_.lowered.expr(id);
    line(level, joined(loweredHead(expr.kind), " : ", typeText(expr.type)));
    dumpLoweredChildren(level + 1, expr.kind);
}

void IRDumper::dumpLoweredList(int level, const std::vector<LExprId>& items) {
    for (const LExprId item : items) {
        dumpLowered(level, item);
    }
}

// The children of one lowered expression, in the order they run
void IRDumper::dumpLoweredChildren(int level, const LExprKind& kind) {
    const auto each = [&](std::initializer_list<LExprId> items) {
        for (const LExprId item : items) dumpLowered(level, item);
    };
    std::visit(
        Overloaded{
            [&](const LDeepCopy& n) { each({n.value}); },
            [&](const LCopyHome& n) { each({n.source}); },
            [&](const LField& n) { each({n.base}); },
            [&](const LListIndex& n) { each({n.base, n.position}); },
            [&](const LBytesIndex& n) { each({n.base, n.position}); },
            [&](const LMapLookup& n) { each({n.base, n.key}); },
            [&](const LArith& n) { each({n.lhs, n.rhs}); },
            [&](const LNegate& n) { each({n.operand}); },
            [&](const LNot& n) { each({n.operand}); },
            [&](const LCompare& n) { each({n.lhs, n.rhs}); },
            [&](const LEqual& n) { each({n.lhs, n.rhs}); },
            [&](const LConcat& n) { each({n.lhs, n.rhs}); },
            [&](const LShortCircuit& n) { each({n.lhs, n.rhs}); },
            [&](const LBox& n) { each({n.payload}); },
            [&](const LListNew& n) { dumpLoweredList(level, n.items); },
            [&](const LTupleNew& n) { dumpLoweredList(level, n.items); },
            [&](const LRecordNew& n) {
                for (const LSlotInit& field : n.fields) {
                    line(level, field.slot >= 0 ? joined("slot ", decimal(field.slot)) : "unstored");
                    dumpLowered(level + 1, field.value);
                }
            },
            [&](const LVariantNew& n) { dumpLoweredList(level, n.args); },
            [&](const LRecast& n) { each({n.value}); },
            [&](const LPropagate& n) { each({n.operand}); },
            [&](const LLen& n) { each({n.subject}); },
            [&](const LBytesConvert& n) { each({n.subject}); },
            [&](const LProcessRun& n) { each({n.command}); },
            [&](const LClauseCall& n) { dumpLoweredList(level, n.args); },
            [&](const LSign& n) {
                for (const LVowBinding& binding : n.bindings) {
                    line(level, joined("vow ", binding.label));
                    dumpLowered(level + 1, binding.value);
                }
            },
            [&](const LResume& n) { each({n.dsn, n.key}); },
            [&](const LFulfill& n) {
                each({n.instance});
                dumpLoweredList(level, n.args);
            },
            [&](const LFulfillValue& n) {
                each({n.callee});
                dumpLoweredList(level, n.args);
            },
            [&](const LPledgeValue& n) { each({n.instance}); },
            [&](const LInstanceVow& n) { each({n.instance}); },
            [&](const LInstanceCall& n) {
                each({n.instance});
                dumpLoweredList(level, n.args);
            },
            [&](const LSignal& n) {
                each({n.instance});
                dumpLoweredList(level, n.args);
            },
            [&](const LStoreOp& n) { dumpStoreOp(level, n); },
            [&](const LMatch& n) { dumpLoweredMatch(level, n); },
            [&](const LFault& n) { dumpLoweredList(level, n.operands); },
            [](const auto&) {},
        },
        kind);
}

// A Store op's operands, its groups of terms, and its limit
void IRDumper::dumpStoreOp(int level, const LStoreOp& op) {
    dumpLoweredList(level, op.operands);
    for (const std::vector<LStoreTerm>& group : op.groups) {
        line(level, "group");
        for (const LStoreTerm& term : group) {
            line(level + 1, joined("term column ", decimal(term.column), " ", opName(term.op)));
            dumpLowered(level + 2, term.value);
        }
    }
    if (op.limit) {
        line(level, "limit");
        dumpLowered(level + 1, *op.limit);
    }
    if (op.fault) {
        line(level, joined("fault ", op.fault->message));
    }
}

}  // namespace geas
