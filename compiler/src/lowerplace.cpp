// Lowering assignment. The target resolves to a place, pointer by pointer
// down the chain, never through the copy a read takes: a local's own
// storage, a record field's slot, a bounds checked list slot, and a map
// slot in the middle of a chain, which must already hold its key. A final
// map index writes no single slot, it is the insert or update of a map set.
// Every other target takes a deep copied value, the isolation a let makes.
// A place that faulted leaves the assignment with no value
#include "emittext.hpp"
#include "lowerbody.hpp"

namespace geas {

namespace {

bool isFaulted(const LoweredArena& arena, LPlaceId place) {
    return std::holds_alternative<LPlaceFault>(arena.place(place).kind);
}

}  // namespace

LStmtId BodyLowering::lowerAssign(const AssignStmt& assign) {
    const Expr& target = arena().expr(assign.target);
    if (const auto* index = std::get_if<IndexExpr>(&target.kind)) {
        return lowerIndexAssign(assign, target, *index);
    }
    const LPlaceId place = lowerPlace(assign.target);
    if (isFaulted(out(), place)) {
        return out().add(LStmt{LAssign{place, std::nullopt}});
    }
    const LExprId value = copyOut(lowerExpr(assign.value, placeType(place)));
    return out().add(LStmt{LAssign{place, value}});
}

// A target ending in an index: a map takes the insert or update, a list the
// bounds checked slot write
LStmtId BodyLowering::lowerIndexAssign(const AssignStmt& assign, const Expr& target,
                                       const IndexExpr& index) {
    const LPlaceId base = lowerPlace(index.base);
    if (isFaulted(out(), base)) {
        return out().add(LStmt{LAssign{base, std::nullopt}});
    }
    const TyNode node = nodeOf(placeType(base));
    if (node.kind == TyKind::Map) {
        const LExprId key = lowerExpr(index.index, node.args[0]);
        const LExprId value = lowerExpr(assign.value, node.args[1]);
        return out().add(LStmt{LMapSet{base, key, value}});
    }
    if (node.kind != TyKind::List) {
        const LPlaceId refused =
            placeFault(base, target, "assignment through this index in a pledge body");
        return out().add(LStmt{LAssign{refused, std::nullopt}});
    }
    const LPlaceId slot = listPlace(base, node.args[0], index.index);
    const LExprId value = copyOut(lowerExpr(assign.value, node.args[0]));
    return out().add(LStmt{LAssign{slot, value}});
}

LPlaceId BodyLowering::listPlace(LPlaceId base, TyId element, ExprId index) {
    const LExprId position = lowerExpr(index, types().scalar(TyKind::Int));
    return out().add(LPlace{element, LPlaceList{base, position}});
}

LPlaceId BodyLowering::placeFault(std::optional<LPlaceId> base, const Expr& expr,
                                  std::string_view what) {
    return out().add(LPlace{unknown(), LPlaceFault{base, unsupportedFault(expr.lo, expr.hi, what)}});
}

// The place walk. A faulted base is the fault of the whole chain
LPlaceId BodyLowering::lowerPlace(ExprId id) {
    if (course_ != nullptr) {
        const CourseSlotId slot = course_->exprSlots[static_cast<std::size_t>(id.index)];
        if (slot.index >= 0) {
            return out().add(LPlace{slotType(slot), LPlaceSlot{slot.index}});
        }
    }
    const Expr& expr = arena().expr(id);
    if (const auto* identifier = std::get_if<Identifier>(&expr.kind)) {
        const std::optional<LocalId> local = lookupLocal(identifier->name);
        if (!local) {
            return placeFault(std::nullopt, expr,
                              joined("assignment to '", identifier->name, "' in a pledge body"));
        }
        return out().add(LPlace{out().local(*local).type, LPlaceLocal{*local}});
    }
    if (const auto* member = std::get_if<MemberExpr>(&expr.kind)) {
        return lowerMemberPlace(expr, *member);
    }
    if (const auto* index = std::get_if<IndexExpr>(&expr.kind)) {
        return lowerIndexPlace(expr, *index);
    }
    return placeFault(std::nullopt, expr, "assignment to this expression in a pledge body");
}

LPlaceId BodyLowering::lowerMemberPlace(const Expr& expr, const MemberExpr& member) {
    const LPlaceId base = lowerPlace(member.base);
    if (isFaulted(out(), base)) {
        return base;
    }
    const TyId type = placeType(base);
    std::optional<FieldSlot> field;
    if (lookup_.namedKind(type) == IRGlobalKind::Record) {
        field = lookup_.fieldOf(types().nameOf(type), member.name);
    }
    if (!field) {
        return placeFault(base, expr, "assignment to this field in a pledge body");
    }
    return out().add(LPlace{field->type, LPlaceField{base, field->index}});
}

LPlaceId BodyLowering::lowerIndexPlace(const Expr& expr, const IndexExpr& index) {
    const LPlaceId base = lowerPlace(index.base);
    if (isFaulted(out(), base)) {
        return base;
    }
    const TyNode node = nodeOf(placeType(base));
    if (node.kind == TyKind::List) {
        return listPlace(base, node.args[0], index.index);
    }
    if (node.kind != TyKind::Map) {
        return placeFault(base, expr, "assignment through this index in a pledge body");
    }
    const LExprId key = lowerExpr(index.index, node.args[0]);
    return out().add(LPlace{node.args[1], LPlaceMap{base, key}});
}

}  // namespace geas
