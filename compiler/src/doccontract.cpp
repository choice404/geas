// The second pass of geas doc over one contract, see docbuilder.hpp
#include "docbuilder.hpp"
#include "hash.hpp"

namespace geas::doc {

namespace {

constexpr std::string_view symbolKey = "symbol";

// What every member reader of one contract reads by
struct Reader {
    const ModuleIR& ir;
    const nav::TokenView& view;
    const IRContract& contract;
    std::vector<nav::FileRange> ranges;

    int line(std::int64_t lo) const { return lineAt(ir.source.text, ranges, lo); }
    std::string type(TyId id) const { return ir.types.render(id); }
    std::string expr(ExprId id) const {
        const Expr& node = ir.bodies.expr(id);
        return spanText(view, node.lo, node.hi);
    }
};

std::vector<Typed> typedParams(const Reader& reader, const std::vector<std::string>& names,
                               const CallableSig& sig) {
    std::vector<Typed> params;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const bool hasType = i < sig.params.size();
        params.push_back(Typed{names[i], hasType ? reader.type(sig.params[i]) : std::string{}});
    }
    return params;
}

// The declared attributes, the keys the language reads itself left out
std::vector<AttrValue> declaredAttrs(const Reader& reader, const std::vector<IRAttr>& attrs) {
    std::vector<AttrValue> out;
    for (const IRAttr& attr : attrs) {
        if (!attr.isBuiltin) {
            out.push_back(AttrValue{attr.key, reader.expr(attr.value)});
        }
    }
    return out;
}

// The name a pledges table row or subcontract ordinal goes by
std::string refName(const IRContract& contract, const IRItemRef& ref) {
    const auto index = static_cast<std::size_t>(ref.index);
    if (ref.index < 0) {
        return "?";
    }
    if (ref.kind == IRRefKind::Sub) {
        const auto& name = index < contract.subs.size() ? contract.subs[index].name : std::nullopt;
        return name.value_or("subcontract " + std::to_string(ref.index + 1));
    }
    if (index < contract.pledges.size()) {
        return contract.pledges[index].name;
    }
    const std::size_t signal = index - contract.pledges.size();
    return signal < contract.signals.size() ? contract.signals[signal].name : "?";
}

Terms termsOf(const IRContract& contract, const IRTerms& terms) {
    Terms out{terms.withinMilliseconds, {}, std::nullopt};
    for (const IRItemRef& ref : terms.after) {
        out.after.push_back(refName(contract, ref));
    }
    if (terms.retry) {
        const IRRetry& retry = *terms.retry;
        out.retry = Retry{retry.count, retry.everyMilliseconds, retry.backoff,
                          retry.capMilliseconds, retry.on};
    }
    return out;
}

// Where a pledge or remedy body comes from, a foreign symbol's name unquoted
void readBody(const Reader& reader, bool hasBody, const std::vector<IRAttr>& attrs, Item& item) {
    item.body = hasBody ? BodyKind::Geas : BodyKind::Host;
    for (const IRAttr& attr : attrs) {
        const std::string text = reader.expr(attr.value);
        if (hasBody || attr.key != symbolKey || text.size() < 2) {
            continue;
        }
        item.body = BodyKind::Foreign;
        item.symbol = text.substr(1, text.size() - 2);
    }
}

std::optional<std::string> subName(const IRContract& contract, int ordinal) {
    if (ordinal < 0) {
        return std::nullopt;
    }
    return refName(contract, IRItemRef{IRRefKind::Sub, ordinal});
}

Item itemHead(const Reader& reader, ItemKind kind, const std::string& name, std::int64_t lo) {
    Item item;
    item.kind = kind;
    item.name = name;
    item.line = reader.line(lo);
    item.doc = docAt(reader.view, lo);
    return item;
}

Item pledgeItem(const Reader& reader, const IRPledge& pledge) {
    Item item = itemHead(reader, ItemKind::Pledge, pledge.name, pledge.lo);
    item.params = typedParams(reader, pledge.params, pledge.sig);
    item.returns = reader.type(pledge.sig.ret);
    item.terms = termsOf(reader.contract, pledge.terms);
    item.attrs = declaredAttrs(reader, pledge.attrs);
    readBody(reader, pledge.body.has_value(), pledge.attrs, item);
    item.subcontract = subName(reader.contract, pledge.subOrdinal);
    const auto ordinal = static_cast<std::size_t>(pledge.subOrdinal);
    item.isTransactional = pledge.subOrdinal >= 0 && ordinal < reader.contract.subs.size() &&
                           reader.contract.subs[ordinal].isTransactional;
    item.mangled = pledge.mangled;
    return item;
}

Item signalItem(const Reader& reader, const IRSignal& signal) {
    Item item = itemHead(reader, ItemKind::Signal, signal.name, signal.lo);
    item.params = typedParams(reader, signal.params, signal.sig);
    item.terms = termsOf(reader.contract, signal.terms);
    item.attrs = declaredAttrs(reader, signal.attrs);
    item.subcontract = subName(reader.contract, signal.subOrdinal);
    return item;
}

Item remedyItem(const Reader& reader, const IRRemedy& remedy) {
    Item item = itemHead(reader, ItemKind::Remedy, remedy.name, remedy.lo);
    if (remedy.param && !remedy.sig.params.empty()) {
        item.params.push_back(Typed{*remedy.param, reader.type(remedy.sig.params.front())});
    }
    item.returns = reader.type(remedy.sig.ret);
    item.terms = termsOf(reader.contract, remedy.terms);
    item.attrs = declaredAttrs(reader, remedy.attrs);
    readBody(reader, remedy.body.has_value(), remedy.attrs, item);
    item.target = remedy.targetName;
    item.mangled = remedy.mangled;
    return item;
}

Item clauseItem(const Reader& reader, const IRClause& clause) {
    Item item = itemHead(reader, ItemKind::Clause, clause.name, clause.lo);
    item.params = typedParams(reader, clause.params, clause.sig);
    item.returns = reader.type(clause.sig.ret);
    return item;
}

Subcontract subItem(const Reader& reader, const IRSub& sub, int ordinal) {
    Subcontract out{sub.name, reader.line(sub.lo), docAt(reader.view, sub.lo), sub.isTransactional,
                    termsOf(reader.contract, sub.terms), declaredAttrs(reader, sub.attrs), {}};
    for (const IRPledge& pledge : reader.contract.pledges) {
        if (pledge.subOrdinal == ordinal) {
            out.members.push_back(pledge.name);
        }
    }
    for (const IRSignal& signal : reader.contract.signals) {
        if (signal.subOrdinal == ordinal) {
            out.members.push_back(signal.name);
        }
    }
    return out;
}

// A schema's line and comment, from its name token inside the contract
Schema schemaItem(const Reader& reader, const IRSchema& schema) {
    Schema out{schema.name, 0, {}, {}};
    const int name = reader.view.findName(reader.contract.lo, reader.contract.hi, schema.name);
    if (name > 0 && reader.view.kind(name - 1) == TokenKind::KwSchema) {
        const std::int64_t lo = reader.view.tokens()[static_cast<std::size_t>(name - 1)].lo;
        out.line = reader.line(lo);
        out.doc = docAt(reader.view, lo);
    }
    if (schema.record >= 0 && static_cast<std::size_t>(schema.record) < reader.ir.records.size()) {
        for (const FieldSig& field : reader.ir.records[static_cast<std::size_t>(schema.record)].fields) {
            out.columns.push_back(Typed{field.name, reader.type(field.type)});
        }
    }
    return out;
}

// The written lines, or the items the synthesized defaults fold over
Requirements requirementsOf(const IRContract& contract, const ContractFacts& facts) {
    if (facts.written.isWritten) {
        return facts.written;
    }
    Requirements out;
    for (std::size_t k = 0; k < contract.subs.size(); ++k) {
        out.subcontracts.push_back(refName(contract, IRItemRef{IRRefKind::Sub,
                                                               static_cast<std::int64_t>(k)}));
    }
    for (const IRPledge& pledge : contract.pledges) {
        if (pledge.subOrdinal < 0) {
            out.items.push_back(pledge.name);
        }
    }
    for (const IRSignal& signal : contract.signals) {
        if (signal.subOrdinal < 0) {
            out.items.push_back(signal.name);
        }
    }
    return out;
}

void readMembers(const Reader& reader, Contract& out) {
    const IRContract& contract = reader.contract;
    for (const IRVow& vow : contract.vows) {
        out.vows.push_back(Vow{vow.name, reader.line(vow.lo), docAt(reader.view, vow.lo),
                               reader.type(vow.type),
                               vow.init ? std::optional{reader.expr(*vow.init)} : std::nullopt});
    }
    for (const IRPledge& pledge : contract.pledges) {
        out.pledges.push_back(pledgeItem(reader, pledge));
    }
    for (std::size_t k = 0; k < contract.subs.size(); ++k) {
        out.subcontracts.push_back(subItem(reader, contract.subs[k], static_cast<int>(k)));
    }
    for (const IRSignal& signal : contract.signals) {
        out.signals.push_back(signalItem(reader, signal));
    }
    for (const IRRemedy& remedy : contract.remedies) {
        out.remedies.push_back(remedyItem(reader, remedy));
    }
    for (const IRClause& clause : contract.clauses) {
        out.clauses.push_back(clauseItem(reader, clause));
    }
    for (const IRSchema& schema : contract.schemas) {
        out.schemas.push_back(schemaItem(reader, schema));
    }
}

}  // namespace

Contract describeContract(const ModuleIR& ir, const nav::TokenView& view,
                          const IRContract& contract, const ContractFacts& facts) {
    const Reader reader{ir, view, contract, rangesOf(ir.source)};
    Contract out;
    out.name = contract.name;
    out.isInternal = contract.isInternal;
    out.line = reader.line(contract.lo);
    out.doc = docAt(view, contract.lo);
    out.version = contract.version;
    out.termMilliseconds = contract.termMilliseconds;
    out.attrs = declaredAttrs(reader, contract.attrs);
    out.incorporates = facts.incorporates;
    readMembers(reader, out);
    out.requirements = requirementsOf(contract, facts);
    if (contract.course) {
        out.course = describeCourse(ir, view, contract);
        out.courseHash = "0x" + hashHex16(contract.courseHash);
    }
    out.amends = facts.amends;
    out.shapeHash = "0x" + hashHex16(contract.shapeHash);
    out.descriptor = mangleSymbol(contract.name, "", contract.shapeHash, contract.version);
    return out;
}

}  // namespace geas::doc
