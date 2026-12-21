// The workflow surface of geas.h past fulfillment: the tick on one instance
// and over a runtime, the ticker, signal delivery and its payload, and the
// program step a compiled body calls through std.process
#include "core.hpp"
#include "signal.hpp"
#include "status.hpp"

using namespace geas::rt;

// ---- the tick and the ticker ----

GEAS_EXPORT GeasStatus geas_instance_tick(GeasContract* c) {
    if (!c) return GEAS_ERR_TYPE;
    return toC(instanceTick(c));
}

GEAS_EXPORT GeasStatus geas_runtime_tick(GeasRuntime* rt) {
    if (!rt) return GEAS_ERR_TYPE;
    return toC(runtimeTick(*rt));
}

GEAS_EXPORT GeasStatus geas_runtime_start_ticker(GeasRuntime* rt, uint32_t interval_ms) {
    if (!rt || interval_ms == 0) return GEAS_ERR_TYPE;
    return toC(tickerStart(*rt, interval_ms));
}

GEAS_EXPORT GeasStatus geas_runtime_stop_ticker(GeasRuntime* rt) {
    if (!rt) return GEAS_ERR_TYPE;
    return toC(tickerStop(*rt));
}

// ---- signals ----

GEAS_EXPORT GeasStatus geas_signal(GeasContract* c, const char* name, const GeasValue* args,
                                   size_t nargs) {
    if (!c || !name) return GEAS_ERR_TYPE;
    if (nargs > 0 && !args) return GEAS_ERR_TYPE;
    return toC(signalDeliver(c, name, args, nargs));
}

GEAS_EXPORT GeasStatus geas_signal_payload(GeasContract* c, const char* name,
                                           const GeasValue** out) {
    if (!c || !name || !out) return GEAS_ERR_TYPE;
    return toC(signalPayload(c, name, out));
}

// ---- program steps ----

GEAS_EXPORT GeasStatus geas_process_run(void* ctx, const GeasValue* args, size_t nargs,
                                        GeasValue* out) {
    if (!ctx || !out || !args) return GEAS_ERR_TYPE;
    return toC(processRun(static_cast<GeasContract*>(ctx), args, nargs, out));
}
