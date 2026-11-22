// Spelling the calls: len and the Bytes conversions, Process.run, a bare
// clause, sign and resume, a fulfill on another instance, break, status,
// park, and partial on one, and a signal delivered through one. An
// instance value is the internal GEAS_TY_INSTANCE handle in as.box, the one
// exception to value semantics: a let or a bind copies the handle, not the
// contract. Every runtime call runs in the body's exit convention, a status
// other than GEAS_OK leaving the body with it
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

// The C helper of a Bytes conversion
std::string_view bytesHelper(LBytesOp op) {
    switch (op) {
        case LBytesOp::FromList: return "geas_bytes_from";
        case LBytesOp::Text: return "geas_bytes_text";
        case LBytesOp::ToList: return "geas_bytes_list";
    }
    return "geas_bytes_list";
}

}  // namespace

std::vector<CValue> CEmitter::genArgs(const std::vector<LExprId>& args) {
    std::vector<CValue> values;
    for (const LExprId arg : args) {
        values.push_back(genExpr(arg));
    }
    return values;
}

// Gathers argument values into one stack GeasValue array and returns its
// name, or NULL for an empty list
std::string CEmitter::genValueArray(const std::vector<CValue>& values) {
    if (values.empty()) {
        return "NULL";
    }
    std::string array = freshName();
    std::string text = joined("GeasValue ", array, "[", countOf(values.size()), "] = { ");
    for (std::size_t i = 0; i < values.size(); ++i) {
        text.append(i > 0 ? ", " : "");
        text.append(values[i].name);
    }
    text.append(" };");
    line(text);
    return array;
}

// A List answers its element count off the header, a Map half the slot
// count of its flat [k0,v0,...] store, Bytes its byte length
CValue CEmitter::genLen(const LLen& len, TyId type) {
    const CValue subject = genExpr(len.subject);
    std::string value = newValue();
    setTag(value, "GEAS_TY_INT");
    if (len.mode == LLenMode::Map) {
        line(joined(value, ".as.i = (int64_t)(", subject.name, ".as.list.len / 2);"));
    } else {
        const std::string_view length =
            len.mode == LLenMode::Bytes ? ".as.s.len;" : ".as.list.len;";
        line(joined(value, ".as.i = (int64_t)", subject.name, length));
    }
    return CValue{std::move(value), type};
}

CValue CEmitter::genBytesConvert(const LBytesConvert& convert, TyId type) {
    const CValue subject = genExpr(convert.subject);
    std::string value = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = ", bytesHelper(convert.op), "(cc, &", subject.name,
                ", &", value, ");"));
    returnUnlessOk(status);
    return CValue{std::move(value), type};
}

CValue CEmitter::genProcessRun(const LProcessRun& run, TyId type) {
    const CValue command = genExpr(run.command);
    std::string value = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_process_run(cc, &", command.name, ", 1, &", value,
                ");"));
    returnUnlessOk(status);
    return CValue{std::move(value), type};
}

// A clause runs as a static function in the thunk's exit convention, its
// value arriving through the out slot
CValue CEmitter::genClauseCall(const LClauseCall& call, TyId type) {
    const std::string array = genValueArray(genArgs(call.args));
    std::string result = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = ", clauseFunctionName(contract_->name, call.clause),
                "(cc, ", array, ", &", result, ");"));
    returnUnlessOk(status);
    return CValue{std::move(result), type};
}

// The named vow overrides of a sign as one GeasVowBinding array, NULL when
// the call overrides nothing
std::string CEmitter::genVowBindings(const LSign& sign) {
    if (sign.bindings.empty()) {
        return "NULL";
    }
    std::string array = freshName();
    line(joined("GeasVowBinding ", array, "[", countOf(sign.bindings.size()), "];"));
    for (std::size_t i = 0; i < sign.bindings.size(); ++i) {
        const CValue value = genExpr(sign.bindings[i].value);
        const std::string slot = joined(array, "[", countOf(i), "]");
        line(joined(slot, ".name = \"", sign.bindings[i].label, "\";"));
        line(joined(slot, ".value = ", value.name, ";"));
    }
    return array;
}

CValue CEmitter::genInstanceHandle(std::string_view instance, TyId type) {
    std::string value = newValue();
    setTag(value, "GEAS_TY_INSTANCE");
    line(joined(value, ".as.box = ", instance, ";"));
    return CValue{std::move(value), type};
}

// The sign runs against the runtime the running instance rides, the
// expected hash 0 since the callee's descriptor came from this same IR
CValue CEmitter::genSign(const LSign& sign, TyId type) {
    const std::string bindings = genVowBindings(sign);
    const std::string instance = freshName();
    line(joined("GeasContract* ", instance, " = NULL;"));
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_contract_sign(geas_instance_runtime(cc), \"",
                sign.contract, "\", ", bindings, ", ", countOf(sign.bindings.size()), ", 0, &",
                instance, ");"));
    returnUnlessOk(status);
    return genInstanceHandle(instance, type);
}

CValue CEmitter::genResume(const LResume& resume, TyId type) {
    const CValue dsn = genExpr(resume.dsn);
    const CValue key = genExpr(resume.key);
    const std::string instance = freshName();
    line(joined("GeasContract* ", instance, " = NULL;"));
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_instance_resume_v(geas_instance_runtime(cc), &",
                dsn.name, ", &", key.name, ", 0, &", instance, ");"));
    returnUnlessOk(status);
    return genInstanceHandle(instance, type);
}

// One synchronous fulfill against the callee; its answer is the callee's
// until the copy home around this node moves it
CValue CEmitter::genFulfill(const LFulfill& fulfill, TyId type) {
    const CValue base = genExpr(fulfill.instance);
    const std::vector<CValue> values = genArgs(fulfill.args);
    const std::string array = genValueArray(values);
    std::string result = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_pledge_fulfill_sync((GeasContract*)", base.name,
                ".as.box, \"", fulfill.pledge, "\", ", array, ", ", countOf(values.size()),
                ", NULL, 0, &", result, ");"));
    returnUnlessOk(status);
    return CValue{std::move(result), type};
}

// break and park answer the zeroed Unit, status the state's canonical name
// borrowing static bytes, and partial a PartialResult on the running instance
CValue CEmitter::genInstanceCall(const LInstanceCall& call, TyId type) {
    const CValue base = genExpr(call.instance);
    const std::string handle = joined("(GeasContract*)", base.name, ".as.box");
    if (call.op == LInstanceOp::Status) {
        std::string value = freshName();
        line(joined("GeasValue ", value, " = geas_state_value((const GeasContract*)", base.name,
                    ".as.box);"));
        return CValue{std::move(value), type};
    }
    if (call.op == LInstanceOp::Partial) {
        std::string value = newValue();
        const std::string status = freshName();
        line(joined("GeasStatus ", status, " = geas_partial_value(", handle, ", cc, &", value, ");"));
        returnUnlessOk(status);
        return CValue{std::move(value), type};
    }
    std::string text = joined("geas_contract_break(", handle, ");");
    if (call.op == LInstanceOp::Park) {
        const CValue dsn = genExpr(call.args[0]);
        const CValue key = genExpr(call.args[1]);
        text = joined("geas_instance_park_v(", handle, ", &", dsn.name, ", &", key.name, ");");
    }
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = ", text));
    returnUnlessOk(status);
    return CValue{newValue(), type};
}

// The event delivered into the callee instance, Unit as the value
CValue CEmitter::genSignal(const LSignal& signal, TyId type) {
    const CValue base = genExpr(signal.instance);
    const std::vector<CValue> values = genArgs(signal.args);
    const std::string array = genValueArray(values);
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_signal((GeasContract*)", base.name, ".as.box, \"",
                signal.signal, "\", ", array, ", ", countOf(values.size()), ");"));
    returnUnlessOk(status);
    return CValue{newValue(), type};
}

}  // namespace geas
