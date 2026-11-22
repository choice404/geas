// The descriptor tables of one contract: the schema columns, the vows with
// their defaults, the pledges with their mangled names, the subcontract
// flag bytes, and the contract descriptor that points at all of them. A
// table the contract has no entries for is not emitted and the descriptor
// references NULL in its place
#include "emitc.hpp"
#include "emittext.hpp"
#include "hash.hpp"

namespace geas {

namespace {

// Whether a vow default is static data the table points at rather than one
// union arm of its own: every composite, and Unit, whose one value has none
bool isStaticComposite(TyKind kind) {
    switch (kind) {
        case TyKind::Named:
        case TyKind::List:
        case TyKind::Map:
        case TyKind::Tuple:
        case TyKind::Option:
        case TyKind::Result:
        case TyKind::Unit: return true;
        default: return false;
    }
}

constexpr std::string_view noDefaultText = "{ .ty = GEAS_TY_UNIT, .tag = 0, .as = { .i = 0 } }";

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

// A table's symbol when it has entries, NULL when it was not emitted
std::string tableRef(std::string_view contract, std::string_view suffix, std::int64_t count) {
    return count > 0 ? joined(contractStem(contract), suffix) : std::string{"NULL"};
}

// The row record of a schema, null when no record carries it
const IRRecord* schemaRow(const ModuleIR& ir, const IRSchema& schema) {
    return schema.record < 0 ? nullptr : &ir.records[static_cast<std::size_t>(schema.record)];
}

// The number a scalar literal carries, a Bool as 0 or 1 and a Char as its
// scalar
std::int64_t literalNumber(const Expr& literal) {
    if (const auto* integer = std::get_if<IntLiteral>(&literal.kind)) {
        return integer->value;
    }
    if (const auto* boolean = std::get_if<BoolLiteral>(&literal.kind)) {
        return boolean->value ? 1 : 0;
    }
    if (const auto* character = std::get_if<CharLiteral>(&literal.kind)) {
        return character->scalar;
    }
    if (const auto* duration = std::get_if<DurationLiteral>(&literal.kind)) {
        return duration->milliseconds;
    }
    return 0;
}

}  // namespace

// Emits one GeasSchemaCol array per schema, its columns in declaration
// order at their scalar tags, then the GeasSchemaDesc array the contract
// descriptor points at. The row shape is read back from the schema's record
// signature, the one the row record and the shape hash share
void CEmitter::emitSchemas(const IRContract& contract) {
    if (contract.schemas.empty()) {
        return;
    }
    const std::string stem = contractStem(contract.name);
    for (const IRSchema& schema : contract.schemas) {
        top(joined("static const GeasSchemaCol ", stem, "_", schema.name, "_cols[] = {"));
        const IRRecord* row = schemaRow(lookup_.ir(), schema);
        for (std::size_t i = 0; row != nullptr && i < row->fields.size(); ++i) {
            const FieldSig& column = row->fields[i];
            top(joined("    { \"", column.name, "\", ", lookup_.tagOf(column.type), " },"));
        }
        top("};");
        top("");
    }
    top(joined("static const GeasSchemaDesc ", stem, "_schemas[] = {"));
    for (const IRSchema& schema : contract.schemas) {
        const IRRecord* row = schemaRow(lookup_.ir(), schema);
        const std::size_t columns = row == nullptr ? 0 : row->fields.size();
        top(joined("    { \"", schema.name, "\", ", countOf(columns), ", ", stem, "_", schema.name,
                   "_cols },"));
    }
    top("};");
    top("");
}

// The initializer of one scalar literal, negated or not, as its type's arm
std::string CEmitter::scalarConstText(const Expr& expr, TyId type) const {
    const Expr* literal = &expr;
    bool isNegated = false;
    if (const auto* unary = std::get_if<UnaryExpr>(&literal->kind)) {
        isNegated = true;
        literal = &bodies().expr(unary->operand);
    }
    std::string value;
    if (kindOf(type) == TyKind::String) {
        const auto* text = std::get_if<StringLiteral>(&literal->kind);
        const CString lowered = cString(text == nullptr ? std::string_view{} : text->body);
        value = joined(".s = { (uint8_t*)", lowered.literal, ", ", decimal(lowered.length), " }");
    } else if (kindOf(type) == TyKind::Float) {
        const auto* number = std::get_if<FloatLiteral>(&literal->kind);
        const std::string spelling =
            number == nullptr ? decimal(literalNumber(*literal)) : cFloat(number->spelling);
        value = joined(".f = ", isNegated ? "-" : "", spelling);
    } else {
        const std::int64_t number = literalNumber(*literal);
        value =
            joined(".", lookup_.unionFieldOf(type), " = ", cInteger(isNegated ? -number : number));
    }
    return joined("{ .ty = ", lookup_.tagOf(type), ", .tag = 0, .as = { ", value, " } }");
}

// The default initializers of every vow, a composite one's static arrays
// and boxes emitted ahead of the table that points at them
std::vector<std::string> CEmitter::vowDefaultTexts(const IRContract& contract) {
    const std::string stem = contractStem(contract.name);
    std::vector<std::string> texts;
    for (const IRVow& vow : contract.vows) {
        const TyId type = vow.type;
        if (!vow.init) {
            texts.emplace_back(noDefaultText);
        } else if (isStaticComposite(kindOf(type))) {
            texts.push_back(constValueText(stem, *vow.init, type));
        } else {
            texts.push_back(scalarConstText(bodies().expr(*vow.init), type));
        }
    }
    return texts;
}

// Emits the vow descriptor table of one contract. Every type the checker
// admits for a vow is carried, a scalar or a string in its own arm and a
// composite as a value whose storage is static data in the module
void CEmitter::emitVows(const IRContract& contract) {
    if (contract.vows.empty()) {
        return;
    }
    for (const IRVow& vow : contract.vows) {
        if (kindOf(vow.type) == TyKind::Contract) {
            lookup_.unsupported(vow.lo, vow.hi, "a vow of this type in a compiled module");
        }
    }
    const std::vector<std::string> defaults = vowDefaultTexts(contract);
    top(joined("static const GeasVowDesc ", contractStem(contract.name), "_vows[] = {"));
    for (std::size_t i = 0; i < contract.vows.size(); ++i) {
        const IRVow& vow = contract.vows[i];
        top(joined("    { \"", vow.name, "\", ", lookup_.tagOf(vow.type), ", ", vow.init ? "1" : "0",
                   ", ", defaults[i], " },"));
    }
    top("};");
    top("");
}

// The pledge table, every pledge body or not in declaration order. An
// abstract pledge carries NULL where a compiled one carries its thunk
void CEmitter::emitPledgeTable(const IRContract& contract) {
    if (contract.pledges.empty() && contract.signals.empty()) {
        return;
    }
    top(joined("static const GeasPledgeDesc ", contractStem(contract.name), "_pledges[] = {"));
    for (const IRPledge& pledge : contract.pledges) {
        const std::string_view thunk = pledge.body ? std::string_view{pledge.mangled} : "NULL";
        top(joined("    { \"", pledge.name, "\", \"", pledge.mangled, "\", ",
                   countOf(pledge.params.size()), ", ", thunk, ", ", decimal(pledge.subOrdinal),
                   " },"));
    }
    // A signal's row: nothing runs and nothing binds, so no thunk and no
    // mangled name, and its kind byte marks it
    for (const IRSignal& signal : contract.signals) {
        top(joined("    { \"", signal.name, "\", NULL, ", countOf(signal.params.size()), ", NULL, ",
                   decimal(signal.subOrdinal), " },"));
    }
    top("};");
    top("");
}

// The subcontract flag bytes, one per subcontract in declaration order. The
// array is emitted only when a subcontract wears the transactional modifier,
// so a contract without one references NULL
std::string CEmitter::emitSubFlags(const IRContract& contract) {
    bool hasTransactional = false;
    for (const IRSub& sub : contract.subs) {
        hasTransactional = hasTransactional || sub.isTransactional;
    }
    if (!hasTransactional) {
        return "NULL";
    }
    top(joined("static const uint8_t ", contractStem(contract.name), "_sub_flags[] = {"));
    for (const IRSub& sub : contract.subs) {
        top(joined("    ", sub.isTransactional ? "GEAS_SUB_TRANSACTIONAL" : "0", ","));
    }
    top("};");
    top("");
    return joined(contractStem(contract.name), "_sub_flags");
}

void CEmitter::emitDescriptor(const IRContract& contract, const RequirementCounts& counts,
                              std::string_view subFlagsRef, const std::vector<std::string>& tail) {
    const std::string& name = contract.name;
    const auto pledges =
        static_cast<std::int64_t>(contract.pledges.size() + contract.signals.size());
    const auto vows = static_cast<std::int64_t>(contract.vows.size());
    const auto schemas = static_cast<std::int64_t>(contract.schemas.size());
    top(joined("static const GeasContractDesc ", contractStem(name), " = {"));
    top(joined("    \"", name, "\", 0x", hashHex16(contract.shapeHash), "ULL,"));
    top(joined("    ", decimal(contract.version), ", ", decimal(pledges), ", ",
               tableRef(name, "_pledges", pledges), ","));
    top(joined("    ", decimal(vows), ", ", tableRef(name, "_vows", vows), ","));
    top(joined("    ", decimal(counts.subs), ", ", tableRef(name, "_subs", counts.subs), ", ",
               decimal(counts.atoms), ","));
    top(joined("    ", tableRef(name, "_atoms", counts.atoms), ", ", counts.hasBlock ? "1" : "0",
               ","));
    top(joined("    ", decimal(counts.fulfill), ", ", decimal(counts.partial), ", ",
               decimal(counts.breakLine), ","));
    top(joined("    ", tableRef(name, "_rf", counts.fulfill), ", ",
               tableRef(name, "_rp", counts.partial), ", ", tableRef(name, "_rb", counts.breakLine),
               ","));
    top(joined("    ", decimal(schemas), ", ", tableRef(name, "_schemas", schemas), ","));
    top(joined("    ", subFlagsRef, ","));
    for (const std::string& text : tail) {
        top(text);
    }
    top("};");
    top("");
}


namespace {

// The owner tag every declared attribute row carries
constexpr std::string_view contractOwner = "GEAS_ATTR_CONTRACT";
constexpr std::string_view subOwner = "GEAS_ATTR_SUBCONTRACT";
constexpr std::string_view pledgeOwner = "GEAS_ATTR_PLEDGE";
constexpr std::string_view signalOwner = "GEAS_ATTR_SIGNAL";
constexpr std::string_view remedyOwner = "GEAS_ATTR_REMEDY";

// The symbol attribute of a declaration, null when it names none
const IRAttr* symbolAttr(const std::vector<IRAttr>& attrs) {
    for (const IRAttr& attr : attrs) {
        if (attr.key == "symbol") {
            return &attr;
        }
    }
    return nullptr;
}

bool hasAnySymbol(const std::vector<const IRAttr*>& rows) {
    for (const IRAttr* row : rows) {
        if (row != nullptr) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::string CEmitter::attrValueText(ExprId value) const {
    const Expr* literal = &bodies().expr(value);
    const auto* unary = std::get_if<UnaryExpr>(&literal->kind);
    const bool isNegative = unary != nullptr;
    if (isNegative) literal = &bodies().expr(unary->operand);
    const std::string sign = isNegative ? "-" : "";
    std::string tag = "GEAS_TY_INT";
    std::string arm;
    if (const auto* integer = std::get_if<IntLiteral>(&literal->kind)) {
        arm = joined(".i = ", sign, cInteger(integer->value));
    } else if (const auto* duration = std::get_if<DurationLiteral>(&literal->kind)) {
        arm = joined(".i = ", sign, cInteger(duration->milliseconds));
    } else if (const auto* number = std::get_if<FloatLiteral>(&literal->kind)) {
        tag = "GEAS_TY_FLOAT";
        arm = joined(".f = ", sign, cFloat(number->spelling));
    } else if (const auto* boolean = std::get_if<BoolLiteral>(&literal->kind)) {
        tag = "GEAS_TY_BOOL";
        arm = joined(".b = ", boolean->value ? "1" : "0");
    } else if (const auto* text = std::get_if<StringLiteral>(&literal->kind)) {
        tag = "GEAS_TY_STRING";
        const CString lowered = cString(text->body);
        arm = joined(".s = { (uint8_t*)", lowered.literal, ", ", decimal(lowered.length), " }");
    }
    return joined("{ .ty = ", tag, ", .as = { ", arm, " } }");
}

void CEmitter::appendAttrEntries(const std::vector<IRAttr>& attrs, std::string_view owner,
                                 std::size_t index, std::vector<std::string>& entries) const {
    for (const IRAttr& attr : attrs) {
        if (attr.isBuiltin) continue;
        entries.push_back(joined("    { ", owner, ", ",
                                 decimal(static_cast<std::int64_t>(index)), ", \"", attr.key,
                                 "\", ", attrValueText(attr.value), " },"));
    }
}

void CEmitter::emitAttrTail(const IRContract& contract, std::vector<std::string>& tail) {
    std::vector<std::string> entries;
    appendAttrEntries(contract.attrs, contractOwner, 0, entries);
    for (std::size_t i = 0; i < contract.pledges.size(); ++i) {
        appendAttrEntries(contract.pledges[i].attrs, pledgeOwner, i, entries);
    }
    for (std::size_t i = 0; i < contract.subs.size(); ++i) {
        appendAttrEntries(contract.subs[i].attrs, subOwner, i, entries);
    }
    for (std::size_t i = 0; i < contract.signals.size(); ++i) {
        appendAttrEntries(contract.signals[i].attrs, signalOwner, contract.pledges.size() + i,
                          entries);
    }
    for (std::size_t i = 0; i < contract.remedies.size(); ++i) {
        appendAttrEntries(contract.remedies[i].attrs, remedyOwner, i, entries);
    }
    if (entries.empty()) return;
    const std::string symbol = joined(contractStem(contract.name), "_attrs");
    top(joined("static const GeasAttrDesc ", symbol, "[] = {"));
    for (const std::string& entry : entries) top(entry);
    top("};");
    top("");
    tail.push_back(joined("    .nattrs = ", decimal(static_cast<std::int64_t>(entries.size())),
                          ", .attrs = ", symbol, ","));
}

/**
 * Emits one foreign symbol table, a C string per row naming the function the
 * host exports and NULL for a row that names none.
 * @params symbol - the table's symbol, rows - one symbol attribute or null per row
 * @returns {std::string} - the table's symbol, NULL when no row names a symbol
 */
std::string CEmitter::emitSymbolTable(std::string_view symbol,
                                      const std::vector<const IRAttr*>& rows) {
    if (!hasAnySymbol(rows)) {
        return "NULL";
    }
    top(joined("static const char* const ", symbol, "[] = {"));
    for (const IRAttr* row : rows) {
        const auto* text = row == nullptr
                               ? nullptr
                               : std::get_if<StringLiteral>(&bodies().expr(row->value).kind);
        top(text == nullptr ? std::string{"    NULL,"}
                            : joined("    ", cString(text->body).literal, ","));
    }
    top("};");
    top("");
    return std::string{symbol};
}

/**
 * Emits the foreign symbol tables of one contract: one row per pledges table
 * row, signals included and always NULL, and one per remedy, each naming the
 * symbol its abi and symbol attributes bind it to.
 * @params contract - the contract
 * @returns {std::string} - the descriptor line naming the tables, empty when no pledge and no
 * remedy names a symbol
 */
std::string CEmitter::emitForeignSymbols(const IRContract& contract) {
    std::vector<const IRAttr*> pledges;
    for (const IRPledge& pledge : contract.pledges) {
        pledges.push_back(pledge.body ? nullptr : symbolAttr(pledge.attrs));
    }
    pledges.resize(contract.pledges.size() + contract.signals.size(), nullptr);
    std::vector<const IRAttr*> remedies;
    for (const IRRemedy& remedy : contract.remedies) {
        remedies.push_back(remedy.body ? nullptr : symbolAttr(remedy.attrs));
    }
    if (!hasAnySymbol(pledges) && !hasAnySymbol(remedies)) {
        return "";
    }
    const std::string stem = contractStem(contract.name);
    const std::string pledgeTable = emitSymbolTable(joined(stem, "_pledge_symbols"), pledges);
    const std::string remedyTable = emitSymbolTable(joined(stem, "_remedy_symbols"), remedies);
    return joined("    .pledge_symbols = ", pledgeTable, ", .remedy_symbols = ", remedyTable, ",");
}

}  // namespace geas
