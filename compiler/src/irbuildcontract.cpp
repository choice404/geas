// The IR builder's descriptor layer: one contract's items, terms,
// attributes, and namespace, see irbuild.hpp
#include <utility>

#include "attributes.hpp"
#include "irbuilder.hpp"

namespace geas {

namespace {

// A lowered signature, the unknown typed empty one for a declaration the
// tables miss, the way every emitter has always read it
template <typename Map, typename Key>
CallableSig sigIn(const Map& map, const Key* key, TypeArena& types) {
    const auto found = map.find(key);
    return found == map.end() ? CallableSig{{}, types.unknown()} : found->second;
}

std::vector<std::string> paramNames(const std::vector<Field>& params) {
    std::vector<std::string> names;
    for (const Field& param : params) {
        names.push_back(param.name);
    }
    return names;
}

std::vector<IRClause> clausesOf(const ContractDecl& contract, const Sigs& sigs,
                                TypeArena& types) {
    std::vector<IRClause> clauses;
    for (const Member& member : contract.members) {
        const auto* clause = std::get_if<ClauseDecl>(&member);
        if (clause != nullptr) {
            clauses.push_back(IRClause{clause->name, clause->lo, clause->hi,
                                       paramNames(clause->params),
                                       sigIn(sigs.clauses, clause, types), clause->body, {}});
        }
    }
    return clauses;
}

IRMemberKind memberKindOf(MemberKind kind) {
    switch (kind) {
        case MemberKind::Vow: return IRMemberKind::Vow;
        case MemberKind::Pledge: return IRMemberKind::Pledge;
        case MemberKind::Clause: return IRMemberKind::Clause;
        case MemberKind::Subcontract: return IRMemberKind::Subcontract;
        case MemberKind::Signal: return IRMemberKind::Signal;
        case MemberKind::Remedy: return IRMemberKind::Remedy;
    }
    return IRMemberKind::Vow;
}

template <typename Item, typename Decl>
std::int32_t positionOf(const std::vector<Item>& items, const Decl* decl) {
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i] == decl) {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

}  // namespace

IRContract IRBuilder::buildContract(ContractShape& shape) {
    const ContractDecl& decl = *shape.decl;
    const GlobalEntry* global = checked_.resolved.global(decl.name);
    IRContract contract;
    contract.name = decl.name;
    contract.isInternal = decl.isInternal;
    contract.package = global == nullptr ? 0 : global->package;
    contract.lo = decl.lo;
    contract.hi = decl.hi;
    contract.version = shape.version;
    contract.termMilliseconds = shape.termMilliseconds;
    contract.attrs = attrsOf(decl.attrs, AttrTarget::Contract);
    addItems(shape, contract);
    contract.clauses = clausesOf(decl, checked_.sigs, checked_.types);
    contract.requirements = requirementsOf(shape);
    const auto course = checked_.tables.courses.find(shape.decl);
    if (shape.course != nullptr && course != checked_.tables.courses.end()) {
        contract.course = IRCourse{shape.course->lo, shape.course->hi, std::move(course->second), {}, {}};
    }
    contract.courseHash = contract.course ? contract.course->lowered.courseHash : 0;
    contract.amends = amendsOf(shape);
    contract.layouts = shape.layouts;
    contract.shape = shape.shape;
    contract.shapeHash = shape.shapeHash;
    contract.recorded = recordShape(shape, checked_.sigs, checked_.types, contract.courseHash);
    addMembers(shape, contract);
    return contract;
}

void IRBuilder::addItems(const ContractShape& shape, IRContract& contract) const {
    for (const VowDecl* vow : shape.vows) {
        const auto sig = checked_.sigs.vows.find(vow);
        const TyId type = sig == checked_.sigs.vows.end() ? checked_.types.unknown()
                                                          : sig->second.type;
        contract.vows.push_back(IRVow{vow->name, vow->lo, vow->hi, type, vow->init});
    }
    for (const PledgeShape& pledge : shape.pledges) {
        contract.pledges.push_back(pledgeOf(shape, pledge));
    }
    for (const SubcontractDecl* sub : shape.subs) {
        contract.subs.push_back(IRSub{sub->name, sub->lo, sub->hi, sub->isTransactional,
                                      termsOf(shape, sub->terms),
                                      attrsOf(sub->attrs, AttrTarget::Subcontract)});
    }
    for (const SignalShape& signal : shape.signals) {
        contract.signals.push_back(signalOf(shape, signal));
    }
    for (const RemedyShape& remedy : shape.remedies) {
        contract.remedies.push_back(remedyOf(shape, remedy));
    }
    for (const SchemaDecl* schema : shape.schemas) {
        const auto found = ir_.recordsByName.find(schema->name);
        const std::int32_t record = found == ir_.recordsByName.end() ? -1 : found->second;
        contract.schemas.push_back(IRSchema{schema->name, record});
    }
}

IRPledge IRBuilder::pledgeOf(const ContractShape& shape, const PledgeShape& pledge) const {
    const PledgeDecl& decl = *pledge.decl;
    return IRPledge{decl.name,
                    decl.lo,
                    decl.hi,
                    pledge.subOrdinal,
                    paramNames(decl.params),
                    sigIn(checked_.sigs.pledges, &decl, checked_.types),
                    pledge.signature,
                    pledge.sigHash,
                    pledge.mangled,
                    decl.body,
                    termsOf(shape, decl.terms),
                    attrsOf(decl.attrs, AttrTarget::Pledge),
                    std::nullopt};
}

IRSignal IRBuilder::signalOf(const ContractShape& shape, const SignalShape& signal) const {
    const SignalDecl& decl = *signal.decl;
    return IRSignal{decl.name,
                    decl.lo,
                    decl.hi,
                    signal.subOrdinal,
                    paramNames(decl.params),
                    sigIn(checked_.sigs.signals, &decl, checked_.types),
                    termsOf(shape, decl.terms),
                    attrsOf(decl.attrs, AttrTarget::Signal)};
}

// A remedy is handed its target's Ok value when it declared the parameter
// and the target answers a Result whose Ok carries a value
IRRemedy IRBuilder::remedyOf(const ContractShape& shape, const RemedyShape& remedy) const {
    const RemedyDecl& decl = *remedy.decl;
    bool takesValue = false;
    if (decl.param && remedy.target != nullptr) {
        const TyId ret = sigIn(checked_.sigs.pledges, remedy.target, checked_.types).ret;
        takesValue = ret.isSet() && checked_.types.kindOf(ret) == TyKind::Result &&
                     checked_.types.kindOf(checked_.types.node(ret).args[0]) != TyKind::Unit;
    }
    std::optional<std::string> param;
    if (decl.param) {
        param = decl.param->name;
    }
    return IRRemedy{decl.name,
                    decl.target,
                    decl.lo,
                    decl.hi,
                    pledgeIndex(shape, remedy.target),
                    std::move(param),
                    takesValue,
                    sigIn(checked_.sigs.remedies, &decl, checked_.types),
                    remedy.signature,
                    remedy.sigHash,
                    remedy.mangled,
                    decl.body,
                    termsOf(shape, decl.terms),
                    attrsOf(decl.attrs, AttrTarget::Remedy),
                    std::nullopt};
}

// The terms of one declaration. Of each kind the last one written wins,
// though the checker holds each to at most once
IRTerms IRBuilder::termsOf(const ContractShape& shape, const std::vector<Term>& terms) const {
    IRTerms lowered;
    lowered.isWritten = !terms.empty();
    const Term* after = nullptr;
    for (const Term& term : terms) {
        if (const auto* within = std::get_if<WithinTerm>(&term.kind)) {
            lowered.withinMilliseconds = within->milliseconds;
        } else if (const auto* retry = std::get_if<RetryTerm>(&term.kind)) {
            lowered.retry = retryOf(*retry);
        } else {
            after = &term;
        }
    }
    if (after == nullptr) {
        return lowered;
    }
    lowered.hasAfter = true;
    lowered.afterLo = after->lo;
    lowered.afterHi = after->hi;
    const auto targets = checked_.tables.afterTargets.find(after);
    for (std::size_t i = 0; targets != checked_.tables.afterTargets.end() &&
                            i < targets->second.size(); ++i) {
        lowered.after.push_back(itemRefOf(shape, targets->second[i]));
    }
    return lowered;
}

// A pledge by its row, a signal after every pledge, a subcontract by its
// ordinal in the subs table
IRItemRef IRBuilder::itemRefOf(const ContractShape& shape, const OrderTarget& target) const {
    if (const auto* sub = std::get_if<const SubcontractDecl*>(&target)) {
        return IRItemRef{IRRefKind::Sub, positionOf(shape.subs, *sub)};
    }
    if (const auto* pledge = std::get_if<const PledgeDecl*>(&target)) {
        return IRItemRef{IRRefKind::Pledge, pledgeIndex(shape, *pledge)};
    }
    const std::int32_t signal = signalIndex(shape, std::get<const SignalDecl*>(target));
    const auto rows = static_cast<std::int64_t>(shape.pledges.size());
    return IRItemRef{IRRefKind::Pledge, signal < 0 ? -1 : rows + signal};
}

IRRetry IRBuilder::retryOf(const RetryTerm& retry) const {
    IRRetry lowered{retry.count, retry.everyMilliseconds, retry.backoff, retry.capMilliseconds,
                    retry.on, {}};
    for (const std::string& name : retry.on) {
        lowered.onTags.push_back(variantTag(name));
    }
    return lowered;
}

std::vector<IRAttr> IRBuilder::attrsOf(const std::vector<Attr>& attrs, AttrTarget target) const {
    std::vector<IRAttr> lowered;
    for (const Attr& attr : attrs) {
        lowered.push_back(IRAttr{attr.key, attr.value, isBuiltinAttr(attr.key, target)});
    }
    return lowered;
}

// The table index one namespace entry names, -1 when it names none
std::int32_t IRBuilder::memberIndex(const ContractShape& shape, const IRContract& contract,
                                    const MemberEntry& entry) const {
    switch (entry.kind()) {
        case MemberKind::Vow: return positionOf(shape.vows, entry.vow());
        case MemberKind::Pledge: return pledgeIndex(shape, entry.pledge());
        case MemberKind::Subcontract: return positionOf(shape.subs, entry.subcontract());
        case MemberKind::Signal: return signalIndex(shape, entry.signal());
        case MemberKind::Remedy: break;
        case MemberKind::Clause: {
            for (std::size_t i = 0; i < contract.clauses.size(); ++i) {
                if (contract.clauses[i].lo == entry.clause()->lo) {
                    return static_cast<std::int32_t>(i);
                }
            }
            return -1;
        }
    }
    for (std::size_t i = 0; i < shape.remedies.size(); ++i) {
        if (shape.remedies[i].decl == entry.remedy()) {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

// The contract namespace, and the pledges and signals an instance answers
// by name, both read off the resolver's tables
void IRBuilder::addMembers(const ContractShape& shape, IRContract& contract) const {
    const auto scope = checked_.resolved.contracts.find(shape.decl);
    if (scope != checked_.resolved.contracts.end()) {
        for (const auto& [name, entry] : scope->second.members) {
            contract.members.emplace(name, IRMember{memberKindOf(entry.kind()),
                                                    memberIndex(shape, contract, entry),
                                                    entry.owner == nullptr});
        }
    }
    for (const IRPledge& pledge : contract.pledges) {
        const std::int32_t index =
            pledgeIndex(shape, checked_.resolved.findPledge(shape.decl, pledge.name));
        if (index >= 0) {
            contract.pledgesByName.emplace(pledge.name, index);
        }
    }
    for (const IRSignal& signal : contract.signals) {
        const std::int32_t index =
            signalIndex(shape, checked_.resolved.findSignal(shape.decl, signal.name));
        if (index >= 0) {
            contract.signalsByName.emplace(signal.name, index);
        }
    }
}

std::int32_t IRBuilder::pledgeIndex(const ContractShape& shape, const PledgeDecl* pledge) const {
    for (std::size_t i = 0; pledge != nullptr && i < shape.pledges.size(); ++i) {
        if (shape.pledges[i].decl == pledge) {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

std::int32_t IRBuilder::signalIndex(const ContractShape& shape, const SignalDecl* signal) const {
    for (std::size_t i = 0; signal != nullptr && i < shape.signals.size(); ++i) {
        if (shape.signals[i].decl == signal) {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

}  // namespace geas
