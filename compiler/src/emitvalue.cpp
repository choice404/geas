// Spelling the constructors and the reads: boxes, lists, tuples, records,
// and variants, field and slot reads, the bounds checked indexes, the map
// lookup, and the propagation operator. A boxed payload lands in an
// instance owned box, a record or a variant payload in an instance owned
// field array; whether a read is copied was settled by the lowering
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

}  // namespace

// A boxed constructor: the payload lands in an instance owned box and the
// wrapper carries the ABI tag, Option 0 None 1 Some, Result 0 Ok 1 Err
CValue CEmitter::genBox(const LBox& box, TyId type) {
    const CValue payload = genExpr(box.payload);
    const std::string slot = freshName();
    line(joined("GeasValue* ", slot, " = geas_box(cc);"));
    line(joined("if (!", slot, ") ", failExit("GEAS_ERR_OOM")));
    line(joined("*", slot, " = ", payload.name, ";"));
    std::string value = newValue();
    setTag(value, box.kind == LBoxKind::Option ? "GEAS_TY_OPTION" : "GEAS_TY_RESULT");
    line(joined(value, ".tag = ", decimal(box.variant), ";"));
    line(joined(value, ".as.box = ", slot, ";"));
    return CValue{std::move(value), type};
}

// A list: the elements in order, then the list built with the element tag
// and each value pushed
CValue CEmitter::genListNew(const LListNew& list, TyId type) {
    std::vector<CValue> values;
    for (const LExprId item : list.items) {
        values.push_back(genExpr(item));
    }
    std::string value = newValue();
    line(joined("if (geas_list_new(cc, ", lookup_.tagOf(list.elementTag), ", ",
                countOf(list.items.size()), ", &", value, ") != GEAS_OK) ",
                failExit("GEAS_ERR_OOM")));
    for (const CValue& item : values) {
        line(joined("if (geas_list_push(cc, &", value, ", &", item.name, ") != GEAS_OK) ",
                    failExit("GEAS_ERR_OOM")));
    }
    return CValue{std::move(value), type};
}

CValue CEmitter::genTupleNew(const LTupleNew& tuple, TyId type) {
    std::vector<CValue> values;
    for (const LExprId item : tuple.items) {
        values.push_back(genExpr(item));
    }
    std::string value = newValue();
    line(joined("if (geas_tuple_new(cc, ", countOf(tuple.items.size()), ", &", value,
                ") != GEAS_OK) ", failExit("GEAS_ERR_OOM")));
    for (std::size_t i = 0; i < values.size(); ++i) {
        line(joined("((GeasValue*)", value, ".as.list.data)[", countOf(i), "] = ", values[i].name,
                    ";"));
    }
    return CValue{std::move(value), type};
}

// Opens the instance owned field array a record or a variant payload fills
std::string CEmitter::genFieldArray(std::size_t count) {
    std::string array = freshName();
    line(joined("GeasValue* ", array, " = (GeasValue*)geas_bytes(cc, ", countOf(count),
                " * sizeof(GeasValue));"));
    line(joined("if (!", array, ") ", failExit("GEAS_ERR_OOM")));
    return array;
}

// Hands a filled field array to the value that owns it
void CEmitter::adoptFieldArray(std::string_view value, std::string_view array, std::size_t count) {
    line(joined(value, ".as.list.data = ", array, ";"));
    line(joined(value, ".as.list.len = ", countOf(count), ";"));
    line(joined(value, ".as.list.cap = ", countOf(count), ";"));
}

// A record: the field array opens first, then each slot fills in turn
CValue CEmitter::genRecordNew(const LRecordNew& record, TyId type) {
    const auto count = static_cast<std::size_t>(record.count);
    const std::string array = count > 0 ? genFieldArray(count) : std::string{};
    for (const LSlotInit& field : record.fields) {
        const CValue value = genExpr(field.value);
        if (field.slot >= 0) {
            line(joined(array, "[", decimal(field.slot), "] = ", value.name, ";"));
        }
    }
    std::string value = newValue();
    setTag(value, "GEAS_TY_RECORD");
    if (count > 0) {
        adoptFieldArray(value, array, count);
    }
    return CValue{std::move(value), type};
}

// A sum variant: the tag, and the payload riding the list arm as an
// instance owned field array of its declared fields
CValue CEmitter::genVariantNew(const LVariantNew& variant, TyId type) {
    const auto count = static_cast<std::size_t>(variant.fieldCount);
    const std::string array = count > 0 ? genFieldArray(count) : std::string{};
    for (std::size_t i = 0; i < variant.args.size(); ++i) {
        const CValue value = genExpr(variant.args[i]);
        if (i < count) {
            line(joined(array, "[", countOf(i), "] = ", value.name, ";"));
        }
    }
    std::string value = newValue();
    setTag(value, "GEAS_TY_SUM");
    line(joined(value, ".tag = ", decimal(variant.tag), ";"));
    if (count > 0) {
        adoptFieldArray(value, array, count);
    }
    return CValue{std::move(value), type};
}

// A field lifted out of its slot by declaration index
CValue CEmitter::genField(const LField& field, TyId type) {
    const CValue base = genExpr(field.base);
    std::string value = freshName();
    line(joined("GeasValue ", value, " = ((const GeasValue*)", base.name, ".as.list.data)[",
                decimal(field.index), "];"));
    return CValue{std::move(value), type};
}

// A list element through geas_list_get: an index outside the list, negative
// included through the unsigned cast, is GEAS_ERR_TYPE
CValue CEmitter::genListIndex(const LListIndex& index, TyId type) {
    const CValue base = genExpr(index.base);
    const CValue position = genExpr(index.position);
    const std::string slot = freshName();
    line(joined("const GeasValue* ", slot, " = geas_list_get(&", base.name, ", (uint64_t)",
                position.name, ".as.i);"));
    line(joined("if (!", slot, ") ", failExit("GEAS_ERR_TYPE")));
    std::string value = freshName();
    line(joined("GeasValue ", value, " = *", slot, ";"));
    return CValue{std::move(value), type};
}

// Bytes take the List index rule, the unsigned rejection of negatives too
CValue CEmitter::genBytesIndex(const LBytesIndex& index, TyId type) {
    const CValue base = genExpr(index.base);
    const CValue position = genExpr(index.position);
    line(joined("if ((uint64_t)", position.name, ".as.i >= ", base.name, ".as.s.len) ",
                failExit("GEAS_ERR_TYPE")));
    std::string value = newValue();
    setTag(value, "GEAS_TY_BYTE");
    line(joined(value, ".as.b = ", base.name, ".as.s.ptr[(uint64_t)", position.name, ".as.i];"));
    return CValue{std::move(value), type};
}

// geas_map_get borrows the value slot on a hit, and the answer is Some
// around a deep copy of the slot, None on a miss
CValue CEmitter::genMapLookup(const LMapLookup& lookup, TyId type) {
    const CValue base = genExpr(lookup.base);
    const CValue key = genExpr(lookup.key);
    const std::string borrowed = freshName();
    line(joined("const GeasValue* ", borrowed, " = NULL;"));
    const std::string found = freshName();
    line(joined("int ", found, " = geas_map_get(&", base.name, ", &", key.name, ", &", borrowed,
                ");"));
    std::string value = newValue();
    setTag(value, "GEAS_TY_OPTION");
    line(joined("if (", found, ") {"));
    ++indent_;
    const std::string box = freshName();
    line(joined("GeasValue* ", box, " = geas_box(cc);"));
    line(joined("if (!", box, ") ", failExit("GEAS_ERR_OOM")));
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_value_deep_copy(cc, ", borrowed, ", ", box, ");"));
    returnUnlessOk(status);
    line(joined(value, ".tag = 1;"));
    line(joined(value, ".as.box = ", box, ";"));
    --indent_;
    line("}");
    return CValue{std::move(value), type};
}

// e?: on the failure tag the whole value returns through the out parameter,
// the same representation under the body's return type, or the course
// ends; on success the payload lifts out of the box
CValue CEmitter::genPropagate(const LPropagate& propagate, TyId type) {
    const CValue operand = genExpr(propagate.operand);
    const std::string failTag = decimal(propagate.failTag);
    if (propagate.endsLane) {
        line(joined("if (", operand.name, ".tag == ", failTag, ") return GEAS_COURSE_FIRED;"));
    } else if (propagate.endsCourse) {
        line(joined("if (", operand.name, ".tag == ", failTag, ") return GEAS_COURSE_DONE;"));
    } else {
        line(joined("if (", operand.name, ".tag == ", failTag, ") { *out = ", operand.name,
                    "; return GEAS_OK; }"));
    }
    std::string value = freshName();
    line(joined("GeasValue ", value, " = *(const GeasValue*)", operand.name, ".as.box;"));
    return CValue{std::move(value), type};
}

}  // namespace geas
