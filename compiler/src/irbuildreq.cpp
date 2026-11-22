// The IR builder's requirements and amends, see irbuild.hpp. A contract
// that wrote a requirements block gets its lines serialized from the same
// tree the satisfiability check walked, atoms in the same first appearance
// order. A contract without one gets the grammar's defaults synthesized:
// fulfill when every subcontract and every loose pledge and signal is
// fulfilled, partial when at least one subcontract is, break when
// everything is broken
#include <algorithm>
#include <limits>

#include "irbuilder.hpp"
#include "typecode.hpp"

namespace geas {

namespace {

constexpr std::int64_t noIndex = -1;
constexpr std::int64_t maxAtomIndex = std::numeric_limits<std::uint8_t>::max();
constexpr std::int64_t defaultAtomKinds = 2;

// A chain program over a run of atom indices: AND or OR folded left, the
// postfix spelling atom0 atom1 op atom2 op and so on
std::vector<IRReqOp> chainOf(const std::vector<std::int64_t>& atoms, IRReqOpKind op) {
    std::vector<IRReqOp> ops;
    for (std::size_t i = 0; i < atoms.size(); ++i) {
        ops.push_back(IRReqOp{IRReqOpKind::Atom, atoms[i]});
        if (i > 0) {
            ops.push_back(IRReqOp{op, 0});
        }
    }
    return ops;
}

// The name on one pledges table row, a pledge's or, past every pledge, a
// signal's
std::string rowName(const ContractShape& shape, std::int64_t index) {
    const auto row = static_cast<std::size_t>(index);
    if (row < shape.pledges.size()) {
        return shape.pledges[row].decl->name;
    }
    return shape.signals[row - shape.pledges.size()].decl->name;
}

IRLatchState latchStateOf(LatchState state) {
    switch (state) {
        case LatchState::Fulfilled: return IRLatchState::Fulfilled;
        case LatchState::Pending: return IRLatchState::Pending;
        case LatchState::Broken: return IRLatchState::Broken;
    }
    return IRLatchState::Pending;
}

std::int32_t vowIndex(const ContractShape& shape, std::string_view name) {
    for (std::size_t i = 0; i < shape.vows.size(); ++i) {
        if (shape.vows[i]->name == name) {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

}  // namespace

IRRequirements IRBuilder::requirementsOf(const ContractShape& shape) const {
    return shape.requirements != nullptr ? sourceBlock(shape) : defaultBlock(shape);
}

// One written atom resolved to its descriptor indices: the sub ordinal for
// a named subcontract, the row for a loose pledge or signal. The resolver
// validated every atom, so one left unresolved is marked for the backend to
// report, never silently wrong indices
IRAtom IRBuilder::sourceAtom(const ContractShape& shape, const std::string& name) const {
    const MemberEntry* member = checked_.resolved.member(shape.decl, name);
    IRAtom atom{name, IRAtomKind::Fulfilled, noIndex, noIndex, true, 0, 0};
    if (member == nullptr) {
        atom.isResolved = false;
        return atom;
    }
    if (member->kind() == MemberKind::Subcontract) {
        const auto found = std::find(shape.subs.begin(), shape.subs.end(), member->subcontract());
        atom.sub = found == shape.subs.end() ? noIndex : found - shape.subs.begin();
    }
    if (member->kind() == MemberKind::Pledge && member->owner == nullptr) {
        atom.pledge = pledgeIndex(shape, member->pledge());
    }
    // A loose signal is an atom on its pledges table row, after every pledge
    if (member->kind() == MemberKind::Signal && member->owner == nullptr) {
        const std::int32_t signal = signalIndex(shape, member->signal());
        const auto rows = static_cast<std::int64_t>(shape.pledges.size());
        atom.pledge = signal < 0 ? noIndex : rows + signal;
    }
    atom.isResolved = atom.sub != noIndex || atom.pledge != noIndex;
    atom.lo = member->lo;
    atom.hi = member->hi;
    return atom;
}

// The postfix program of one source line, a post order walk of the tree
void IRBuilder::postfixOf(ReqId id, const ContractShape& shape, std::vector<IRReqOp>& ops) const {
    const ReqNode& node = checked_.program.ast.req(id);
    if (const auto* atom = std::get_if<ReqAtom>(&node.kind)) {
        const auto& atoms = shape.requirementAtoms;
        const auto found = std::find(atoms.begin(), atoms.end(), atom->name);
        const auto index = found == atoms.end() ? 0 : found - atoms.begin();
        ops.push_back(IRReqOp{IRReqOpKind::Atom, static_cast<std::int64_t>(index)});
    } else if (const auto* negation = std::get_if<ReqNot>(&node.kind)) {
        postfixOf(negation->operand, shape, ops);
        ops.push_back(IRReqOp{IRReqOpKind::Not, 0});
    } else if (const auto* conjunction = std::get_if<ReqAnd>(&node.kind)) {
        postfixOf(conjunction->lhs, shape, ops);
        postfixOf(conjunction->rhs, shape, ops);
        ops.push_back(IRReqOp{IRReqOpKind::And, 0});
    } else if (const auto* disjunction = std::get_if<ReqOr>(&node.kind)) {
        postfixOf(disjunction->lhs, shape, ops);
        postfixOf(disjunction->rhs, shape, ops);
        ops.push_back(IRReqOp{IRReqOpKind::Or, 0});
    }
}

IRRequirements IRBuilder::sourceBlock(const ContractShape& shape) const {
    IRRequirements lowered{true, {}, {}, {}, {}};
    for (const std::string& name : shape.requirementAtoms) {
        lowered.atoms.push_back(sourceAtom(shape, name));
    }
    const RequirementsDecl& block = *shape.requirements;
    if (block.fulfill) {
        postfixOf(*block.fulfill, shape, lowered.fulfill);
    }
    if (block.partial) {
        postfixOf(*block.partial, shape, lowered.partial);
    }
    if (block.breakLine) {
        postfixOf(*block.breakLine, shape, lowered.breakLine);
    }
    return lowered;
}

// The default atoms are one fulfilled atom per item, subcontracts then
// loose pledges and signals in declaration order, then the same items again
// as broken atoms. fulfill is the AND chain over the fulfilled atoms,
// partial the OR chain over the fulfilled subcontract atoms, break the AND
// chain over the broken atoms. A contract with no items, or with more than
// the atom index reaches, carries none and the runtime folds its items
IRRequirements IRBuilder::defaultBlock(const ContractShape& shape) const {
    const auto subs = static_cast<std::int64_t>(shape.subs.size());
    std::vector<std::int64_t> loose;
    for (std::size_t i = 0; i < shape.pledges.size(); ++i) {
        if (shape.pledges[i].subOrdinal < 0) {
            loose.push_back(static_cast<std::int64_t>(i));
        }
    }
    for (std::size_t i = 0; i < shape.signals.size(); ++i) {
        if (shape.signals[i].subOrdinal < 0) {
            loose.push_back(static_cast<std::int64_t>(shape.pledges.size() + i));
        }
    }
    const std::int64_t items = subs + static_cast<std::int64_t>(loose.size());
    IRRequirements lowered{false, {}, {}, {}, {}};
    if (items == 0 || items * defaultAtomKinds > maxAtomIndex + 1) {
        return lowered;
    }
    for (const IRAtomKind kind : {IRAtomKind::Fulfilled, IRAtomKind::Broken}) {
        for (std::int64_t i = 0; i < subs; ++i) {
            const SubcontractDecl* sub = shape.subs[static_cast<std::size_t>(i)];
            lowered.atoms.push_back(IRAtom{sub->name, kind, i, noIndex, true, 0, 0});
        }
        for (const std::int64_t index : loose) {
            lowered.atoms.push_back(
                IRAtom{rowName(shape, index), kind, noIndex, index, true, 0, 0});
        }
    }
    std::vector<std::int64_t> fulfilled;
    std::vector<std::int64_t> fulfilledSubs;
    std::vector<std::int64_t> broken;
    for (std::int64_t i = 0; i < items; ++i) {
        fulfilled.push_back(i);
        broken.push_back(items + i);
        if (i < subs) {
            fulfilledSubs.push_back(i);
        }
    }
    lowered.fulfill = chainOf(fulfilled, IRReqOpKind::And);
    lowered.partial = chainOf(fulfilledSubs, IRReqOpKind::Or);
    lowered.breakLine = chainOf(broken, IRReqOpKind::And);
    return lowered;
}

std::vector<IRAmends> IRBuilder::amendsOf(const ContractShape& shape) {
    std::vector<IRAmends> lowered;
    for (const Member& member : shape.decl->members) {
        const auto* amends = std::get_if<AmendsDecl>(&member);
        if (amends == nullptr) {
            continue;
        }
        const auto plan = checked_.tables.amends.find(amends);
        if (plan != checked_.tables.amends.end()) {
            lowered.push_back(amendOf(shape, *amends, plan->second));
        }
    }
    return lowered;
}

// One block: the plan's maps and seeds, each vow item placed by its index,
// and N's vow types read back so a prior read is typed without the codes
IRAmends IRBuilder::amendOf(const ContractShape& shape, const AmendsDecl& amends,
                            const AmendPlan& plan) {
    IRAmends lowered{amends.version, amends.lo,  amends.hi,     plan.from,
                     plan.vowMap,    plan.itemMap, plan.subMap, plan.remedyMap,
                     {},             plan.isCourseRestarted,    false,
                     {},             {},                        {}};
    for (const AmendSeed& seed : plan.seeds) {
        lowered.seeds.push_back(IRLatchSeed{seed.item, latchStateOf(seed.state)});
    }
    for (const AmendItem& item : amends.items) {
        if (const auto* vow = std::get_if<AmendVow>(&item)) {
            lowered.vows.push_back(IRAmendVow{vowIndex(shape, vow->name), vow->value});
            lowered.hasVowItems = true;
        }
    }
    for (const RecordedVow& vow : plan.from.vows) {
        lowered.priorVowTypes.push_back(
            typeFromCode(checked_.types, vow.type).value_or(TyId{}));
    }
    return lowered;
}

}  // namespace geas
