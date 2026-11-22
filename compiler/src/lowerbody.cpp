// The body lowering's driver and its small toolbox, see lowerbody.hpp
#include "lowerbody.hpp"

#include <utility>

#include "emittext.hpp"

namespace geas {

namespace {

// The subcontract a pledge sits in runs its bodies inside one episode when
// it is transactional
bool isInEpisode(const IRContract& contract, const IRPledge& pledge) {
    if (pledge.subOrdinal < 0) {
        return false;
    }
    const auto ordinal = static_cast<std::size_t>(pledge.subOrdinal);
    return ordinal < contract.subs.size() && contract.subs[ordinal].isTransactional;
}

}  // namespace

void lowerBodies(ModuleIR& ir) {
    BodyLowering{ir}.run();
}

BodyLowering::BodyLowering(ModuleIR& ir) : ir_{ir}, lookup_{ir, scratch_} {}

void BodyLowering::run() {
    for (IRContract& contract : ir_.contracts) {
        lowerContract(contract);
    }
}

// Every body of one contract: its clauses, its pledges and remedies with a
// body, its course, and the vows function of each amends block
void BodyLowering::lowerContract(IRContract& contract) {
    contract_ = &contract;
    for (IRClause& clause : contract.clauses) {
        clause.lowered =
            lowerFrame(clause.params, clause.sig, clause.body, clause.sig.ret, clause.lo, clause.hi);
    }
    for (IRPledge& pledge : contract.pledges) {
        if (!pledge.body) {
            continue;
        }
        pledge.lowered =
            lowerFrame(pledge.params, pledge.sig, *pledge.body, pledge.sig.ret, pledge.lo, pledge.hi);
        pledge.lowered->isEpisode = isInEpisode(contract, pledge);
    }
    for (IRRemedy& remedy : contract.remedies) {
        if (!remedy.body) {
            continue;
        }
        std::vector<std::string> params;
        if (remedy.param) {
            params.push_back(*remedy.param);
        }
        remedy.lowered =
            lowerFrame(params, remedy.sig, *remedy.body, remedy.sig.ret, remedy.lo, remedy.hi);
    }
    if (contract.course) {
        lowerCourse(*contract.course);
    }
    for (IRAmends& amends : contract.amends) {
        lowerAmends(contract, amends);
    }
    contract_ = nullptr;
}

// One frame: the parameters bound by name in their own scope, then the block
LBody BodyLowering::lowerFrame(const std::vector<std::string>& params, const CallableSig& sig,
                               BlockId body, TyId ret, std::int64_t lo, std::int64_t hi) {
    beginBody(ret, lo, hi);
    LBody lowered;
    pushScope();
    for (std::size_t i = 0; i < params.size(); ++i) {
        const TyId type = i < sig.params.size() ? sig.params[i] : unknown();
        lowered.params.push_back(
            declare(params[i], LLocalKind::Param, type, static_cast<std::int64_t>(i)));
    }
    lowered.block = lowerBlock(body);
    popScope();
    return lowered;
}

// The vows function of one amends block: every vow of this version in
// scope as its slot, then each vow item, its value copied into the slot
void BodyLowering::lowerAmends(IRContract& contract, IRAmends& amends) {
    beginBody(TyId{}, amends.lo, amends.hi);
    amend_ = &amends;
    LAmendBody lowered;
    pushScope();
    for (std::size_t i = 0; i < contract.vows.size(); ++i) {
        lowered.vows.push_back(declare(contract.vows[i].name, LLocalKind::VowSlot,
                                       contract.vows[i].type, static_cast<std::int64_t>(i)));
    }
    for (const IRAmendVow& item : amends.vows) {
        if (item.vow < 0) {
            continue;
        }
        const IRVow& vow = contract.vows[static_cast<std::size_t>(item.vow)];
        lowered.items.push_back(LAmendStore{item.vow, lowerExpr(item.value, vow.type)});
    }
    popScope();
    amend_ = nullptr;
    amends.lowered = std::move(lowered);
}

void BodyLowering::beginBody(TyId ret, std::int64_t lo, std::int64_t hi) {
    scopes_.clear();
    returnType_ = ret;
    spanLo_ = lo;
    spanHi_ = hi;
}

TyNode BodyLowering::nodeOf(TyId type) const {
    return type.isSet() ? types().node(type) : TyNode{};
}

LExprId BodyLowering::make(TyId type, LExprKind kind) {
    return out().add(LExpr{type, std::move(kind)});
}

// A fault node, typed unknown the way a value nothing could lower is
LExprId BodyLowering::fault(std::int64_t lo, std::int64_t hi, std::string message) {
    return make(unknown(), LFault{lo, hi, std::move(message), {}});
}

LFault BodyLowering::unsupportedFault(std::int64_t lo, std::int64_t hi,
                                      std::string_view what) const {
    return LFault{lo, hi, joined("codegen: not yet supported: ", what), {}};
}

LExprId BodyLowering::unsupported(const Expr& expr, std::string_view what,
                                  std::vector<LExprId> operands) {
    LFault refused = unsupportedFault(expr.lo, expr.hi, what);
    refused.operands = std::move(operands);
    return make(unknown(), std::move(refused));
}

// Whether a type is a composite whose value is more than one union field,
// the values that carry a data pointer or a box, so a bare struct copy
// aliases them and a copy has to walk the whole shape
bool BodyLowering::isComposite(TyId type) const {
    switch (kindOf(type)) {
        case TyKind::Named:
        case TyKind::List:
        case TyKind::Map:
        case TyKind::Tuple:
        case TyKind::Option:
        case TyKind::Result: return true;
        default: return false;
    }
}

// A value given its own instance owned storage: a scalar or a string rides
// through and a composite is deep copied
LExprId BodyLowering::copyOut(LExprId value) {
    return copyAs(value, typeOf(value));
}

// The copy a slot of type takes, decided by the slot's type
LExprId BodyLowering::copyAs(LExprId value, TyId type) {
    if (!isComposite(type)) {
        return value;
    }
    return make(type, LDeepCopy{value});
}

void BodyLowering::pushScope() {
    scopes_.emplace_back();
}

void BodyLowering::popScope() {
    scopes_.pop_back();
}

LocalId BodyLowering::declare(const std::string& name, LLocalKind kind, TyId type,
                              std::int64_t index) {
    const LocalId local = out().add(LLocal{name, type, kind, index});
    scopes_.back().insert_or_assign(name, local);
    return local;
}

std::optional<LocalId> BodyLowering::lookupLocal(std::string_view name) const {
    const std::string key{name};
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        const auto found = scope->find(key);
        if (found != scope->end()) {
            return found->second;
        }
    }
    return std::nullopt;
}

LExprId BodyLowering::readLocal(LocalId local) {
    return make(out().local(local).type, LLocalRead{local});
}

}  // namespace geas
