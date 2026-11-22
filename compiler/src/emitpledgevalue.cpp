// The first class pledge value and the vow of another instance. A value of
// pledge type is the internal GEAS_TY_PLEDGE_REF: as.box holds the
// GeasContract* of the signed instance it binds, and as.list.len holds the
// address of the pledge's name, a string literal of this module. A call
// through the value is the same synchronous fulfill a call on the instance
// makes, by the same name, so the gate, the terms, the retries, the latch,
// and the checked boundary are the ones that call meets. Like the instance
// handle the value never crosses the boundary, so no table, frame, or row
// ever carries the tag
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

}  // namespace

// instance.pledge named without a call
CValue CEmitter::genPledgeValue(const LPledgeValue& value, TyId type) {
    const CValue base = genExpr(value.instance);
    std::string out = newValue();
    setTag(out, "GEAS_TY_PLEDGE_REF");
    line(joined(out, ".as.box = (GeasContract*)", base.name, ".as.box;"));
    line(joined(out, ".as.list.len = (uint64_t)(uintptr_t)\"", value.pledge, "\";"));
    return CValue{std::move(out), type};
}

// p(args): the fulfill runs on the bound instance by the bound name, and
// its answer is that instance's until the copy home around this node
CValue CEmitter::genFulfillValue(const LFulfillValue& fulfill, TyId type) {
    const CValue callee = genExpr(fulfill.callee);
    const std::vector<CValue> values = genArgs(fulfill.args);
    const std::string array = genValueArray(values);
    std::string result = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_pledge_fulfill_sync((GeasContract*)", callee.name,
                ".as.box, (const char*)(uintptr_t)", callee.name, ".as.list.len, ", array, ", ",
                countOf(values.size()), ", NULL, 0, &", result, ");"));
    returnUnlessOk(status);
    return CValue{std::move(result), type};
}

// A vow of another instance, geas_vow_ref borrowing the locked value for
// the copy home that wraps this node
CValue CEmitter::genInstanceVow(const LInstanceVow& read) {
    const CValue base = genExpr(read.instance);
    std::string borrowed = freshName();
    line(joined("const GeasValue* ", borrowed, " = geas_vow_ref((GeasContract*)", base.name,
                ".as.box, \"", read.name, "\");"));
    line(joined("if (!", borrowed, ") ", failExit("GEAS_ERR_NAME")));
    return CValue{std::move(borrowed), TyId{}, true};
}

}  // namespace geas
