// Remedies in a compiled module: a thunk per remedy with a body, in the
// uniform frame a pledge thunk uses with the target's Ok value in slot 0
// when the remedy takes it, then the remedy table in declaration order. An
// abstract remedy carries NULL where a compiled one carries its thunk and
// binds by "Contract.remedy" or its mangled name, the way an abstract pledge
// does. The descriptor's workflow tail closes the file's view of a contract
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

}  // namespace

// The parameter checks and bindings of one frame, the argument count first
void CEmitter::emitFrameChecks(const std::vector<std::string>& params, const CallableSig& sig) {
    line(joined("if (nargs != ", countOf(params.size()), ") return GEAS_ERR_TYPE;"));
    for (std::size_t i = 0; i < params.size(); ++i) {
        const TyId type = i < sig.params.size() ? sig.params[i] : unknown();
        const std::string_view tag = lookup_.tagOf(type);
        const std::string index = countOf(i);
        if (!tag.empty()) {
            line(joined("if (args[", index, "].ty != ", tag, ") return GEAS_ERR_TYPE;"));
        }
        declare(params[i], joined("args[", index, "]"), type);
    }
}

// Emits one remedy thunk. A body that runs off its end reports Unit, which
// the remedy pass reads as success the way it reads an Ok
void CEmitter::emitRemedyThunk(const IRRemedy& remedy) {
    const CallableSig& sig = remedy.sig;
    beginBody(sig.ret, remedy.lo, remedy.hi);
    bool hasBindingAttrs = false;
    for (const IRAttr& attr : remedy.attrs) {
        hasBindingAttrs = hasBindingAttrs || attr.isBuiltin;
    }
    if (hasBindingAttrs) {
        lookup_.unsupported(remedy.lo, remedy.hi, "remedy attributes in a compiled module");
    }
    std::vector<std::string> params;
    if (remedy.param) {
        params.push_back(*remedy.param);
    }
    pushScope();
    emitFrameChecks(params, sig);
    genBlock(*remedy.body);
    popScope();
    top(joined("static GeasStatus ", remedy.mangled,
               "(void* ctx, const GeasValue* args, size_t nargs,"));
    top("                           GeasValue* out) {");
    top("    GeasContract* cc = (GeasContract*)ctx;");
    top("    (void)cc;");
    top("    (void)args;");
    endBody();
}

// The pledges table index of the pledge a remedy undoes
std::int64_t CEmitter::remedyTargetIndex(const IRRemedy& remedy) const {
    if (remedy.target >= 0) {
        return remedy.target;
    }
    lookup_.fault(remedy.lo, remedy.hi,
                  joined("codegen: remedy '", remedy.name, "' names no pledge of the table"));
    return 0;
}

// The remedy table, NULL when the contract declares no remedy. The arrays
// each remedy's terms point at land first
std::string CEmitter::emitRemedyTable(const IRContract& contract) {
    if (contract.remedies.empty()) {
        return "NULL";
    }
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < contract.remedies.size(); ++i) {
        const IRRemedy& remedy = contract.remedies[i];
        const std::string terms =
            termEntry(contract, remedy.terms, joined("remedy_", countOf(i)), remedy.lo, remedy.hi);
        const std::string_view thunk = remedy.body ? std::string_view{remedy.mangled} : "NULL";
        rows.push_back(joined("    { \"", remedy.name, "\", \"", remedy.mangled, "\", ",
                              decimal(remedyTargetIndex(remedy)), ", ",
                              remedy.takesValue ? "1" : "0", ", ", thunk, ", ", terms, " },"));
    }
    top(joined("static const GeasRemedyDesc ", contractStem(contract.name), "_remedies[] = {"));
    for (const std::string& row : rows) {
        top(row);
    }
    top("};");
    top("");
    return joined(contractStem(contract.name), "_remedies");
}

// Every workflow table of one contract and the descriptor lines that point
// at them, empty for a contract outside the workflow surface
std::vector<std::string> CEmitter::emitWorkflowTail(const IRContract& contract) {
    if (!hasWorkflowTail(contract)) {
        return {};
    }
    const std::string kinds = emitKinds(contract);
    const std::string terms = emitPledgeTerms(contract);
    const std::string subTerms = emitSubTerms(contract);
    const std::string remedies = emitRemedyTable(contract);
    const std::int64_t termMilliseconds = contract.termMilliseconds.value_or(0);
    return {
        joined("    ", kinds, ", ", terms, ", ", subTerms, ","),
        joined("    ", countOf(contract.remedies.size()), ", ", remedies, ","),
        joined("    ", decimal(termMilliseconds), ","),
    };
}

}  // namespace geas
