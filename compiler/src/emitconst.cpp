// The constant value of a composite vow default as static data. A record, a
// tuple, and a sum payload lay their slots out in a static GeasValue array,
// a list its elements, an Option or a Result its payload in a static box,
// and an empty map is its key tag alone. Every array and box is emitted
// ahead of the value that points at it, so the descriptor's default is one
// initializer whose pointers all reach into the module image, and sign deep
// copies it onto the instance the way it copies a string default
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

constexpr int tagSome = 1;
constexpr int tagOk = 0;
constexpr int tagErr = 1;

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

// The initializer of a value whose payload is a slot array, NULL when empty
std::string slotsText(std::string_view tag, std::int64_t variant, std::string_view array,
                      std::size_t count, std::string_view elementTag) {
    const std::string data = count == 0 ? std::string{"NULL"} : joined("(void*)", array);
    return joined("{ .ty = ", tag, ", .tag = ", decimal(variant), ", .as = { .list = { .data = ",
                  data, ", .len = ", countOf(count), ", .cap = ", countOf(count),
                  ", .elem_ty = ", elementTag, " } } }");
}

}  // namespace

// A fresh static symbol for one array or box of a constant default
std::string CEmitter::constSymbol(std::string_view stem) {
    return joined(stem, "_d", decimal(nextConstant_++));
}

// Emits the static array behind a run of slots and returns its symbol
std::string CEmitter::emitConstSlots(std::string_view stem, const std::vector<std::string>& slots) {
    if (slots.empty()) {
        return {};
    }
    std::string symbol = constSymbol(stem);
    top(joined("static const GeasValue ", symbol, "[] = {"));
    for (const std::string& slot : slots) {
        top(joined("    ", slot, ","));
    }
    top("};");
    return symbol;
}

// The box an Option's Some or a Result's arm points at
std::string CEmitter::constBoxed(std::string_view stem, ExprId inner, TyId innerType,
                                 std::string_view tag, int variant) {
    const std::string payload = constValueText(stem, inner, innerType);
    const std::string symbol = constSymbol(stem);
    top(joined("static const GeasValue ", symbol, " = ", payload, ";"));
    return joined("{ .ty = ", tag, ", .tag = ", decimal(variant), ", .as = { .box = (void*)&",
                  symbol, " } }");
}

// A record literal's slots in declaration order
std::string CEmitter::constRecord(std::string_view stem, const RecordLiteral& record) {
    const RecordSig* sig = lookup_.sigs().record(record.name);
    std::vector<std::string> slots;
    for (std::size_t i = 0; sig != nullptr && i < sig->fields.size(); ++i) {
        const FieldSig& field = sig->fields[i];
        for (const FieldInit& init : record.fields) {
            if (init.name == field.name) {
                slots.push_back(constValueText(stem, init.value, field.type));
            }
        }
    }
    const std::string array = emitConstSlots(stem, slots);
    return slotsText("GEAS_TY_RECORD", 0, array, slots.size(), "0");
}

// A sum variant, bare or with its payload in positional order
std::string CEmitter::constVariant(std::string_view stem, std::string_view name,
                                   const std::vector<Argument>& args) {
    const std::optional<VariantSlot> variant = lookup_.variantOf(name);
    if (!variant) {
        return "{ .ty = GEAS_TY_SUM, .tag = 0, .as = { .i = 0 } }";
    }
    const std::vector<FieldSig>& fields = variant->sig->fields;
    std::vector<std::string> slots;
    for (std::size_t i = 0; i < args.size() && i < fields.size(); ++i) {
        slots.push_back(constValueText(stem, args[i].value, fields[i].type));
    }
    const std::string array = emitConstSlots(stem, slots);
    return slotsText("GEAS_TY_SUM", variant->index, array, slots.size(), "0");
}

// A list's elements, its element tag the checked element type's
std::string CEmitter::constList(std::string_view stem, const std::vector<ExprId>& items,
                                TyId type) {
    const TyNode node = nodeOf(type);
    const TyId element = node.args.empty() ? unknown() : node.args[0];
    std::vector<std::string> slots;
    for (const ExprId item : items) {
        slots.push_back(constValueText(stem, item, element));
    }
    const std::string array = emitConstSlots(stem, slots);
    const std::string_view elementTag = lookup_.tagOf(element);
    return slotsText("GEAS_TY_LIST", 0, array, slots.size(),
                     elementTag.empty() ? "GEAS_TY_UNIT" : elementTag);
}

// A tuple's slots in order, each against its own slot type
std::string CEmitter::constTuple(std::string_view stem, const std::vector<ExprId>& items,
                                 TyId type) {
    const TyNode node = nodeOf(type);
    std::vector<std::string> slots;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const TyId slot = i < node.args.size() ? node.args[i] : unknown();
        slots.push_back(constValueText(stem, items[i], slot));
    }
    const std::string array = emitConstSlots(stem, slots);
    return slotsText("GEAS_TY_TUPLE", 0, array, slots.size(), "0");
}

// Some, Ok, or Err around a constant payload
std::string CEmitter::constWrap(std::string_view stem, const WrapExpr& wrap, TyId type) {
    const TyNode node = nodeOf(type);
    if (wrap.kind == WrapKind::Some) {
        const TyId inner = node.args.empty() ? unknown() : node.args[0];
        return constBoxed(stem, wrap.inner, inner, "GEAS_TY_OPTION", tagSome);
    }
    const bool isOk = wrap.kind == WrapKind::Ok;
    const std::size_t arm = isOk ? 0 : 1;
    const TyId inner = arm < node.args.size() ? node.args[arm] : unknown();
    return constBoxed(stem, wrap.inner, inner, "GEAS_TY_RESULT", isOk ? tagOk : tagErr);
}

// List<T>(..), Tuple<..>(..), Option<T>(..), and Result<T, E>(r)
std::string CEmitter::constGeneric(std::string_view stem, const GenericNewExpr& ctor, TyId type) {
    std::vector<ExprId> values;
    for (const Argument& arg : ctor.args) {
        values.push_back(arg.value);
    }
    const TyNode node = nodeOf(type);
    switch (node.kind) {
        case TyKind::List: return constList(stem, values, type);
        case TyKind::Tuple: return constTuple(stem, values, type);
        case TyKind::Result: return constValueText(stem, values.front(), type);
        default: break;
    }
    if (values.empty()) {
        return "{ .ty = GEAS_TY_OPTION, .tag = 0, .as = { .box = NULL } }";
    }
    return constBoxed(stem, values.front(), node.args[0], "GEAS_TY_OPTION", tagSome);
}

// A composite constant by its expression form; a scalar literal goes
// through the descriptor's scalar spelling
std::string CEmitter::constValueText(std::string_view stem, ExprId id, TyId type) {
    const Expr& expr = ast().expr(id);
    const ExprKind& kind = expr.kind;
    if (const auto* record = std::get_if<RecordLiteral>(&kind)) {
        return constRecord(stem, *record);
    }
    if (const auto* call = std::get_if<CallExpr>(&kind)) {
        const auto* callee = std::get_if<Identifier>(&ast().expr(call->callee).kind);
        return constVariant(stem, callee == nullptr ? std::string_view{} : callee->name,
                            call->args);
    }
    if (const auto* ident = std::get_if<Identifier>(&kind)) {
        if (lookup_.variantOf(ident->name)) {
            return constVariant(stem, ident->name, {});
        }
        return "{ .ty = GEAS_TY_UNIT, .tag = 0, .as = { .i = 0 } }";
    }
    if (const auto* wrap = std::get_if<WrapExpr>(&kind)) {
        return constWrap(stem, *wrap, type);
    }
    if (const auto* list = std::get_if<ListExpr>(&kind)) {
        return constList(stem, list->elements, type);
    }
    if (const auto* tuple = std::get_if<TupleExpr>(&kind)) {
        return constTuple(stem, tuple->elements, type);
    }
    if (const auto* ctor = std::get_if<GenericNewExpr>(&kind)) {
        return constGeneric(stem, *ctor, lowering_.lower(ctor->type, expr.lo, expr.hi));
    }
    return constLeafText(expr, type);
}

// None, an empty map, or a scalar literal
std::string CEmitter::constLeafText(const Expr& expr, TyId type) {
    if (std::holds_alternative<NoneExpr>(expr.kind)) {
        return "{ .ty = GEAS_TY_OPTION, .tag = 0, .as = { .box = NULL } }";
    }
    if (const auto* ctor = std::get_if<MapNewExpr>(&expr.kind)) {
        const TyNode node = nodeOf(lowering_.lower(ctor->type, expr.lo, expr.hi));
        const std::string_view key = node.args.empty() ? "GEAS_TY_UNIT" : lookup_.tagOf(node.args[0]);
        return slotsText("GEAS_TY_MAP", 0, {}, 0, key);
    }
    return scalarConstText(expr, type);
}

}  // namespace geas
