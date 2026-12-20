// Lowering the constructors and the reads: the Option and Result wrappers,
// list, tuple, and record literals, sum variants, field reads, list, Bytes,
// and map indexing, and the propagation operator. A read yields a value, so
// a composite lifted out of a field or a slot is wrapped in its own deep
// copy and mutating it never writes back
#include "emittext.hpp"
#include "lowerbody.hpp"

namespace geas {

namespace {

constexpr int tagSome = 1;
constexpr int tagOk = 0;
constexpr int tagErr = 1;
constexpr std::int64_t optionFailTag = 0;
constexpr std::int64_t resultFailTag = 1;

}  // namespace

LExprId BodyLowering::lowerWrap(const WrapExpr& wrap, TyId want) {
    switch (wrap.kind) {
        case WrapKind::Some: return lowerSome(wrap, want);
        case WrapKind::Mut: return lowerExpr(wrap.inner, want);
        default: return lowerOkErr(wrap, want);
    }
}

LExprId BodyLowering::box(LExprId payload, LBoxKind kind, int variant, TyId type) {
    return make(type, LBox{kind, variant, payload});
}

LExprId BodyLowering::lowerSome(const WrapExpr& wrap, TyId want) {
    const TyNode wanted = nodeOf(want);
    const TyId inner = wanted.kind == TyKind::Option ? wanted.args[0] : TyId{};
    const LExprId payload = lowerExpr(wrap.inner, inner);
    return box(payload, LBoxKind::Option, tagSome, types().option(typeOf(payload)));
}

// Ok and Err take the position's Result when it asked for one, and leave
// the other side unknown when it did not
LExprId BodyLowering::lowerOkErr(const WrapExpr& wrap, TyId want) {
    const bool isOk = wrap.kind == WrapKind::Ok;
    const TyNode wanted = nodeOf(want);
    const bool hasResult = wanted.kind == TyKind::Result;
    const TyId inner = hasResult ? wanted.args[isOk ? 0 : 1] : TyId{};
    const LExprId payload = lowerExpr(wrap.inner, inner);
    TyId type = want;
    if (!hasResult) {
        type = isOk ? types().result(typeOf(payload), unknown())
                    : types().result(unknown(), typeOf(payload));
    }
    return box(payload, LBoxKind::Result, isOk ? tagOk : tagErr, type);
}

LExprId BodyLowering::lowerNone(TyId want) {
    const TyId type = kindOf(want) == TyKind::Option ? want : types().option(unknown());
    return make(type, LNone{});
}

// A list literal: the elements in source order, the element type taken
// from the position or else from the first element. An empty literal with
// no expectation has no element tag, so Unit stands in, and nothing is ever
// pushed against it
LExprId BodyLowering::lowerList(const std::vector<ExprId>& items, TyId want) {
    const TyNode wanted = nodeOf(want);
    TyId element = wanted.kind == TyKind::List ? wanted.args[0] : TyId{};
    std::vector<LExprId> values;
    for (const ExprId item : items) {
        values.push_back(lowerExpr(item, element));
        if (!element.isSet()) {
            element = typeOf(values.back());
        }
    }
    if (!element.isSet()) {
        element = unknown();
    }
    const TyId tag = lookup_.tagOf(element).empty() ? types().scalar(TyKind::Unit) : element;
    return make(types().list(element), LListNew{tag, std::move(values)});
}

LExprId BodyLowering::lowerTuple(const std::vector<ExprId>& items, TyId want) {
    const TyNode wanted = nodeOf(want);
    const bool hasShape = wanted.kind == TyKind::Tuple && wanted.args.size() == items.size();
    std::vector<LExprId> values;
    std::vector<TyId> elementTypes;
    for (std::size_t i = 0; i < items.size(); ++i) {
        values.push_back(lowerExpr(items[i], hasShape ? wanted.args[i] : TyId{}));
        elementTypes.push_back(typeOf(values.back()));
    }
    return make(types().tuple(std::move(elementTypes)), LTupleNew{std::move(values)});
}

// A record literal, its slots filled in declaration order, each value
// lowered against its declared field type
LExprId BodyLowering::lowerRecord(const Expr& expr, const RecordLiteral& record) {
    const IRRecord* sig = ir_.record(record.name);
    if (sig == nullptr) {
        return unsupported(expr, joined("the record literal '", record.name, "' in a pledge body"));
    }
    LRecordNew lowered{static_cast<std::int64_t>(sig->fields.size()), {}};
    for (std::size_t i = 0; i < sig->fields.size(); ++i) {
        const FieldSig& field = sig->fields[i];
        const FieldInit* init = nullptr;
        for (const FieldInit& candidate : record.fields) {
            init = candidate.name == field.name ? &candidate : init;
        }
        if (init == nullptr) {
            lowered.fields.push_back(LSlotInit{
                -1, fault(expr.lo, expr.hi,
                          joined("codegen: record literal is missing field '", field.name, "'"))});
            continue;
        }
        lowered.fields.push_back(
            LSlotInit{static_cast<std::int64_t>(i), lowerExpr(init->value, field.type)});
    }
    return make(types().named(record.name), std::move(lowered));
}

// A sum variant constructor, bare or with its payload. The value's tag is
// the variant's declaration index; an argument past the declared fields is
// lowered and never stored, and a variant with no fields lowers none
LExprId BodyLowering::lowerVariant(const Expr& expr, std::string_view name,
                                   const std::vector<Argument>& args) {
    const std::optional<VariantSlot> variant = lookup_.variantOf(name);
    if (!variant) {
        return unsupported(expr, joined("the constructor '", name, "' in a pledge body"));
    }
    const std::vector<FieldSig>& fields = variant->variant->fields;
    LVariantNew lowered{variant->index, static_cast<std::int64_t>(fields.size()), {}};
    for (std::size_t i = 0; !fields.empty() && i < args.size(); ++i) {
        const bool hasSlot = i < fields.size();
        lowered.args.push_back(lowerExpr(args[i].value, hasSlot ? fields[i].type : TyId{}));
    }
    const std::string sum = variant->sum->name;
    return make(types().named(sum), std::move(lowered));
}

// A member read: a prior vow in an amends vows function, a record field
// lifted out of its slot and copied, a pledge read off an instance as a
// pledge value, or a vow of another instance copied home
LExprId BodyLowering::lowerMember(const Expr& expr, const MemberExpr& member) {
    if (std::optional<LExprId> prior = lowerPriorRead(expr, member)) {
        return *prior;
    }
    const LExprId base = lowerExpr(member.base, TyId{});
    const TyId baseType = typeOf(base);
    std::optional<FieldSlot> field;
    if (lookup_.namedKind(baseType) == IRGlobalKind::Record) {
        field = lookup_.fieldOf(types().nameOf(baseType), member.name);
    }
    if (field) {
        return copyOut(make(field->type, LField{base, field->index}));
    }
    if (kindOf(baseType) == TyKind::Contract) {
        const IRContract* contract = lookup_.contractOf(baseType);
        if (contract != nullptr && contract->pledgeNamed(member.name) != nullptr) {
            return lowerInstancePledgeValue(expr, member, base);
        }
        return lowerInstanceVow(expr, member, base);
    }
    return unsupported(expr, joined("member access '.", member.name, "' in a pledge body"), {base});
}

// A vow read through another instance, borrowed and copied home so the
// value survives that instance's break
LExprId BodyLowering::lowerInstanceVow(const Expr& expr, const MemberExpr& member, LExprId base) {
    const IRContract* contract = lookup_.contractOf(typeOf(base));
    const IRMember* entry = contract == nullptr ? nullptr : contract->member(member.name);
    if (entry == nullptr || entry->kind != IRMemberKind::Vow || entry->index < 0) {
        return unsupported(expr, joined("member access '.", member.name, "' on this instance"),
                           {base});
    }
    const TyId type = contract->vows[static_cast<std::size_t>(entry->index)].type;
    const LExprId borrowed = make(type, LInstanceVow{base, member.name});
    return make(type, LCopyHome{borrowed});
}

LExprId BodyLowering::lowerInstancePledgeValue(const Expr& expr, const MemberExpr& member,
                                               LExprId base) {
    const IRContract* contract = lookup_.contractOf(typeOf(base));
    const IRPledge* pledge = contract == nullptr ? nullptr : contract->pledgeNamed(member.name);
    if (pledge == nullptr) {
        return unsupported(expr, joined("member access '.", member.name, "' on this instance"),
                           {base});
    }
    const TyId type = types().pledge(pledge->sig.params, pledge->sig.ret);
    return make(type, LPledgeValue{base, pledge->name});
}

// prior.NAME inside an amends vows function, the slot of N's vow
std::optional<LExprId> BodyLowering::lowerPriorRead(const Expr& expr, const MemberExpr& member) {
    if (amend_ == nullptr) {
        return std::nullopt;
    }
    const auto index = static_cast<std::size_t>(&expr - ir_.bodies.exprs.data());
    if (ir_.exprUses[index] != ExprUse::PriorVow) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < amend_->from.vows.size(); ++i) {
        if (amend_->from.vows[i].name != member.name) {
            continue;
        }
        const TyId type = amend_->priorVowTypes[i];
        return make(type.isSet() ? type : unknown(), LPriorVow{static_cast<std::int64_t>(i)});
    }
    return std::nullopt;
}

// An index read: a map answers an Option through its lookup, Bytes a bounds
// checked Byte, and a List a bounds checked element, copied
LExprId BodyLowering::lowerIndex(const Expr& expr, const IndexExpr& index) {
    const LExprId base = lowerExpr(index.base, TyId{});
    const TyNode node = nodeOf(typeOf(base));
    if (node.kind == TyKind::Map) {
        const LExprId key = lowerExpr(index.index, node.args[0]);
        return make(types().option(node.args[1]), LMapLookup{base, key});
    }
    const LExprId position = lowerExpr(index.index, types().scalar(TyKind::Int));
    if (node.kind == TyKind::Bytes) {
        return make(types().scalar(TyKind::Byte), LBytesIndex{base, position});
    }
    if (node.kind != TyKind::List) {
        return unsupported(expr, "indexing this type in a pledge body", {base, position});
    }
    return copyOut(make(node.args[0], LListIndex{base, position}));
}

// e?: the failure tag is None's 0 or Err's 1, the failure returns as the
// enclosing body's return type, and a course has no caller, so it ends
LExprId BodyLowering::lowerQuestion(const Expr& expr, const QuestionExpr& question) {
    const LExprId operand = lowerExpr(question.operand, TyId{});
    const TyNode node = nodeOf(typeOf(operand));
    if (node.kind != TyKind::Result && node.kind != TyKind::Option) {
        return unsupported(expr, "'?' on this type", {operand});
    }
    const std::int64_t failTag = node.kind == TyKind::Result ? resultFailTag : optionFailTag;
    const bool endsCourse = course_ != nullptr;
    return make(node.args[0],
                LPropagate{operand, failTag, endsCourse ? TyId{} : returnType_, endsCourse,
                           isInLane_});
}

}  // namespace geas
