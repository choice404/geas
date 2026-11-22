// The workflow tail of one contract's descriptor: the kind bytes that mark a
// signal's row of the pledges table, the terms of every pledge, signal, and
// subcontract with the after and retry on arrays they point at, the remedy
// table, and the contract's own term. A contract that declares none of the
// workflow surface emits none of it, and its descriptor names no positional
// field past sub_flags; the later tails it carries are designated fields.
//
// Signals ride the pledges table after every pledge, in declaration order,
// so a pledge keeps the index it always had and a signal's index is the
// pledge count plus its own ordinal
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

// A float spelling as C reads it, the underscores the lexer allows dropped
std::string floatText(const std::string& spelling) {
    std::string out;
    for (const char c : spelling) {
        if (c != '_') {
            out.push_back(c);
        }
    }
    return out;
}

// The pledges table index of an after target: a pledge by its row, a signal
// after every pledge, a subcontract by its ordinal in the subs table
std::string itemRefText(const IRItemRef& ref) {
    if (ref.index < 0) {
        return "";
    }
    const std::string_view kind = ref.kind == IRRefKind::Sub ? "GEAS_REF_SUB" : "GEAS_REF_PLEDGE";
    return joined("{ ", kind, ", ", decimal(ref.index), " }");
}

}  // namespace

bool hasWorkflowTail(const IRContract& contract) {
    if (!contract.signals.empty() || !contract.remedies.empty() || contract.termMilliseconds) {
        return true;
    }
    for (const IRPledge& pledge : contract.pledges) {
        if (pledge.terms.isWritten) {
            return true;
        }
    }
    for (const IRSub& sub : contract.subs) {
        if (sub.terms.isWritten) {
            return true;
        }
    }
    return false;
}

// Emits the after array of one term set and returns its symbol, NULL for a
// set that waits on nothing
std::string CEmitter::emitAfterArray(const IRTerms& terms, std::string_view symbol,
                                     std::size_t& count) {
    count = 0;
    if (terms.after.empty()) {
        return "NULL";
    }
    top(joined("static const GeasItemRef ", symbol, "[] = {"));
    for (const IRItemRef& target : terms.after) {
        const std::string ref = itemRefText(target);
        if (ref.empty()) {
            lookup_.fault(terms.afterLo, terms.afterHi,
                          "codegen: an after target did not resolve to a descriptor index");
            continue;
        }
        top(joined("    ", ref, ","));
        ++count;
    }
    top("};");
    top("");
    return std::string{symbol};
}

// Emits the retry on array of one retry term, each listed variant as its
// declaration index in the Err sum, and returns its symbol
std::string CEmitter::emitRetryOnArray(const IRRetry& retry, std::string_view symbol,
                                       std::int64_t lo, std::int64_t hi) {
    if (retry.on.empty()) {
        return "NULL";
    }
    top(joined("static const uint32_t ", symbol, "[] = {"));
    for (std::size_t i = 0; i < retry.on.size(); ++i) {
        if (retry.onTags[i] < 0) {
            lookup_.fault(lo, hi, joined("codegen: the retry on variant '", retry.on[i],
                                         "' has no declaration index"));
            continue;
        }
        top(joined("    ", decimal(retry.onTags[i]), ","));
    }
    top("};");
    top("");
    return std::string{symbol};
}

// The retry fields of one GeasTermDesc, the on array emitted first
void CEmitter::appendRetryFields(const IRRetry& retry, std::string_view onSymbol,
                                 std::int64_t lo, std::int64_t hi,
                                 std::vector<std::string>& fields) {
    fields.push_back(joined(".retry_count = ", decimal(retry.count)));
    if (retry.everyMilliseconds) {
        fields.push_back(joined(".retry_every_ms = ", decimal(*retry.everyMilliseconds)));
    }
    if (retry.backoff) {
        fields.push_back(joined(".retry_backoff = ", floatText(*retry.backoff)));
    }
    if (retry.capMilliseconds) {
        fields.push_back(joined(".retry_cap_ms = ", decimal(*retry.capMilliseconds)));
    }
    const std::string on = emitRetryOnArray(retry, onSymbol, lo, hi);
    if (!retry.on.empty()) {
        fields.push_back(
            joined(".nretry_on = ", countOf(retry.on.size()), ", .retry_on = ", on));
    }
}

/**
 * Emits the arrays one declaration's terms point at and spells its
 * GeasTermDesc initializer.
 * @params contract - the contract, terms - the declaration's terms, stem - the suffix that
 * names its arrays, lo - the span start, hi - the span end
 * @returns {std::string} - the initializer, { 0 } for a declaration with no terms
 */
std::string CEmitter::termEntry(const IRContract& contract, const IRTerms& terms,
                                std::string_view stem, std::int64_t lo, std::int64_t hi) {
    const std::string& name = contract.name;
    std::vector<std::string> fields;
    if (terms.withinMilliseconds) {
        fields.push_back(joined(".within_ms = ", decimal(*terms.withinMilliseconds)));
    }
    std::size_t afterCount = 0;
    const std::string after =
        emitAfterArray(terms, joined(contractStem(name), "_after_", stem), afterCount);
    if (afterCount > 0) {
        fields.push_back(joined(".nafter = ", countOf(afterCount), ", .after = ", after));
    }
    if (terms.retry) {
        appendRetryFields(*terms.retry, joined(contractStem(name), "_retry_on_", stem), lo, hi,
                          fields);
    }
    if (fields.empty()) {
        return "{ 0 }";
    }
    std::string out = "{ ";
    for (std::size_t i = 0; i < fields.size(); ++i) {
        out.append(i > 0 ? ", " : "");
        out.append(fields[i]);
    }
    return out + " }";
}

// The kind byte per pledges table row, NULL when no row is a signal
std::string CEmitter::emitKinds(const IRContract& contract) {
    if (contract.signals.empty()) {
        return "NULL";
    }
    top(joined("static const uint8_t ", contractStem(contract.name), "_kinds[] = {"));
    for (std::size_t i = 0; i < contract.pledges.size(); ++i) {
        top("    GEAS_KIND_PLEDGE,");
    }
    for (std::size_t i = 0; i < contract.signals.size(); ++i) {
        top("    GEAS_KIND_SIGNAL,");
    }
    top("};");
    top("");
    return joined(contractStem(contract.name), "_kinds");
}

// The terms per pledges table row, NULL when no pledge or signal has one.
// The arrays every entry points at land first, then the full length table
std::string CEmitter::emitPledgeTerms(const IRContract& contract) {
    bool hasTerms = false;
    for (const IRPledge& pledge : contract.pledges) {
        hasTerms = hasTerms || pledge.terms.isWritten;
    }
    for (const IRSignal& signal : contract.signals) {
        hasTerms = hasTerms || signal.terms.isWritten;
    }
    if (!hasTerms) {
        return "NULL";
    }
    std::vector<std::string> entries;
    for (std::size_t i = 0; i < contract.pledges.size(); ++i) {
        const IRPledge& pledge = contract.pledges[i];
        entries.push_back(termEntry(contract, pledge.terms, countOf(i), pledge.lo, pledge.hi));
    }
    for (std::size_t i = 0; i < contract.signals.size(); ++i) {
        const IRSignal& signal = contract.signals[i];
        entries.push_back(termEntry(contract, signal.terms, countOf(contract.pledges.size() + i),
                                    signal.lo, signal.hi));
    }
    top(joined("static const GeasTermDesc ", contractStem(contract.name), "_terms[] = {"));
    for (const std::string& entry : entries) {
        top(joined("    ", entry, ","));
    }
    top("};");
    top("");
    return joined(contractStem(contract.name), "_terms");
}

// The terms per subcontract, NULL when none carries one
std::string CEmitter::emitSubTerms(const IRContract& contract) {
    bool hasTerms = false;
    for (const IRSub& sub : contract.subs) {
        hasTerms = hasTerms || sub.terms.isWritten;
    }
    if (!hasTerms) {
        return "NULL";
    }
    std::vector<std::string> entries;
    for (std::size_t i = 0; i < contract.subs.size(); ++i) {
        const IRSub& sub = contract.subs[i];
        entries.push_back(
            termEntry(contract, sub.terms, joined("sub_", countOf(i)), sub.lo, sub.hi));
    }
    top(joined("static const GeasTermDesc ", contractStem(contract.name), "_sub_terms[] = {"));
    for (const std::string& entry : entries) {
        top(joined("    ", entry, ","));
    }
    top("};");
    top("");
    return joined(contractStem(contract.name), "_sub_terms");
}

}  // namespace geas
