// The first class pledge value. A value of pledge type is the internal
// GEAS_TY_PLEDGE_REF: as.box holds the GeasContract* of the signed instance
// it binds, and as.list.len holds the address of the pledge's name, a string literal
// of this module. A call through the value is the same synchronous fulfill
// a call on the instance makes, by the same name, so the gate, the terms,
// the retries, the latch, and the checked boundary are the ones that call
// meets. Like the instance handle the value never crosses the boundary, so
// no table, frame, or row ever carries the tag
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

}  // namespace

// The value binding one pledge on the instance handle given as C text
CValue CEmitter::genPledgeValue(std::string_view handle, const PledgeDecl& pledge) {
    const CallableSig sig = lookup_.pledgeSig(pledge);
    std::string value = newValue();
    setTag(value, "GEAS_TY_PLEDGE_REF");
    line(joined(value, ".as.box = ", handle, ";"));
    line(joined(value, ".as.list.len = (uint64_t)(uintptr_t)\"", pledge.name, "\";"));
    return CValue{std::move(value), types().pledge(sig.params, sig.ret)};
}

// instance.pledge named without a call
CValue CEmitter::genInstancePledgeValue(const Expr& expr, const MemberExpr& member,
                                        const CValue& base) {
    const ContractDecl* contract = lookup_.contractOf(base.type);
    const PledgeDecl* pledge = lookup_.resolved().findPledge(contract, member.name);
    if (contract == nullptr || pledge == nullptr) {
        unsupportedAt(expr, joined("member access '.", member.name, "' on this instance"));
        return badValue();
    }
    return genPledgeValue(joined("(GeasContract*)", base.name, ".as.box"), *pledge);
}

// p(args) through a pledge value. The arguments are lowered against the
// value's own params, the fulfill runs on the bound instance by the bound
// name, and the answer, which that instance owns, is deep copied home at
// once the way a call on the instance copies it
CValue CEmitter::genPledgeValueCall(const CallExpr& call, const CValue& callee) {
    const TyNode node = nodeOf(callee.type);
    const std::vector<CValue> values = genArgs(node.args, call.args);
    const std::string array = genValueArray(values);
    const std::string result = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_pledge_fulfill_sync((GeasContract*)", callee.name,
                ".as.box, (const char*)(uintptr_t)", callee.name, ".as.list.len, ", array, ", ",
                countOf(values.size()), ", NULL, 0, &", result, ");"));
    returnUnlessOk(status);
    std::string home = newValue();
    const std::string copyStatus = freshName();
    line(joined("GeasStatus ", copyStatus, " = geas_value_deep_copy(cc, &", result, ", &", home,
                ");"));
    returnUnlessOk(copyStatus);
    return CValue{std::move(home), node.ret.isSet() ? node.ret : unknown()};
}

}  // namespace geas
