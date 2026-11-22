// The module layer and one contract's items of the dump-ir listing, see
// irdump.hpp
#include "irdump.hpp"

#include <algorithm>
#include <utility>

#include "emittext.hpp"
#include "hash.hpp"
#include "irdumper.hpp"

namespace geas {

namespace {

constexpr std::size_t indentationWidth = 2;

std::string_view globalKindName(IRGlobalKind kind) {
    switch (kind) {
        case IRGlobalKind::Record: return "record";
        case IRGlobalKind::Sum: return "sum";
        case IRGlobalKind::Variant: return "variant";
        case IRGlobalKind::Provisional: return "provisional";
        case IRGlobalKind::Contract: return "contract";
    }
    return "contract";
}

std::string_view memberKindName(IRMemberKind kind) {
    switch (kind) {
        case IRMemberKind::Vow: return "vow";
        case IRMemberKind::Pledge: return "pledge";
        case IRMemberKind::Clause: return "clause";
        case IRMemberKind::Subcontract: return "subcontract";
        case IRMemberKind::Signal: return "signal";
        case IRMemberKind::Remedy: return "remedy";
    }
    return "vow";
}

// Every key of a map, sorted, so a listing never follows hash order
template <typename Map>
std::vector<std::string> sortedKeys(const Map& map) {
    std::vector<std::string> keys;
    for (const auto& entry : map) {
        keys.push_back(entry.first);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

std::string subText(int subOrdinal) {
    return subOrdinal < 0 ? std::string{"loose"} : joined("sub ", decimal(subOrdinal));
}

}  // namespace

std::string_view wrapName(WrapKind kind) {
    switch (kind) {
        case WrapKind::Some: return "Some";
        case WrapKind::Ok: return "Ok";
        case WrapKind::Err: return "Err";
        case WrapKind::Mut: return "mut";
    }
    return "Some";
}

std::string listText(const std::vector<std::int32_t>& values) {
    std::string out{"["};
    for (std::size_t i = 0; i < values.size(); ++i) {
        out.append(joined(i > 0 ? ", " : "", decimal(values[i])));
    }
    return out + "]";
}

std::string dumpIR(const ModuleIR& ir) {
    return IRDumper{ir}.run();
}

std::string IRDumper::run() && {
    line(0, "module");
    dumpRecords();
    dumpSums();
    dumpGlobals();
    for (const IRContract& contract : ir_.contracts) {
        dumpContract(contract);
    }
    return std::move(out_);
}

void IRDumper::line(int level, std::string_view text) {
    out_.append(static_cast<std::size_t>(level) * indentationWidth, ' ');
    out_.append(text);
    out_.push_back('\n');
}

std::string IRDumper::typeText(TyId type) const {
    return type.isSet() ? ir_.types.render(type) : std::string{"?"};
}

std::string IRDumper::fieldsText(const std::vector<FieldSig>& fields) const {
    std::string out;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        out.append(joined(i > 0 ? ", " : "", fields[i].name, ": ", typeText(fields[i].type)));
    }
    return out;
}

// (name: Type, ...) -> Ret, the way the source spelled the signature
std::string IRDumper::signatureText(const std::vector<std::string>& params,
                                    const CallableSig& sig) const {
    std::string out{"("};
    for (std::size_t i = 0; i < params.size(); ++i) {
        const TyId type = i < sig.params.size() ? sig.params[i] : TyId{};
        out.append(joined(i > 0 ? ", " : "", params[i], ": ", typeText(type)));
    }
    return joined(out, ") -> ", typeText(sig.ret));
}

void IRDumper::dumpRecords() {
    for (std::size_t i = 0; i < ir_.records.size(); ++i) {
        const IRRecord& record = ir_.records[i];
        line(1, joined("record ", decimal(static_cast<std::int64_t>(i)), " ", record.name, " { ",
                       fieldsText(record.fields), " }"));
    }
}

// Each sum with its variants under their tags
void IRDumper::dumpSums() {
    for (std::size_t i = 0; i < ir_.sums.size(); ++i) {
        const IRSum& sum = ir_.sums[i];
        line(1, joined("sum ", decimal(static_cast<std::int64_t>(i)), " ", sum.name));
        for (std::size_t tag = 0; tag < sum.variants.size(); ++tag) {
            const IRVariant& variant = sum.variants[tag];
            const std::string payload =
                variant.fields.empty() ? std::string{}
                                       : joined("(", fieldsText(variant.fields), ")");
            line(2, joined("tag ", decimal(static_cast<std::int64_t>(tag)), " ", variant.name,
                           payload));
        }
    }
}

void IRDumper::dumpGlobals() {
    line(1, "globals");
    for (const std::string& name : sortedKeys(ir_.globals)) {
        const IRGlobal& global = ir_.globals.at(name);
        const std::string variant =
            global.kind == IRGlobalKind::Variant ? joined(" tag ", decimal(global.variant)) : "";
        line(2, joined(name, " ", globalKindName(global.kind), " ", decimal(global.index), variant,
                       " package ", decimal(global.package)));
    }
}

void IRDumper::dumpContract(const IRContract& contract) {
    dumpHeader(contract);
    dumpVows(contract);
    dumpPledges(contract);
    dumpSignals(contract);
    dumpSubs(contract);
    dumpRemedies(contract);
    dumpClauses(contract);
    dumpSchemas(contract);
    dumpMembers(contract);
    dumpRequirements(contract.requirements);
    for (const IRAmends& amends : contract.amends) {
        dumpAmends(amends);
    }
    dumpTypeTable(contract.types);
    dumpCourse(contract);
}

// The contract line, its hashes and shape, its term, and its attributes
void IRDumper::dumpHeader(const IRContract& contract) {
    line(1, joined("contract ", contract.name, " version ", decimal(contract.version),
                   contract.isInternal ? " internal" : "", " package ",
                   decimal(contract.package)));
    line(2, joined("shape hash 0x", hashHex16(contract.shapeHash)));
    line(2, joined("shape ", contract.shape));
    if (contract.course) {
        line(2, joined("course hash 0x", hashHex16(contract.courseHash)));
    }
    if (contract.termMilliseconds) {
        line(2, joined("term ", decimal(*contract.termMilliseconds), "ms"));
    }
    for (const TypeLayout& layout : contract.layouts) {
        line(2, joined("layout ", layout.name, " ", layout.definition));
    }
    dumpAttrs(2, contract.attrs);
}

void IRDumper::dumpAttrs(int level, const std::vector<IRAttr>& attrs) {
    for (const IRAttr& attr : attrs) {
        line(level, joined("attr ", attr.key, " = ", exprHead(ir_.bodies.expr(attr.value)),
                           attr.isBuiltin ? " builtin" : ""));
    }
}

// The terms of one declaration, nothing for a declaration that wrote none
void IRDumper::dumpTerms(int level, const IRTerms& terms) {
    if (terms.withinMilliseconds) {
        line(level, joined("within ", decimal(*terms.withinMilliseconds), "ms"));
    }
    for (const IRItemRef& ref : terms.after) {
        line(level, joined("after ", ref.kind == IRRefKind::Sub ? "sub " : "row ",
                           decimal(ref.index)));
    }
    if (!terms.retry) {
        return;
    }
    const IRRetry& retry = *terms.retry;
    std::string text = joined("retry ", decimal(retry.count));
    if (retry.everyMilliseconds) {
        text.append(joined(" every ", decimal(*retry.everyMilliseconds), "ms"));
    }
    if (retry.backoff) {
        text.append(joined(" backoff ", *retry.backoff));
    }
    if (retry.capMilliseconds) {
        text.append(joined(" cap ", decimal(*retry.capMilliseconds), "ms"));
    }
    for (std::size_t i = 0; i < retry.on.size(); ++i) {
        text.append(joined(i == 0 ? " on " : ", ", retry.on[i], " tag ", decimal(retry.onTags[i])));
    }
    line(level, text);
}

void IRDumper::dumpVows(const IRContract& contract) {
    for (std::size_t i = 0; i < contract.vows.size(); ++i) {
        const IRVow& vow = contract.vows[i];
        line(2, joined("vow ", decimal(static_cast<std::int64_t>(i)), " ", vow.name, ": ",
                       typeText(vow.type), vow.init ? " default" : ""));
        if (vow.init) {
            dumpExpr(3, *vow.init);
        }
    }
}

// Each pledge on its pledges table row, then its terms, attributes, and body
void IRDumper::dumpPledges(const IRContract& contract) {
    for (std::size_t i = 0; i < contract.pledges.size(); ++i) {
        const IRPledge& pledge = contract.pledges[i];
        line(2, joined("pledge row ", decimal(static_cast<std::int64_t>(i)), " ", pledge.name,
                       signatureText(pledge.params, pledge.sig), " ", subText(pledge.subOrdinal)));
        line(3, joined("mangled ", pledge.mangled));
        line(3, joined("signature ", pledge.signature, " hash 0x", hashHex16(pledge.sigHash)));
        dumpTerms(3, pledge.terms);
        dumpAttrs(3, pledge.attrs);
        dumpOptionalBody(3, pledge.body);
    }
}

void IRDumper::dumpSignals(const IRContract& contract) {
    const auto rows = static_cast<std::int64_t>(contract.pledges.size());
    for (std::size_t i = 0; i < contract.signals.size(); ++i) {
        const IRSignal& signal = contract.signals[i];
        line(2, joined("signal row ", decimal(rows + static_cast<std::int64_t>(i)), " ",
                       signal.name, signatureText(signal.params, signal.sig), " ",
                       subText(signal.subOrdinal)));
        dumpTerms(3, signal.terms);
        dumpAttrs(3, signal.attrs);
    }
}

void IRDumper::dumpSubs(const IRContract& contract) {
    for (std::size_t i = 0; i < contract.subs.size(); ++i) {
        const IRSub& sub = contract.subs[i];
        line(2, joined("sub ", decimal(static_cast<std::int64_t>(i)), " ",
                       sub.name.value_or("(anonymous)"),
                       sub.isTransactional ? " transactional" : ""));
        dumpTerms(3, sub.terms);
        dumpAttrs(3, sub.attrs);
    }
}

// Each remedy with the row it undoes and whether it is handed the Ok value
void IRDumper::dumpRemedies(const IRContract& contract) {
    for (std::size_t i = 0; i < contract.remedies.size(); ++i) {
        const IRRemedy& remedy = contract.remedies[i];
        std::vector<std::string> params;
        if (remedy.param) {
            params.push_back(*remedy.param);
        }
        line(2, joined("remedy ", decimal(static_cast<std::int64_t>(i)), " ", remedy.name,
                       signatureText(params, remedy.sig), " for ", remedy.targetName, " row ",
                       decimal(remedy.target), remedy.takesValue ? " takes value" : ""));
        line(3, joined("mangled ", remedy.mangled));
        line(3, joined("signature ", remedy.signature, " hash 0x", hashHex16(remedy.sigHash)));
        dumpTerms(3, remedy.terms);
        dumpAttrs(3, remedy.attrs);
        dumpOptionalBody(3, remedy.body);
    }
}

void IRDumper::dumpClauses(const IRContract& contract) {
    for (const IRClause& clause : contract.clauses) {
        line(2, joined("clause ", clause.name, signatureText(clause.params, clause.sig)));
        line(3, "body");
        dumpBlock(4, clause.body);
    }
}

void IRDumper::dumpSchemas(const IRContract& contract) {
    for (const IRSchema& schema : contract.schemas) {
        line(2, joined("schema ", schema.name, " row record ", decimal(schema.record)));
    }
}

void IRDumper::dumpMembers(const IRContract& contract) {
    line(2, "members");
    for (const std::string& name : sortedKeys(contract.members)) {
        const IRMember& member = contract.members.at(name);
        line(3, joined(name, " ", memberKindName(member.kind), " ", decimal(member.index),
                       member.isLoose ? " loose" : ""));
    }
}

void IRDumper::dumpOptionalBody(int level, const std::optional<BlockId>& body) {
    if (!body) {
        line(level, "abstract");
        return;
    }
    line(level, "body");
    dumpBlock(level + 1, *body);
}

}  // namespace geas
