// The names the bridge surface writes, held apart from the names a program
// declares. emit-proto writes the .proto, and protoc and the two session
// wrappers then spell every record, sum, and contract it carries in one Go
// package and one TypeScript module beside fixed names of their own:
// SessionEnd, SessionEndKind, the lifecycle messages, the per contract
// session handles, and the gRPC stubs. Each name lands as a claim in one of
// the three spaces, together with what wrote it and where that comes from,
// and two claims of one name in one space from two sources are refused at
// the declaration, before protoc or a Go build ever sees the files
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "irlookup.hpp"

namespace geas {

// The three namespaces the bridge writes into
enum class BridgeSpace { Proto, Go, TypeScript };

// One name the bridge writes, what writes it, and where that comes from: a
// declaration's span when isDeclared, the pledge, signal, or contract that
// brings it otherwise, and -1 for the fixed surface
struct BridgeName {
    std::string name;
    std::string origin;
    BridgeSpace space;
    std::int64_t lo;
    std::int64_t hi;
    bool isDeclared;
};

/**
 * The Go identifier protoc-gen-go and protoc-gen-go-grpc spell a proto
 * name as, their GoCamelCase rule: an underscore before a lowercase letter
 * drops and the letter rises, a leading one becomes X, and the first letter
 * of every run rises.
 * @params name - a proto message, enum, service, or rpc name
 * @returns {std::string} - the Go spelling
 */
std::string goCamelCase(std::string_view name);

/**
 * Claims a proto message or enum name in the .proto and its GoCamelCase type
 * in Go.
 * @params names - the claims, message - the proto name, origin - what writes it,
 * lo, hi - where it comes from, isDeclared - whether a program declaration names it
 * @returns {void}
 */
void claimMessage(std::vector<BridgeName>& names, std::string_view message,
                  std::string_view origin, std::int64_t lo, std::int64_t hi, bool isDeclared);

/**
 * Claims the fixed surface and every public contract's own names, the
 * .proto's, the gRPC stubs', and both session wrappers'.
 * @params lookup - the module, names - the claims to append to
 * @returns {void}
 */
void claimSurfaceNames(const IRLookup& lookup, std::vector<BridgeName>& names);

/**
 * Refuses every name two sources claim in one space, once per pair of
 * sources, at the declaration when one of them is a program's own.
 * @params lookup - the module whose faults collect the refusals, names - the claims
 * @returns {void}
 */
void checkBridgeNames(const IRLookup& lookup, const std::vector<BridgeName>& names);

}  // namespace geas
