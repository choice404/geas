// The signal surface and the program step, the two calls a host or a body
// makes into the workflow beside fulfillment
#pragma once

#include <geas/geas.h>

#include <cstddef>

#include "status.hpp"

namespace geas::rt {

// geas_signal and geas_signal_payload, signal.cpp
Status signalDeliver(GeasContract* c, const char* name, const GeasValue* args, size_t nargs);
Status signalPayload(GeasContract* c, const char* name, const GeasValue** out);

// geas_process_run, process.cpp: the command checked, the child spawned and
// reaped, its exit read back as a Result on the instance
Status processRun(GeasContract* c, const GeasValue* args, size_t nargs, GeasValue* out);

}  // namespace geas::rt
