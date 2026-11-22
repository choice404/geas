// The lookups the emitters share, see irlookup.hpp
#include "irlookup.hpp"

#include <utility>

#include "emittext.hpp"

namespace geas {

IRLookup::IRLookup(ModuleIR& ir, std::vector<Diagnostic>& diagnostics)
    : ir_{ir}, diagnostics_{diagnostics} {}

void IRLookup::fault(std::int64_t lo, std::int64_t hi, std::string message) const {
    diagnostics_.push_back(Diagnostic{lo, hi, std::move(message)});
}

void IRLookup::unsupported(std::int64_t lo, std::int64_t hi, std::string_view what) const {
    fault(lo, hi, joined("codegen: not yet supported: ", what));
}

std::vector<const IRContract*> IRLookup::publicContracts() const {
    std::vector<const IRContract*> contracts;
    for (const IRContract& contract : ir_.contracts) {
        if (!contract.isInternal) {
            contracts.push_back(&contract);
        }
    }
    return contracts;
}

void IRLookup::checkVersionAttr(const IRContract& contract) const {
    for (const IRAttr& attr : contract.attrs) {
        if (attr.key != "version") {
            continue;
        }
        const Expr& value = bodies().expr(attr.value);
        if (std::holds_alternative<IntLiteral>(value.kind)) {
            return;
        }
        fault(value.lo, value.hi, "codegen: the version attribute must be an integer literal");
    }
}

TyKind IRLookup::kindOf(TyId type) const {
    return type.isSet() ? types().kindOf(type) : TyKind::Unknown;
}

std::optional<IRGlobalKind> IRLookup::namedKind(TyId type) const {
    if (kindOf(type) != TyKind::Named) {
        return std::nullopt;
    }
    const IRGlobal* global = ir_.global(types().nameOf(type));
    if (global == nullptr) {
        return std::nullopt;
    }
    return global->kind;
}

const IRContract* IRLookup::contractOf(TyId type) const {
    if (kindOf(type) != TyKind::Contract) {
        return nullptr;
    }
    const IRGlobal* global = ir_.global(types().nameOf(type));
    if (global == nullptr || global->kind != IRGlobalKind::Contract || global->index < 0) {
        return nullptr;
    }
    return &ir_.contracts[static_cast<std::size_t>(global->index)];
}

const IRSum* IRLookup::sumOf(TyId type) const {
    if (namedKind(type) != IRGlobalKind::Sum) {
        return nullptr;
    }
    const IRGlobal* global = ir_.global(types().nameOf(type));
    return global->index < 0 ? nullptr : &ir_.sums[static_cast<std::size_t>(global->index)];
}

const IRRecord* IRLookup::recordOf(TyId type) const {
    if (namedKind(type) != IRGlobalKind::Record) {
        return nullptr;
    }
    return ir_.record(types().nameOf(type));
}

std::optional<FieldSlot> IRLookup::fieldOf(std::string_view record,
                                           std::string_view field) const {
    const IRRecord* found = ir_.record(record);
    if (found == nullptr) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < found->fields.size(); ++i) {
        if (found->fields[i].name == field) {
            return FieldSlot{static_cast<std::int64_t>(i), found->fields[i].type};
        }
    }
    return std::nullopt;
}

std::optional<VariantSlot> IRLookup::variantOf(std::string_view name) const {
    const IRGlobal* global = ir_.global(name);
    if (global == nullptr || global->kind != IRGlobalKind::Variant || global->index < 0 ||
        global->variant < 0) {
        return std::nullopt;
    }
    const IRSum& sum = ir_.sums[static_cast<std::size_t>(global->index)];
    const IRVariant& variant = sum.variants[static_cast<std::size_t>(global->variant)];
    return VariantSlot{global->variant, &variant, &sum};
}

std::string_view IRLookup::tagOf(TyId type) const {
    switch (kindOf(type)) {
        // Duration and Time cross as Int, milliseconds and epoch milliseconds
        case TyKind::Int:
        case TyKind::Duration:
        case TyKind::Time: return "GEAS_TY_INT";
        case TyKind::UInt: return "GEAS_TY_UINT";
        case TyKind::Float: return "GEAS_TY_FLOAT";
        case TyKind::Bool: return "GEAS_TY_BOOL";
        case TyKind::Byte: return "GEAS_TY_BYTE";
        case TyKind::Char: return "GEAS_TY_CHAR";
        case TyKind::String: return "GEAS_TY_STRING";
        case TyKind::Bytes: return "GEAS_TY_BYTES";
        case TyKind::Unit: return "GEAS_TY_UNIT";
        case TyKind::List: return "GEAS_TY_LIST";
        case TyKind::Map: return "GEAS_TY_MAP";
        case TyKind::Tuple: return "GEAS_TY_TUPLE";
        case TyKind::Option: return "GEAS_TY_OPTION";
        case TyKind::Result: return "GEAS_TY_RESULT";
        case TyKind::Contract: return "GEAS_TY_INSTANCE";
        case TyKind::Pledge: return "GEAS_TY_PLEDGE_REF";
        default: break;
    }
    const std::optional<IRGlobalKind> kind = namedKind(type);
    if (kind == IRGlobalKind::Record) {
        return "GEAS_TY_RECORD";
    }
    if (kind == IRGlobalKind::Sum) {
        return "GEAS_TY_SUM";
    }
    return "";
}

std::string_view IRLookup::unionFieldOf(TyId type) const {
    switch (kindOf(type)) {
        case TyKind::Int:
        case TyKind::Duration:
        case TyKind::Time: return "i";
        case TyKind::UInt: return "u";
        case TyKind::Float: return "f";
        case TyKind::Bool: return "b";
        case TyKind::Byte: return "b";
        case TyKind::Char: return "ch";
        default: return "";
    }
}

}  // namespace geas
