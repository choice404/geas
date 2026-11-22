// Lowering the call expression. The callables are len and the Bytes
// conversions, a sum variant constructor, a bare clause of the enclosing
// contract, sign and resume on a contract name, Process.run, the Store
// namespace, the pledge, break, status, park, and partial operations on a
// signed instance, a signal delivered through one, and a call through a
// pledge value. A fulfill's answer belongs to the instance that ran it, so
// every one is wrapped in a copy home onto the running instance
#include "emittext.hpp"
#include "lowerbody.hpp"

namespace geas {

LExprId BodyLowering::lowerCall(const Expr& expr, const CallExpr& call) {
    const Expr& callee = arena().expr(call.callee);
    if (const auto* identifier = std::get_if<Identifier>(&callee.kind)) {
        if (std::optional<LExprId> value = lowerNamedCall(expr, call, *identifier)) {
            return *value;
        }
    }
    if (const auto* member = std::get_if<MemberExpr>(&callee.kind)) {
        if (std::optional<LExprId> value = lowerStaticCall(expr, call, *member)) {
            return *value;
        }
        const LExprId base = lowerExpr(member->base, TyId{});
        if (kindOf(typeOf(base)) == TyKind::Contract) {
            return lowerInstanceCall(expr, call, *member, base);
        }
        return unsupported(expr, "a call in a pledge body", {base});
    }
    const LExprId value = lowerExpr(call.callee, TyId{});
    if (kindOf(typeOf(value)) == TyKind::Pledge) {
        return lowerPledgeValueCall(call, value);
    }
    return unsupported(expr, "a call in a pledge body", {value});
}

// A call through a bare name no local shadows: len, a Bytes conversion, a
// clause of the enclosing contract, or a variant constructor
std::optional<LExprId> BodyLowering::lowerNamedCall(const Expr& expr, const CallExpr& call,
                                                    const Identifier& callee) {
    if (lookupLocal(callee.name)) {
        return std::nullopt;
    }
    if (callee.name == "len") {
        return lowerLen(call);
    }
    if (callee.name == "bytes" || callee.name == "text" || callee.name == "byte_list") {
        return lowerBytesConversion(call, callee.name);
    }
    const IRMember* member = contract_->member(callee.name);
    if (member != nullptr && member->kind == IRMemberKind::Clause && member->index >= 0) {
        return lowerClauseCall(contract_->clauses[static_cast<std::size_t>(member->index)], call);
    }
    const IRGlobal* global = ir_.global(callee.name);
    if (global != nullptr && global->kind == IRGlobalKind::Variant) {
        return lowerVariant(expr, callee.name, call.args);
    }
    return std::nullopt;
}

// A call on a bare name that is not a value: sign or resume on a contract
// name, Process.run, or an operation of the Store namespace
std::optional<LExprId> BodyLowering::lowerStaticCall(const Expr& expr, const CallExpr& call,
                                                     const MemberExpr& callee) {
    const auto* base = std::get_if<Identifier>(&arena().expr(callee.base).kind);
    if (base == nullptr || lookupLocal(base->name)) {
        return std::nullopt;
    }
    const IRGlobal* global = ir_.global(base->name);
    if (global == nullptr && base->name == "Process") {
        return lowerProcessCall(call);
    }
    if (global == nullptr || global->kind != IRGlobalKind::Contract) {
        if (base->name == "Store") {
            return lowerStoreOp(expr, call, callee.name);
        }
        return std::nullopt;
    }
    const IRContract* contract =
        global->index < 0 ? nullptr : &ir_.contracts[static_cast<std::size_t>(global->index)];
    if (contract != nullptr && callee.name == "sign") {
        return lowerSign(expr, call, *contract);
    }
    if (contract != nullptr && callee.name == "resume") {
        return lowerResume(expr, call, *contract);
    }
    return unsupported(expr, "this call on a contract name in a pledge body");
}

LExprId BodyLowering::lowerInstanceCall(const Expr& expr, const CallExpr& call,
                                        const MemberExpr& callee, LExprId base) {
    if (callee.name == "break") {
        return lowerInstanceOp(LInstanceOp::Break, call, base);
    }
    if (callee.name == "status") {
        return lowerInstanceOp(LInstanceOp::Status, call, base);
    }
    if (callee.name == "park") {
        return lowerInstanceOp(LInstanceOp::Park, call, base);
    }
    if (callee.name == "partial") {
        return lowerInstanceOp(LInstanceOp::Partial, call, base);
    }
    const IRContract* contract = lookup_.contractOf(typeOf(base));
    const IRSignal* signal = contract == nullptr ? nullptr : contract->signalNamed(callee.name);
    if (signal != nullptr) {
        return lowerSignalCall(call, *signal, base);
    }
    return lowerPledgeCall(expr, call, callee, base);
}

// A positional argument list, each value lowered against its parameter
std::vector<LExprId> BodyLowering::lowerArgs(const std::vector<TyId>& params,
                                             const std::vector<Argument>& args) {
    std::vector<LExprId> values;
    for (std::size_t i = 0; i < args.size(); ++i) {
        values.push_back(lowerExpr(args[i].value, i < params.size() ? params[i] : TyId{}));
    }
    return values;
}

// len(x) on a List, a Map, or Bytes, as an Int
LExprId BodyLowering::lowerLen(const CallExpr& call) {
    const LExprId subject = lowerExpr(call.args.front().value, TyId{});
    const TyKind kind = kindOf(typeOf(subject));
    const LLenMode mode = kind == TyKind::Map     ? LLenMode::Map
                          : kind == TyKind::Bytes ? LLenMode::Bytes
                                                  : LLenMode::List;
    return make(types().scalar(TyKind::Int), LLen{mode, subject});
}

// bytes(list) and bytes(s), text(b), and byte_list(b), each copying its
// answer onto the running instance
LExprId BodyLowering::lowerBytesConversion(const CallExpr& call, std::string_view name) {
    const TyId byteList = types().list(types().scalar(TyKind::Byte));
    const LExprId subject = lowerExpr(call.args.front().value, name == "bytes" ? byteList : TyId{});
    if (name == "bytes") {
        return make(types().scalar(TyKind::Bytes), LBytesConvert{LBytesOp::FromList, subject});
    }
    if (name == "text") {
        const TyId text = types().option(types().scalar(TyKind::String));
        return make(text, LBytesConvert{LBytesOp::Text, subject});
    }
    return make(byteList, LBytesConvert{LBytesOp::ToList, subject});
}

LExprId BodyLowering::lowerProcessCall(const CallExpr& call) {
    const LExprId command = lowerExpr(call.args.front().value, types().named("Command"));
    const TyId type = types().result(types().scalar(TyKind::Unit), types().named("ExitError"));
    return make(type, LProcessRun{command});
}

LExprId BodyLowering::lowerClauseCall(const IRClause& clause, const CallExpr& call) {
    const CallableSig& sig = clause.sig;
    std::vector<LExprId> args = lowerArgs(sig.params, call.args);
    return make(sig.ret.isSet() ? sig.ret : unknown(), LClauseCall{clause.name, std::move(args)});
}

// Contract.sign(named vow overrides), each value lowered against its vow's
// type. An internal contract emits no descriptor, so it cannot be signed
// by name from a body
LExprId BodyLowering::lowerSign(const Expr& expr, const CallExpr& call,
                                const IRContract& contract) {
    if (contract.isInternal) {
        return unsupported(
            expr, joined("signing the internal contract '", contract.name, "' in a pledge body"));
    }
    LSign sign{contract.name, {}};
    for (const Argument& arg : call.args) {
        const std::string label = arg.label.value_or("");
        const IRMember* member = contract.member(label);
        const bool isVow =
            member != nullptr && member->kind == IRMemberKind::Vow && member->index >= 0;
        const TyId type =
            isVow ? contract.vows[static_cast<std::size_t>(member->index)].type : TyId{};
        sign.bindings.push_back(LVowBinding{label, lowerExpr(arg.value, type)});
    }
    return make(types().contract(contract.name), std::move(sign));
}

LExprId BodyLowering::lowerResume(const Expr& expr, const CallExpr& call,
                                  const IRContract& contract) {
    if (contract.isInternal) {
        return unsupported(
            expr, joined("resuming the internal contract '", contract.name, "' in a pledge body"));
    }
    const TyId text = types().scalar(TyKind::String);
    const LExprId dsn = lowerExpr(call.args[0].value, text);
    const LExprId key = lowerExpr(call.args[1].value, text);
    return make(types().contract(contract.name), LResume{contract.name, dsn, key});
}

// instance.pledge(args), one synchronous fulfill on the callee, its answer
// copied home at once so it outlives the callee's break
LExprId BodyLowering::lowerPledgeCall(const Expr& expr, const CallExpr& call,
                                      const MemberExpr& callee, LExprId base) {
    const IRContract* contract = lookup_.contractOf(typeOf(base));
    const IRPledge* pledge = contract == nullptr ? nullptr : contract->pledgeNamed(callee.name);
    if (pledge == nullptr) {
        return unsupported(
            expr, joined("the call '", callee.name, "' on this instance in a pledge body"), {base});
    }
    const CallableSig& sig = pledge->sig;
    std::vector<LExprId> args = lowerArgs(sig.params, call.args);
    const TyId type = sig.ret.isSet() ? sig.ret : unknown();
    const LExprId answer = make(type, LFulfill{base, callee.name, std::move(args)});
    return make(type, LCopyHome{answer});
}

// p(args) through a pledge value, against the value's own params, the
// answer copied home the way a call on the instance copies it
LExprId BodyLowering::lowerPledgeValueCall(const CallExpr& call, LExprId callee) {
    const TyNode node = nodeOf(typeOf(callee));
    std::vector<LExprId> args = lowerArgs(node.args, call.args);
    const TyId type = node.ret.isSet() ? node.ret : unknown();
    const LExprId answer = make(type, LFulfillValue{callee, std::move(args)});
    return make(type, LCopyHome{answer});
}

// break, status, park, and partial on an instance. break and park answer
// Unit, status the state's name, and partial a PartialResult built on the
// running instance
LExprId BodyLowering::lowerInstanceOp(LInstanceOp op, const CallExpr& call, LExprId base) {
    LInstanceCall lowered{op, base, {}};
    TyId type = types().scalar(TyKind::Unit);
    if (op == LInstanceOp::Park) {
        const TyId text = types().scalar(TyKind::String);
        lowered.args.push_back(lowerExpr(call.args[0].value, text));
        lowered.args.push_back(lowerExpr(call.args[1].value, text));
    } else if (op == LInstanceOp::Status) {
        type = types().scalar(TyKind::String);
    } else if (op == LInstanceOp::Partial) {
        type = types().named("PartialResult");
    }
    return make(type, std::move(lowered));
}

// instance.signal(args): the event delivered into the callee instance
LExprId BodyLowering::lowerSignalCall(const CallExpr& call, const IRSignal& signal, LExprId base) {
    std::vector<LExprId> args = lowerArgs(signal.sig.params, call.args);
    return make(types().scalar(TyKind::Unit), LSignal{base, signal.name, std::move(args)});
}

}  // namespace geas
