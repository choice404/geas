// The status vocabulary of the C++ engine. Status mirrors GeasStatus value for
// value, so a shim maps one to the other with a cast, and Result carries a
// value or the status that stopped it. Every exported symbol is defined
// through GEAS_EXPORT in an abi*.cpp file and nowhere else
#pragma once

#include <geas/geas.h>

#include <cstdint>
#include <expected>

#define GEAS_EXPORT extern "C" __attribute__((visibility("default")))

namespace geas::rt {

enum class Status : int {
    Ok = GEAS_OK,
    State = GEAS_ERR_STATE,
    Type = GEAS_ERR_TYPE,
    Version = GEAS_ERR_VERSION,
    Unbound = GEAS_ERR_UNBOUND,
    Name = GEAS_ERR_NAME,
    Deadlock = GEAS_ERR_DEADLOCK,
    OOM = GEAS_ERR_OOM,
    Load = GEAS_ERR_LOAD,
    Net = GEAS_ERR_NET,
    Store = GEAS_ERR_STORE,
};

template <class T>
using Result = std::expected<T, Status>;

using Fail = std::unexpected<Status>;

constexpr GeasStatus toC(Status s) {
    return static_cast<GeasStatus>(s);
}

constexpr Status fromC(GeasStatus s) {
    return static_cast<Status>(s);
}

// The status a Result carries, Ok for a value
template <class T>
constexpr Status statusOf(const Result<T>& r) {
    return r ? Status::Ok : r.error();
}

}  // namespace geas::rt
