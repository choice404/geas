// Spelling assignment. A place resolves in place, pointer by pointer down
// the chain: the root is the address of the local's own C variable or of a
// course slot, a record field is the address of its slot in the live field
// array, a list element its bounds checked address through geas_list_get,
// and a map slot in the middle of a chain the borrowed value slot through
// geas_map_get, a miss being GEAS_ERR_TYPE since a place has no Option to
// hang a None on. A final map index is the insert or update geas_map_set
// carries out. A place that faulted takes no value
#include "emitc.hpp"
#include "emittext.hpp"
#include "overloaded.hpp"

namespace geas {

void CEmitter::genAssign(const LAssign& assign) {
    const std::optional<std::string> slot = genPlace(assign.place);
    if (!slot || !assign.value) {
        return;
    }
    const CValue value = genExpr(*assign.value);
    line(joined("*", *slot, " = ", value.name, ";"));
}

void CEmitter::genMapSet(const LMapSet& set) {
    const std::optional<std::string> base = genPlace(set.place);
    if (!base) {
        return;
    }
    const CValue key = genExpr(set.key);
    const CValue value = genExpr(set.value);
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_map_set(cc, ", *base, ", &", key.name, ", &",
                value.name, ");"));
    returnUnlessOk(status);
}

// The bounds checked address of a list element, out of range being the
// standing GEAS_ERR_TYPE fault
std::string CEmitter::genListSlot(std::string_view base, LExprId position) {
    const CValue index = genExpr(position);
    std::string slot = freshName();
    line(joined("GeasValue* ", slot, " = (GeasValue*)geas_list_get(", base, ", (uint64_t)",
                index.name, ".as.i);"));
    line(joined("if (!", slot, ") ", failExit("GEAS_ERR_TYPE")));
    return slot;
}

// The pointer a place names, nullopt after a fault
std::optional<std::string> CEmitter::genPlace(LPlaceId id) {
    return genPlaceKind(lowered().place(id).kind);
}

std::optional<std::string> CEmitter::genPlaceKind(const LPlaceKind& kind) {
    const auto pointerTo = [&](std::string_view target) {
        std::string pointer = freshName();
        line(joined("GeasValue* ", pointer, " = &", target, ";"));
        return std::optional<std::string>{std::move(pointer)};
    };
    return std::visit(
        Overloaded{
            [&](const LPlaceLocal& n) { return pointerTo(localName(n.local)); },
            [&](const LPlaceSlot& n) { return pointerTo(slotText(n.slot)); },
            [&](const LPlaceField& n) -> std::optional<std::string> {
                const std::optional<std::string> base = genPlace(n.base);
                std::string pointer = freshName();
                line(joined("GeasValue* ", pointer, " = ((GeasValue*)", base.value_or("bad"),
                            "->as.list.data) + ", decimal(n.index), ";"));
                return pointer;
            },
            [&](const LPlaceList& n) -> std::optional<std::string> {
                const std::optional<std::string> base = genPlace(n.base);
                return genListSlot(base.value_or("bad"), n.position);
            },
            [&](const LPlaceMap& n) -> std::optional<std::string> {
                const std::optional<std::string> base = genPlace(n.base);
                const CValue key = genExpr(n.key);
                const std::string borrowed = freshName();
                line(joined("const GeasValue* ", borrowed, " = NULL;"));
                std::string pointer = freshName();
                line(joined("if (!geas_map_get(", base.value_or("bad"), ", &", key.name, ", &",
                            borrowed, ")) ", failExit("GEAS_ERR_TYPE")));
                line(joined("GeasValue* ", pointer, " = (GeasValue*)", borrowed, ";"));
                return pointer;
            },
            [&](const LPlaceFault& n) -> std::optional<std::string> {
                if (n.base) {
                    genPlace(*n.base);
                }
                genFault(n.fault);
                return std::nullopt;
            },
        },
        kind);
}

}  // namespace geas
