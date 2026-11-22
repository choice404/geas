// The type table of one contract, see typetable.hpp
#include "typetable.hpp"

#include <set>
#include <unordered_map>

#include "emittext.hpp"
#include "quote.hpp"
#include "smallest.hpp"

namespace geas {

namespace {

constexpr std::string_view tagPrefix = "GEAS_TY_";
constexpr std::string_view recordTag = "GEAS_TY_RECORD";
constexpr std::string_view sumTag = "GEAS_TY_SUM";

// What the table can say about a type: it spells it, a name inside it has
// no layout, or a contract instance or a pledge value sits inside it, which
// the checker keeps out of every boundary position
enum class Spelling { Known, Opaque, Unbound };

Spelling worse(Spelling a, Spelling b) {
    return static_cast<int>(a) > static_cast<int>(b) ? a : b;
}

class TypeTableBuilder {
public:
    explicit TypeTableBuilder(const IRLookup& lookup) : lookup_{lookup} {}

    ContractTypes run(const IRContract& contract) &&;

private:
    std::uint32_t slotOf(TyId type, std::int64_t lo, std::int64_t hi);
    std::uint32_t courseSlotOf(TyId type, const SmallestValues& smallest, std::int64_t lo,
                               std::int64_t hi);
    bool isSlotStartable(TyId type, const SmallestValues& smallest, std::int64_t lo,
                         std::int64_t hi);
    bool judgeSlotType(TyId type, const SmallestValues& smallest, std::int64_t lo,
                       std::int64_t hi) const;
    TypeTableItem itemOf(const CallableSig& sig, bool isSignal, std::int64_t lo, std::int64_t hi);
    TypeTableItem remedyItemOf(const IRContract& contract, const IRRemedy& remedy);
    Spelling spellingOf(TyId type, std::set<std::string>& seen) const;
    Spelling namedSpelling(TyId type, std::set<std::string>& seen) const;
    Spelling fieldsSpelling(const std::vector<FieldSig>& fields, std::set<std::string>& seen) const;
        std::string keyOf(TyId type) const;
    std::uint32_t indexOf(TyId type);
    std::uint32_t reserve(std::string key, std::string_view tag, std::string name);
    std::vector<std::uint32_t> indicesOf(const std::vector<TyId>& types);
    std::vector<std::uint32_t> fieldIndices(const std::vector<FieldSig>& fields);
    void fillSum(std::uint32_t index, const IRSum& sum);

    const IRLookup& lookup_;
    ContractTypes out_;
    std::unordered_map<std::string, std::uint32_t> indices_;
    // Whether each slot type judged so far can start a slot, so a type many
    // slots share is faulted once
    std::unordered_map<std::string, bool> slotVerdicts_;
};

// Vows, pledges, signals, remedies, then the course slots: the fixed walk
// order the indices follow, the slots last so every index the boundary
// items take is the one they take in a contract with no course
ContractTypes TypeTableBuilder::run(const IRContract& contract) && {
    for (const IRVow& vow : contract.vows) {
        out_.vows.push_back(slotOf(vow.type, vow.lo, vow.hi));
    }
    for (const IRPledge& pledge : contract.pledges) {
        out_.items.push_back(itemOf(pledge.sig, false, pledge.lo, pledge.hi));
    }
    for (const IRSignal& signal : contract.signals) {
        out_.items.push_back(itemOf(signal.sig, true, signal.lo, signal.hi));
    }
    for (const IRRemedy& remedy : contract.remedies) {
        out_.remedies.push_back(remedyItemOf(contract, remedy));
    }
    if (!contract.course) {
        return std::move(out_);
    }
    const IRCourse& course = *contract.course;
    std::vector<TyId> slotTypes;
    for (const CourseSlot& slot : course.lowered.slots) {
        if (slot.type.isSet()) {
            slotTypes.push_back(slot.type);
        }
    }
    const SmallestValues smallest{lookup_, slotTypes};
    for (const CourseSlot& slot : course.lowered.slots) {
        out_.courseSlots.push_back(courseSlotOf(slot.type, smallest, course.lo, course.hi));
    }
    return std::move(out_);
}

// The index a course slot carries. A slot the table cannot spell, a name with
// no layout or a pledge value the wire codec refuses to park anyway, carries
// noTypeIndex. The runtime starts every slot at the smallest value of its
// type, so a type whose smallest value the runtime would refuse to build is a
// build fault, see smallest.hpp
std::uint32_t TypeTableBuilder::courseSlotOf(TyId type, const SmallestValues& smallest,
                                             std::int64_t lo, std::int64_t hi) {
    if (!type.isSet()) {
        return noTypeIndex;
    }
    std::set<std::string> seen;
    if (spellingOf(type, seen) != Spelling::Known) {
        return noTypeIndex;
    }
    if (!isSlotStartable(type, smallest, lo, hi)) {
        return noTypeIndex;
    }
    return indexOf(type);
}

// Whether the runtime can start a slot of this type, judged once per type
bool TypeTableBuilder::isSlotStartable(TyId type, const SmallestValues& smallest,
                                       std::int64_t lo, std::int64_t hi) {
    std::string key = keyOf(type);
    const auto found = slotVerdicts_.find(key);
    if (found != slotVerdicts_.end()) {
        return found->second;
    }
    const bool isStartable = judgeSlotType(type, smallest, lo, hi);
    slotVerdicts_.emplace(std::move(key), isStartable);
    return isStartable;
}

// Whether a type has a finite value whose smallest one nests no deeper than
// a value may and holds no more nodes than a slot may start with. A type
// that fails is faulted here
bool TypeTableBuilder::judgeSlotType(TyId type, const SmallestValues& smallest,
                                     std::int64_t lo, std::int64_t hi) const {
    const SmallestValue value = smallest.of(type);
    const std::string head =
        joined("codegen: the course holds a value of type ", quoted(lookup_.types().render(type)));
    if (!value.isFinite()) {
        lookup_.fault(lo, hi,
                      joined(head, ", which has no finite value, so no frame could hold one"));
        return false;
    }
    if (value.height > valueMaxDepth) {
        lookup_.fault(lo, hi, joined(head, " whose smallest value nests more than ",
                                     decimal(static_cast<std::int64_t>(valueMaxDepth)),
                                     " levels; hold it behind an Option or a List"));
        return false;
    }
    if (value.nodes > slotMinNodesMax) {
        lookup_.fault(lo, hi, joined(head, " whose smallest value has more than ",
                                     decimal(static_cast<std::int64_t>(slotMinNodesMax)),
                                     " nodes; hold it behind an Option or a List"));
        return false;
    }
    return true;
}

// The index one slot carries: the type's own, or noTypeIndex when the type
// reaches a name with no layout. An instance or a pledge type is a build fault
std::uint32_t TypeTableBuilder::slotOf(TyId type, std::int64_t lo, std::int64_t hi) {
    std::set<std::string> seen;
    const Spelling spelling = spellingOf(type, seen);
    if (spelling == Spelling::Unbound) {
        lookup_.fault(lo, hi, "codegen: a contract instance or pledge type cannot reach the type table");
        return noTypeIndex;
    }
    if (spelling == Spelling::Opaque) {
        return noTypeIndex;
    }
    return indexOf(type);
}

// A signal's return is no value, so it carries noTypeIndex
TypeTableItem TypeTableBuilder::itemOf(const CallableSig& sig, bool isSignal, std::int64_t lo,
                                       std::int64_t hi) {
    TypeTableItem item;
    for (const TyId param : sig.params) {
        item.params.push_back(slotOf(param, lo, hi));
    }
    item.ret = isSignal ? noTypeIndex : slotOf(sig.ret, lo, hi);
    return item;
}

// A remedy is handed its target's Ok value when it takes one at all
TypeTableItem TypeTableBuilder::remedyItemOf(const IRContract& contract, const IRRemedy& remedy) {
    TypeTableItem item;
    if (remedy.takesValue && remedy.target >= 0) {
        const IRPledge& target = contract.pledges[static_cast<std::size_t>(remedy.target)];
        const TyId okType = lookup_.types().node(target.sig.ret).args[0];
        item.params.push_back(slotOf(okType, remedy.lo, remedy.hi));
    }
    item.ret = slotOf(remedy.sig.ret, remedy.lo, remedy.hi);
    return item;
}

Spelling TypeTableBuilder::spellingOf(TyId type, std::set<std::string>& seen) const {
    switch (lookup_.kindOf(type)) {
        case TyKind::Unknown: return Spelling::Opaque;
        case TyKind::Contract:
        case TyKind::Pledge: return Spelling::Unbound;
        case TyKind::Named: return namedSpelling(type, seen);
        case TyKind::List:
        case TyKind::Option:
        case TyKind::Map:
        case TyKind::Result:
        case TyKind::Tuple: break;
        default: return Spelling::Known;
    }
    Spelling spelling = Spelling::Known;
    const std::vector<TyId> args = lookup_.types().node(type).args;
    for (const TyId arg : args) {
        spelling = worse(spelling, spellingOf(arg, seen));
    }
    return spelling;
}

// A name met again is already being judged further up the walk, so it adds
// nothing; a name neither a record, a schema row, nor a sum is opaque
Spelling TypeTableBuilder::namedSpelling(TyId type, std::set<std::string>& seen) const {
    const std::string name{lookup_.types().nameOf(type)};
    if (!seen.insert(name).second) {
        return Spelling::Known;
    }
    if (const IRRecord* record = lookup_.recordOf(type)) {
        return fieldsSpelling(record->fields, seen);
    }
    const IRSum* sum = lookup_.sumOf(type);
    if (sum == nullptr) {
        return Spelling::Opaque;
    }
    Spelling spelling = Spelling::Known;
    for (const IRVariant& variant : sum->variants) {
        spelling = worse(spelling, fieldsSpelling(variant.fields, seen));
    }
    return spelling;
}

Spelling TypeTableBuilder::fieldsSpelling(const std::vector<FieldSig>& fields,
                                          std::set<std::string>& seen) const {
    Spelling spelling = Spelling::Known;
    for (const FieldSig& field : fields) {
        spelling = worse(spelling, spellingOf(field.type, seen));
    }
    return spelling;
}

// The identity a node is shared under: the type as a conforming value sees
// it. Duration and Time are Int, and a declared name stands for its
// declaration, so two types the runtime cannot tell apart share one node
std::string TypeTableBuilder::keyOf(TyId type) const {
    const TyNode& node = lookup_.types().node(type);
    if (node.kind == TyKind::Named) {
        return joined("N", node.name, ";");
    }
    std::string key{lookup_.tagOf(type)};
    if (node.args.empty()) {
        return key;
    }
    const std::vector<TyId> args = node.args;
    key.push_back('(');
    for (const TyId arg : args) {
        key.append(keyOf(arg));
        key.push_back(',');
    }
    return key + ")";
}

// The index of a type the table spells, assigned before its kids are walked
// so a recursive type finds its own index on the way back
std::uint32_t TypeTableBuilder::indexOf(TyId type) {
    std::string key = keyOf(type);
    const auto found = indices_.find(key);
    if (found != indices_.end()) {
        return found->second;
    }
    const TyNode node = lookup_.types().node(type);
    if (const IRRecord* record = lookup_.recordOf(type)) {
        const std::uint32_t index = reserve(std::move(key), recordTag, node.name);
        out_.nodes[index].kids = fieldIndices(record->fields);
        return index;
    }
    if (const IRSum* sum = lookup_.sumOf(type)) {
        const std::uint32_t index = reserve(std::move(key), sumTag, node.name);
        fillSum(index, *sum);
        return index;
    }
    const std::uint32_t index = reserve(std::move(key), lookup_.tagOf(type), "");
    out_.nodes[index].kids = indicesOf(node.args);
    return index;
}

std::uint32_t TypeTableBuilder::reserve(std::string key, std::string_view tag, std::string name) {
    const auto index = static_cast<std::uint32_t>(out_.nodes.size());
    out_.nodes.push_back(TypeTableNode{tag, {}, std::move(name), {}});
    indices_.emplace(std::move(key), index);
    return index;
}

std::vector<std::uint32_t> TypeTableBuilder::indicesOf(const std::vector<TyId>& types) {
    std::vector<std::uint32_t> indices;
    for (const TyId type : types) {
        indices.push_back(indexOf(type));
    }
    return indices;
}

std::vector<std::uint32_t> TypeTableBuilder::fieldIndices(const std::vector<FieldSig>& fields) {
    std::vector<std::uint32_t> indices;
    for (const FieldSig& field : fields) {
        indices.push_back(indexOf(field.type));
    }
    return indices;
}

// Variants in declaration order, the order their tags are numbered in. The
// node is reached through its index each time, since walking a payload may
// grow the table under it
void TypeTableBuilder::fillSum(std::uint32_t index, const IRSum& sum) {
    for (const IRVariant& variant : sum.variants) {
        std::vector<std::uint32_t> fields = fieldIndices(variant.fields);
        out_.nodes[index].variants.push_back(TypeTableVariant{variant.name, std::move(fields)});
    }
}

}  // namespace

ContractTypes buildContractTypes(const IRLookup& lookup, const IRContract& contract) {
    return TypeTableBuilder{lookup}.run(contract);
}

std::string_view shortTagName(std::string_view tag) {
    if (tag.starts_with(tagPrefix)) {
        tag.remove_prefix(tagPrefix.size());
    }
    return tag;
}

}  // namespace geas
